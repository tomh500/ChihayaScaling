// FluxScale osd.rs / cursor.rs. GDI is isolated here for Win32 glyphs and system cursors.
#include "pch.h"
#include "ChihayaScaling.h"
#include "Overlay.h"
#include "Strings.h"
#include <dwmapi.h>
#include <format>
#include <magnification.h>
#pragma comment(lib, "Magnification.lib")

namespace chihaya {
namespace {
struct Dib {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ old{};
    DWORD *pixels{};
    ~Dib() {
        if (old) {
            SelectObject(dc, old);
        }
        if (bitmap) {
            DeleteObject(bitmap);
        }
        if (dc) {
            DeleteDC(dc);
        }
    }
};
bool create(Dib &dib, int w, int h) {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void *data = nullptr;
    dib.bitmap = CreateDIBSection(dib.dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    if (!dib.bitmap || !dib.dc) {
        return false;
    }
    dib.old = SelectObject(dib.dc, dib.bitmap);
    dib.pixels = static_cast<DWORD *>(data);
    std::fill_n(dib.pixels, w * h, 0);
    return true;
}
void upload(ID3D11Device *d, Layer &layer, DWORD *pixels, int w, int h) {
    if (!d) {
        layer.w = w;
        layer.h = h;
        layer.pixels.assign(pixels, pixels + w * h);
        ++layer.revision;
        return;
    }
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init{pixels, UINT(w * 4)};
    Layer next{w, h};
    if (FAILED(d->CreateTexture2D(&desc, &init, next.texture.put()))) {
        return;
    }
    if (FAILED(d->CreateShaderResourceView(next.texture.get(), nullptr, next.view.put()))) {
        return;
    }
    layer = std::move(next);
}
void cursorImage(ID3D11Device *d, Overlay &o, HCURSOR icon) {
    ICONINFO ii{};
    if (!GetIconInfo(icon, &ii)) {
        return;
    }
    o.hotspot = {LONG(ii.xHotspot), LONG(ii.yHotspot)};
    if (ii.hbmMask) {
        DeleteObject(ii.hbmMask);
    }
    if (ii.hbmColor) {
        DeleteObject(ii.hbmColor);
    }
    Dib black, white;
    if (!create(black, 128, 128) || !create(white, 128, 128)) {
        return;
    }
    std::fill_n(white.pixels, 128 * 128, 0xffffff);
    for (auto dc : {black.dc, white.dc}) {
        DrawIconEx(dc, 0, 0, icon, 0, 0, 0, nullptr, DI_NORMAL);
    }
    GdiFlush();
    // Monochrome cursor masks have no alpha. Reconstruct coverage over black and white.
    for (int i = 0; i < 128 * 128; ++i) {
        DWORD a = black.pixels[i], b = white.pixels[i];
        int alpha = 255 - std::clamp(int(b & 255) - int(a & 255), 0, 255);
        black.pixels[i] = (a & 0xffffff) | (DWORD(alpha) << 24);
    }
    upload(d, o.pointer, black.pixels, 128, 128);
    o.lastCursor = icon;
}
} // namespace

void updateStats(ID3D11Device *d, Overlay &o, const Config &c, const Json &s, const std::deque<double> &samples) {
    int f = c.font, w = f * 21, h = f * 7;
    if (c.osd == 1) {
        w = f * 18;
        h = f * 2;
    }
    Dib dib;
    if (!create(dib, w, h)) {
        return;
    }
    auto font = CreateFontW(-f, 0, 0, 0, 600, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            ANTIALIASED_QUALITY, 0, L"Segoe UI");
    auto old = SelectObject(dib.dc, font);
    SetTextColor(dib.dc, 0xffffff);
    SetBkMode(dib.dc, TRANSPARENT);
    auto durationText = [&](const char *key) -> std::string {
        auto it = s.find(key);
        if (it == s.end() || !it->is_number()) {
            return "N/A";
        }
        double ms = it->get<double>();
        if (ms < 0.001) {
            return "<0.001";
        }
        return std::format("{:.3f}", ms);
    };
    std::string api = "WGC";
    if (c.dxgi) {
        api = "DXGI";
    }
    std::string ageLine =
        std::format("{} age {}  P95 {} ms", api, durationText("capture_ms"), durationText("capture_p95_ms"));
    int invalid = s.value("capture_invalid", 0);
    if (invalid > 0 && s.value("capture_valid", 0) == 0) {
        ageLine = std::format("{} age N/A  fetch {} ms", api, durationText("fetch_ms"));
    } else if (invalid > 0) {
        ageLine += std::format(" !{}", invalid);
    }
    std::string low = "-", gpu = "GPU   —", memory = "VRAM   —";
    if (s.value("low_fps", 0.) > 0) {
        low = std::format("{:.0f}", s.at("low_fps").get<double>());
    }
    if (s.value("adapter_busy", -1) >= 0) {
        gpu = std::format("GPU    {}%", s.value("adapter_busy", 0));
    }
    if (s.value("dedicated_mib", -1) >= 0) {
        memory = std::format("VRAM    {} MiB", s.value("dedicated_mib", 0));
    }
    std::string timing;
    if (s.contains("gpu_timing_valid") && (s.at("pair_ms").is_null() || s.at("mid_ms").is_null())) {
        timing = std::format("1% {}  GPU N/A", low);
    } else {
        timing = std::format("1% {}  GPU {:.1f}+{:.1f} ms", low, s.value("pair_ms", 0.), s.value("mid_ms", 0.));
    }
    std::string lines[] = {
        std::format("{} {}  /  {} {} FPS", tr("input"), s.value("fps", 0), tr("output"), s.value("output_fps", 0)),
        ageLine,
        timing,
        std::format("{}   {} ms    ×{:.1f}", s.at("renderer").get<std::string>(), durationText("surface_ms"),
                    s.value("factor", 1.)),
        gpu,
        memory,
        std::format("Δ   {} ms", durationText("delay_ms")),
        std::format("FlyHigh   {} FPS", s.value("generated_fps", 0))};
    for (int i = 0; i < int(c.rows.size()) && (i == 0 || c.osd == 2); ++i) {
        auto text = wide(lines[c.rows[i]]);
        TextOutW(dib.dc, f / 2, f / 3 + i * f * 4 / 3, text.c_str(), int(text.size()));
    }
    GdiFlush();
    SelectObject(dib.dc, old);
    DeleteObject(font);
    DWORD color = 0xffffff;
    if (c.color == 1) {
        color = 0x5affba;
    } else if (c.color == 2) {
        color = 0xffca48;
    }
    for (int i = 0; i < w * h; ++i) {
        DWORD light = dib.pixels[i] & 255;
        DWORD pixel = std::max(light, DWORD(c.opacity)) << 24;
        for (int k = 0; k < 24; k += 8) {
            pixel |= (((color >> k) & 255) * light / 255) << k;
        }
        dib.pixels[i] = pixel;
    }
    if (c.osd == 2) {
        for (int i = 0; i < int(samples.size()); ++i) {
            int x = w - 1 - i * w / 240;
            int y = h - 2 - int(std::min(60., samples[samples.size() - 1 - i]) / 60 * f);
            dib.pixels[y * w + x] = 0xff000000 | color;
        }
    }
    upload(d, o.stats, dib.pixels, w, h);
}

void drawOverlay(ID3D11Device *d, ID3D11DeviceContext *ctx, Overlay &o, const Config &c, HWND hwnd,
                 ID3D11RenderTargetView *dst, int w, int h, int sw, int sh, bool hide) {
    if (!o.shader) {
        return;
    }
    ctx->OMSetRenderTargets(1, &dst, nullptr);
    ctx->PSSetShader(o.shader.get(), nullptr, 0);
    ctx->OMSetBlendState(o.alpha.get(), nullptr, ~0u);
    auto draw = [&](const Layer &layer, float x, float y, float width, float height) {
        if (!layer.view) {
            return;
        }
        D3D11_VIEWPORT viewport{x, y, width, height, 0, 1};
        ctx->RSSetViewports(1, &viewport);
        auto srv = layer.view.get();
        ctx->PSSetShaderResources(0, 1, &srv);
        ctx->Draw(3, 0);
    };
    layoutOverlay(d, o, c, hwnd, w, h, sw, sh, hide, draw);
    ctx->OMSetBlendState(nullptr, nullptr, ~0u);
    ctx->OMSetRenderTargets(0, nullptr, nullptr);
}

void layoutOverlay(ID3D11Device *d, Overlay &o, const Config &c, HWND hwnd, int w, int h, int sw, int sh, bool hide,
                   const DrawLayer &draw) {
    CURSORINFO ci{sizeof ci};
    RECT r{};
    auto overTarget = [&] {
        HWND hit = WindowFromPoint(ci.ptScreenPos);
        return hit == hwnd || IsChild(hwnd, hit);
    };
    auto overCrop = [&] {
        r.left += o.crop.x;
        r.top += o.crop.y;
        r.right = r.left + o.crop.w;
        r.bottom = r.top + o.crop.h;
        return PtInRect(&r, ci.ptScreenPos);
    };
    auto origin = [&] {
        if (!c.dxgi) {
            return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) ||
                   !!GetWindowRect(hwnd, &r);
        }
        POINT p{};
        if (!ClientToScreen(hwnd, &p)) {
            return false;
        }
        r.left = p.x;
        r.top = p.y;
        return true;
    };
    if (!c.full && c.independent && GetCursorInfo(&ci) && ci.flags == CURSOR_SHOWING && ci.hCursor && overTarget() &&
        origin() && overCrop()) {
        if (ci.hCursor != o.lastCursor) {
            cursorImage(d, o, ci.hCursor);
        }
        float k = fitScale(float(w), float(h), float(sw), float(sh), c.ratio), scale = c.cursorScale;
        // Match the 3% guard band of the warped frame, around the image center.
        if (c.cursorWarp) {
            k /= 0.97f;
        }
        float x = w * 0.5f + ((ci.ptScreenPos.x - r.left + 0.5f) / o.crop.w - 0.5f) * sw * k - o.hotspot.x * scale;
        float y = h * 0.5f + ((ci.ptScreenPos.y - r.top + 0.5f) / o.crop.h - 0.5f) * sh * k - o.hotspot.y * scale;
        draw(o.pointer, x, y, 128 * scale, 128 * scale);
        if (o.pointer.view || !o.pointer.pixels.empty()) {
            ++o.draws;
        }
    }
    if (!hide && c.osd) {
        float x = float(std::min(o.stats.w, w)), y = float(std::min(o.stats.h, h));
        draw(o.stats, (c.corner % 2) * (w - x), int(c.corner >= 2) * (h - y), x, y);
    }
}

// 系统限制是桌面共享状态。只恢复自己确实改过且仍持有的矩形。
void ClipGuard::confine(const RECT &region) {
    managed = true;
    RECT current{}, next{};
    if (!GetClipCursor(&current)) {
        return restore();
    }
    if (active && !EqualRect(&current, &applied)) {
        active = false;
        return suspend();
    }
    if (!active) {
        old = current;
    }
    if (!IntersectRect(&next, &old, &region)) {
        return restore();
    }
    if (!EqualRect(&current, &next)) {
        if (!ClipCursor(&next)) {
            return restore();
        }
        applied = next;
        active = true;
    }
}

static bool gameClient(HWND hwnd, RECT &client, bool &fullscreen) {
    POINT p{};
    MONITORINFO m{sizeof m};
    if (!IsWindowVisible(hwnd) || IsIconic(hwnd) || !GetClientRect(hwnd, &client) || IsRectEmpty(&client) ||
        !ClientToScreen(hwnd, &p) || !GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONULL), &m)) {
        return false;
    }
    OffsetRect(&client, p.x, p.y);
    fullscreen = EqualRect(&client, &m.rcMonitor);
    return true;
}

void ClipGuard::updateLossless(HWND hwnd, DWORD pid, bool running) {
    DWORD owner = 0;
    RECT client{};
    bool fullscreen = false;
    if (!running || !hwnd || GetForegroundWindow() != hwnd || !GetWindowThreadProcessId(hwnd, &owner) ||
        owner != pid || !gameClient(hwnd, client, fullscreen) || !fullscreen) {
        return restore();
    }
    confine(client);
}

// NinaUI 暂无逐像素透明、穿透点击的系统光标窗口。真实热点留在游戏里，只移动显示副本。
void ClipGuard::update(HWND hwnd, HWND output, const Config &c, Overlay &o, int w, int h) {
    int version = c.implementationStandard;
    if (version == 100) {
        return updateCommon(hwnd, output, c, o, w, h);
    } else if (version == 101) {
        return updateCommon(hwnd, output, c, o, w, h);
    } else if (version == 102) {
        return updateCommon(hwnd, output, c, o, w, h);
    } else if (version == 103) {
        return updateCommon(hwnd, output, c, o, w, h);
    } else if (version == 2147483647) {
        return updateDraft(hwnd, output, c, o, w, h);
    }
    restore();
}

void ClipGuard::updateCommon(HWND hwnd, HWND output, const Config &c, Overlay &o, int w, int h) {
    if (!c.full || (!c.independent && !c.clip)) {
        return;
    }
    if (GetForegroundWindow() != hwnd) {
        return restore();
    }
    RECT r{};
    if (c.dxgi || c.renderer == "vulkan") {
        POINT origin{};
        if (!ClientToScreen(hwnd, &origin)) {
            return restore();
        }
        r = {origin.x, origin.y, origin.x + o.rawW, origin.y + o.rawH};
    } else if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) &&
               !GetWindowRect(hwnd, &r)) {
        return restore();
    }
    float sx = float(r.right - r.left) / o.rawW, sy = float(r.bottom - r.top) / o.rawH;
    float margin = 0;
    if (c.cursorWarp) {
        margin = .015f;
    }
    float left = r.left + (o.crop.x + o.crop.w * margin) * sx, top = r.top + (o.crop.y + o.crop.h * margin) * sy;
    float width = o.crop.w * (1 - 2 * margin) * sx, height = o.crop.h * (1 - 2 * margin) * sy;
    if (width <= 0 || height <= 0) {
        return restore();
    }
    RECT region{std::lround(left), std::lround(top), std::lround(left + width), std::lround(top + height)};
    if (c.clip) {
        RECT next{};
        if (!active && !GetClipCursor(&old)) {
            return restore();
        }
        if (!IntersectRect(&next, &old, &region)) {
            return restore();
        }
        if ((!active || !EqualRect(&applied, &next)) && ClipCursor(&next)) {
            active = true;
            applied = next;
        }
    }
    if (!c.independent) {
        return;
    }
    CURSORINFO ci{sizeof ci};
    RECT out{};
    if (!GetCursorInfo(&ci) || ci.flags != CURSOR_SHOWING || !ci.hCursor || !GetWindowRect(output, &out)) {
        return suspend();
    }
    HWND hit = WindowFromPoint(ci.ptScreenPos);
    float x = (ci.ptScreenPos.x + .5f - left) / width, y = (ci.ptScreenPos.y + .5f - top) / height;
    if ((hit != hwnd && !IsChild(hwnd, hit)) || x < 0 || x >= 1 || y < 0 || y >= 1) {
        return suspend();
    }
    showPointer(output, c, o, w, h, ci, out, x, y, false);
}

void ClipGuard::updateDraft(HWND hwnd, HWND output, const Config &c, Overlay &o, int w, int h) {
    RECT client{}, out{};
    bool fullscreen = false;
    if (!c.full || (!c.independent && !c.clip) || !hwnd || hwnd == output || !IsWindowVisible(output) ||
        !GetWindowRect(output, &out) || IsRectEmpty(&out) || !gameClient(hwnd, client, fullscreen) ||
        o.rawW <= 0 || o.rawH <= 0 || w <= 0 || h <= 0) {
        return restore();
    }
    if (GetForegroundWindow() != hwnd) {
        return restore();
    }
    RECT r{};
    // Vulkan 使用 WGC，裁剪偏移相对于捕获帧，不能再加一次客户区偏移。
    if (c.dxgi) {
        POINT origin{};
        if (!ClientToScreen(hwnd, &origin)) {
            return restore();
        }
        r = {origin.x, origin.y, origin.x + o.rawW, origin.y + o.rawH};
    } else if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) &&
               !GetWindowRect(hwnd, &r)) {
        return restore();
    }
    float sx = float(r.right - r.left) / o.rawW, sy = float(r.bottom - r.top) / o.rawH;
    float margin = 0;
    if (c.cursorWarp) {
        margin = .015f;
    }
    float left = r.left + (o.crop.x + o.crop.w * margin) * sx, top = r.top + (o.crop.y + o.crop.h * margin) * sy;
    float width = o.crop.w * (1 - 2 * margin) * sx, height = o.crop.h * (1 - 2 * margin) * sy;
    if (width <= 0 || height <= 0) {
        return restore();
    }
    RECT region{std::lround(left), std::lround(top), std::lround(left + width), std::lround(top + height)};
    bool mapped = c.independent;
    if (c.clip) {
        RECT limit{};
        if (!IntersectRect(&limit, &client, &region)) {
            return restore();
        }
        // 全屏穿透窗口不接收点击。保留游戏热点，仅把可见光标投影到放大后的内容。
        // WGC 已捕获光标时不能再叠加副本。
        if (!fullscreen && !c.independent) {
            mapped = !c.cursor || c.dxgi;
        }
        region = limit;
        confine(region);
        if (!mapped) {
            return suspend();
        }
    } else if (active) {
        restore();
    }
    CURSORINFO ci{sizeof ci};
    if (!GetCursorInfo(&ci) || ci.flags != CURSOR_SHOWING || !ci.hCursor) {
        return suspend();
    }
    HWND hit = WindowFromPoint(ci.ptScreenPos);
    float x = (ci.ptScreenPos.x + .5f - left) / width, y = (ci.ptScreenPos.y + .5f - top) / height;
    if ((hit != hwnd && !IsChild(hwnd, hit)) || x < 0 || x >= 1 || y < 0 || y >= 1 ||
        (c.clip && !PtInRect(&region, ci.ptScreenPos))) {
        return suspend();
    }
    showPointer(output, c, o, w, h, ci, out, x, y, c.clip && !fullscreen && !c.independent);
}

void ClipGuard::showPointer(HWND output, const Config &c, Overlay &o, int w, int h, const CURSORINFO &ci,
                            const RECT &out, float x, float y, bool releaseOnFailure) {
    auto unavailable = [&] {
        if (releaseOnFailure) {
            return restore();
        }
        suspend();
    };
    if (!layer) {
        HWND owner = output;
        if (ownerless) {
            owner = nullptr;
        }
        // 独立指针线程不能让置顶同步等待正在停止渲染的 UI owner。
        layer = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
                                L"Static", L"ChihayaScaling Pointer", WS_POPUP, 0, 0, 1, 1, owner, nullptr,
                                GetModuleHandleW(nullptr), nullptr);
        if (!layer) {
            if (releaseOnFailure) {
                unavailable();
            }
            return;
        }
        if (c.dxgi && !SetWindowDisplayAffinity(layer, WDA_EXCLUDEFROMCAPTURE)) {
            throw std::runtime_error("engine.surface");
        }
        initialized = !!MagInitialize();
    }
    if (!initialized) {
        if (releaseOnFailure) {
            unavailable();
        }
        return;
    }
    bool changed = ci.hCursor != o.lastCursor;
    if (changed) {
        cursorImage(nullptr, o, ci.hCursor);
        if (o.lastCursor != ci.hCursor) {
            return unavailable();
        }
        int n = std::lround(128 * c.cursorScale);
        Dib dib;
        if (!create(dib, n, n)) {
            o.lastCursor = nullptr;
            return unavailable();
        }
        auto at = [&](int i) {
            return std::min(127, int((i + .5f) / c.cursorScale));
        };
        for (int j = 0; j < n; ++j) {
            for (int i = 0; i < n; ++i) {
                dib.pixels[j * n + i] = o.pointer.pixels[at(j) * 128 + at(i)];
            }
        }
        POINT origin{};
        SIZE size{n, n};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        if (!UpdateLayeredWindow(layer, nullptr, nullptr, &size, dib.dc, &origin, 0, &blend, ULW_ALPHA)) {
            o.lastCursor = nullptr;
            return unavailable();
        }
    }
    float ow = float(out.right - out.left), oh = float(out.bottom - out.top);
    float k = fitScale(ow, oh, float(w), float(h), c.ratio);
    POINT pos{out.left + std::lround(ow * .5f + (x - .5f) * w * k - o.hotspot.x * c.cursorScale),
              out.top + std::lround(oh * .5f + (y - .5f) * h * k - o.hotspot.y * c.cursorScale)};
    if (changed || pos.x != last.x || pos.y != last.y) {
        if (!SetWindowPos(layer, HWND_TOPMOST, pos.x, pos.y, 0, 0, SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW)) {
            return unavailable();
        }
        last = pos;
        ++o.draws;
    }
    if (!hidden) {
        hidden = !!MagShowSystemCursor(FALSE);
    }
    if (!hidden) {
        unavailable();
    }
}
void ClipGuard::suspend() {
    if (hidden && MagShowSystemCursor(TRUE)) {
        hidden = false;
    }
    if (layer && last.x != LONG_MIN) {
        ShowWindow(layer, SW_HIDE);
    }
    last = {LONG_MIN, LONG_MIN};
}
void ClipGuard::restore() {
    suspend();
    if (managed) {
        RECT current{};
        if (active && GetClipCursor(&current) && (!EqualRect(&current, &applied) || ClipCursor(&old))) {
            active = false;
        }
        return;
    }
    RECT current{};
    if (active && GetClipCursor(&current) && EqualRect(&current, &applied)) {
        ClipCursor(&old);
    }
    active = false;
}
ClipGuard::~ClipGuard() {
    restore();
    if (layer) {
        DestroyWindow(layer);
    }
    if (initialized) {
        MagUninitialize();
    }
}
} // namespace chihaya
