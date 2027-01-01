#include "pch.h"
#include "Ui.h"
#include "Resource.h"
#include <nina/native.h>
#include <shlobj.h>
#include <shellapi.h>
#include <wincodec.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <d3d12.h>
#include <wrl/client.h>
#include <winrt/base.h>
#include <format>
#include <set>
#include <commctrl.h>
#include <map>
#include <condition_variable>
#include <uxtheme.h>
#pragma comment(lib, "uxtheme.lib")
#include <algorithm>
using std::max;
using std::min;
#include <gdiplus.h>
#include <charconv>
#include <bcrypt.h>
#include <sstream>
#include <d3dkmthk.h>
#include "Strings.h"

namespace chihaya {
fs::path profilesDir() {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) {
        return {};
    }
    fs::path root(path);
    CoTaskMemFree(path);
    return root / "ChihayaScaling" / "Profiles";
}

fs::path program(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) {
        return {};
    }
    std::wstring buf(32768, 0);
    DWORD n = DWORD(buf.size());
    if (!QueryFullProcessImageNameW(process, 0, buf.data(), &n)) {
        n = 0;
    }
    CloseHandle(process);
    buf.resize(n);
    return buf;
}

// NinaUI 1.0 has no window icon, global hotkey or pointer-up API.
// Keep the borrowed native handle local to the Windows adapter.
static HWND handle(ui::Window &win) { return static_cast<HWND>(ui::native::handle(win)); }

// 本地内置渲染器在 UI 进程内运行，调度级别只随本次进程生效，不写入配置。
static int readPriority(HANDLE process) {
    D3DKMT_SCHEDULINGPRIORITYCLASS level{};
    if (D3DKMTGetProcessSchedulingPriorityClass(process, &level) < 0) {
        return -1;
    }
    return int(level);
}
int gpuPriority() { return readPriority(GetCurrentProcess()); }
static DWORD applyPriority(HANDLE process, int target) {
    auto code = D3DKMTSetProcessSchedulingPriorityClass(process, D3DKMT_SCHEDULINGPRIORITYCLASS(target));
    if (code < 0) {
        return DWORD(code);
    }
    if (readPriority(process) != target) {
        return ERROR_INVALID_DATA;
    }
    return ERROR_SUCCESS;
}
static uint64_t creationTime(HANDLE process) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) {
        return 0;
    }
    return uint64_t(created.dwHighDateTime) << 32 | created.dwLowDateTime;
}
int boostRenderer(std::wstring_view args) {
    std::wistringstream input{std::wstring(args)};
    DWORD pid{};
    uint64_t created{};
    int target = 5;
    if (!(input >> pid >> created) || !pid || !created) {
        return 1;
    }
    input >> std::ws;
    if (!input.eof()) {
        if (!(input >> target) || target < 0 || target > 5 || !(input >> std::ws).eof()) {
            return 1;
        }
    }
    // 同一进程句柄完成身份核验和设置，避免 PID 被复用。辅助进程不启动 UI。
    winrt::handle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_SET_INFORMATION, FALSE, pid));
    auto own = program(GetCurrentProcessId());
    std::wstring path(32768, 0);
    DWORD size = DWORD(path.size());
    if (!process || creationTime(process.get()) != created || own.empty() ||
        !QueryFullProcessImageNameW(process.get(), 0, path.data(), &size) || _wcsicmp(own.c_str(), path.c_str())) {
        return 2;
    }
    return int(applyPriority(process.get(), target));
}
DWORD setGpuPriority(int level) {
    auto result = applyPriority(GetCurrentProcess(), level);
    if (result != 0xC0000061u && result != 0xC0000022u) {
        return result;
    }
    // 仅在用户切换时且系统明确要求权限时请求 UAC。后台等待，不阻塞 NinaUI。
    auto app = program(GetCurrentProcessId());
    auto created = creationTime(GetCurrentProcess());
    if (app.empty() || !created) {
        return ERROR_INVALID_DATA;
    }
    auto args = std::format(L"--boost-renderer {} {} {}", GetCurrentProcessId(), created, level);
    SHELLEXECUTEINFOW info{sizeof(info)};
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.lpVerb = L"runas";
    info.lpFile = app.c_str();
    info.lpParameters = args.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) {
        return GetLastError();
    }
    winrt::handle helper(info.hProcess);
    if (!helper || WaitForSingleObject(helper.get(), INFINITE) != WAIT_OBJECT_0 ||
        !GetExitCodeProcess(helper.get(), &result)) {
        return ERROR_PROCESS_ABORTED;
    }
    if (!result && gpuPriority() != level) {
        return ERROR_INVALID_DATA;
    }
    return result;
}

// NinaUI has no notification-area API or cancellable close event.
static constexpr wchar_t instanceKey[] = L"ChihayaScaling.Main.72eb8469";
static constexpr UINT trayEvent = WM_APP + 431, wakeEvent = WM_APP + 432;
static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
static std::wstring startupCommand() {
    auto exe = program(GetCurrentProcessId());
    if (exe.empty()) {
        return {};
    }
    return L"\"" + exe.wstring() + L"\" --startup-tray";
}
bool startupToTray() {
    auto command = startupCommand();
    if (command.empty()) {
        return false;
    }
    std::wstring saved(32768, L'\0');
    DWORD bytes = DWORD(saved.size() * sizeof(wchar_t));
    auto result = RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                              L"ChihayaScaling", RRF_RT_REG_SZ, nullptr, saved.data(), &bytes);
    if (result != ERROR_SUCCESS || bytes < sizeof(wchar_t)) {
        return false;
    }
    saved.resize(bytes / sizeof(wchar_t) - 1);
    return saved == command;
}
bool setStartupToTray(bool enabled) {
    HKEY key{};
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr,
                        0, KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS result = ERROR_INVALID_DATA;
    if (enabled) {
        auto command = startupCommand();
        if (!command.empty()) {
            result = RegSetValueExW(key, L"ChihayaScaling", 0, REG_SZ,
                                   reinterpret_cast<const BYTE *>(command.c_str()),
                                   DWORD((command.size() + 1) * sizeof(wchar_t)));
        }
    } else {
        std::wstring saved(32768, L'\0');
        DWORD bytes = DWORD(saved.size() * sizeof(wchar_t));
        result = RegGetValueW(key, nullptr, L"ChihayaScaling", RRF_RT_REG_SZ, nullptr, saved.data(), &bytes);
        if (result == ERROR_SUCCESS && bytes >= sizeof(wchar_t)) {
            saved.resize(bytes / sizeof(wchar_t) - 1);
            if (saved == startupCommand()) {
                result = RegDeleteValueW(key, L"ChihayaScaling");
            } else {
                // 同名值可能属于另一安装目录，关闭当前副本的开关不能删除它。
                result = ERROR_INVALID_DATA;
            }
        }
        if (result == ERROR_FILE_NOT_FOUND) {
            result = ERROR_SUCCESS;
        }
    }
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}
bool firstInstance(ui::Window &win) {
    static winrt::handle mutex;
    if (mutex) {
        if (!SetPropW(handle(win), instanceKey, HANDLE(1))) {
            throw std::runtime_error("Instance");
        }
        return true;
    }
    auto raw = CreateMutexW(nullptr, FALSE, L"Local\\ChihayaScaling.Main.72eb8469");
    auto error = GetLastError();
    winrt::handle candidate(raw);
    if (!candidate) {
        throw std::runtime_error("CreateMutex");
    }
    if (error != ERROR_ALREADY_EXISTS) {
        if (!SetPropW(handle(win), instanceKey, HANDLE(1))) {
            throw std::runtime_error("Instance");
        }
        mutex = std::move(candidate);
        return true;
    }
    HWND main{};
    for (int i = 0; i < 60 && !main; ++i) {
        EnumWindows(
            [](HWND h, LPARAM out) -> BOOL {
                if (!GetPropW(h, instanceKey)) {
                    return TRUE;
                }
                *reinterpret_cast<HWND *>(out) = h;
                return FALSE;
            },
            LPARAM(&main));
        if (!main) {
            Sleep(50);
        }
    }
    if (main) {
        DWORD pid{};
        GetWindowThreadProcessId(main, &pid);
        AllowSetForegroundWindow(pid);
        PostMessageW(main, wakeEvent, 0, 0);
    }
    return false;
}
static bool notify(HWND owner, DWORD action) {
    NOTIFYICONDATAW icon{sizeof icon};
    icon.hWnd = owner;
    icon.uID = 1;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.hIcon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_CHIHAYASCALING));
    icon.uCallbackMessage = trayEvent;
    wcscpy_s(icon.szTip, L"ChihayaScaling");
    return Shell_NotifyIconW(action, &icon) != FALSE;
}
bool Tray::hide() {
    if (!notify(owner, NIM_ADD)) {
        return false;
    }
    ShowWindow(owner, SW_HIDE);
    return true;
}
void Tray::restore() {
    if (restoreTarget) {
        ShowWindow(restoreTarget, SW_SHOW);
        SetForegroundWindow(GetLastActivePopup(restoreTarget));
        return;
    }
    notify(owner, NIM_DELETE);
    int mode = SW_SHOW;
    if (IsIconic(owner)) {
        mode = SW_RESTORE;
    }
    ShowWindow(owner, mode);
    SetForegroundWindow(GetLastActivePopup(owner));
}
void Tray::restoreTo(ui::Window *win) {
    restoreTarget = nullptr;
    if (win) {
        restoreTarget = handle(*win);
    }
}
static LRESULT CALLBACK trayProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto &tray = *reinterpret_cast<Tray *>(data);
    if (msg == WM_CLOSE) {
        tray.close();
        return 0;
    }
    if (msg == wakeEvent) {
        tray.restore();
        return 0;
    }
    if (msg == taskbarCreated && !IsWindowVisible(h) && !notify(h, NIM_ADD)) {
        tray.restore();
    }
    if (msg != trayEvent) {
        return DefSubclassProc(h, msg, wp, lp);
    }
    if (lp == WM_LBUTTONDBLCLK) {
        tray.restore();
    }
    if (lp == WM_RBUTTONUP) {
        POINT p{};
        GetCursorPos(&p);
        auto menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, wide(tr("restoreWindow")).c_str());
        AppendMenuW(menu, MF_STRING, 2, wide(tr("exitApp")).c_str());
        SetMenuDefaultItem(menu, 1, FALSE);
        SetForegroundWindow(h);
        auto choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, h, nullptr);
        DestroyMenu(menu);
        PostMessageW(h, WM_NULL, 0, 0);
        if (choice == 1) {
            tray.restore();
        }
        if (choice == 2) {
            tray.quit();
        }
    }
    return 0;
}
void Tray::attach(ui::Window &win) {
    owner = handle(win);
    if (!SetWindowSubclass(owner, trayProc, 87, DWORD_PTR(this))) {
        throw std::runtime_error("Tray");
    }
}
Tray::~Tray() {
    if (!owner) {
        return;
    }
    RemovePropW(owner, instanceKey);
    RemoveWindowSubclass(owner, trayProc, 87);
    notify(owner, NIM_DELETE);
}
static LOGFONTW messageFont(UINT dpi) {
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    if (!SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi) ||
        !metrics.lfMessageFont.lfFaceName[0]) {
        wcscpy_s(metrics.lfMessageFont.lfFaceName, L"Segoe UI");
    }
    auto font = metrics.lfMessageFont;
    font.lfHeight = -MulDiv(14, dpi, 96);
    return font;
}
std::string systemFont() { return utf8(messageFont(96).lfFaceName); }
void titleTheme(ui::Window &win, bool dark) {
    BOOL enabled = dark;
    DwmSetWindowAttribute(handle(win), 20, &enabled, sizeof(enabled));
}

// NinaUI only accepts items at construction. Update the localized prefix
// without touching device names, profile names or the selection callback.
void replaceLabels(ui::ComboBox &box, const ui::WidgetOptions &labels) {
    auto h = static_cast<HWND>(ui::native::handle(box));
    int selected = box.value();
    for (int i = 0; i < int(labels.items.size()); ++i) {
        auto text = wide(labels.items[i]);
        if (SendMessageW(h, CB_INSERTSTRING, i, LPARAM(text.c_str())) == i) {
            SendMessageW(h, CB_DELETESTRING, i + 1, 0);
        }
    }
    box.value(selected);
    InvalidateRect(h, nullptr, FALSE);
}

// NinaUI has no owned, borderless modal window option.
void centerDialog(ui::Window &owner, ui::Window &shade, ui::Window &dialog) {
    RECT r{};
    GetClientRect(handle(owner), &r);
    MapWindowPoints(handle(owner), nullptr, reinterpret_cast<POINT *>(&r), 2);
    auto popup = [&](ui::Window &window, HWND parent, int w, int h) {
        auto hwnd = handle(window);
        SetWindowLongPtrW(hwnd, GWLP_HWNDPARENT, LONG_PTR(parent));
        SetWindowLongPtrW(hwnd, GWL_STYLE, WS_POPUP | WS_CLIPCHILDREN);
        SetWindowPos(hwnd, HWND_TOP, (r.left + r.right - w) / 2, (r.top + r.bottom - h) / 2, w, h,
                     SWP_FRAMECHANGED | SWP_NOACTIVATE);
    };
    popup(shade, handle(owner), r.right - r.left, r.bottom - r.top);
    auto dpi = GetDpiForWindow(handle(owner));
    popup(dialog, handle(shade), MulDiv(dialog.size().width, dpi, 96), MulDiv(dialog.size().height, dpi, 96));
    int rounded = 2;
    DwmSetWindowAttribute(handle(dialog), 33, &rounded, sizeof(rounded));
}

// NinaUI 1.0 schedules request_frame at a fixed 16 ms. Only queue dirty
// controls during transitions. The worker never calls NinaUI or draws.
class FrameClock {
    std::mutex mutex;
    std::condition_variable wake;
    std::set<HWND> pending;
    std::jthread thread;

  public:
    FrameClock()
        : thread([this](std::stop_token stop) {
              using Clock = std::chrono::steady_clock;
              HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                    SYNCHRONIZE | TIMER_MODIFY_STATE);
              HMONITOR previous{};
              int hz = 120;
              auto next = Clock::now();
              std::unique_lock lock(mutex);
              while (true) {
                  wake.wait(lock, [&] { return !pending.empty() || stop.stop_requested(); });
                  if (stop.stop_requested()) {
                      break;
                  }
                  auto hwnd = *pending.begin();
                  lock.unlock();
                  auto monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
                  if (monitor != previous) {
                      MONITORINFOEXW info{};
                      info.cbSize = sizeof(info);
                      DEVMODEW mode{};
                      mode.dmSize = sizeof(mode);
                      if (GetMonitorInfoW(monitor, &info) &&
                          EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode)) {
                          hz = std::clamp(int(mode.dmDisplayFrequency), 120, 500);
                      }
                      previous = monitor;
                  }
                  auto period = std::chrono::nanoseconds(1000000000 / hz);
                  next += period;
                  if (next < Clock::now()) {
                      next = Clock::now() + period;
                  }
                  LARGE_INTEGER due{};
                  due.QuadPart = -std::max(
                      1LL, std::chrono::duration_cast<std::chrono::nanoseconds>(next - Clock::now()).count() / 100);
                  if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
                      WaitForSingleObject(timer, 20);
                  } else {
                      std::this_thread::sleep_until(next);
                  }
                  lock.lock();
                  std::set<HWND> dirty;
                  dirty.swap(pending);
                  lock.unlock();
                  for (auto h : dirty) {
                      DWORD pid{};
                      GetWindowThreadProcessId(h, &pid);
                      if (pid == GetCurrentProcessId() && IsWindowVisible(h)) {
                          InvalidateRect(h, nullptr, FALSE);
                      }
                  }
                  lock.lock();
              }
              if (timer) {
                  CloseHandle(timer);
              }
          }) {}
    ~FrameClock() {
        std::lock_guard lock(mutex);
        thread.request_stop();
        wake.notify_one();
    }
    void request(HWND hwnd) {
        std::lock_guard lock(mutex);
        pending.insert(hwnd);
        wake.notify_one();
    }
};
static void queueFrame(HWND hwnd) {
    static FrameClock clock;
    clock.request(hwnd);
}
void animate(ui::Widget &item) { queueFrame(static_cast<HWND>(ui::native::handle(item))); }
float Transition::sample(float value, float milliseconds) {
    auto now = Clock::now();
    if (since == Clock::time_point{}) {
        since = now;
        start = target = value;
    }
    float t = std::min(1.f, std::chrono::duration<float, std::milli>(now - since).count() / milliseconds);
    float current = target;
    if (t != 1) {
        current = target + (start - target) * (1 - t) * (1 - t) * (1 - t);
    }
    if (target != value) {
        since = now;
        start = current;
        target = value;
    }
    return current;
}

// NinaUI ControlPaint 尚未提供展开状态与原生字体度量。
// TODO: 跨平台控件支持这些信息后，用自封装画布替换 GDI+ 并核对箭头和日文注音。
static bool graphicsReady() {
    struct Session {
        ULONG_PTR token{};
        bool buffered = SUCCEEDED(BufferedPaintInit());
        Session() {
            Gdiplus::GdiplusStartupInput input;
            Gdiplus::GdiplusStartup(&token, &input, nullptr);
        }
        ~Session() {
            if (token) {
                Gdiplus::GdiplusShutdown(token);
            }
            if (buffered) {
                BufferedPaintUnInit();
            }
        }
    };
    static Session session;
    return session.token != 0;
}
static std::map<HWND, Transition> transitions;
static std::set<HWND> trackingInputs;
struct InputSelection {
    int before = -1;
    int value = -1;
    bool open = false;
    bool transaction = false;
    bool pending = false;
};
static std::map<HWND, InputSelection> inputSelections;
static LRESULT CALLBACK inputProc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR kind, DWORD_PTR data) {
    bool dark = (data & 1) != 0;
    if (msg == WM_NCDESTROY) {
        trackingInputs.erase(h);
        inputSelections.erase(h);
        transitions.erase(h);
        RemoveWindowSubclass(h, inputProc, kind);
        return DefSubclassProc(h, msg, w, l);
    }
    if (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN || msg == WM_CHAR || msg == WM_MOUSEWHEEL) {
        auto p = inputSelections.find(h);
        if (p != inputSelections.end() && p->second.transaction && !p->second.open &&
            !SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0)) {
            // 新的收起态输入先承接上次判决，不能吞掉计时器到达前的连续按键。
            SendMessageW(h, CB_SETCURSEL, p->second.value, 0);
            p->second.transaction = false;
        }
    }
    // 进入时登记一次离开通知。后续移动仍交给原生控件，动画由帧时钟续画。
    if (msg == WM_MOUSEMOVE && !trackingInputs.contains(h)) {
        TRACKMOUSEEVENT event{sizeof(event), TME_LEAVE, h};
        if (TrackMouseEvent(&event)) {
            trackingInputs.insert(h);
        }
        InvalidateRect(h, nullptr, FALSE);
    } else if (msg == WM_MOUSELEAVE) {
        trackingInputs.erase(h);
        InvalidateRect(h, nullptr, FALSE);
    } else if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_ENABLE || msg == CB_SETCURSEL ||
               msg == CB_SHOWDROPDOWN || msg == TBM_SETPOS) {
        InvalidateRect(h, nullptr, FALSE);
    }
    if (msg == WM_ERASEBKGND && graphicsReady()) {
        return 1;
    }
    if (msg != WM_PAINT || !graphicsReady()) {
        return DefSubclassProc(h, msg, w, l);
    }
    PAINTSTRUCT ps{};
    auto screen = BeginPaint(h, &ps);
    RECT r{};
    GetClientRect(h, &r);
    // 背景、圆角、文字与箭头一起提交，系统无法分配缓冲时仍可直接绘制。
    HDC dc{};
    auto buffer = BeginBufferedPaint(screen, &r, BPBF_COMPATIBLEBITMAP, nullptr, &dc);
    if (!buffer) {
        dc = screen;
    }
    POINT pt{};
    GetCursorPos(&pt);
    ScreenToClient(h, &pt);
    bool enabled = IsWindowEnabled(h);
    bool active = enabled && (PtInRect(&r, pt) || GetFocus() == h);
    // 下拉框用边框表示焦点，鼠标离开后底色仍要淡出。
    if (kind == 1) {
        active = enabled && trackingInputs.contains(h) && PtInRect(&r, pt);
    }
    float hover = transitions[h].sample(float(active));
    if (hover != float(active)) {
        queueFrame(h);
    }
    float scale = GetDpiForWindow(h) / 96.f;
    Gdiplus::Color surface(255, 255, 255);
    if (dark) {
        surface = Gdiplus::Color(45, 45, 48);
    }
    if (kind == 1) {
        // Windows resets the combo region on resize. Paint all four corners
        // and the border in this same DC, independent of the parent's clip.
        auto old = SelectObject(dc, HFONT(SendMessageW(h, WM_GETFONT, 0, 0)));
        auto bg = RGB(255, 255, 255);
        auto fg = RGB(32, 36, 42);
        auto disabled = RGB(113, 119, 128);
        Gdiplus::Color header(248, 249, 251), edge(196, 202, 211), focus(0, 103, 177);
        if (dark) {
            bg = RGB(57, 57, 60);
            fg = RGB(245, 245, 245);
            disabled = RGB(172, 174, 180);
            header = Gdiplus::Color(32, 32, 32);
            edge = Gdiplus::Color(117, 120, 125);
            focus = Gdiplus::Color(99, 189, 255);
        }
        if (!enabled) {
            fg = disabled;
        }
        if (data & 2) {
            surface = header;
        }
        if (GetFocus() == h) {
            edge = focus;
        }
        {
            Gdiplus::Graphics g(dc);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            g.Clear(surface);
            float d = 12 * scale, x = r.right - d - .5f, y = r.bottom - d - .5f;
            Gdiplus::GraphicsPath path;
            path.AddArc(.5f, .5f, d, d, 180.f, 90.f);
            path.AddArc(x, .5f, d, d, 270.f, 90.f);
            path.AddArc(x, y, d, d, 0.f, 90.f);
            path.AddArc(.5f, y, d, d, 90.f, 90.f);
            path.CloseFigure();
            Gdiplus::Color fill;
            fill.SetFromCOLORREF(bg);
            Gdiplus::SolidBrush brush(fill);
            Gdiplus::Pen pen(edge, 1.f);
            g.FillPath(&brush, &path);
            // 与普通按钮相同，悬停时逐渐叠加 9% 强调色。
            if (hover > 0.f) {
                Gdiplus::SolidBrush tint(
                    Gdiplus::Color(static_cast<BYTE>(23.f * hover + .5f), focus.GetR(), focus.GetG(), focus.GetB()));
                g.FillPath(&tint, &path);
            }
            g.DrawPath(&pen, &path);
        }
        SetTextColor(dc, fg);
        SetBkMode(dc, TRANSPARENT);
        wchar_t text[1024]{};
        GetWindowTextW(h, text, 1024);
        RECT label{LONG(10 * scale), 0, r.right - LONG(30 * scale), r.bottom};
        if (annotateJapanese && activeLocale == Locale::ja) {
            std::wstring_view line(text);
            auto first = size_t(std::find_if(line.begin(), line.end(), katakana) - line.begin());
            if (first < line.size()) {
                auto end = first + 1;
                while (end < line.size() && katakana(line[end])) {
                    ++end;
                }
                auto reading = wide(katakanaEnglish(utf8(line.substr(first, end - first))));
                if (!reading.empty()) {
                    SIZE before{}, run{};
                    GetTextExtentPoint32W(dc, text, int(first), &before);
                    GetTextExtentPoint32W(dc, text + first, int(end - first), &run);
                    auto readingFont = CreateFontW(-int(9 * scale), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                                                   DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI");
                    if (readingFont) {
                        auto normal = SelectObject(dc, readingFont);
                        RECT top{label.left + before.cx, 1, std::min(label.right, label.left + before.cx + run.cx),
                                 LONG(12 * scale)};
                        DrawTextW(dc, reading.c_str(), -1, &top, DT_CENTER | DT_NOPREFIX | DT_SINGLELINE);
                        SelectObject(dc, normal);
                        DeleteObject(readingFont);
                        label.top = LONG(9 * scale);
                    }
                }
            }
        }
        DrawTextW(dc, text, -1, &label, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS);
        SelectObject(dc, old);
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        Gdiplus::Color color;
        color.SetFromCOLORREF(fg);
        Gdiplus::Pen pen(color, 1.2f * scale);
        float x = r.right - 15 * scale, y = r.bottom / 2.f + hover * scale;
        float d = scale;
        if (SendMessageW(h, CB_GETDROPPEDSTATE, 0, 0)) {
            d = -scale;
        }
        g.DrawLine(&pen, x - 4 * scale, y - 2 * d, x, y + 2 * d);
        g.DrawLine(&pen, x, y + 2 * d, x + 4 * scale, y - 2 * d);
    } else {
        RECT thumb{};
        SendMessageW(h, TBM_GETTHUMBRECT, 0, LPARAM(&thumb));
        Gdiplus::Graphics g(dc);
        g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
        g.Clear(surface);
        float x = (thumb.left + thumb.right) / 2.f, y = r.bottom / 2.f;
        Gdiplus::Color accent(0, 103, 183), ringColor(255, 255, 255);
        if (dark) {
            accent = Gdiplus::Color(99, 189, 255);
            ringColor = Gdiplus::Color(65, 65, 68);
        }
        if (!enabled) {
            accent = Gdiplus::Color(143, 145, 148);
        }
        Gdiplus::Pen rail(Gdiplus::Color(157, 161, 168), 3 * scale), progress(accent, 3 * scale);
        Gdiplus::SolidBrush knob(accent), ring(ringColor);
        g.DrawLine(&rail, 9 * scale, y, r.right - 9 * scale, y);
        g.DrawLine(&progress, 9 * scale, y, x, y);
        float radius = (5 + hover * 2) * scale;
        g.FillEllipse(&ring, x - 9 * scale, y - 9 * scale, 18 * scale, 18 * scale);
        g.FillEllipse(&knob, x - radius, y - radius, 2 * radius, 2 * radius);
    }
    if (buffer) {
        EndBufferedPaint(buffer, TRUE);
    }
    EndPaint(h, &ps);
    return 0;
}

// NinaUI has no font or collapsed selection-height setter for native inputs.
bool inputFocused(ui::Widget &widget) { return ui::native::handle(widget) == GetFocus(); }
// NinaUI 尚未公开下拉展开状态，集中在平台适配层查询，避免刷新时取消原生选择。
bool inputExpanded(ui::ComboBox &widget) {
    return SendMessageW(static_cast<HWND>(ui::native::handle(widget)), CB_GETDROPPEDSTATE, 0, 0) != 0;
}
void trackInputSelection(ui::ComboBox &widget) {
    auto h = static_cast<HWND>(ui::native::handle(widget));
    auto &s = inputSelections[h];
    s.before = widget.value();
    s.value = s.before;
}
std::optional<int> takeInputSelection(ui::ComboBox &widget) {
    auto h = static_cast<HWND>(ui::native::handle(widget));
    auto p = inputSelections.find(h);
    if (p == inputSelections.end() || p->second.open || !p->second.pending || inputExpanded(widget)) {
        return std::nullopt;
    }
    int value = p->second.value;
    p->second.pending = false;
    p->second.transaction = false;
    // 原生取消可能只关闭弹层而保留导航项；退出通知栈后恢复事务的最终值。
    widget.value(value);
    return value;
}
// NinaUI 尚未公开弹出列表宽度；用控件实际字体计算，避免长选项继承折叠框的窄宽度。
// TODO: NinaUI 提供列表宽度接口后，改由公共控件接口处理。
static void fitComboDropdown(HWND h) {
    auto dc = GetDC(h);
    if (!dc) {
        return;
    }
    auto font = HFONT(SendMessageW(h, WM_GETFONT, 0, 0));
    HGDIOBJ old{};
    if (font) {
        old = SelectObject(dc, font);
    }
    int width = 0;
    int n = int(SendMessageW(h, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < n; ++i) {
        int length = int(SendMessageW(h, CB_GETLBTEXTLEN, i, 0));
        if (length < 0 || length > 32768) {
            continue;
        }
        std::wstring text(length + 1, L'\0');
        if (SendMessageW(h, CB_GETLBTEXT, i, LPARAM(text.data())) == CB_ERR) {
            continue;
        }
        SIZE size{};
        if (GetTextExtentPoint32W(dc, text.data(), length, &size)) {
            width = std::max(width, int(size.cx));
        }
    }
    if (old) {
        SelectObject(dc, old);
    }
    ReleaseDC(h, dc);
    int dpi = GetDpiForWindow(h);
    width += MulDiv(44, dpi, 96);
    RECT bounds{};
    if (GetWindowRect(h, &bounds)) {
        width = std::max(width, int(bounds.right - bounds.left));
    }
    MONITORINFO monitor{sizeof(monitor)};
    if (GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &monitor)) {
        int limit = int(monitor.rcWork.right - monitor.rcWork.left) - MulDiv(24, dpi, 96);
        width = std::min(width, std::max(1, limit));
    }
    SendMessageW(h, CB_SETDROPPEDWIDTH, width, 0);
}
bool styleInput(ui::Widget &widget, bool dark) {
    auto hwnd = static_cast<HWND>(ui::native::handle(widget));
    wchar_t type[32]{};
    GetClassNameW(hwnd, type, 32);
    bool combo = !_wcsicmp(type, L"ComboBox");
    if (!_wcsicmp(type, TRACKBAR_CLASSW)) {
        SetWindowSubclass(hwnd, inputProc, 2, dark);
        InvalidateRect(hwnd, nullptr, FALSE);
        return false;
    }
    if (!combo && _wcsicmp(type, L"Edit")) {
        return false;
    }
    auto dpi = GetDpiForWindow(hwnd);
    struct Fonts {
        std::map<UINT, HFONT> handles;
        ~Fonts() {
            for (auto [key, font] : handles) {
                DeleteObject(font);
            }
        }
    };
    static Fonts fonts;
    auto &font = fonts.handles[dpi];
    if (!font) {
        auto face = messageFont(dpi);
        font = CreateFontIndirectW(&face);
    }
    if (font && SendMessageW(hwnd, WM_GETFONT, 0, 0) != LRESULT(font)) {
        SendMessageW(hwnd, WM_SETFONT, WPARAM(font), TRUE);
    }
    if (combo) {
        // 草案在 CBN_DROPDOWN 时按当前字体和选项测宽，切页时不遍历列表。
        bool draft = GetPropW(GetParent(hwnd), L"ChihayaDraftUi") != nullptr;
        if (!draft) {
            fitComboDropdown(hwnd);
        }
        DWORD_PTR flags = dark;
        if (widget.position().y < 110) {
            flags |= 2;
        }
        DWORD_PTR previous{};
        bool styled = draft && GetWindowSubclass(hwnd, inputProc, 1, &previous);
        if (!styled || previous != flags) {
            SetWindowSubclass(hwnd, inputProc, 1, flags);
        }
        COMBOBOXINFO ci{sizeof(ci)};
        if ((!styled || (previous & 1) != (flags & 1)) && GetComboBoxInfo(hwnd, &ci)) {
            auto theme = L"Explorer";
            if (dark) {
                theme = L"DarkMode_Explorer";
            }
            SetWindowTheme(ci.hwndList, theme, nullptr);
        }
        auto height = MulDiv(widget.size().height, dpi, 96) - 6;
        if (SendMessageW(hwnd, CB_GETITEMHEIGHT, -1, 0) != height) {
            SendMessageW(hwnd, CB_SETITEMHEIGHT, -1, height);
        }
        InvalidateRect(hwnd, nullptr, FALSE);
        return false;
    } else {
        int pad = MulDiv(7, dpi, 96);
        SendMessageW(hwnd, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(pad, pad));
    }
    // Leave the outer border to the parent Canvas. Retain the native hit
    // target, drop-down menu, caret and selection inside the rounded frame.
    RECT r{};
    GetWindowRect(hwnd, &r);
    int inset = MulDiv(5, dpi, 96);
    auto region = CreateRectRgn(inset, 3, r.right - r.left - inset, r.bottom - r.top - 3);
    if (region && !SetWindowRgn(hwnd, region, TRUE)) {
        DeleteObject(region);
    }
    return true;
}
ui::Size mainSize() {
    RECT area{};
    if (!SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0)) {
        return {1080, 700};
    }
    return {1080, std::clamp(MulDiv(area.bottom - area.top, 96, GetDpiForSystem()) - 60, 480, 784)};
}

// NinaUI exposes scrolling at window level only. Keep navigation outside the
// scrollable child, and repaint its fixed Canvas when native controls move.
static LRESULT CALLBACK formProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    bool dark = *reinterpret_cast<bool *>(data);
    if (msg == WM_COMMAND && l) {
        auto h = reinterpret_cast<HWND>(l);
        auto p = inputSelections.find(h);
        if (p != inputSelections.end()) {
            auto &s = p->second;
            int code = HIWORD(w);
            if (code == CBN_DROPDOWN) {
                if (s.transaction) {
                    // 上次事务尚未被计时器消费就再次展开，先保留其最终选择。
                    SendMessageW(h, CB_SETCURSEL, s.value, 0);
                }
                s.before = int(SendMessageW(h, CB_GETCURSEL, 0, 0));
                s.value = s.before;
                s.open = true;
                s.transaction = true;
                s.pending = false;
            } else if (code == CBN_SELENDOK && s.transaction) {
                s.value = int(SendMessageW(h, CB_GETCURSEL, 0, 0));
                s.pending = true;
            } else if (code == CBN_SELENDCANCEL && s.transaction) {
                s.value = s.before;
                s.pending = true;
            } else if (code == CBN_CLOSEUP && s.transaction) {
                // 未收到确认时也按取消处理，不把列表导航或悬停项当成提交。
                s.open = false;
                s.pending = true;
            } else if (code == CBN_SELCHANGE && !s.transaction) {
                s.value = int(SendMessageW(h, CB_GETCURSEL, 0, 0));
                s.pending = true;
            }
        }
    }
    // 键盘展开和点击外部收起时鼠标可能没动，按原生通知刷新箭头和选项。
    if (msg == WM_COMMAND && l &&
        (HIWORD(w) == CBN_DROPDOWN || HIWORD(w) == CBN_CLOSEUP || HIWORD(w) == CBN_SELCHANGE)) {
        DWORD_PTR flags{};
        auto child = reinterpret_cast<HWND>(l);
        if (HIWORD(w) == CBN_DROPDOWN) {
            fitComboDropdown(child);
        }
        if (GetWindowSubclass(child, inputProc, 1, &flags)) {
            InvalidateRect(child, nullptr, FALSE);
        }
    }
    COLORREF surface = RGB(255, 255, 255);
    if (dark) {
        surface = RGB(45, 45, 48);
    }
    if (msg == WM_COMMAND && (HIWORD(w) == CBN_SETFOCUS || HIWORD(w) == CBN_KILLFOCUS || HIWORD(w) == EN_SETFOCUS ||
                              HIWORD(w) == EN_KILLFOCUS)) {
        RECT rect{};
        if (GetPropW(hwnd, L"ChihayaDraftUi") && l && GetWindowRect(reinterpret_cast<HWND>(l), &rect)) {
            MapWindowPoints(nullptr, hwnd, reinterpret_cast<POINT *>(&rect), 2);
            InflateRect(&rect, 3, 3);
            InvalidateRect(hwnd, &rect, FALSE);
        } else {
            InvalidateRect(hwnd, nullptr, FALSE);
        }
    }
    if (msg == WM_CTLCOLOREDIT || msg == WM_CTLCOLORLISTBOX || msg == WM_CTLCOLORSTATIC) {
        auto dc = reinterpret_cast<HDC>(w);
        auto fill = RGB(255, 255, 255);
        auto ink = RGB(32, 36, 42);
        if (dark) {
            fill = RGB(57, 57, 60);
            ink = RGB(245, 245, 245);
        }
        SetTextColor(dc, ink);
        SetBkColor(dc, fill);
        SetDCBrushColor(dc, fill);
        return LRESULT(GetStockObject(DC_BRUSH));
    }
    // Native check boxes have no NinaUI paint hook. Preserve BM_GETCHECK,
    // keyboard focus and accessibility while replacing only the indicator.
    if (msg == WM_NOTIFY) {
        auto draw = reinterpret_cast<NMCUSTOMDRAW *>(l);
        auto control = draw->hdr.hwndFrom;
        if (draw->hdr.code == NM_CUSTOMDRAW && draw->dwDrawStage == CDDS_PREPAINT &&
            (GetWindowLongPtrW(control, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX) {
            auto dc = draw->hdc;
            auto r = draw->rc;
            auto px = [dpi = GetDpiForWindow(hwnd)](int n) { return MulDiv(n, dpi, 96); };
            bool on = SendMessageW(control, BM_GETCHECK, 0, 0) == BST_CHECKED;
            bool enabled = IsWindowEnabled(control);
            SetDCBrushColor(dc, surface);
            FillRect(dc, &r, HBRUSH(GetStockObject(DC_BRUSH)));
            auto edge = RGB(93, 98, 105);
            if (!enabled) {
                edge = RGB(154, 154, 154);
            } else if (on) {
                edge = RGB(0, 103, 183);
            } else if (dark) {
                edge = RGB(210, 210, 210);
            }
            if (!graphicsReady()) {
                return CDRF_DODEFAULT;
            }
            float phase = transitions[control].sample(float(on));
            if (phase != float(on)) {
                queueFrame(control);
            }
            {
                Gdiplus::Graphics g(dc);
                g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
                g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
                g.TranslateTransform((r.right - px(40)) / 2.f, (r.bottom - px(20)) / 2.f);
                float scale = GetDpiForWindow(hwnd) / 96.f;
                g.ScaleTransform(scale, scale);
                auto fill = [&](float x, float y, float width, float height, COLORREF rgb) {
                    Gdiplus::Color color;
                    color.SetFromCOLORREF(rgb);
                    Gdiplus::SolidBrush brush(color);
                    Gdiplus::GraphicsPath path;
                    path.AddArc(x, y, height, height, 90.f, 180.f);
                    path.AddArc(x + width - height, y, height, height, 270.f, 180.f);
                    path.CloseFigure();
                    g.FillPath(&brush, &path);
                };
                if ((draw->uItemState & CDIS_FOCUS) &&
                    !(SendMessageW(control, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS)) {
                    auto focus = RGB(0, 103, 177);
                    if (dark) {
                        focus = RGB(99, 189, 255);
                    }
                    fill(-3, -3, 46, 26, focus);
                    fill(-1.5f, -1.5f, 43, 23, surface);
                }
                fill(0, 0, 40, 20, edge);
                if (!on) {
                    fill(1, 1, 38, 18, surface);
                }
                auto dot = edge;
                if (on) {
                    dot = RGB(255, 255, 255);
                }
                fill(4 + 20 * phase, 4, 12, 12, dot);
            }
            return CDRF_SKIPDEFAULT;
        }
    }
    if (msg == WM_NCDESTROY) {
        RemovePropW(hwnd, L"ChihayaDraftUi");
        RemoveWindowSubclass(hwnd, formProc, id);
    }
    auto result = DefSubclassProc(hwnd, msg, w, l);
    if (msg == WM_MOUSEWHEEL || (msg == WM_VSCROLL && !l)) {
        InvalidateRect(hwnd, nullptr, FALSE);
    }
    return result;
}
// NinaUI 的子控件不会向窗口转发按键，只在选窗期间接收本窗口的 Esc。
static LRESULT CALLBACK focusCancelProc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, focusCancelProc, id);
    }
    if (msg == WM_KEYDOWN && w == VK_ESCAPE && !(l & (1L << 30))) {
        HWND start = reinterpret_cast<HWND>(data);
        if (IsWindowEnabled(start) && IsWindowEnabled(GetAncestor(h, GA_ROOT))) {
            SendMessageW(start, BM_CLICK, 0, 0);
            return 0;
        }
    }
    return DefSubclassProc(h, msg, w, l);
}
void focusCancelShortcut(ui::Window &win, ui::Window &form, ui::Button &start, bool enable) {
    auto set = [&](HWND h) {
        if (enable) {
            SetWindowSubclass(h, focusCancelProc, 1, DWORD_PTR(ui::native::handle(start)));
        } else {
            RemoveWindowSubclass(h, focusCancelProc, 1);
        }
    };
    for (auto root : {handle(win), handle(form)}) {
        set(root);
        for (auto child = GetWindow(root, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            set(child);
        }
    }
}

// NinaUI key events do not bubble from focused child controls. Keep these
// accelerators local to the visible HUD tools and leave text editing alone.
static LRESULT CALLBACK hudKeyProc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, hudKeyProc, id);
    }
    if (msg == WM_LBUTTONDOWN) {
        SendMessageW(h, WM_CHANGEUISTATE, MAKEWPARAM(UIS_SET, UISF_HIDEFOCUS), 0);
    }
    if (msg == WM_KEYDOWN && (w == 'Z' || w == 'Y') && GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0 &&
        GetKeyState(VK_SHIFT) >= 0) {
        HWND button = reinterpret_cast<HWND>(data);
        if (w == 'Z') {
            button = reinterpret_cast<HWND>(id);
        }
        if (IsWindowVisible(button) && IsWindowEnabled(button)) {
            SendMessageW(button, BM_CLICK, 0, 0);
            return 0;
        }
    }
    return DefSubclassProc(h, msg, w, l);
}
void hudShortcuts(ui::Window &parent, ui::Window &form, ui::Button &undo, ui::Button &redo) {
    for (auto root : {handle(parent), handle(form)}) {
        auto attach = [&](HWND h) {
            SetWindowSubclass(h, hudKeyProc, UINT_PTR(ui::native::handle(undo)), DWORD_PTR(ui::native::handle(redo)));
        };
        attach(root);
        for (auto child = GetWindow(root, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            wchar_t type[32]{};
            GetClassNameW(child, type, 32);
            if (!_wcsicmp(type, L"Button") || !_wcsicmp(type, L"ComboBox")) {
                attach(child);
            }
        }
    }
}
// NinaUI 1.0 exposes mouse-down but not mouse-up. Capture until release
// so a drag can finish outside the preview, even between two paints.
static LRESULT CALLBACK regionProc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    auto &edit = *reinterpret_cast<RegionEdit *>(data);
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, regionProc, id);
    }
    if (edit.dragging && (msg == WM_MOUSEMOVE || msg == WM_LBUTTONUP)) {
        auto dpi = GetDpiForWindow(h);
        ui::Point point{MulDiv(short(LOWORD(l)), 96, dpi), MulDiv(short(HIWORD(l)), 96, dpi)};
        point.y += reinterpret_cast<ui::Window *>(id)->scroll_offset();
        moveRegion(edit, point, msg == WM_MOUSEMOVE);
        InvalidateRect(h, nullptr, FALSE);
    }
    if (msg == WM_CAPTURECHANGED) {
        edit.dragging = false;
    }
    if (msg == WM_LBUTTONUP && GetCapture() == h) {
        ReleaseCapture();
    }
    auto result = DefSubclassProc(h, msg, w, l);
    if (msg == WM_LBUTTONDOWN && edit.dragging) {
        SetCapture(h);
    }
    return result;
}
void styleToggleParent(ui::Window &win, bool &dark) { SetWindowSubclass(handle(win), formProc, 2, DWORD_PTR(&dark)); }
// NinaUI 没有嵌入窗口的尺寸回调。保留表单的逻辑宽度和滚动位置。
static LRESULT CALLBACK mainResizeProc(HWND h, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(h, mainResizeProc, id);
    }
    auto result = DefSubclassProc(h, msg, w, l);
    if (msg != WM_GETMINMAXINFO && (msg != WM_SIZE || w == SIZE_MINIMIZED)) {
        return result;
    }
    const UINT dpi = GetDpiForWindow(h);
    auto px = [dpi](int n) { return MulDiv(n, dpi, 96); };
    if (msg == WM_GETMINMAXINFO) {
        RECT bounds{0, 0, px(1080), px(480)};
        AdjustWindowRectExForDpi(&bounds, GetWindowLongW(h, GWL_STYLE), FALSE, GetWindowLongW(h, GWL_EXSTYLE), dpi);
        reinterpret_cast<MINMAXINFO *>(l)->ptMinTrackSize = {bounds.right - bounds.left, bounds.bottom - bounds.top};
        return result;
    }
    RECT client{};
    if (!GetClientRect(h, &client)) {
        return result;
    }
    const auto flags = SWP_NOZORDER | SWP_NOACTIVATE;
    HWND form = reinterpret_cast<HWND>(id);
    HWND settings = reinterpret_cast<HWND>(data);
    if (GetPropW(form, L"ChihayaDraftUi")) {
        auto place = [&](HWND child, int x, int y, int w, int height, bool resize) {
            UINT childFlags = flags;
            if (!resize) {
                childFlags |= SWP_NOSIZE;
            }
            RECT current{};
            if (GetWindowRect(child, &current)) {
                MapWindowPoints(nullptr, h, reinterpret_cast<POINT *>(&current), 2);
                if (current.left == x && current.top == y) {
                    childFlags |= SWP_NOMOVE;
                }
                if (current.right - current.left == w && current.bottom - current.top == height) {
                    childFlags |= SWP_NOSIZE;
                }
            }
            if ((childFlags & (SWP_NOMOVE | SWP_NOSIZE)) == (SWP_NOMOVE | SWP_NOSIZE)) {
                return;
            }
            SetWindowPos(child, nullptr, x, y, w, height, childFlags);
        };
        // 水平拖动时表单宽度固定，避免重复触发子窗尺寸和布局更新。
        place(form, px(192) + (client.right - px(1080)) / 2, 0, px(888),
              std::max(1, int(client.bottom) - px(40)), true);
        place(settings, px(8), client.bottom - px(54), 0, 0, false);
        InvalidateRect(h, nullptr, FALSE);
        return result;
    }
    SetWindowPos(reinterpret_cast<HWND>(id), nullptr, px(192) + (client.right - px(1080)) / 2, 0, px(888),
                 std::max(1, int(client.bottom) - px(40)), flags);
    SetWindowPos(reinterpret_cast<HWND>(data), nullptr, px(8), client.bottom - px(54), 0, 0, flags | SWP_NOSIZE);
    InvalidateRect(h, nullptr, FALSE);
    return result;
}
void resizeMain(ui::Window &parent, ui::Window &form, ui::Button &settings) {
    if (!SetWindowSubclass(handle(parent), mainResizeProc, UINT_PTR(handle(form)),
                           DWORD_PTR(ui::native::handle(settings)))) {
        throw std::runtime_error("resize");
    }
}
void setDraftUi(ui::Window &form, int standard) {
    HWND hwnd = handle(form);
    if (executionImplementationStandard(standard) == 2147483647) {
        SetPropW(hwnd, L"ChihayaDraftUi", reinterpret_cast<HANDLE>(1));
    } else {
        RemovePropW(hwnd, L"ChihayaDraftUi");
    }
}
// NinaUI 暂无批量显示接口。只在已显示的草案页面合并子控件切换，避免提前显示初始化中的窗口。
void updatePage(ui::Window &form, const std::function<void()> &layout) {
    auto h = handle(form);
    if (!GetPropW(h, L"ChihayaDraftUi") || !IsWindowVisible(h)) {
        layout();
        return;
    }
    struct Resume {
        HWND h;
        ~Resume() {
            if (IsWindow(h)) {
                SendMessageW(h, WM_SETREDRAW, TRUE, 0);
                RedrawWindow(h, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_ALLCHILDREN);
            }
        }
    } resume{h};
    SendMessageW(h, WM_SETREDRAW, FALSE, 0);
    layout();
}
void embedForm(ui::Window &parent, ui::Window &form, bool &dark, RegionEdit &edit) {
    auto child = handle(form);
    auto px = [dpi = GetDpiForWindow(handle(parent))](int n) { return MulDiv(n, dpi, 96); };
    SetWindowLongPtrW(child, GWL_STYLE, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VSCROLL);
    SetWindowLongPtrW(child, GWL_EXSTYLE, WS_EX_CONTROLPARENT);
    SetParent(child, handle(parent));
    if (GetParent(child) != handle(parent) || !SetWindowSubclass(child, formProc, 2, DWORD_PTR(&dark)) ||
        !SetWindowSubclass(child, regionProc, UINT_PTR(&form), DWORD_PTR(&edit)) ||
        !SetWindowPos(child, nullptr, px(192), 0, px(888), px(parent.size().height - 40),
                      SWP_FRAMECHANGED | SWP_NOACTIVATE)) {
        throw std::runtime_error("form");
    }
}
void setIcon(ui::Window &win) {
    auto hwnd = handle(win);
    for (int kind : {ICON_SMALL, ICON_BIG}) {
        int metric = SM_CXICON;
        if (kind == ICON_SMALL) {
            metric = SM_CXSMICON;
        }
        int size = GetSystemMetricsForDpi(metric, GetDpiForWindow(hwnd));
        auto icon = LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_CHIHAYASCALING), IMAGE_ICON, size, size,
                               LR_SHARED);
        SendMessageW(hwnd, WM_SETICON, kind, LPARAM(icon));
    }
}
// NinaUI Canvas does not yet expose area filtering or cached image handles.
// TODO: move thumbnail sampling to NinaUI when Canvas supports it.
static fs::path badgePath(bool app = false) {
    wchar_t module[32768]{};
    if (!GetModuleFileNameW(nullptr, module, 32768)) {
        return {};
    }
    if (app) {
        return fs::path(module).parent_path() / L"ChihayaScaling.png";
    }
    return fs::path(module).parent_path() / L"qualification.jpg";
}
bool openLicense(ui::Window &win) {
    auto file = badgePath().parent_path() / L"LICENSE";
    wchar_t system[MAX_PATH]{};
    if (!GetSystemDirectoryW(system, MAX_PATH) || GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    return INT_PTR(ShellExecuteW(handle(win), L"open", (fs::path(system) / L"notepad.exe").c_str(),
                                 (L"\"" + file.wstring() + L"\"").c_str(), nullptr, SW_SHOWNORMAL)) > 32;
}
void openFluxLink(ui::Window &win) {
    ShellExecuteW(handle(win), L"open", wide(fluxLink).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}
static LRESULT CALLBACK badgeProc(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR action) {
    if (msg == WM_DESTROY) {
        if (auto tip = RemovePropW(h, L"ChihayaHolidayTip")) {
            DestroyWindow(static_cast<HWND>(tip));
        }
        DeleteObject(reinterpret_cast<HBITMAP>(SendMessageW(h, STM_SETIMAGE, IMAGE_BITMAP, 0)));
    }
    if (GetDlgCtrlID(h) == 0x5c13) {
        return DefSubclassProc(h, msg, wp, lp);
    }
    if (msg == WM_SETCURSOR) {
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        return TRUE;
    }
    if (msg == WM_LBUTTONUP) {
        if (action) {
            (*reinterpret_cast<std::function<void()> *>(action))();
        } else {
            ShellExecuteW(h, L"open", badgePath(true).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return 0;
    }
    return DefSubclassProc(h, msg, wp, lp);
}
static constexpr bool christmasDay(int month, int day) {
    return month == 12 && (day == 24 || day == 25);
}
static_assert(!christmasDay(12, 23) && christmasDay(12, 24) && christmasDay(12, 25) &&
              !christmasDay(12, 26) && !christmasDay(1, 1) && !christmasDay(1, 2));

// NinaUI 的 Canvas 暂无内存位图入口。TODO: 自封装画布支持后迁移节日覆盖层。
static void holidayHat(BYTE *data, int side) {
    if (!graphicsReady()) {
        return;
    }
    Gdiplus::Bitmap dst(side, side, side * 4, PixelFormat32bppRGB, data);
    Gdiplus::Graphics g(&dst);
    g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias);
    g.ScaleTransform(side / 100.f, side / 100.f);
    Gdiplus::SolidBrush red(Gdiplus::Color(208, 38, 65)), white(Gdiplus::Color(255, 252, 248));
    Gdiplus::Pen edge(Gdiplus::Color(107, 49, 68), 1.3f);
    Gdiplus::GraphicsPath hat;
    hat.AddBezier(53, 9, 71, -2, 91, -3, 93, 22);
    hat.AddLine(93, 22, 84, 14);
    hat.AddLine(84, 14, 81, 25);
    hat.CloseFigure();
    g.FillPath(&red, &hat);
    g.DrawPath(&edge, &hat);
    Gdiplus::GraphicsPath brim;
    brim.AddBezier(51, 6, 63, 6, 77, 13, 84, 23);
    brim.AddBezier(84, 23, 87, 27, 82, 32, 78, 28);
    brim.AddBezier(78, 28, 70, 20, 61, 15, 50, 14);
    brim.AddBezier(50, 14, 45, 14, 45, 6, 51, 6);
    g.FillPath(&white, &brim);
    g.DrawPath(&edge, &brim);
    g.FillEllipse(&white, 88, 17, 11, 11);
    g.DrawEllipse(&edge, 88, 17, 11, 11);
}

static bool aboutImage(ui::Window &win, bool visible, int resource, int x, int y, int width, int height, bool dark,
                       std::function<void()> *action = nullptr) {
    using Microsoft::WRL::ComPtr;
    const bool app = resource == IDR_AVATAR;
    const bool chart = resource == IDR_COMPARISON || resource == IDR_CONSISTENCY || resource == IDR_COMPARISON_LATEST;
    int id = 0x5c12;
    if (chart) {
        id = 0x5c13;
    } else if (app) {
        id = 0x5c11;
    }
    HWND parent = handle(win), h = GetDlgItem(parent, id);
    if (!visible) {
        if (h) {
            ShowWindow(h, SW_HIDE);
        }
        return false;
    }
    auto px = [dpi = GetDpiForWindow(parent)](int n) { return MulDiv(n, dpi, 96); };
    const int side = px(width), rows = px(height);
    bool holiday = false;
    LONG_PTR styleKey = dark;
    if (app && GetPropW(parent, L"ChihayaDraftUi")) {
        SYSTEMTIME day{};
        GetLocalTime(&day);
        holiday = christmasDay(day.wMonth, day.wDay);
        if (holiday) {
            styleKey |= 2 + 4 * LONG_PTR(activeLocale.load());
        }
    }
    RECT bounds{};
    if (!h || !GetClientRect(h, &bounds) || bounds.right != side ||
        GetWindowLongPtrW(h, GWLP_USERDATA) != styleKey) {
        ComPtr<IWICImagingFactory> factory;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICBitmapScaler> scaler;
        ComPtr<IWICBitmapSource> pixels;
        ComPtr<IWICStream> stream;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)))) {
            return false;
        }
        // NinaUI draw_image accepts paths only. Decode embedded PNGs without writing a temporary file.
        if (resource) {
            auto module = GetModuleHandleW(nullptr);
            auto info = FindResourceW(module, MAKEINTRESOURCEW(resource), RT_RCDATA);
            if (!info) {
                return false;
            }
            auto bytes = static_cast<BYTE *>(LockResource(LoadResource(module, info)));
            if (!bytes || FAILED(factory->CreateStream(&stream)) ||
                FAILED(stream->InitializeFromMemory(bytes, SizeofResource(module, info))) ||
                FAILED(
                    factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) {
                return false;
            }
        } else if (FAILED(factory->CreateDecoderFromFilename(badgePath().c_str(), nullptr, GENERIC_READ,
                                                             WICDecodeMetadataCacheOnLoad, &decoder))) {
            return false;
        }
        if (FAILED(decoder->GetFrame(0, &frame)) || FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppPBGRA, frame.Get(), &pixels)) ||
            FAILED(scaler->Initialize(pixels.Get(), side, rows, WICBitmapInterpolationModeFant))) {
            return false;
        }
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), side, -rows, 1, 32, BI_RGB};
        void *data = nullptr;
        HBITMAP image = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &data, nullptr, 0);
        if (!image) {
            return false;
        }
        if (FAILED(scaler->CopyPixels(nullptr, side * 4, side * rows * 4, static_cast<BYTE *>(data)))) {
            DeleteObject(image);
            return false;
        }
        // SS_BITMAP needs opaque pixels. Remove the JPEG's white matte and
        // composite premultiplied edges onto the same surface as the card.
        auto p = static_cast<BYTE *>(data);
        for (int j = 0; j < rows; ++j) {
            for (int i = 0; i < side; ++i, p += 4) {
                if (chart) {
                    p[3] = 0;
                    continue;
                }
                if (app && i >= side * 96 / 100 && j >= side / 5 && j < side * 42 / 100) {
                    std::fill_n(p, 4, 0);
                }
                int white = 0;
                int transparent = 255 - p[3];
                if (!app) {
                    white = std::min({p[0], p[1], p[2]});
                    transparent = white;
                }
                if (!app && dark) {
                    // Give dark blue lettering a readable minimum luminance at its original coverage.
                    int opacity = 255 - white;
                    p[0] = BYTE(std::max(int(p[0]), white + opacity * 240 / 255));
                    p[1] = BYTE(std::max(int(p[1]), white + opacity * 183 / 255));
                    p[2] = BYTE(std::max(int(p[2]), white + opacity * 72 / 255));
                }
                for (int k = 0; k < 3; ++k) {
                    int base = 255;
                    if (dark) {
                        base = 45;
                        if (!k) {
                            base = 48;
                        }
                    }
                    p[k] = BYTE(p[k] - white + (transparent * base + 127) / 255);
                }
                p[3] = 0;
            }
        }
        if (!h) {
            DWORD style = WS_CHILD | SS_BITMAP;
            if (!chart) {
                style |= SS_NOTIFY;
            }
            h = CreateWindowExW(0, L"STATIC", L"", style, 0, 0, side, rows, parent,
                                reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            if (!h) {
                DeleteObject(image);
                return false;
            }
            SetWindowSubclass(h, badgeProc, id, DWORD_PTR(action));
        }
        if (app) {
            // 图标是原生 STATIC，NinaUI 的 Widget 提示接口无法绑定。
            if (auto old = RemovePropW(h, L"ChihayaHolidayTip")) {
                DestroyWindow(static_cast<HWND>(old));
            }
            if (holiday) {
                holidayHat(static_cast<BYTE *>(data), side);
                // GDI+ 写入非零 alpha 会让 SS_BITMAP 把已经合成好的头像当作透明背景。
                auto pixels = static_cast<BYTE *>(data);
                for (int i = 0; i < side * rows; ++i) {
                    pixels[4 * i + 3] = 0;
                }
                auto tip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                                           WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
                                           0, 0, 0, 0, h, nullptr, GetModuleHandleW(nullptr), nullptr);
                if (tip) {
                    auto greeting = wide(tr("christmasGreeting"));
                    TOOLINFOW tool{sizeof(TOOLINFOW)};
                    tool.uFlags = TTF_SUBCLASS | TTF_IDISHWND;
                    tool.hwnd = parent;
                    tool.uId = UINT_PTR(h);
                    tool.lpszText = greeting.data();
                    if (!SendMessageW(tip, TTM_ADDTOOLW, 0, LPARAM(&tool)) ||
                        !SetPropW(h, L"ChihayaHolidayTip", tip)) {
                        DestroyWindow(tip);
                    }
                }
            }
        }
        SetWindowLongPtrW(h, GWLP_USERDATA, styleKey);
        DeleteObject(reinterpret_cast<HBITMAP>(SendMessageW(h, STM_SETIMAGE, IMAGE_BITMAP, LPARAM(image))));
        if (SendMessageW(h, STM_GETIMAGE, IMAGE_BITMAP, 0) != LRESULT(image)) {
            DeleteObject(image);
        }
    }
    SetWindowPos(h, nullptr, px(x), px(y), side, rows, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    return true;
}
void showAppIcon(ui::Window &win, bool visible, int x, int y, int size, bool dark) {
    aboutImage(win, visible, IDR_AVATAR, x, y, size, size, dark);
}
bool showComparison(ui::Window &win, int x, int y, int width, int height, int chart) {
    int resource = IDR_COMPARISON;
    if (chart == 1) {
        resource = IDR_CONSISTENCY;
    } else if (chart == 2) {
        resource = IDR_COMPARISON_LATEST;
    }
    return aboutImage(win, true, resource, x, y, width, height, false);
}
bool showBadge(ui::Window &win, bool visible, int layout, int offset, bool dark, std::function<void()> &action) {
    if (layout) {
        return aboutImage(win, visible, IDR_QUALIFICATION, 134, 114 - offset, 104, 104, dark, &action);
    }
    return aboutImage(win, visible, IDR_QUALIFICATION, 689, 80 - offset, 108, 108, dark, &action);
}
// DWM excludes the invisible resize border, matching WGC's physical pixel origin.
std::optional<CropRect> detectClient(HWND hwnd, int w, int h) {
    RECT frame{}, client{};
    POINT origin{};
    if (IsIconic(hwnd) || FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof frame)) ||
        frame.right - frame.left != w || frame.bottom - frame.top != h || !GetClientRect(hwnd, &client) ||
        !ClientToScreen(hwnd, &origin)) {
        return {};
    }
    CropRect rect{origin.x - frame.left, origin.y - frame.top, client.right, client.bottom};
    if (rect.x < 0 || rect.y < 0 || rect.w < 64 || rect.h < 64 || rect.x + rect.w > w || rect.y + rect.h > h ||
        (rect.w == w && rect.h == h)) {
        return {};
    }
    return rect;
}

bool pointerPosition(ui::Window &win, ui::Point &position) {
    HWND hwnd = handle(win);
    POINT pt{};
    if (!GetCursorPos(&pt) || !ScreenToClient(hwnd, &pt)) {
        return false;
    }
    auto dpi = GetDpiForWindow(hwnd);
    position = {MulDiv(pt.x, 96, dpi), MulDiv(pt.y, 96, dpi)};
    int primary = VK_LBUTTON;
    if (GetSystemMetrics(SM_SWAPBUTTON)) {
        primary = VK_RBUTTON;
    }
    return (GetAsyncKeyState(primary) & 0x8000) != 0;
}

// NinaUI doesn't expose child-window hit testing across processes. Invert the
// centered viewport before delivering client coordinates to the source control.
static LRESULT CALLBACK outputPointer(HWND h, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR, DWORD_PTR data) {
    auto &s = *reinterpret_cast<Surface *>(data);
    if (msg == WM_CAPTURECHANGED || msg == WM_CANCELMODE || msg == WM_DESTROY || (msg == WM_SHOWWINDOW && !wp)) {
        if (auto drag = std::exchange(s.drag, nullptr)) {
            PostMessageW(drag, WM_CANCELMODE, 0, 0);
        }
        if (GetCapture() == h) {
            ReleaseCapture();
        }
    }
    if (msg < WM_MOUSEFIRST || msg > WM_MOUSELAST) {
        return DefSubclassProc(h, msg, wp, lp);
    }
    bool wheel = msg == WM_MOUSEWHEEL || msg == WM_MOUSEHWHEEL;
    if ((s.full || !fixOutputPointer) && !wheel) {
        return DefSubclassProc(h, msg, wp, lp);
    }
    if (!IsWindow(s.source)) {
        return 0;
    }
    POINT p{short(LOWORD(lp)), short(HIWORD(lp))};
    if (wheel) {
        HWND active = GetForegroundWindow();
        if (s.drag || !s.visible || s.closed || (active != s.source && (s.full || active != h))) {
            return 0;
        }
        if (!s.full && !ScreenToClient(h, &p)) {
            return 0;
        }
    }
    // 全屏的透传滚轮已带桌面坐标，预览才需要反向投影和黑边过滤。
    if (!s.full) {
        RECT out{}, frame{};
        if (!GetClientRect(h, &out) || !out.right || !out.bottom) {
            return 0;
        }
        auto [x, y, w, height] = s.crop;
        float k = fitScale(float(out.right), float(out.bottom), float(w), float(height), s.ratio);
        if (executionImplementationStandard(s.presentationStandard) == 2147483647) {
            // 捕获坐标仍用原裁剪，倍率上限按神经超分后的图像计算。
            k = fitScale(float(out.right), float(out.bottom), float(w * s.presentationScale),
                float(height * s.presentationScale), s.ratio) * s.presentationScale;
        }
        int u = int(std::floor((p.x + .5 - out.right * .5) / k + w * .5));
        int v = int(std::floor((p.y + .5 - out.bottom * .5) / k + height * .5));
        if (!s.drag && (u < 0 || u >= w || v < 0 || v >= height)) {
            return 0;
        }
        p = {x + std::clamp(u, 0, w - 1), y + std::clamp(v, 0, height - 1)};
        if (s.windowFrame) {
            if (FAILED(DwmGetWindowAttribute(s.source, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof frame)) &&
                !GetWindowRect(s.source, &frame)) {
                return 0;
            }
            p.x += frame.left;
            p.y += frame.top;
        } else if (!ClientToScreen(s.source, &p)) {
            return 0;
        }
    }
    HWND target = s.source;
    if (s.drag) {
        target = s.drag;
    }
    if (target != s.source && !IsChild(s.source, target)) {
        return 0;
    }
    POINT local = p;
    if (!ScreenToClient(target, &local)) {
        return 0;
    }
    while (!s.drag) {
        HWND child = ChildWindowFromPointEx(target, local, CWP_SKIPDISABLED | CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
        if (!child || child == target || !IsChild(s.source, child)) {
            break;
        }
        local = p;
        if (!ScreenToClient(child, &local)) {
            return 0;
        }
        target = child;
    }
    if (!wheel) {
        p = local;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_RBUTTONDOWN || msg == WM_MBUTTONDOWN) {
        s.drag = target;
        SetCapture(h);
    }
    PostMessageW(target, msg, wp, MAKELPARAM(p.x, p.y));
    if ((msg == WM_LBUTTONUP || msg == WM_RBUTTONUP || msg == WM_MBUTTONUP) &&
        !(wp & (MK_LBUTTON | MK_RBUTTON | MK_MBUTTON))) {
        s.drag = nullptr;
        if (GetCapture() == h) {
            ReleaseCapture();
        }
    }
    return 0;
}

// DXGI requires an HWND, physical monitor bounds, click-through styles and
// capture exclusion. NinaUI owns the window and handles every window event.
void configureOutput(ui::Window &win, Surface &s) {
    HWND hwnd = handle(win);
    auto b = s.bounds;
    int w = b.right - b.left, h = b.bottom - b.top;
    int offset = 0;
    DWORD style = WS_POPUP;
    if (!s.full) {
        offset = 48;
        style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
        w = std::min(w, 1024);
        h = std::min(h, 640);
    }
    DWORD ex = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (s.source && !SetWindowSubclass(hwnd, outputPointer, 1, DWORD_PTR(&s))) {
        throw std::runtime_error("engine.surface");
    }
    if (s.full) {
        ex |= WS_EX_LAYERED | WS_EX_TRANSPARENT;
    }
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    if (!SetWindowPos(hwnd, HWND_TOPMOST, b.left + offset, b.top + offset, w, h, SWP_NOACTIVATE | SWP_FRAMECHANGED) ||
        (s.full && !SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA)) ||
        (s.dxgi && !SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE))) {
        throw std::runtime_error("engine.surface");
    }
    s.hwnd = hwnd;
}
void showOutput(ui::Window &win) {
    // SW_SHOW would activate the preview and pause the game.
    ShowWindow(handle(win), SW_SHOWNOACTIVATE);
}

std::string utf8(std::wstring_view s) {
    std::string text(3 * s.size(), 0);
    text.resize(
        WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), text.data(), int(text.size()), nullptr, nullptr));
    return text;
}
std::wstring wide(std::string_view s) {
    std::wstring text(s.size(), 0);
    text.resize(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), text.data(), int(text.size())));
    return text;
}

// NinaUI does not expose system language selection or script conversion.
bool japaneseEnvironment(unsigned short id) {
    return PRIMARYLANGID(id) == LANG_JAPANESE || PRIMARYLANGID(GetUserDefaultLangID()) == LANG_JAPANESE;
}
Locale resolveLocale(int selection, bool alternate, unsigned short id) {
    if (!selection) {
        if (!id) {
            id = GetUserDefaultUILanguage();
        }
        if (PRIMARYLANGID(id) == LANG_JAPANESE) {
            return Locale::ja;
        }
        if (PRIMARYLANGID(id) != LANG_CHINESE) {
            return Locale::en;
        }
        auto sub = SUBLANGID(id);
        selection = 2;
        if (sub == SUBLANG_CHINESE_TRADITIONAL || sub == SUBLANG_CHINESE_HONGKONG || sub == SUBLANG_CHINESE_MACAU) {
            selection = 3;
        }
    }
    if (selection == 2) {
        if (alternate) {
            return Locale::zh_CN2;
        }
        return Locale::zh_CN;
    }
    if (selection == 3) {
        if (alternate) {
            return Locale::zh_TW2;
        }
        return Locale::zh_TW;
    }
    if (selection == 4) {
        return Locale::ja;
    }
    return Locale::en;
}
std::string traditionalText(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    auto source = wide(text);
    int n = LCMapStringEx(L"zh-Hant", LCMAP_TRADITIONAL_CHINESE, source.data(), int(source.size()), nullptr, 0, nullptr,
                          nullptr, 0);
    std::wstring result(n, 0);
    if (!n || !LCMapStringEx(L"zh-Hant", LCMAP_TRADITIONAL_CHINESE, source.data(), int(source.size()), result.data(), n,
                             nullptr, nullptr, 0)) {
        return std::string(text);
    }
    return utf8(result);
}

static BOOL CALLBACK collect(HWND window, LPARAM data) {
    DWORD pid = 0, cloaked = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) ||
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
        return TRUE;
    }
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    wchar_t title[512];
    int n = GetWindowTextW(window, title, 512);
    if (!cloaked && n) {
        reinterpret_cast<Json *>(data)->push_back(
            {{"title", utf8(title)}, {"hwnd", std::to_string(uintptr_t(window))}, {"pid", pid}});
    }
    return TRUE;
}
Json windows() {
    auto list = Json::array();
    EnumWindows(collect, reinterpret_cast<LPARAM>(&list));
    return list;
}
// The foreground window can change after the countdown. Apply the same eligibility
// rules as the picker, excluding the shell and our own windows.
Json foregroundTarget() {
    HWND hwnd = GetForegroundWindow();
    if (!hwnd || hwnd == GetShellWindow() || hwnd == GetDesktopWindow()) {
        return {};
    }
    auto list = Json::array();
    collect(hwnd, reinterpret_cast<LPARAM>(&list));
    if (list.empty()) {
        return {};
    }
    return list[0];
}
bool alive(HWND window, DWORD pid) {
    DWORD current = 0;
    return pid && pid != GetCurrentProcessId() && GetWindowThreadProcessId(window, &current) && pid == current;
}
bool supportsEnhancedRenderer() {
    // Match Render12's minimum feature level. A null output probes the
    // default adapter without allocating a persistent D3D12 device.
    return SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr));
}
Json adapters() {
    using Microsoft::WRL::ComPtr;
    // 独立参考引擎的 display 字段使用 DPI 虚拟化后的逻辑坐标。
    // 仅枚举协议元数据时沿用该单位，不改变 UI 或捕获线程的 PerMonitorV2。
    struct MetadataDpi {
        DPI_AWARENESS_CONTEXT previous = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_UNAWARE);
        ~MetadataDpi() {
            if (previous) {
                SetThreadDpiAwarenessContext(previous);
            }
        }
    } dpi;
    auto list = Json::array();
    auto render = Json::array();
    std::set<uint64_t> seen;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return list;
    }
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) {
            break;
        }
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(adapter->GetDesc1(&d)) || (d.Flags & (DXGI_ADAPTER_FLAG_SOFTWARE | DXGI_ADAPTER_FLAG_REMOTE)) ||
            (d.VendorId == 0x1414 && d.DeviceId == 0x008c)) {
            continue;
        }
        auto pci = std::format("{:04x}:{:04x}", d.VendorId, d.DeviceId);
        uint64_t luid = (uint64_t(uint32_t(d.AdapterLuid.HighPart)) << 32) | d.AdapterLuid.LowPart;
        if (luid && !seen.insert(luid).second) {
            continue;
        }
        Json display = nullptr, first = nullptr;
        unsigned outputs = 0;
        bool primary = false;
        for (UINT j = 0;; ++j) {
            ComPtr<IDXGIOutput> output;
            if (FAILED(adapter->EnumOutputs(j, &output))) {
                break;
            }
            ++outputs;
            DXGI_OUTPUT_DESC description{};
            if (FAILED(output->GetDesc(&description))) {
                continue;
            }
            auto rect = description.DesktopCoordinates;
            Json resolution = nullptr;
            if (rect.right > rect.left && rect.bottom > rect.top) {
                resolution = std::format("{}×{}", rect.right - rect.left, rect.bottom - rect.top);
                if (first.is_null()) {
                    first = resolution;
                }
            }
            MONITORINFO monitor{sizeof monitor};
            if (GetMonitorInfoW(description.Monitor, &monitor) && (monitor.dwFlags & MONITORINFOF_PRIMARY)) {
                primary = true;
                display = resolution;
            }
        }
        if (display.is_null()) {
            display = first;
        }
        Json row{{"id", pci}, {"pci", pci}, {"luid", std::format("{:016x}", luid)},
                 {"name", utf8(d.Description)}, {"vram_mib", d.DedicatedVideoMemory >> 20},
                 {"outputs", outputs}, {"primary", primary}, {"display", display}};
        list.push_back(row);
        if (SUCCEEDED(D3D12CreateDevice(adapter.Get(), D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), nullptr))) {
            render.push_back(std::move(row));
        }
    }
    if (!render.empty()) {
        list = std::move(render);
    }
    std::map<std::string, unsigned> counts, ordinals;
    for (auto &row : list) {
        ++counts[row.at("pci").get<std::string>()];
    }
    for (auto &row : list) {
        auto pci = row.at("pci").get<std::string>();
        if (counts[pci] > 1) {
            row["id"] = pci + "#" + std::to_string(++ordinals[pci]);
        }
    }
    return list;
}
// FluxScale stores the SHA-256 of the UTF-8 window title, not a transient HWND.
std::string sha256(std::string_view text) {
    if (text.size() > MAXDWORD) {
        return {};
    }
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) {
        return {};
    }
    BYTE digest[32];
    auto result = BCryptHash(algorithm, nullptr, 0, reinterpret_cast<BYTE *>(const_cast<char *>(text.data())),
                             ULONG(text.size()), digest, 32);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (result < 0) {
        return {};
    }
    std::string hash;
    for (BYTE byte : digest) {
        hash += std::format("{:02X}", byte);
    }
    return hash;
}
std::pair<UINT, UINT> parseKey(std::string s) {
    for (char &c : s) {
        if (c >= 'a' && c <= 'z') {
            c -= 32;
        }
    }
    UINT mods = 0;
    std::string_view text = s;
    for (;;) {
        size_t split = text.find('+');
        auto part = text.substr(0, split);
        while (part.starts_with(' ')) {
            part.remove_prefix(1);
        }
        while (part.ends_with(' ')) {
            part.remove_suffix(1);
        }
        if (split == text.npos) {
            if (part.starts_with('F')) {
                UINT n = 0;
                auto end = part.data() + part.size();
                auto result = std::from_chars(part.data() + 1, end, n);
                if (result.ec == std::errc{} && result.ptr == end && n && n <= 24 && n != 12) {
                    return {mods, VK_F1 + n - 1};
                }
            }
            if (mods && part.size() == 1 &&
                ((part[0] >= 'A' && part[0] <= 'Z') || (part[0] >= '0' && part[0] <= '9'))) {
                return {mods, UINT(part[0])};
            }
            return {};
        }
        UINT flag = 0;
        if (part == "CTRL") {
            flag = MOD_CONTROL;
        } else if (part == "ALT") {
            flag = MOD_ALT;
        } else if (part == "SHIFT") {
            flag = MOD_SHIFT;
        }
        if (!flag || (mods & flag)) {
            return {};
        }
        mods |= flag;
        text.remove_prefix(split + 1);
    }
}

static LRESULT CALLBACK hotkeyProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_HOTKEY && w >= 0x4651 && w <= 0x4654) {
        auto &keys = *reinterpret_cast<Hotkeys *>(data);
        unsigned bit = 1u << (w - 0x4651);
        if (keys.registered & bit) {
            if (bit == 1) {
                // 消息到达时记录目标，防止定时器处理前切窗。
                keys.foreground = foregroundTarget();
            } else if (bit == 8) {
                HWND foreground = GetForegroundWindow();
                DWORD pid = 0;
                GetWindowThreadProcessId(foreground, &pid);
                keys.autoGrabExternal = pid != 0 && pid != GetCurrentProcessId();
                keys.autoGrabForeground = foregroundTarget();
            }
            keys.pending |= bit;
            return 0;
        }
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, hotkeyProc, id);
    }
    return DefSubclassProc(hwnd, msg, w, l);
}
std::string bindKeys(ui::Window &win, Hotkeys &keys, const Json &s, int standard) {
    HWND hwnd = handle(win);
    auto clear = [&] {
        for (int i = 0; i < 4; ++i) {
            if (keys.registered & (1u << i)) {
                UnregisterHotKey(hwnd, 0x4651 + i);
            }
        }
        keys = {};
    };
    clear();
    RemoveWindowSubclass(hwnd, hotkeyProc, 1);
    bool autoGrab = false;
    if (executionImplementationStandard(standard) == 2147483647) {
        autoGrab = s.value("AutoGrabEnabled", false);
    }
    if (s.at("ToggleEnabled") != true && s.at("PauseEnabled") != true && s.at("OsdEnabled") != true && !autoGrab) {
        return {};
    }
    if (!SetWindowSubclass(hwnd, hotkeyProc, 1, reinterpret_cast<DWORD_PTR>(&keys))) {
        return tr("disabled");
    }
    int count = 0;
    std::set<std::pair<UINT, UINT>> combinations;
    for (auto prefix : {"Toggle", "Pause", "Osd", "AutoGrab"}) {
        int id = 0x4651 + count++;
        if (id == 0x4654 && !autoGrab) {
            continue;
        }
        if (s.at(std::string(prefix) + "Enabled") != true) {
            continue;
        }
        auto text = s.at(std::string(prefix) + "Key").get<std::string>();
        auto input = text;
        if (executionImplementationStandard(standard) == 2147483647) {
            // 上游会裁掉每个组合片段两端的空白字符。
            for (char &c : input) {
                if (c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f') {
                    c = ' ';
                }
            }
        }
        auto [mods, key] = parseKey(input);
        bool duplicate = false;
        if (executionImplementationStandard(standard) == 2147483647 && key) {
            duplicate = !combinations.emplace(mods, key).second;
        }
        if (!key || duplicate || !RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, key)) {
            clear();
            auto reason = "invalid";
            if (key) {
                reason = "taken";
            }
            auto msg = tr(reason);
            msg.replace(msg.find("{0}"), 3, text);
            return msg + " · " + tr("disabled");
        }
        keys.registered |= 1u << (id - 0x4651);
    }
    return {};
}

static BOOL CALLBACK listScreen(HMONITOR, HDC, LPRECT r, LPARAM data) {
    auto &list = *reinterpret_cast<Json *>(data);
    list.push_back({{"key", std::format("{},{}", r->left, r->top)},
                    {"title", std::format("{}  ·  {} × {}", list.size() + 1, r->right - r->left, r->bottom - r->top)}});
    return TRUE;
}
Json screens() {
    auto list = Json::array();
    EnumDisplayMonitors(nullptr, nullptr, listScreen, reinterpret_cast<LPARAM>(&list));
    return list;
}
} // namespace chihaya
