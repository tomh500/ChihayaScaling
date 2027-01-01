#pragma once
#include <deque>
#include <functional>
#include <d3d11.h>
#include <winrt/base.h>

namespace chihaya {
struct Layer {
    int w = 0, h = 0;
    winrt::com_ptr<ID3D11Texture2D> texture;
    winrt::com_ptr<ID3D11ShaderResourceView> view;
    std::vector<DWORD> pixels;
    unsigned revision = 0;
};
struct Overlay {
    CropRect crop{};
    int rawW = 0, rawH = 0;
    Layer stats, pointer;
    uint64_t draws = 0;
    HCURSOR lastCursor{};
    POINT hotspot{};
    winrt::com_ptr<ID3D11PixelShader> shader;
    winrt::com_ptr<ID3D11BlendState> alpha;
};
void updateStats(ID3D11Device*, Overlay&, const Config&, const Json&, const std::deque<double>&);
using DrawLayer = std::function<void(const Layer&, float, float, float, float)>;
void layoutOverlay(ID3D11Device*, Overlay&, const Config&, HWND, int, int, int, int, bool, const DrawLayer&);
void drawOverlay(ID3D11Device*, ID3D11DeviceContext*, Overlay&, const Config&, HWND, ID3D11RenderTargetView*, int, int,
                 int, int, bool);
struct ClipGuard {
    RECT old{}, applied{};
    bool active = false, hidden = false, initialized = false;
    bool managed = false;
    bool ownerless = false;
    HWND layer{};
    void confine(const RECT &);
    void updateLossless(HWND, DWORD, bool);
    POINT last{LONG_MIN, LONG_MIN};
    void update(HWND, HWND, const Config&, Overlay&, int, int);
    void updateCommon(HWND, HWND, const Config&, Overlay&, int, int);
    void updateDraft(HWND, HWND, const Config&, Overlay&, int, int);
    void showPointer(HWND, const Config&, Overlay&, int, int, const CURSORINFO&, const RECT&, float, float, bool);
    void suspend();
    void restore();
    ~ClipGuard();
};
} // namespace chihaya
