#include <NinaUI>
#include "VulkanOutput.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/extensions/Xcomposite.h>
#include <X11/extensions/XShm.h>
#include <sys/shm.h>
#include <atomic>
#include <algorithm>
#include <clocale>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <optional>
#include <thread>

namespace ui = NinaUI;
namespace fs = std::filesystem;
using chihaya::ScaleFilter;

static auto messages() {
    auto dir = fs::canonical("/proc/self/exe").parent_path();
    auto path = dir/"strings.tsv";
    if (!fs::exists(path)) path = dir.parent_path()/"share/chihayascaling/strings.tsv";
    std::ifstream file(path);
    if (!file) throw std::runtime_error("Missing " + path.string());
    const char* lang = std::getenv("LC_ALL");
    if (!lang || !*lang) lang = std::getenv("LC_MESSAGES");
    if (!lang || !*lang) lang = std::getenv("LANG");
    bool zh = lang && std::string_view(lang).starts_with("zh");
    std::map<std::string,std::string> result;
    std::string key,en,cn;
    while (getline(file,key,'\t') && getline(file,en,'\t') && getline(file,cn)) {
        if (cn.ends_with('\r')) cn.pop_back();
        result[key] = zh ? cn : en;
    }
    return result;
}

// X11 has asynchronous errors when a client disappears between enumeration and capture.
static Display* captureDisplay;
static XErrorHandler previousError;
static int xerror;
static int onError(Display* d, XErrorEvent* e) {
    if (d != captureDisplay) return previousError(d,e);
    xerror = e->error_code;
    return 0;
}

static void collectWindows(Display* d,Window container,int depth,
                           std::vector<std::pair<Window,std::string>>& result) {
    Window root,parent,*children{};
    unsigned count{};
    if (!XQueryTree(d,container,&root,&parent,&children,&count)) return;
    for (unsigned i=0;i<count;++i) {
        XWindowAttributes a{};
        XTextProperty title{};
        if (!XGetWindowAttributes(d,children[i],&a) || a.map_state!=IsViewable || a.depth<24) continue;
        if (depth) collectWindows(d,children[i],depth-1,result);
        if (a.override_redirect || !XGetWMName(d,children[i],&title)) continue;
        int length{};
        char** names{};
        if (Xutf8TextPropertyToTextList(d,&title,&names,&length)>=0 && length &&
            *names[0] && std::string_view(names[0])!="ChihayaScaling")
            result.emplace_back(children[i],names[0]);
        if (names) XFreeStringList(names);
        XFree(title.value);
    }
    XFree(children);
}

static std::vector<std::pair<Window,std::string>> windows(Display* d) {
    std::vector<std::pair<Window,std::string>> result;
    collectWindows(d,DefaultRootWindow(d),2,result);
    return result;
}

// NinaUI has no Vulkan surface handle on GTK. Keep the output and capture XIDs here.
struct Session {
    Display* d;
    Window src{},out{};
    Pixmap pixmap{};
    Atom close{};
    bool redirected{};
    XShmSegmentInfo shm{};
    XImage* shared{};
    int w{},h{},ow{},oh{};
    std::unique_ptr<chihaya::VulkanOutput> vk;
    explicit Session(Display* display):d(display) {}
    ~Session() {
        vk.reset();
        if (shared) {
            XShmDetach(d,&shm);
            XSync(d,False);
            XDestroyImage(shared);
            shmdt(shm.shmaddr);
        }
        if (pixmap) XFreePixmap(d,pixmap);
        if (redirected) XCompositeUnredirectWindow(d,src,CompositeRedirectAutomatic);
        if (out) XDestroyWindow(d,out);
        XSync(d,False);
    }
    // A remote X server or a separate IPC namespace can reject MIT-SHM.
    void tryShared(const XWindowAttributes& a) {
        if (!XShmQueryExtension(d)) return;
        auto image=XShmCreateImage(d,a.visual,a.depth,ZPixmap,nullptr,&shm,w,h);
        if (!image) return;
        if (image->bits_per_pixel==32 && image->byte_order==LSBFirst) {
            shm.shmid=shmget(IPC_PRIVATE,size_t(image->bytes_per_line)*h,IPC_CREAT|0600);
            if (shm.shmid>=0) {
                shm.shmaddr=static_cast<char*>(shmat(shm.shmid,nullptr,0));
                if (shm.shmaddr!=reinterpret_cast<char*>(-1)) {
                    image->data=shm.shmaddr;
                    xerror=0;
                    bool attached=XShmAttach(d,&shm);
                    XSync(d,False);
                    if (attached && !xerror) shared=image;
                    else shmdt(shm.shmaddr);
                }
                shmctl(shm.shmid,IPC_RMID,nullptr);
            }
        }
        if (!shared) XDestroyImage(image);
    }
    void start(Window id,int factor) {
        src=id;
        XWindowAttributes a{};
        if (!XGetWindowAttributes(d,src,&a) || a.map_state!=IsViewable ||
            (a.depth!=24 && a.depth!=32) || a.visual->red_mask!=0xff0000 || a.visual->blue_mask!=255)
            throw std::runtime_error("Unsupported X11 window");
        w=a.width;
        h=a.height;
        tryShared(a);
        int event,error;
        if (XCompositeQueryExtension(d,&event,&error)) {
            xerror=0;
            XCompositeRedirectWindow(d,src,CompositeRedirectAutomatic);
            XSync(d,False);
            redirected=!xerror;
            xerror=0;
            pixmap=XCompositeNameWindowPixmap(d,src);
            XSync(d,False);
            if (xerror) pixmap=0;
        }
        double scale=std::min({double(factor),0.95*WidthOfScreen(a.screen)/w,0.9*HeightOfScreen(a.screen)/h});
        ow=std::max(1,int(w*scale));
        oh=std::max(1,int(h*scale));
        out=XCreateSimpleWindow(d,a.root,50,50,ow,oh,0,0,0);
        XStoreName(d,out,"ChihayaScaling - Vulkan");
        close=XInternAtom(d,"WM_DELETE_WINDOW",False);
        XSetWMProtocols(d,out,&close,1);
        XSelectInput(d,out,StructureNotifyMask|KeyPressMask);
        XMapRaised(d,out);
        XSync(d,False);
        vk=std::make_unique<chihaya::VulkanOutput>(d,out,w,h,true);
    }
    bool frame(ScaleFilter filter,float strength=0.85f) {
        while (XPending(d)) {
            XEvent e{};
            XNextEvent(d,&e);
            if (e.xany.window!=out) continue;
            if ((e.type==ClientMessage && Atom(e.xclient.data.l[0])==close) ||
                (e.type==KeyPress && XLookupKeysym(&e.xkey,0)==XK_Escape) ||
                (e.type==ConfigureNotify && (e.xconfigure.width!=ow || e.xconfigure.height!=oh))) return false;
        }
        XWindowAttributes a{};
        if (!XGetWindowAttributes(d,src,&a) || a.map_state!=IsViewable || a.width!=w || a.height!=h) return false;
        if (shared && XShmGetImage(d,pixmap ? pixmap : src,shared,0,0,AllPlanes)) {
            vk->present(shared->data,shared->bytes_per_line,filter,strength);
            return true;
        }
        auto release=[](XImage* image){XDestroyImage(image);};
        std::unique_ptr<XImage,decltype(release)> image(
            XGetImage(d,pixmap ? pixmap : src,0,0,w,h,AllPlanes,ZPixmap),release);
        if (!image || image->bits_per_pixel!=32 || image->byte_order!=LSBFirst) return false;
        vk->present(image->data,image->bytes_per_line,filter,strength);
        return true;
    }
};

// Only the worker touches the X11 connection while a session is active.
struct Playback {
    Session session;
    std::atomic<ScaleFilter> filter;
    std::atomic<float> strength;
    std::atomic_bool done{};
    std::atomic_uint frames{};
    std::string error;
    std::jthread worker;

    Playback(Display* d,Window source,int scale,ScaleFilter initial,float amount=0.85f)
        :session(d),filter(initial),strength(amount) {
        session.start(source,scale);
        worker=std::jthread([this](std::stop_token stop) {
            try {
                while (!stop.stop_requested() && session.frame(filter,strength)) ++frames;
            } catch (const std::exception& e) { error=e.what(); }
            done=true;
        });
    }
};

static void testPlayback(Display* d) {
    auto src=XCreateSimpleWindow(d,DefaultRootWindow(d),0,0,320,180,0,0,0x1188bb);
    XStoreName(d,src,"Chihaya playback");
    XMapWindow(d,src);
    XSync(d,False);
    XWindowAttributes a{};
    for (int i=0;i<100;++i) {
        if (XGetWindowAttributes(d,src,&a) && a.map_state==IsViewable) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    {
        Playback play(d,src,2,ScaleFilter::Linear);
        for (int i=0;i<100 && !play.done && play.frames<8;++i) {
            if (play.frames>=3) play.filter=ScaleFilter::Nearest;
            std::this_thread::sleep_for(std::chrono::milliseconds(30));
        }
        if (play.done) throw std::runtime_error("Worker failed: "+play.error);
        if (play.frames<8) throw std::runtime_error("Worker timeout");
        std::cout<<"PASS playback, frames="<<play.frames<<", shm="<<bool(play.session.shared)<<std::endl;
    }
    XDestroyWindow(d,src);
}

static void smoke(Display* d) {
    auto src=XCreateSimpleWindow(d,DefaultRootWindow(d),0,0,160,90,0,0,0);
    XStoreName(d,src,"Chihaya test");
    XMapWindow(d,src);
    XSync(d,False);
    for (int attempt=0;;++attempt) {
        auto list=windows(d);
        if (std::any_of(list.begin(),list.end(),[&](auto& item){return item.first==src;})) break;
        if (attempt==100) throw std::runtime_error("Source missing");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Session s(d);
    s.start(src,2);
    std::cout<<"Vulkan "<<s.vk->deviceName()<<" "<<s.ow<<"x"<<s.oh<<" composite="<<bool(s.pixmap)<<std::endl;
    auto gc=XCreateGC(d,src,0,nullptr);
    for (unsigned color:{0xff2200u,0x11ff33u}) {
        XSetForeground(d,gc,color);
        XFillRectangle(d,src,gc,80,0,80,90);
        bool ok=false;
        for (int i=0;i<40 && !ok;++i) {
            if (!s.frame(color==0x11ff33u ? ScaleFilter::Linear : ScaleFilter::Nearest))
                throw std::runtime_error("Lost capture");
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            auto image=XGetImage(d,s.out,0,0,320,180,AllPlanes,ZPixmap);
            if (!image) continue;
            ok=(XGetPixel(image,150,80)&0xffffff)==0 && (XGetPixel(image,170,80)&0xffffff)==color;
            XDestroyImage(image);
        }
        if (!ok) throw std::runtime_error("Scaled pixel mismatch");
    }
    XFreeGC(d,gc);
    XDestroyWindow(d,src);
    if (s.frame(ScaleFilter::Nearest)) throw std::runtime_error("Lost window still captured");
    std::cout<<"PASS capture, nearest, bilinear, source teardown\n";
}

static void testFilters(Display* d) {
#ifdef CHI_FILTERS
    auto src=XCreateSimpleWindow(d,DefaultRootWindow(d),0,0,160,90,0,0,0);
    XStoreName(d,src,"Chihaya filters");
    XMapWindow(d,src);
    XWindowAttributes a{};
    for (int i=0;i<100;++i) {
        if (XGetWindowAttributes(d,src,&a) && a.map_state==IsViewable) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    Session s(d);
    s.start(src,2);
    auto gc=XCreateGC(d,src,0,nullptr);
    std::cout<<s.vk->deviceName()<<std::endl;
    // A unique marker per filter rejects stale presents. Test a non-symmetric step separately.
    const char* names[]={"enhance","lanczosPlus","bicubic","easu+rcas","nis","lanczos"};
    for (int i = 0; i < int(std::size(names)); ++i) {
        auto filter=ScaleFilter(int(ScaleFilter::Enhance)+i);
        unsigned marker=0x2050c0+i*0x100000;
        XSetForeground(d,gc,marker);
        XFillRectangle(d,src,gc,0,0,160,90);
        XSetForeground(d,gc,0x303030);
        XFillRectangle(d,src,gc,0,45,80,45);
        XSetForeground(d,gc,0xc0c0c0);
        XFillRectangle(d,src,gc,80,45,80,45);
        bool ok=false;
        for (int n=0;n<60 && !ok;++n) {
            if (!s.frame(filter)) throw std::runtime_error("Filter capture lost");
            std::this_thread::sleep_for(std::chrono::milliseconds(16));
            auto image=XGetImage(d,s.out,0,0,320,180,AllPlanes,ZPixmap);
            if (!image) continue;
            auto sample=[&](int x,int y){return unsigned(XGetPixel(image,x,y)&0xffffff);};
            auto edge=sample(159,135)&255;
            ok=sample(40,30)==marker && sample(40,135)==0x303030 && sample(280,135)==0xc0c0c0 &&
               edge>=48 && edge<120;
            if (filter == ScaleFilter::Lanczos || filter == ScaleFilter::LanczosPlus ||
                filter == ScaleFilter::Bicubic) {
                ok = ok && edge >= 76 && edge <= 79;
            }
            if (ok) std::cout<<"PASS "<<names[i]<<" edge="<<edge<<std::endl;
            if (n==59) std::cerr<<names[i]<<" marker="<<std::hex<<sample(40,30)<<std::dec<<" edge="<<edge<<'\n';
            XDestroyImage(image);
        }
        if (!ok) throw std::runtime_error("Filter output mismatch");
    }
    XFreeGC(d,gc);
    XDestroyWindow(d,src);
#else
    throw std::runtime_error("Built without CHI_FILTERS");
#endif
}

static int run(std::string_view mode) {
    const bool test=mode=="--smoke" || mode=="--test-playback" || mode=="--test-filters";
    ui::Application app;
    std::unique_ptr<Display,decltype(&XCloseDisplay)> display(XOpenDisplay(nullptr),XCloseDisplay);
    if (!display) throw std::runtime_error("X11 / XWayland display unavailable");
    auto d=captureDisplay=display.get();
    previousError=XSetErrorHandler(onError);
    auto t=messages();
    ui::Window win({"ChihayaScaling",{560,310},false});
    ui::Label title(win,t.at("target")),filter(win,t.at("filter")),size(win,t.at("size")),status(win,t.at("ready"));
    title.position(20,12).size(380,26);
    filter.position(20,96).size(240,26);
    size.position(290,96).size(240,26);
    status.position(20,244).size(390,44);
    ui::Button refresh(win,t.at("refresh")),start(win,t.at("start"));
    refresh.position(420,44).size(120,36);
    start.position(420,244).size(120,38);
    ui::WidgetOptions filters{.items={t.at("linear"),t.at("nearest")}};
#ifdef CHI_FILTERS
    for (auto key:{"enhance","lanczos","bicubic","fsr","nis"}) filters.items.push_back(t.at(key));
#endif
    ui::ComboBox algorithm(win,filters);
    ui::Label amount(win,t.at("strength"));
    ui::Slider strength(win,ui::WidgetOptions{.maximum=150});
    amount.position(20,184).size(180,36);
    strength.position(202,184).size(338,36).value(85).enabled(false);
    ui::ComboBox ratio(win,ui::WidgetOptions{.items={"1x","2x","3x"}});
    algorithm.position(20,128).size(250,36).value(0);
    ratio.position(290,128).size(250,36).value(1);
    std::optional<ui::ComboBox> target;
    std::vector<std::pair<Window,std::string>> list;
    std::optional<Playback> session;
    auto reload=[&] {
        if (session) return;
        list=windows(d);
        ui::WidgetOptions options;
        for (auto& item:list) options.items.push_back(item.second);
        if (list.empty()) options.items.push_back(t.at("empty"));
        target.emplace(win,options);
        target->position(20,44).size(390,36).value(0);
        start.enabled(!list.empty());
    };
    auto stop=[&](std::string text) {
        session.reset();
        target->enabled(true);
        refresh.enabled(true);
        ratio.enabled(true);
        start.text(t.at("start"));
        status.text(text);
    };
    refresh.on_click(reload);
    reload();
    start.on_click([&] {
        if (session) return stop(t.at("ready"));
        try {
            if (target->value()<0 || ratio.value()<0 || algorithm.value()<0) return;
            session.emplace(d,list.at(target->value()).first,ratio.value()+1,
                            ScaleFilter(algorithm.value()),strength.value()/100.f);
            target->enabled(false);
            refresh.enabled(false);
            ratio.enabled(false);
            start.text(t.at("stop"));
            status.text(session->session.vk->deviceName());
        } catch (const std::exception& e) { stop(e.what()); }
    });
    win.on_close([&]{app.quit();});
    win.show();
    algorithm.on_change([&] {
        if (algorithm.value()<0) return;
        auto selected=ScaleFilter(algorithm.value());
        strength.enabled(selected==ScaleFilter::Enhance || selected==ScaleFilter::Fsr || selected==ScaleFilter::Nis);
        if (session) session->filter=selected;
    });
    strength.on_change([&] {
        if (session) session->strength=strength.value()/100.f;
    });
    auto timer=ui::start_timer(150,[&] {
        try {
            if (test) {
                if (mode=="--smoke") smoke(d);
                else if (mode=="--test-filters") testFilters(d);
                else testPlayback(d);
                app.quit();
            } else if (session && session->done)
                stop(session->error.empty() ? t.at("lost") : session->error);
        } catch (const std::exception& e) {
            std::cerr<<e.what()<<std::endl;
            if (test) app.quit(1);
            else stop(e.what());
        }
    });
    auto result=app.run();
    ui::stop_timer(timer);
    return result;
}

int main(int argc,char** argv) try {
    XInitThreads();
    return run(argc>1 ? argv[1] : "");
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
