// NinaUI port of FluxScale's CropEditor. See NOTICE.txt.
#include "pch.h"
#include "Ui.h"
#include "Strings.h"
#include <NinaModern>
#include <charconv>
#include <format>
#include <future>

namespace chihaya {
std::string cropSummary(const Json &rect) {
    if (rect.is_null()) {
        return tr("cropNone");
    }
    auto [l, t, r, b] = rect.get<std::array<int, 4>>();
    double left = l / 100., top = t / 100., right = (10000 - r) / 100., bottom = (10000 - b) / 100.;
    return std::vformat(tr("cropActive"), std::make_format_args(left, top, right, bottom));
}

namespace {
struct Snapshot {
    fs::path file;
    int w{}, h{};
    ~Snapshot() {
        std::error_code ec;
        if (!file.empty()) {
            fs::remove(file, ec);
        }
    }
};
// The editor rounds halfway positions to even, matching Math.Round in the UI.
int scale(int value, int to, int from) { return int(std::nearbyint(double(value) * to / from)); }
} // namespace

struct CropEditor {
    Host &host;
    Json query, initial;
    std::unique_ptr<Snapshot> shot;
    std::future<std::unique_ptr<Snapshot>> pending;
    bool dark = false;
    ui::modern::Theme theme;
    ui::Window win{PRODUCT_NAME " · " + tr("crop"), {1024, 700}};
    ui::TextBox fields[4]{ui::TextBox(win), ui::TextBox(win), ui::TextBox(win), ui::TextBox(win)};
    ui::Button again{win, tr("recapture")}, reset{win, tr("cropReset")}, cancel{win, tr("cancel")},
        apply{win, tr("cropApply")};
    std::string notice;
    bool syncing = false, closed = false, accepted = false;
    int width = 0, height = 0;
    enum { Left = 1, Right = 2, Top = 4, Bottom = 8, Move = 16, Create = 32 };
    int drag = 0;
    ui::Point start{};
    struct Edges {
        int l, t, r, b;
    } box{}, original{};
    ui::Rect image{};

    CropEditor(Host &owner, Json target, bool dxgi, const Json &crop) : host(owner), initial(crop) {
        query = {{"command", "snapshot"}, {"hwnd", target.at("hwnd")}, {"pid", target.at("pid")}, {"dxgi", dxgi}};
        setIcon(win);
        if (ui::supports(ui::GraphicsBackend::GDIPlus)) {
            win.backend(ui::GraphicsBackend::GDIPlus);
        }
        styleToggleParent(win, dark);
        again.on_click([&] { capture(); });
        reset.on_click([&] { load(nullptr); });
        apply.on_click([&] { accepted = closed = true; });
        cancel.on_click([&] { closed = true; });
        win.on_close([&] { closed = true; });
        win.on_mouse_down([&](ui::Point p) { begin(p); });
        win.on_paint([&](ui::Canvas &c) { paint(c); });
        for (int i = 0; i < 4; ++i) {
            fields[i].on_change([&, i] { change(i); });
        }
        capture();
    }

    void capture() {
        if (pending.valid()) {
            return;
        }
        drag = 0;
        notice = tr("cropWait");
        for (auto b : {&again, &reset, &apply}) {
            b->enabled(false);
        }
        for (auto &field : fields) {
            field.enabled(false);
        }
        win.redraw();
        pending = std::async(std::launch::async, [request = query, &owner = host] {
            auto next = std::make_unique<Snapshot>();
            auto data = command(owner, request);
            next->file = wide(data.at("path").get<std::string>());
            next->w = data.at("width");
            next->h = data.at("height");
            return next;
        });
    }
    void poll() {
        if (!pending.valid() || pending.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        try {
            Json rect;
            if (shot) {
                rect = normalized();
            } else {
                rect = initial;
            }
            shot = pending.get();
            load(rect);
            win.show();
        } catch (...) {
            notice = tr("cropError");
            if (!shot) {
                closed = true;
                return;
            }
            win.redraw();
        }
        for (auto b : {&again, &reset, &apply}) {
            b->enabled(true);
        }
        for (auto &field : fields) {
            field.enabled(true);
        }
    }
    Json normalized() const {
        int w = shot->w, h = shot->h;
        Json rect{scale(box.l, 10000, w), scale(box.t, 10000, h), scale(box.r, 10000, w), scale(box.b, 10000, h)};
        if (rect == Json{0, 0, 10000, 10000}) {
            return nullptr;
        }
        return rect;
    }
    void load(const Json &rect) {
        int w = shot->w, h = shot->h;
        box = {0, 0, w, h};
        if (!rect.is_null()) {
            box.l = std::min(scale(rect[0], w, 10000), w - std::min(w, 64));
            box.t = std::min(scale(rect[1], h, 10000), h - std::min(h, 64));
            box.r = std::max(scale(rect[2], w, 10000), box.l + std::min(w, 64));
            box.b = std::max(scale(rect[3], h, 10000), box.t + std::min(h, 64));
        }
        notice.clear();
        sync();
        win.redraw();
    }
    void sync() {
        syncing = true;
        int values[]{box.l, box.t, shot->w - box.r, shot->h - box.b};
        for (int i = 0; i < 4; ++i) {
            auto text = std::to_string(values[i]);
            if (fields[i].text() != text) {
                fields[i].text(text);
            }
        }
        syncing = false;
    }
    void change(int i) {
        if (!shot || syncing || pending.valid()) {
            return;
        }
        auto text = fields[i].text();
        int n = 0;
        auto parsed = std::from_chars(text.data(), text.data() + text.size(), n);
        if (!text.empty() && (parsed.ec != std::errc{} || parsed.ptr != text.data() + text.size() || n < 0)) {
            sync();
            return;
        }
        int w = shot->w, h = shot->h, mx = std::min(64, w), my = std::min(64, h);
        if (i == 0) {
            box.l = std::min(n, box.r - mx);
        }
        if (i == 1) {
            box.t = std::min(n, box.b - my);
        }
        if (i == 2) {
            box.r = std::max(w - n, box.l + mx);
        }
        if (i == 3) {
            box.b = std::max(h - n, box.t + my);
        }
        if (!text.empty()) {
            sync();
        }
        win.redraw();
    }
    ui::Point pixel(ui::Point p) const {
        return {std::clamp(scale(p.x - image.position.x, shot->w, image.size.width), 0, shot->w),
                std::clamp(scale(p.y - image.position.y, shot->h, image.size.height), 0, shot->h)};
    }
    Edges display() const {
        auto x = [&](int n) { return image.position.x + scale(n, image.size.width, shot->w); };
        auto y = [&](int n) { return image.position.y + scale(n, image.size.height, shot->h); };
        return {x(box.l), y(box.t), x(box.r), y(box.b)};
    }
    void begin(ui::Point p) {
        if (!shot || pending.valid() || !image.size.width || !image.size.height) {
            return;
        }
        auto [x, y] = p;
        if (x < image.position.x - 14 || x > image.position.x + image.size.width + 14 || y < image.position.y - 14 ||
            y > image.position.y + image.size.height + 14) {
            return;
        }
        auto [l, t, r, b] = display();
        drag = Create;
        if (x >= l - 14 && x <= r + 14 && y >= t - 14 && y <= b + 14) {
            drag = 0;
            if (abs(x - l) <= 14) {
                drag |= Left;
            } else if (abs(x - r) <= 14) {
                drag |= Right;
            }
            if (abs(y - t) <= 14) {
                drag |= Top;
            } else if (abs(y - b) <= 14) {
                drag |= Bottom;
            }
            if (!drag) {
                drag = Move;
            }
        }
        original = box;
        start = pixel(p);
        notice.clear();
        win.redraw();
    }
    void move(ui::Point p) {
        auto [x, y] = pixel(p);
        int dx = x - start.x, dy = y - start.y;
        int w = shot->w, h = shot->h, mx = std::min(w, 64), my = std::min(h, 64);
        auto [l, t, r, b] = original;
        if (drag == Move) {
            dx = std::clamp(dx, -l, w - r);
            dy = std::clamp(dy, -t, h - b);
            box = {l + dx, t + dy, r + dx, b + dy};
        } else if (drag == Create) {
            if (abs(dx) >= mx) {
                box.l = std::min(x, start.x);
                box.r = std::max(x, start.x);
            }
            if (abs(dy) >= my) {
                box.t = std::min(y, start.y);
                box.b = std::max(y, start.y);
            }
        } else {
            if (drag & Left) {
                box.l = std::clamp(l + dx, 0, r - mx);
            }
            if (drag & Top) {
                box.t = std::clamp(t + dy, 0, b - my);
            }
            if (drag & Right) {
                box.r = std::clamp(r + dx, l + mx, w);
            }
            if (drag & Bottom) {
                box.b = std::clamp(b + dy, t + my, h);
            }
        }
        sync();
    }
    void paint(ui::Canvas &c) {
        if (!shot || closed) {
            return;
        }
        auto size = win.size();
        int w = std::max(660, size.width), h = std::max(350, size.height), column = (w - 26) / 4;
        if (w != width || h != height) {
            width = w;
            height = h;
            for (int i = 0; i < 4; ++i) {
                fields[i].position(18 + i * column, h - 96).size(column - 10, 32);
            }
            again.position(18, h - 50).size(102, 32);
            reset.position(128, h - 50).size(145, 32);
            cancel.position(w - 232, h - 50).size(88, 32);
            apply.position(w - 136, h - 50).size(118, 32);
        }
        double k = std::min(double(w - 60) / shot->w, double(h - 232) / shot->h);
        int iw = std::max(1, int(std::round(k * shot->w))), ih = std::max(1, int(std::round(k * shot->h)));
        int x = (w - iw) / 2, y = 82 + (h - 232 - ih) / 2;
        image = {{x, y}, {iw, ih}};
        if (drag) {
            ui::Point p{};
            bool held = pointerPosition(win, p);
            move(p);
            if (held) {
                c.request_frame();
            } else {
                drag = 0;
            }
        }
        c.fill_rect({{0, 0}, {w, h}}, theme.surface);
        c.fill_rounded_rect({{18, 70}, {w - 36, h - 208}}, 8, {18, 22, 30});
        try {
            c.draw_image(image, utf8(shot->file.native()));
        } catch (const ui::UIError &) {
            notice = tr("imageError");
        }
        auto [l, t, r, b] = display();
        auto mask = [&](int x0, int y0, int dx, int dy) {
            if (dx > 0 && dy > 0) {
                c.fill_rect({{x0, y0}, {dx, dy}}, {0, 0, 0, 165});
            }
        };
        mask(x, y, iw, t - y);
        mask(x, b, iw, y + ih - b);
        mask(x, t, l - x, b - t);
        mask(r, t, x + iw - r, b - t);
        constexpr ui::Color accent{68, 231, 212};
        c.stroke_width(2).draw_rect({{l, t}, {std::max(1, r - l), std::max(1, b - t)}}, accent);
        c.stroke_width(1);
        auto grip = [&](int cx, int cy, int a, int d) {
            ui::Rect rect{{cx - a / 2, cy - d / 2}, {a, d}};
            c.fill_rounded_rect(rect, 2, accent);
            c.draw_rounded_rect(rect, 2, {12, 16, 22});
        };
        for (int xx : {l, r}) {
            for (int yy : {t, b}) {
                grip(xx, yy, 12, 12);
            }
            grip(xx, (t + b) / 2, 6, 30);
        }
        for (int yy : {t, b}) {
            grip((l + r) / 2, yy, 30, 6);
        }
        auto label = [&](int a, int d, int len, const std::string &text, bool bold = false) {
            c.font({"Microsoft YaHei UI", 14, bold}).draw_text({{a, d}, {len, 24}}, text, theme.foreground);
        };
        int outW = box.r - box.l, outH = box.b - box.t, right = shot->w - box.r, bottom = shot->h - box.b;
        label(18, 10, w - 36, tr("cropHint"));
        label(18, 36, w - 36,
              std::vformat(tr("cropDimensions"),
                           std::make_format_args(shot->w, shot->h, outW, outH, box.l, box.t, right, bottom)),
              true);
        constexpr const char *sides[]{"cropLeft", "cropTop", "cropRight", "cropBottom"};
        for (int i = 0; i < 4; ++i) {
            label(18 + i * column, h - 124, column - 10, tr(sides[i]));
        }
        label(281, h - 46, w - 522, notice);
    }
};

void themeCrop(CropEditor &editor, bool dark) {
    if (editor.closed || !editor.win.valid()) {
        return;
    }
    editor.dark = dark;
    if (dark) {
        editor.theme = {{32, 32, 32}, {99, 189, 255}, {246, 246, 246}, {26, 35, 47}};
    } else {
        editor.theme = {{248, 249, 251}, {0, 103, 177}, {26, 35, 47}, ui::colors::white};
    }
    titleTheme(editor.win, dark);
    for (auto &field : editor.fields) {
        styleInput(field, dark);
    }
    for (auto button : {&editor.again, &editor.reset, &editor.cancel}) {
        ui::modern::apply(*button, ui::modern::Style::Standard, editor.theme);
    }
    ui::modern::apply(editor.apply, ui::modern::Style::Accent, editor.theme);
    editor.win.redraw();
}
std::shared_ptr<CropEditor> openCrop(Host &host, Json target, bool dxgi, const Json &crop, bool dark) {
    auto editor = std::make_shared<CropEditor>(host, std::move(target), dxgi, crop);
    themeCrop(*editor, dark);
    return editor;
}
bool pollCrop(std::shared_ptr<CropEditor> &editor, Json &crop, std::string &error) {
    if (!editor->closed) {
        editor->poll();
    }
    if (!editor->closed) {
        return false;
    }
    if (editor->accepted) {
        crop = editor->normalized();
    }
    if (!editor->shot) {
        error = editor->notice;
    }
    editor.reset();
    return true;
}
} // namespace chihaya
