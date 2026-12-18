// FluxScale osd.rs / cursor.rs. GDI is isolated here for Win32 glyphs and system cursors.
#include "pch.h"
#include "ChihayaScaling.h"
#include "Overlay.h"
#include "Strings.h"
#include <dwmapi.h>
#include <format>
#include <magnification.h>
#pragma comment(lib,"Magnification.lib")

namespace chihaya {
namespace {
struct Dib {
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap{};
    HGDIOBJ old{};
    DWORD* pixels{};
    ~Dib() {
        if (old) SelectObject(dc, old);
        if (bitmap) DeleteObject(bitmap);
        if (dc) DeleteDC(dc);
    }
};
bool create(Dib& dib, int w, int h) {
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void* data = nullptr;
    dib.bitmap = CreateDIBSection(dib.dc, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    if (!dib.bitmap || !dib.dc) return false;
    dib.old = SelectObject(dib.dc, dib.bitmap);
    dib.pixels = static_cast<DWORD*>(data);
    std::fill_n(dib.pixels, w * h, 0);
    return true;
}
void upload(ID3D11Device* d, Layer& layer, DWORD* pixels, int w, int h) {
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
    if (FAILED(d->CreateTexture2D(&desc, &init, next.texture.put()))) return;
    if (FAILED(d->CreateShaderResourceView(next.texture.get(), nullptr, next.view.put()))) return;
    layer = std::move(next);
}
void cursorImage(ID3D11Device* d, Overlay& o, HCURSOR icon) {
    ICONINFO ii{};
    if (!GetIconInfo(icon, &ii)) return;
    o.hotspot = {LONG(ii.xHotspot), LONG(ii.yHotspot)};
    if (ii.hbmMask) DeleteObject(ii.hbmMask);
    if (ii.hbmColor) DeleteObject(ii.hbmColor);
    Dib black, white;
    if (!create(black, 128, 128) || !create(white, 128, 128)) return;
    std::fill_n(white.pixels, 128 * 128, 0xffffff);
    for (auto dc : {black.dc, white.dc}) DrawIconEx(dc, 0, 0, icon, 0, 0, 0, nullptr, DI_NORMAL);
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

void updateStats(ID3D11Device* d, Overlay& o, const Config& c, const Json& s, const std::deque<double>& samples) {
    int f = c.font, w = f * 18, h = f * (c.osd == 1 ? 2 : 7);
    Dib dib;
    if (!create(dib, w, h)) return;
    auto font = CreateFontW(-f, 0, 0, 0, 600, 0, 0, 0, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            ANTIALIASED_QUALITY, 0, L"Segoe UI");
    auto old = SelectObject(dib.dc, font);
    SetTextColor(dib.dc, 0xffffff);
    SetBkMode(dib.dc, TRANSPARENT);
    std::string lines[] = {
        std::format("{} {}  /  {} {} FPS", tr("input"), s.value("fps", 0), tr("output"), s.value("output_fps", 0)),
        std::format("{}  {:.1f} ms   P95  {:.1f} ms", c.dxgi ? "DXGI" : "WGC", s.value("capture_ms", 0.),
                    s.value("p95_ms", 0.)),
        std::format("1% {}  GPU {:.1f}+{:.1f} ms",
                    s.value("low_fps", 0.) > 0 ? std::format("{:.0f}", s.at("low_fps").get<double>()) : "-",
                    s.value("pair_ms", 0.), s.value("mid_ms", 0.)),
        std::format("{}   {:.2f} ms    ×{:.1f}", s.at("renderer").get<std::string>(), s.value("surface_ms", 0.), s.value("factor", 1.)),
        s.value("adapter_busy", -1) < 0 ? "GPU   —" : std::format("GPU    {}%", s.value("adapter_busy", 0)),
        s.value("dedicated_mib", -1) < 0 ? "VRAM   —" : std::format("VRAM    {} MiB", s.value("dedicated_mib", 0)),
        std::format("Δ   {:.1f} ms", s.value("delay_ms", 0.)),
        std::format("FlyHigh   {} FPS", s.value("generated_fps", 0))};
    for (int i = 0; i < int(c.rows.size()) && (i == 0 || c.osd == 2); ++i) {
        auto text = wide(lines[c.rows[i]]);
        TextOutW(dib.dc, f / 2, f / 3 + i * f * 4 / 3, text.c_str(), int(text.size()));
    }
    GdiFlush();
    SelectObject(dib.dc, old);
    DeleteObject(font);
    DWORD color = c.color == 1 ? 0x5affba : c.color == 2 ? 0xffca48 : 0xffffff;
    for (int i = 0; i < w * h; ++i) {
        DWORD light = dib.pixels[i] & 255;
        DWORD pixel = std::max(light, DWORD(c.opacity)) << 24;
        for (int k = 0; k < 24; k += 8) pixel |= (((color >> k) & 255) * light / 255) << k;
        dib.pixels[i] = pixel;
    }
    if (c.osd == 2)
        for (int i = 0; i < int(samples.size()); ++i) {
            int x = w - 1 - i * w / 240;
            int y = h - 2 - int(std::min(60., samples[samples.size() - 1 - i]) / 60 * f);
            dib.pixels[y * w + x] = 0xff000000 | color;
        }
    upload(d, o.stats, dib.pixels, w, h);
}

void drawOverlay(ID3D11Device* d, ID3D11DeviceContext* ctx, Overlay& o, const Config& c, HWND hwnd,
                 ID3D11RenderTargetView* dst, int w, int h, int sw, int sh, bool hide) {
    if (!o.shader) return;
    ctx->OMSetRenderTargets(1, &dst, nullptr);
    ctx->PSSetShader(o.shader.get(), nullptr, 0);
    ctx->OMSetBlendState(o.alpha.get(), nullptr, ~0u);
    auto draw = [&](const Layer& layer, float x, float y, float width, float height) {
        if (!layer.view) return;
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

void layoutOverlay(ID3D11Device* d, Overlay& o, const Config& c, HWND hwnd, int w, int h, int sw, int sh,
                   bool hide, const DrawLayer& draw) {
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
        if (!c.dxgi) return SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) || !!GetWindowRect(hwnd, &r);
        POINT p{};
        if (!ClientToScreen(hwnd,&p)) return false;
        r.left=p.x;
        r.top=p.y;
        return true;
    };
    if (c.independent && GetCursorInfo(&ci) && ci.flags == CURSOR_SHOWING && ci.hCursor && overTarget() && origin() &&
        overCrop()) {
        if (ci.hCursor != o.lastCursor) cursorImage(d, o, ci.hCursor);
        float k = fitScale(float(w), float(h), float(sw), float(sh), c.ratio), scale = c.cursorScale;
        // Match the 3% guard band of the warped frame, around the image center.
        if (c.cursorWarp) k /= 0.97f;
        float x = w * 0.5f + ((ci.ptScreenPos.x - r.left + 0.5f) / o.crop.w - 0.5f) * sw * k - o.hotspot.x * scale;
        float y = h * 0.5f + ((ci.ptScreenPos.y - r.top + 0.5f) / o.crop.h - 0.5f) * sh * k - o.hotspot.y * scale;
        draw(o.pointer, x, y, 128 * scale, 128 * scale);
        if (o.pointer.view || !o.pointer.pixels.empty()) ++o.draws;
    }
    if (!hide && c.osd) {
        float x = float(std::min(o.stats.w, w)), y = float(std::min(o.stats.h, h));
        draw(o.stats, c.corner % 2 ? w - x : 0, c.corner >= 2 ? h - y : 0, x, y);
    }
}

void ClipGuard::apply(HWND hwnd) {
    if (active || hidden || !GetClipCursor(&old)) return;
    RECT r{};
    if (!GetClientRect(hwnd, &r)) return;
    POINT p{};
    if (!ClientToScreen(hwnd, &p)) return;
    OffsetRect(&r, p.x, p.y);
    if (!IntersectRect(&applied, &old, &r)) return;
    if (!EqualRect(&old, &applied)) {
        active = ClipCursor(&applied);
        if (!active) return;
    }
    // Keep native hit testing and hover in the source. Only the enlarged
    // pointer should be visible while the fullscreen surface is active.
    if (fixOutputPointer && MagInitialize()) {
        hidden=!!MagShowSystemCursor(FALSE);
        if (!hidden) MagUninitialize();
    }
}
void ClipGuard::restore() {
    if (hidden) {
        MagShowSystemCursor(TRUE);
        MagUninitialize();
        hidden=false;
    }
    RECT current{};
    if (active && GetClipCursor(&current) && EqualRect(&current, &applied)) ClipCursor(&old);
    active = false;
}
} // namespace chihaya
