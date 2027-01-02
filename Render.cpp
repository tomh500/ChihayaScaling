// C++ port of FluxScale capture/dxgi, capture/wgc, render/window and render/scaling.
#include "pch.h"
#ifdef CHI_VULKAN
#include "VulkanOutput.h"
#endif
#include "ChihayaScaling.h"
#include "Strings.h"
#include "Phases.h"
#include "Resource.h"
#include "Generation.h"
#include "Render12.h"
#if defined(CHI_PREVIEW_BUILD)
#include "ChihayaCudaInterop.h"
#ifdef CHI_VULKAN
#include "ChihayaVulkan.h"
#endif
#endif
#include "Overlay.h"
#include "Transfer.h"
#include "Monitor.h"
#include <numeric>
#include <bit>
#include <d3d11.h>
#include <dxgi1_6.h>
#include <d3dcompiler.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <format>
#include <iostream>
#include <dwmapi.h>
#include <fstream>
#include <d3d11_4.h>

namespace chihaya {
namespace {
using winrt::com_ptr;
namespace capture = winrt::Windows::Graphics::Capture;
namespace dx = winrt::Windows::Graphics::DirectX;
using Clock = std::chrono::steady_clock;
constexpr auto bgra = DXGI_FORMAT_B8G8R8A8_UNORM;

void check(HRESULT hr, const char *error = "engine.gpuError") {
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG) {
        throw std::runtime_error("engine.lost");
    }
    if (FAILED(hr)) {
        throw std::runtime_error(error);
    }
}

static int draftPacer(const Config &c, const Network &net) {
    if (c.implementationStandard == 2147483647 && c.fg && c.pacer && !c.captureOnly &&
        !c.frayxel && !c.fsrGenerate && c.model == net.model) {
        return net.draftFsfg;
    }
    return 0;
}

// Three timestamps separate motion estimation from the first generated frame.
// Query results arrive later. Never stall capture for timing data.
struct FrameTime {
    com_ptr<ID3D11Query> clock, begin, split, end;
    bool pending = false;
    bool extra = false;
};
struct Meter {
    FrameTime slots[6];
    FsfgTiming timing;
    double pair = 0, mid = 0, extra = 0;
    double phaseCost(double phases) const {
        double cost = extra;
        if (cost <= 0) {
            cost = mid;
        }
        return mid + cost * std::max(0., phases - 1);
    }
};
static FrameTime *sampleGpu(Meter &m, ID3D11Device *device, ID3D11DeviceContext *ctx,
                            FsfgTiming *timing, bool drain = false) {
    FrameTime *free = nullptr;
    constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
    for (auto &q : m.slots) {
        if (q.pending) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
            UINT64 a = 0, b = 0, c = 0;
            auto ready = ctx->GetData(q.clock.get(), &clock, sizeof clock, flags);
            if (ready == S_FALSE) {
                continue;
            }
            auto read = [&](ID3D11Query *query, UINT64 &tick) {
                ready = ctx->GetData(query, &tick, sizeof tick, flags);
                return ready == S_OK;
            };
            bool good = ready == S_OK && !clock.Disjoint && clock.Frequency &&
                        read(q.begin.get(), a) && read(q.split.get(), b) && read(q.end.get(), c);
            if (timing) {
                if (ready == S_FALSE) {
                    continue;
                }
                if (FAILED(ready)) {
                    check(device->GetDeviceRemovedReason());
                }
                if (good) {
                    timing->record(a, b, c, clock.Frequency, q.extra);
                } else {
                    ++timing->invalid;
                }
            }
            q.pending = false;
            if (good && a < c) {
                auto smooth = [&](double &old, UINT64 delta) {
                    double v = 1000.0 * delta / clock.Frequency;
                    if (old > 0) {
                        v = 0.8 * old + 0.2 * v;
                    }
                    old = v;
                };
                if (q.extra) {
                    smooth(m.extra, c - a);
                } else if (a < b && b < c) {
                    smooth(m.pair, b - a);
                    smooth(m.mid, c - b);
                }
            }
        }
        if (!free) {
            free = &q;
        }
    }
    if (drain || !free) {
        return nullptr;
    }
    if (!free->clock) {
        D3D11_QUERY_DESC desc{D3D11_QUERY_TIMESTAMP, 0};
        FrameTime temp;
        for (auto p : {&temp.begin, &temp.split, &temp.end}) {
            if (FAILED(device->CreateQuery(&desc, p->put()))) {
                return nullptr;
            }
        }
        desc.Query = D3D11_QUERY_TIMESTAMP_DISJOINT;
        if (FAILED(device->CreateQuery(&desc, temp.clock.put()))) {
            return nullptr;
        }
        *free = std::move(temp);
    }
    ctx->Begin(free->clock.get());
    ctx->End(free->begin.get());
    return free;
}

struct Image {
    int w = 0, h = 0;
    com_ptr<ID3D11Texture2D> texture;
    com_ptr<ID3D11ShaderResourceView> view;
    com_ptr<ID3D11RenderTargetView> target;
};
Image image(ID3D11Device *d, int w, int h, bool output = false, DXGI_FORMAT format = bgra) {
    Image a{w, h};
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = w;
    desc.Height = h;
    desc.Format = format;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    if (output) {
        desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
    }
    check(d->CreateTexture2D(&desc, nullptr, a.texture.put()));
    check(d->CreateShaderResourceView(a.texture.get(), nullptr, a.view.put()));
    if (output) {
        check(d->CreateRenderTargetView(a.texture.get(), nullptr, a.target.put()));
    }
    return a;
}

com_ptr<ID3DBlob> compile(const char *entry, const char *target = "ps_5_0") {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_SHADER), RT_RCDATA);
    auto code = LockResource(LoadResource(nullptr, res));
    com_ptr<ID3DBlob> blob, errors;
    auto hr = D3DCompile(code, SizeofResource(nullptr, res), "Scaling.hlsl", nullptr, nullptr, entry, target,
                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob.put(), errors.put());
    if (errors) {
        OutputDebugStringA(static_cast<const char *>(errors->GetBufferPointer()));
    }
    check(hr);
    return blob;
}

struct Pass {
    com_ptr<ID3D11PixelShader> ps;
    com_ptr<ID3D11Buffer> options;
};
Pass makePass(ID3D11Device *d, const char *entry, int w, int h, float strength, bool nativeHdr = false) {
    Pass pass;
    auto blob = compile(entry);
    check(d->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, pass.ps.put()));
    float values[] = {float(w), float(h), strength, float(nativeHdr)};
    D3D11_BUFFER_DESC desc{sizeof values, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER};
    D3D11_SUBRESOURCE_DATA data{values};
    check(d->CreateBuffer(&desc, &data, pass.options.put()));
    return pass;
}
struct Scaling {
    com_ptr<ID3D11VertexShader> vs;
    com_ptr<ID3D11SamplerState> sampler;
    com_ptr<ID3D11Buffer> coefficients;
    Pass scale, rcas;
    Image temp;
    float ratio;
};
Scaling pipeline(ID3D11Device *d, const Config &c, int w, int h, int ow, int oh) {
    Scaling s{};
    s.ratio = c.ratio;
    auto vertex = compile("screen", "vs_5_0");
    check(d->CreateVertexShader(vertex->GetBufferPointer(), vertex->GetBufferSize(), nullptr, s.vs.put()));
    D3D11_SAMPLER_DESC desc{};
    desc.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    if (c.nearest) {
        desc.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    }
    desc.AddressU = desc.AddressV = desc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    desc.MaxLOD = D3D11_FLOAT32_MAX;
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    check(d->CreateSamplerState(&desc, s.sampler.put()));
    if (c.filter == 4) {
        float k = fitScale(float(ow), float(oh), float(w), float(h), c.ratio);
        int tw = std::max(1, int(std::round(w * k))), th = std::max(1, int(std::round(h * k)));
        auto format = bgra;
        if (c.nativeHdr) {
            format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }
        s.temp = image(d, tw, th, true, format);
        s.rcas = makePass(d, "rcas", tw, th, c.strength);
    }
    if (c.filter == 5) {
        float table[128][8]{};
        for (int i = 0; i < 128; ++i) {
            for (int j = 0; j < 6; ++j) {
                table[i][j] = phases[i][j] / 10000.f;
            }
        }
        D3D11_BUFFER_DESC bd{sizeof table, D3D11_USAGE_IMMUTABLE, D3D11_BIND_CONSTANT_BUFFER};
        D3D11_SUBRESOURCE_DATA init{table};
        check(d->CreateBuffer(&bd, &init, s.coefficients.put()));
    }
    s.scale = makePass(d, c.scaleShader(), w, h, c.strength, c.nativeHdr);
    return s;
}

void draw(ID3D11DeviceContext *ctx, const Scaling &s, const Image &src, const Image &dst) {
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(s.vs.get(), nullptr, 0);
    auto sampler = s.sampler.get();
    ctx->PSSetSamplers(0, 1, &sampler);
    auto blit = [&](const Pass &pass, const Image &a, const Image &b, float ratio) {
        float w = float(b.w), h = float(b.h);
        float k = fitScale(w, h, float(a.w), float(a.h), ratio);
        float rw = std::min(w, a.w * k), rh = std::min(h, a.h * k);
        D3D11_VIEWPORT viewport{(w - rw) / 2, (h - rh) / 2, rw, rh, 0, 1};
        ctx->RSSetViewports(1, &viewport);
        auto target = b.target.get();
        const float black[] = {0, 0, 0, 1};
        ctx->OMSetRenderTargets(1, &target, nullptr);
        ctx->ClearRenderTargetView(target, black);
        ctx->PSSetShader(pass.ps.get(), nullptr, 0);
        ID3D11Buffer *buffers[] = {pass.options.get(), s.coefficients.get()};
        ctx->PSSetConstantBuffers(0, 2, buffers);
        auto view = a.view.get();
        ctx->PSSetShaderResources(0, 1, &view);
        ctx->Draw(3, 0);
        view = nullptr;
        ctx->PSSetShaderResources(0, 1, &view);
        ctx->OMSetRenderTargets(0, nullptr, nullptr);
    };
    if (s.temp.texture) {
        blit(s.scale, src, s.temp, 0);
        blit(s.rcas, s.temp, dst, 1);
    } else {
        blit(s.scale, src, dst, s.ratio);
    }
}

struct Capture {
    int rawW{}, rawH{};
    CropRect crop{};
    capture::Direct3D11CaptureFramePool pool{nullptr};
    capture::Direct3D11CaptureFrame pending{nullptr};
    capture::GraphicsCaptureSession session{nullptr};
    com_ptr<IDXGIOutputDuplication> desktop;
    RECT bounds{};
    double pts = 0, copyMs = 0;
    Image hdr;
    Image src;
    ~Capture() {
        try {
            if (session) {
                session.Close();
            }
        } catch (...) {
        }
        try {
            if (pending) {
                pending.Close();
            }
            if (pool) {
                pool.Close();
            }
        } catch (...) {
        }
    }
};

void openWgc(Capture &cap, HWND hwnd, ID3D11Device *d, const Config &c) {
    if (!capture::GraphicsCaptureSession::IsSupported()) {
        throw std::runtime_error("engine.unsupported");
    }
    auto interop = winrt::get_activation_factory<capture::GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    capture::GraphicsCaptureItem item{nullptr};
    check(interop->CreateForWindow(hwnd, winrt::guid_of<capture::GraphicsCaptureItem>(), winrt::put_abi(item)),
          "engine.captureInit");
    auto size = item.Size();
    if (size.Width <= 0 || size.Height <= 0) {
        throw std::runtime_error("engine.restore");
    }
    cap.rawW = size.Width;
    cap.rawH = size.Height;
    cap.crop = resolveCrop(c.crop, cap.rawW, cap.rawH);
    // Only WGC includes the window frame. A saved manual crop already uses
    // the full capture as its coordinate system and takes precedence.
    if (c.autoCrop && c.crop.is_null()) {
        cap.crop = detectClient(hwnd, cap.rawW, cap.rawH).value_or(cap.crop);
    }
    cap.src = image(d, cap.crop.w, cap.crop.h, c.hdr);
    if (c.hdr) {
        cap.hdr = image(d, cap.crop.w, cap.crop.h, false, DXGI_FORMAT_R16G16B16A16_FLOAT);
    }
    com_ptr<IDXGIDevice> dev;
    check(d->QueryInterface(__uuidof(IDXGIDevice), dev.put_void()));
    com_ptr<IInspectable> inspectable;
    check(CreateDirect3D11DeviceFromDXGIDevice(dev.get(), inspectable.put()));
    auto device = inspectable.as<dx::Direct3D11::IDirect3DDevice>();
    auto pixelFormat = dx::DirectXPixelFormat::B8G8R8A8UIntNormalized;
    if (c.hdr) {
        pixelFormat = dx::DirectXPixelFormat::R16G16B16A16Float;
    }
    cap.pool = capture::Direct3D11CaptureFramePool::CreateFreeThreaded(device, pixelFormat, std::max(2, c.queue), size);
    cap.session = cap.pool.CreateCaptureSession(item);
    cap.session.IsCursorCaptureEnabled(c.cursor && !c.independent);
    // FluxScale requests every available frame. Older WGC versions have
    // no interval control and retain their system default.
    if (auto session = cap.session.try_as<capture::IGraphicsCaptureSession5>()) {
        try {
            session.MinUpdateInterval({});
        } catch (const winrt::hresult_error &) {
            // The optional interval hint can be rejected by the compositor.
        }
    }
    cap.session.StartCapture();
}

void openDesktop(Capture &cap, HWND hwnd, ID3D11Device *d, IDXGIOutput1 *output, const Config &c) {
    DXGI_OUTPUT_DESC desc{};
    check(output->GetDesc(&desc));
    if (desc.Rotation != DXGI_MODE_ROTATION_IDENTITY) {
        throw std::runtime_error("engine.dxBounds");
    }
    cap.bounds = desc.DesktopCoordinates;
    RECT r{};
    if (!GetClientRect(hwnd, &r) || !r.right || !r.bottom) {
        throw std::runtime_error("engine.restore");
    }
    cap.rawW = r.right;
    cap.rawH = r.bottom;
    cap.crop = resolveCrop(c.crop, cap.rawW, cap.rawH);
    cap.src = image(d, cap.crop.w, cap.crop.h);
    check(output->DuplicateOutput(d, cap.desktop.put()), "engine.dxOutput");
}

double milliseconds(LONGLONG ticks = 0) {
    static const auto frequency = [] {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        return double(f.QuadPart);
    }();
    LARGE_INTEGER now{};
    if (!ticks) {
        QueryPerformanceCounter(&now);
        ticks = now.QuadPart;
    }
    return ticks * 1000. / frequency;
}
// A default Sleep(1) can consume an entire display interval. Keep the higher
// resolution local to this worker and fall back on older Windows builds.
void waitMs(HANDLE timer, double ms) {
    if (ms <= 0) {
        return;
    }
    LARGE_INTEGER due{};
    due.QuadPart = -std::max(1LL, std::llround(ms * 10000));
    if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) {
        WaitForSingleObject(timer, DWORD(std::ceil(ms)) + 10);
    } else {
        Sleep(DWORD(std::ceil(ms)));
    }
}
winrt::handle frameTimer() {
    return winrt::handle(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,
                                                TIMER_MODIFY_STATE | SYNCHRONIZE));
}
bool next(Capture &cap, HWND hwnd, ID3D11DeviceContext *ctx, int &skipped, HANDLE timer,
    Render12 *direct = nullptr, bool poll = false) {
    auto &a = cap.src;
    com_ptr<ID3D11Texture2D> frame;
    if (!cap.desktop) {
        auto f = std::move(cap.pending);
        if (!f) {
            f = cap.pool.TryGetNextFrame();
        }
        if (!f) {
            if (!poll) {
                waitMs(timer, 1);
            }
            return false;
        }
        while (auto newer = cap.pool.TryGetNextFrame()) {
            f.Close();
            f = std::move(newer);
            ++skipped;
        }
        auto size = f.ContentSize();
        if (size.Width != cap.rawW || size.Height != cap.rawH) {
            throw std::runtime_error("engine.resize");
        }
        auto access = f.Surface().as<Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess>();
        check(access->GetInterface(__uuidof(ID3D11Texture2D), frame.put_void()), "engine.capture");
        cap.pts = f.SystemRelativeTime().count() / 10000.;
        ID3D11Texture2D *dest;
        if (direct) {
            dest = direct->captureTarget();
        } else if (cap.hdr.texture) {
            dest = cap.hdr.texture.get();
        } else {
            dest = a.texture.get();
        }
        double copyStart = milliseconds();
        if (a.w == cap.rawW && a.h == cap.rawH) {
            ctx->CopyResource(dest, frame.get());
        } else {
            UINT x = cap.crop.x, y = cap.crop.y;
            D3D11_BOX box{x, y, 0, x + a.w, y + a.h, 1};
            ctx->CopySubresourceRegion(dest, 0, 0, 0, 0, frame.get(), 0, &box);
        }
        cap.copyMs = milliseconds() - copyStart;
        f.Close();
        return true;
    }
    RECT r{};
    POINT origin{};
    if (!GetClientRect(hwnd, &r) || !ClientToScreen(hwnd, &origin)) {
        throw std::runtime_error("engine.closed");
    }
    if (r.right != cap.rawW || r.bottom != cap.rawH) {
        throw std::runtime_error("engine.resize");
    }
    origin.x += cap.crop.x;
    origin.y += cap.crop.y;
    auto b = cap.bounds;
    if (origin.x < b.left || origin.y < b.top || origin.x + a.w > b.right || origin.y + a.h > b.bottom) {
        throw std::runtime_error("engine.dxBounds");
    }
    UINT x = origin.x - b.left, y = origin.y - b.top;
    D3D11_BOX box{x, y, 0, x + a.w, y + a.h, 1};
    DXGI_OUTDUPL_FRAME_INFO info{};
    com_ptr<IDXGIResource> resource;
    UINT timeout = 8;
    if (poll) {
        timeout = 0;
    }
    auto hr = cap.desktop->AcquireNextFrame(timeout, &info, resource.put());
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        return false;
    }
    check(hr, "engine.capture");
    struct Release {
        IDXGIOutputDuplication *output;
        ~Release() {
            output->ReleaseFrame();
        }
    } release{cap.desktop.get()};
    if (!info.LastPresentTime.QuadPart || GetForegroundWindow() != hwnd) {
        return false;
    }
    frame = resource.as<ID3D11Texture2D>();
    cap.pts = milliseconds(info.LastPresentTime.QuadPart);
    double copyStart = milliseconds();
    ctx->CopySubresourceRegion(a.texture.get(), 0, 0, 0, 0, frame.get(), 0, &box);
    cap.copyMs = milliseconds() - copyStart;
    skipped += std::max(0, int(info.AccumulatedFrames) - 1);
    return true;
}

CropRect clientBox(HWND hwnd, int w, int h) {
    RECT frame{}, client{};
    POINT origin{};
    if (!GetClientRect(hwnd, &client) || !ClientToScreen(hwnd, &origin) ||
        (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof frame)) &&
         !GetWindowRect(hwnd, &frame))) {
        return {0, 0, w, h};
    }
    int x = std::max(0L, origin.x - frame.left), y = std::max(0L, origin.y - frame.top);
    if (x >= w || y >= h || client.right <= 0 || client.bottom <= 0) {
        return {0, 0, w, h};
    }
    return {x, y, std::min<int>(client.right, w - x), std::min<int>(client.bottom, h - y)};
}
} // namespace

// Even for DXGI, use WGC here so the editor never includes overlapping windows.
Json captureSnapshot(HWND hwnd, bool dxgi) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    struct Cleanup {
        ~Cleanup() {
            winrt::uninit_apartment();
        }
    } cleanup;
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                            D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
    Capture cap;
    openWgc(cap, hwnd, d.get(), Config(Json::object()));
    int skipped = 0;
    auto timer = frameTimer();
    auto deadline = Clock::now() + std::chrono::seconds(2);
    while (!next(cap, hwnd, ctx.get(), skipped, timer.get())) {
        if (Clock::now() >= deadline) {
            throw std::runtime_error("engine.noFrames");
        }
    }
    auto area = cap.crop;
    if (dxgi) {
        area = clientBox(hwnd, cap.rawW, cap.rawH);
    }
    auto [x, y, w, h] = area;
    D3D11_TEXTURE2D_DESC desc{};
    cap.src.texture->GetDesc(&desc);
    desc.Width = w;
    desc.Height = h;
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc, nullptr, staging.put()));
    D3D11_BOX region{UINT(x), UINT(y), 0, UINT(x + w), UINT(y + h), 1};
    ctx->CopySubresourceRegion(staging.get(), 0, 0, 0, 0, cap.src.texture.get(), 0, &region);
    std::vector<DWORD> pixels(size_t(w) * h);
    D3D11_MAPPED_SUBRESOURCE data{};
    check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
    for (int row = 0; row < h; ++row) {
        auto src = reinterpret_cast<const DWORD *>(static_cast<const BYTE *>(data.pData) + row * data.RowPitch);
        for (int col = 0; col < w; ++col) {
            pixels[(h - 1 - row) * w + col] = src[col] | 0xff000000;
        }
    }
    ctx->Unmap(staging.get(), 0);
    constexpr DWORD offset = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
    DWORD bytes = DWORD(pixels.size() * sizeof(DWORD));
    BITMAPFILEHEADER file{0x4d42, offset + bytes, 0, 0, offset};
    BITMAPINFOHEADER header{sizeof header, w, h, 1, 32, BI_RGB, bytes};
    static std::atomic<unsigned> sequence{};
    auto path = fs::temp_directory_path() / std::format(L"fluxscale-crop-{}-{}.bmp", GetCurrentProcessId(), sequence++);
    Json reply{{"path", utf8(path.native())}, {"width", w}, {"height", h}};
    HANDLE out = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY, nullptr);
    if (out == INVALID_HANDLE_VALUE) {
        throw std::runtime_error("engine.capture");
    }
    auto write = [&](const void *p, DWORD length) {
        DWORD done{};
        return WriteFile(out, p, length, &done, nullptr) && done == length;
    };
    bool ok = write(&file, sizeof file) && write(&header, sizeof header) && write(pixels.data(), bytes);
    CloseHandle(out);
    if (!ok) {
        DeleteFileW(path.c_str());
        throw std::runtime_error("engine.capture");
    }
    return reply;
}

static int fg2ModeRebuild103(const Config &c, const Network &net) {
    int rebuild = 0;
    if (c.fg && !c.frayxel && !c.fsrGenerate) {
        if (c.model == "flyhighfg2") {
            if (c.renderer == "dx11-enhanced") {
                if (net.renderMode > 0) {
                    rebuild = 1;
                }
                for (auto key : {L"CHIHAYA_FG2_PACK_NORMAL", L"CHIHAYA_FG2_PACK_PLUS",
                                 L"CHIHAYA_FG2_PACK_TWO_NORMAL", L"CHIHAYA_FG2_PACK_TWO_PLUS"}) {
                    wchar_t value[2]{};
                    if (GetEnvironmentVariableW(key, value, 2) == 1 && value[0] == L'1') {
                        rebuild = 1;
                    }
                }
            }
        }
    }
    return rebuild;
}
static int fg2ModeRebuild(const Config &c, const Network &net) {
    int standard = c.implementationStandard;
    if (standard == 103) {
        return fg2ModeRebuild103(c, net);
    } else if (standard == 2147483647) {
        return fg2ModeRebuild103(c, net);
    }
    return 0;
}

static Network loadFg2ModeGraph(ID3D11Device *d, int w, int h, const Config &motion, bool plus,
                               const DXGI_ADAPTER_DESC1 *gpu) {
    // motion.internal 是当前真实网格，不能退回会话最初请求的尺寸。
    auto options = motion;
    options.plusOptimizations = plus;
    return loadNetwork(d, w, h, options, gpu);
}

// 只在帧边界改分派表，不重启捕获。编译期间 UI 可以继续点击，提交前再核对最后一次请求。
static bool updateMode(Host &host, std::stop_token stop, Config &c, Network &net, auto prepare, auto commit) {
    if (host.requestedPlus == c.plusOptimizations) {
        return false;
    }
    uint64_t revision;
    {
        std::lock_guard lock(host.mutex);
        if (host.requestedPlus == c.plusOptimizations) {
            return false;
        }
        revision = host.plusRevision;
    }
    auto next = c;
    next.plusOptimizations = !c.plusOptimizations;
    try {
        prepare(next);
    } catch (const std::exception &e) {
        std::lock_guard lock(host.mutex);
        if (revision != host.plusRevision || stop.stop_requested()) {
            return false;
        }
        host.requestedPlus = c.plusOptimizations;
        host.switchError = e.what();
        host.state["switch_error"] = host.switchError;
        host.state["plus_optimizations"] = c.plusOptimizations;
        return false;
    }
    std::lock_guard lock(host.mutex);
    if (revision != host.plusRevision || stop.stop_requested()) {
        return false;
    }
    commit(next);
    if (c.fg && !c.frayxel && !c.fsrGenerate) {
        selectKernel(net, convolutionMode(next));
    }
    c.plusOptimizations = next.plusOptimizations;
    return true;
}

// 模拟驱动编译失败，也检查旧请求的失败不会覆盖较新的请求。
bool testSwitch() {
    Config c(Json{{"fg", false}});
    Host host;
    Network net;
    int commits = 0;
    auto commit = [&](const Config &) {
        ++commits;
    };
    auto fail = [](const Config &) {
        throw std::runtime_error("engine.streamInit");
    };
    host.requestedPlus = true;
    updateMode(host, {}, c, net, fail, commit);
    if (host.requestedPlus || c.plusOptimizations || host.state["switch_error"] != "engine.streamInit") {
        return false;
    }
    host.switchError.clear();
    host.requestedPlus = true;
    updateMode(
        host, {}, c, net,
        [&](const Config &next) {
            host.plusRevision += 2;
            fail(next);
        },
        commit);
    if (!host.requestedPlus || !host.switchError.empty() || c.plusOptimizations) {
        return false;
    }
    std::stop_source stop;
    updateMode(
        host, stop.get_token(), c, net,
        [&](const Config &) {
            stop.request_stop();
        },
        commit);
    return commits == 0 && !c.plusOptimizations;
}

static int testFg2ModeSwitch() {
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_NORMAL", nullptr);
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_PLUS", nullptr);
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_TWO_NORMAL", L"1");
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_TWO_PLUS", L"1");
    Config c(Json{{"fg", true}, {"model", "flyhighfg2"}, {"renderer", "dx11-enhanced"}, {"passes", 1},
                  {"fast", true}, {"linear", true}, {"contrail", "off"}, {"static_hud", false},
                  {"pin", false}, {"blend", "soft"}, {"internal", 240}, {"factor", 4},
                  {"implementation_standard", 2147483647}});
    c.plusOptimizations = false;
    auto motion = c;
    c.internal = 192;
    DXGI_ADAPTER_DESC1 gpu{};
    gpu.VendorId = 0x10de;
    gpu.DeviceId = 0x2f04;
    auto net = loadFg2ModeGraph(nullptr, 1280, 720, motion, false, &gpu);
    if (net.renderMode != 3 || !fg2ModeRebuild(c, net)) {
        return 110;
    }
    for (int standard : {100, 101, 102}) {
        auto legacy = c;
        legacy.implementationStandard = standard;
        if (fg2ModeRebuild(legacy, net)) {
            return 111;
        }
    }
    Host host;
    host.pause = true;
    std::stop_source stop;
    std::unique_ptr<Network> pending;
    int commits = 0;
    bool fail = false;
    bool supersede = false;
    bool cancel = false;
    auto prepare = [&](const Config &next) {
        if (fail) {
            throw std::runtime_error("engine.streamInit");
        }
        pending = std::make_unique<Network>(
            loadFg2ModeGraph(nullptr, 1280, 720, motion, next.plusOptimizations, &gpu));
        if (supersede) {
            ++host.plusRevision;
            host.requestedPlus = false;
        }
        if (cancel) {
            stop.request_stop();
        }
    };
    auto commit = [&](const Config &next) {
        net = std::move(*pending);
        pending.reset();
        motion.plusOptimizations = next.plusOptimizations;
        ++commits;
    };
    host.requestedPlus = true;
    ++host.plusRevision;
    net.previousPair = true;
    if (!updateMode(host, stop.get_token(), c, net, prepare, commit) || net.renderMode != 4 ||
        net.height != 240 || net.previousPair || !host.pause || !c.plusOptimizations) {
        return 112;
    }
    host.requestedPlus = false;
    ++host.plusRevision;
    if (!updateMode(host, stop.get_token(), c, net, prepare, commit) || net.renderMode != 3 ||
        net.height != 240 || !host.pause || c.plusOptimizations) {
        return 113;
    }
    host.requestedPlus = true;
    ++host.plusRevision;
    supersede = true;
    if (updateMode(host, stop.get_token(), c, net, prepare, commit) || net.renderMode != 3 ||
        commits != 2 || c.plusOptimizations || host.requestedPlus || !host.pause) {
        return 114;
    }
    pending.reset();
    supersede = false;
    fail = true;
    host.requestedPlus = true;
    ++host.plusRevision;
    if (updateMode(host, stop.get_token(), c, net, prepare, commit) || net.renderMode != 3 ||
        commits != 2 || host.switchError != "engine.streamInit" || host.requestedPlus || !host.pause) {
        return 115;
    }
    fail = false;
    host.switchError.clear();
    host.state.erase("switch_error");
    // 仅普通候选开关存在时，Plus 必须重建为兼容图，随后还能切回普通候选。
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_TWO_PLUS", nullptr);
    host.requestedPlus = true;
    ++host.plusRevision;
    if (!updateMode(host, stop.get_token(), c, net, prepare, commit) || net.renderMode ||
        net.height != 240 || !c.plusOptimizations || !fg2ModeRebuild(c, net)) {
        return 116;
    }
    host.requestedPlus = false;
    ++host.plusRevision;
    if (!updateMode(host, stop.get_token(), c, net, prepare, commit) || net.renderMode != 3 ||
        net.height != 240 || c.plusOptimizations || !host.pause) {
        return 117;
    }
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_TWO_PLUS", L"1");
    host.requestedPlus = true;
    ++host.plusRevision;
    cancel = true;
    if (updateMode(host, stop.get_token(), c, net, prepare, commit) || net.renderMode != 3 ||
        commits != 4 || c.plusOptimizations || !host.pause) {
        return 118;
    }
    pending.reset();
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_TWO_NORMAL", nullptr);
    SetEnvironmentVariableW(L"CHIHAYA_FG2_PACK_TWO_PLUS", nullptr);
    Network legacy;
    if (fg2ModeRebuild(c, legacy) || !fg2ModeRebuild(c, net)) {
        return 119;
    }
    std::cout << Json{{"kind", "fg2_switch"}, {"cpu_graph_only", true}, {"simulated_device", gpu.DeviceId},
                       {"pause_kept", true}, {"motion_height", net.height}, {"commits", commits},
                       {"stale_discarded", true}, {"failure_kept_old", true}, {"stop_won", true},
                       {"candidate_legacy_roundtrip", true}}.dump() << std::endl;
    return 0;
}

// SDK 给出的是有效位图，不保证所有相位都有结果。首个相位优先，后续相位过期就跳过。
static double presentFrayxel(const Config &c, unsigned mask, double dt, double start, double age, HANDLE timer,
                             int &generated, const PhasePlan &plan, auto present, auto stop) {
    int before = generated;
    double interval = std::clamp(dt, 0., 40.);
    int count = c.factor - 1;
    if (c.adaptive) {
        interval = std::clamp(dt, 0., 150.);
        count = int(plan.times.size());
    }
    if (c.responsive) {
        interval *= .55;
    } else {
        age = 0;
    }
    double slept = 0;
    for (int i = 1; i <= count && !stop(); ++i) {
        double time = double(i) / c.factor;
        if (c.adaptive) {
            time = plan.times[i - 1];
        }
        double due = start + time * interval;
        if (!(mask & (1u << (i - 1))) || (i > 1 && milliseconds() > due)) {
            continue;
        }
        // 自适应组不一定包含真实帧，按相位时刻先等待再呈现。
        if (c.adaptive) {
            double now = milliseconds();
            waitMs(timer, due - now - age);
            slept += milliseconds() - now;
            if (stop()) {
                return slept;
            }
        }
        bool newer = present(i);
        ++generated;
        if (newer) {
            return slept;
        }
        if (c.adaptive) {
            continue;
        }
        double now = milliseconds();
        waitMs(timer, due - now - age);
        slept += milliseconds() - now;
    }
    if (c.adaptive && plan.presentReal && generated > before && !stop()) {
        double now = milliseconds();
        waitMs(timer, start + interval - now - age);
        slept += milliseconds() - now;
    }
    return slept;
}

static const char *blendName(const Config &c) {
    if (c.coherent) {
        return "fh_v1";
    }
    if (c.decisive) {
        return "decisive";
    }
    return "soft";
}

#ifdef CHI_VULKAN
static ScaleFilter vulkanFilter(const Config &c) {
    const ScaleFilter filters[] = {ScaleFilter::Enhance, ScaleFilter::Linear, ScaleFilter::Nearest,
                                   ScaleFilter::Lanczos, ScaleFilter::Fsr,    ScaleFilter::Nis,
                                   ScaleFilter::Bicubic};
    if (!c.filter && !c.sharp) {
        return ScaleFilter::Linear;
    }
    if (c.filter == 3 && c.plusOptimizations) {
        return ScaleFilter::LanczosPlus;
    }
    return filters[c.filter];
}

// 硬件加速窗口的 GDI 客户区可能一直返回旧图。用 WGC 取帧，Vulkan 负责计算和呈现。
// TODO: 验证多卡同步后用外部内存代替 CPU 中转。
static void renderVulkan(std::stop_token stop, Host &host, HWND hwnd, DWORD pid, Config &c) {
    static const auto loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!loader || (c.hdr && (!c.frayxel || !c.nativeHdr))) {
        throw std::runtime_error("engine.gpuInit");
    }
    RECT client{};
    if (!GetClientRect(hwnd, &client) || !client.right || !client.bottom) {
        throw std::runtime_error("engine.capture");
    }
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                            D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
    Capture cap;
    openWgc(cap, hwnd, d.get(), c);
    auto [x, y, w, h] = cap.crop;
    D3D11_TEXTURE2D_DESC desc{};
    cap.src.texture->GetDesc(&desc);
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc, nullptr, staging.put()));
    unsigned pixelBytes = 4;
    if (c.nativeHdr) {
        pixelBytes = 8;
    }
    std::vector<unsigned char> current(size_t(w) * h * pixelBytes);
    int skipped = 0;
    double resumeAfter = 0;
    auto monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    POINT point{};
    if (sscanf_s(c.screen.c_str(), "%ld,%ld", &point.x, &point.y) == 2) {
        monitor = MonitorFromPoint(point, MONITOR_DEFAULTTONEAREST);
    }
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(monitor, &mi)) {
        throw std::runtime_error("engine.surface");
    }
    DEVMODEW dm{};
    dm.dmSize = sizeof dm;
    EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm);
    double hz = 60., target = c.target;
    if (dm.dmDisplayFrequency > 1) {
        hz = dm.dmDisplayFrequency;
    }
    if (c.followRefresh) {
        target = hz;
    }
    auto surface = std::make_shared<Surface>();
    surface->bounds = mi.rcMonitor;
    surface->full = c.full;
    surface->dxgi = false;
    surface->source = hwnd;
    surface->crop = {x, y, w, h};
    surface->ratio = c.ratio;
    {
        std::lock_guard lock(host.mutex);
        host.surface = surface;
    }
    HWND output{};
    while (!(output = surface->hwnd.load())) {
        if (surface->closed || stop.stop_requested()) {
            return;
        }
        if (surface->failed) {
            throw std::runtime_error("engine.surface");
        }
        Sleep(1);
    }
    RECT out{};
    GetClientRect(output, &out);
    Network net;
    auto scale = fitScale(float(out.right), float(out.bottom), float(w), float(h), c.ratio);
    auto selector = c.gpu;
    for (const auto &adapter : adapters()) {
        if (adapter.at("id") == selector || adapter.at("pci") == selector) {
            if (adapter.at("luid") != "0000000000000000") {
                selector = "luid:" + adapter.at("luid").get<std::string>();
            }
            break;
        }
    }
    VulkanOutput vk(host.vulkan, uintptr_t(output), w, h, !c.nosync && !c.vrr, scale, c.nativeHdr, selector);
    if (c.frayxel) {
        vk.openFrayxel(c);
    } else if (c.fg) {
        net = loadNetwork(nullptr, w, h, c);
        vk.model(net, c);
    }
    auto filter = vulkanFilter(c);
    std::vector<unsigned char> previous(size_t(w) * h * pixelBytes);
    auto timer = frameTimer();
    bool have = false, paused = false;
    ClipGuard clip;
    Overlay pointer;
    pointer.crop = {x, y, w, h};
    pointer.rawW = cap.rawW;
    pointer.rawH = cap.rawH;
    int frames = 0, generated = 0, inputs = 0, outputs = 0;
    double start = milliseconds(), last = start, period = 1000. / 60, age = 0;
    while (!stop.stop_requested() && !surface->closed && alive(hwnd, pid)) {
        bool switched = updateMode(
            host, stop, c, net,
            [&](const Config &next) {
                vk.prepareMode(vulkanFilter(next));
            },
            [&](const Config &next) {
                filter = vulkanFilter(next);
            });
        if (host.pause || IsIconic(hwnd) || (c.full && GetForegroundWindow() != hwnd)) {
            if (!paused || switched) {
                surface->visible = false;
                clip.restore();
                publish(host, {{"state", "paused"},
                               {"manual", host.pause.load()},
                               {"frames", frames},
                               {"plus_optimizations", c.plusOptimizations},
                               {"scale_shader", c.scaleShader()}});
                paused = true;
            }
            Sleep(25);
            continue;
        }
        if (paused) {
            paused = have = net.previousPair = false;
            resumeAfter = milliseconds();
            start = milliseconds();
            inputs = outputs = 0;
            age = 0;
            publish(host, {{"state", "resuming"}});
        }
        RECT now{};
        if (!GetClientRect(hwnd, &now) || !EqualRect(&client, &now)) {
            throw std::runtime_error("engine.resize");
        }
        double begin = milliseconds();
        if (surface->visible) {
            clip.update(hwnd, output, c, pointer, w, h);
        }
        if (!next(cap, hwnd, ctx.get(), skipped, timer.get()) || cap.pts < resumeAfter) {
            continue;
        }
        ctx->CopyResource(staging.get(), cap.src.texture.get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        auto *pixels = current.data();
        auto *src = static_cast<const unsigned char *>(mapped.pData);
        for (int row = 0; row < h; ++row) {
            std::memcpy(pixels + size_t(row) * w * pixelBytes, src + size_t(row) * mapped.RowPitch,
                        size_t(w) * pixelBytes);
        }
        ctx->Unmap(staging.get(), 0);
        age += milliseconds() - begin;
        double dt = begin - last;
        if (have) {
            period = std::clamp(.8 * period + .2 * dt, 4., 100.);
        }
        last = begin;
        int factor = 1;
        if (have && c.fg) {
            factor = c.factor;
            if (c.adaptive) {
                factor = std::clamp(int(std::round(target * period / 1000)), 1, 4);
            }
        }
        bool presentReal = true;
        if (c.frayxel) {
            unsigned mask = vk.frayxel(pixels, begin, !have || dt < 1 || dt > 150, target);
            int before = generated;
            presentFrayxel(
                c, mask, dt, begin, 0, timer.get(), generated, vk.frayxelPlan(),
                [&](int phase) {
                    vk.selectPhase(phase);
                    vk.present(pixels, w * pixelBytes, filter, c.strength);
                    ++outputs;
                    // 此处按已获取的帧完成当前插帧组。
                    return false;
                },
                [&] {
                    return stop.stop_requested() || host.pause.load();
                });
            presentReal = !c.adaptive || vk.frayxelPlan().presentReal || generated == before;
        } else {
            for (int phase = 1; phase < factor; ++phase) {
                vk.interpolate(previous.data(), phase, factor);
                vk.present(pixels, w * pixelBytes, filter, c.strength);
                ++generated;
                ++outputs;
                waitMs(timer.get(), begin + phase * period / factor - milliseconds());
            }
        }
        if (presentReal) {
            vk.present(pixels, w * pixelBytes, filter, c.strength);
            ++outputs;
        }
        surface->visible = !c.captureOnly;
        net.previousPair = factor > 1;
        have = true;
        previous.swap(current);
        ++frames;
        ++inputs;
        double elapsed = milliseconds() - start;
        if (elapsed >= 500 || frames <= 2 || (inputs == 1 && !c.fg)) {
            double fps = 0;
            if (elapsed >= 500) {
                fps = 1000. * inputs / elapsed;
            }
            Json report = {{"state", "running"},
                           {"renderer", "vulkan"},
                           {"requested_renderer", c.requestedRenderer},
                           {"backend", "Vulkan"},
                           {"coop", false},
                           {"cursor_mapped", clip.hidden},
                           {"cursor_draws", pointer.draws},
                           {"compute_api", "Vulkan"},
                           {"present_api", "Vulkan"},
                           {"capture_api", "WGC"},
                           {"transfer_path", "CPU"},
                           {"plus_optimizations", c.plusOptimizations},
                           {"recovered", false},
                           {"gpu", vk.deviceName()},
                           {"gpu_id", vk.deviceId()},
                           {"frames", frames},
                           {"generated", generated},
                           {"width", w},
                           {"height", h},
                           {"factor", factor},
                           {"output_width", out.right},
                           {"output_height", out.bottom},
                           {"output_scale", scale},
                           {"filter", c.filter},
                           {"scale_shader", c.scaleShader()},
                           {"gpu_pair_ms", vk.pairMs()},
                           {"gpu_mid_ms", vk.midMs()},
                           {"pair_ms", vk.pairMs()},
                           {"mid_ms", vk.midMs()},
                           {"fps", fps},
                           {"output_fps", fps * outputs / inputs},
                           {"generated_fps", fps * (outputs - inputs) / inputs},
                           {"capture_ms", age / inputs},
                           {"smart", false},
                           {"monitor_hz", hz},
                           {"target_fps", target}};
            if (factor>2 && vk.extraMs()>0) {
                report["gpu_extra_ms"]=vk.extraMs();
            }
            if (c.frayxel) {
                report["generation"] = c.frayxelStats(w, h, vk.frayxelBytes(), vk.frayxelBalancedActive());
            } else if (c.fg) {
                report["generation"] = {{"model", net.model},          {"width", net.width},    {"height", net.height},
                                        {"anchor", c.anchor}, {"linear", net.linear},
                                        {"plus_nodes", net.plusNodes}, {"blend", blendName(c)}, {"k", net.passes}};
            }
            publish(host, std::move(report));
            if (elapsed >= 500) {
                inputs = outputs = 0;
                age = 0;
                start = milliseconds();
            }
        }
    }
}
#endif
#if defined(CHI_PREVIEW_BUILD)
static int rtConvolutionGraph(const ChihayaCudaConfig &q, const char *pairGraph) {
    if (q.factor == 2) {
        if (q.graph == pairGraph) {
            return 1;
        }
    } else if (q.factor == 4) {
        if (q.graph == "swift") {
            return 1;
        }
    }
    return 0;
}
static int rtConvolutionModel(const ChihayaCudaConfig &q) {
    if (q.model == "Chihaya-sq") {
        return rtConvolutionGraph(q, "midpoint-x4");
    } else if (q.model == "Chihaya-lemoe") {
        return rtConvolutionGraph(q, "temporal-x2");
    } else if (q.model == "Chihaya-yaoxi") {
        return rtConvolutionGraph(q, "temporal-x2");
    } else if (q.model == "Chihaya-tsuki") {
        return rtConvolutionGraph(q, "temporal-x2");
    }
    return 0;
}
static int rtConvolutionScale(const ChihayaCudaConfig &q) {
    if (q.scale == 1) {
        return rtConvolutionModel(q);
    } else if (q.scale == 2) {
        return rtConvolutionModel(q);
    }
    return 0;
}
static int rtConvolutionOrdinaryPair(const ChihayaCudaConfig &q) {
    if (q.plus) {
        return 0;
    }
    if (q.factor != 2) {
        return 0;
    }
    if (q.scale != 1) {
        return 0;
    }
    return rtConvolutionModel(q);
}
static int rtConvolutionBackend(const ChihayaCudaConfig &q) {
    if (q.backend != "cuda") {
        return 0;
    }
    if (q.srWeights != "base") {
        return 0;
    }
    if (q.renderer == "dx11") {
        return rtConvolutionScale(q);
    } else if (q.renderer == "dx11-enhanced") {
        return rtConvolutionScale(q);
    } else if (q.renderer == "dx12") {
        return rtConvolutionScale(q);
    } else if (q.renderer == "vulkan") {
        return rtConvolutionOrdinaryPair(q);
    }
    return 0;
}
static int rtDefaultConvolution(const ChihayaCudaConfig &q) {
    if (q.standard != 2147483647) {
        return 0;
    }
    if (cudnnBuildVersion != 90701) {
        return 0;
    }
    if (!q.plus) {
        return rtConvolutionBackend(q);
    } else if (q.plus) {
        return rtConvolutionBackend(q);
    }
    return 0;
}
static int rtSelectedConvolution(const ChihayaCudaConfig &q, int requested) {
    if (requested == -1) {
        return rtDefaultConvolution(q);
    }
    if (requested == 1) {
        if (cudnnBuildVersion != 90701) {
            throw std::runtime_error("Chihaya cuDNN convolution is unavailable in this build");
        }
    }
    return requested;
}
static void rtRequireSrFusion(const ChihayaCudaConfig &q, bool pipeline) {
    if (q.srFusion == 0) {
        return;
    }
    if (q.srFusion != 1) {
        throw std::runtime_error("Chihaya SR fusion selection is unsupported");
    }
    if (q.standard != 2147483647) {
        throw std::runtime_error("Chihaya SR fusion requires Latest");
    }
    if (!pipeline) {
        throw std::runtime_error("Chihaya SR fusion requires explicit pipeline mode");
    }
    if (q.model != "Chihaya-tsuki") {
        throw std::runtime_error("Chihaya SR fusion requires Tsuki");
    }
    if (q.plus) {
        throw std::runtime_error("Chihaya SR fusion requires ordinary mode");
    }
    if (q.renderer != "dx11-enhanced") {
        throw std::runtime_error("Chihaya SR fusion requires DX11 Enhanced");
    }
    if (q.backend != "cuda") {
        throw std::runtime_error("Chihaya SR fusion requires CUDA");
    }
    if (q.graph != "swift") {
        throw std::runtime_error("Chihaya SR fusion requires Swift");
    }
    if (q.srWeights != "base") {
        throw std::runtime_error("Chihaya SR fusion requires base SR weights");
    }
    if (q.factor != 4) {
        throw std::runtime_error("Chihaya SR fusion requires FG4");
    }
    if (q.scale != 2) {
        throw std::runtime_error("Chihaya SR fusion requires SR2");
    }
    if (q.width != 1280) {
        throw std::runtime_error("Chihaya SR fusion requires 1280x720 input");
    }
    if (q.height != 720) {
        throw std::runtime_error("Chihaya SR fusion requires 1280x720 input");
    }
    if (q.convolution != 1) {
        throw std::runtime_error("Chihaya SR fusion requires cuDNN convolution 1");
    }
}
static ChihayaCudaConfig rtConfig(const Config &c, int w, int h, const LUID &luid) {
    if (w < 32 || w > 2560) {
        throw std::runtime_error("Chihaya input width must be between 32 and 2560");
    }
    if (h < 32 || h > 1440) {
        throw std::runtime_error("Chihaya input height must be between 32 and 1440");
    }
    ChihayaCudaConfig q;
    q.standard = c.implementationStandard;
    q.width = w;
    q.height = h;
    q.factor = c.factor;
    q.scale = c.rtUpscale;
    q.model = c.model;
    q.graph = c.rtGraph;
    q.srWeights = c.rtSrWeights;
    q.renderer = c.renderer;
    std::memcpy(q.adapterLuid.data(), &luid, sizeof luid);
    // 本路径创建的是适配器节点 0 的 D3D11 设备；不能把缺省 0 当作节点身份。
    q.adapterNodeMask = 1;
    if (c.plusOptimizations) {
        q.plus = true;
    } else if (!c.plusOptimizations) {
        q.plus = false;
    }
    if (q.graph.empty()) {
        if (c.model == "Chihaya-sq") {
            if (c.factor == 2) {
                q.graph = "midpoint-x4";
            } else if (c.factor == 4) {
                q.graph = "swift";
            }
        } else if (c.model == "Chihaya-lemoe") {
            if (c.factor == 2) {
                q.graph = "temporal-x2";
            } else if (c.factor == 4) {
                q.graph = "swift";
            }
        } else if (c.model == "Chihaya-yaoxi") {
            if (c.factor == 2) {
                q.graph = "temporal-x2";
            } else if (c.factor == 4) {
                q.graph = "swift";
            }
        } else if (c.model == "Chihaya-tsuki") {
            if (c.factor == 2) {
                q.graph = "temporal-x2";
            } else if (c.factor == 4) {
                q.graph = "swift";
            }
        }
    }
    q.convolution = rtSelectedConvolution(q, c.rtConvolution);
    q.srFusion = c.rtSrFusion;
    rtRequireSrFusion(q, c.rtPipeline);
    return q;
}
int chihayaConvolutionBuildProbe() {
    int expected = 0;
    if (cudnnBuildVersion == 90701) {
        expected = 1;
    }
    int cases = 0;
    for (const char *model : {"Chihaya-sq", "Chihaya-lemoe", "Chihaya-yaoxi", "Chihaya-tsuki"}) {
        Config c(Json{{"implementation_standard", 2147483647}, {"model", model},
            {"fg", true}, {"factor", 2}, {"renderer", "dx11"}});
        LUID luid{};
        auto automatic = rtConfig(c, 1280, 720, luid);
        if (automatic.convolution != expected) {
            throw std::runtime_error("Chihaya automatic convolution disagrees with build capability");
        }
        ++cases;
        c.rtConvolution = 0;
        if (rtConfig(c, 1280, 720, luid).convolution != 0) {
            throw std::runtime_error("Chihaya explicit scalar request changed");
        }
        ++cases;
        c.rtConvolution = 1;
        bool rejected = false;
        try {
            if (rtConfig(c, 1280, 720, luid).convolution != 1) {
                throw std::runtime_error("Chihaya explicit cuDNN request changed");
            }
        } catch (const std::runtime_error &error) {
            if (std::string_view(error.what()) != "Chihaya cuDNN convolution is unavailable in this build") {
                throw;
            }
            rejected = true;
        }
        if (rejected != (expected == 0)) {
            throw std::runtime_error("Chihaya unavailable cuDNN request was accepted");
        }
        ++cases;
    }
    std::cout << Json{{"ok", true}, {"scope", "new convolution build-capability contract"},
        {"cases", cases}, {"cudnn_build_version", cudnnBuildVersion},
        {"cuda_model_execution", false}}.dump() << std::endl;
    return 0;
}
struct RtSession {
    ChihayaCudaInterop *value{};
    ~RtSession() {
        chihayaCudaDestroy(value);
    }
    void create(const ChihayaCudaConfig &q) {
        std::string error;
        auto next = chihayaCudaCreate(q, error);
        if (!next) {
            throw std::runtime_error("Chihaya CUDA " + error);
        }
        chihayaCudaDestroy(value);
        value = next;
    }
};
static bool useChihayaRenderer(const Config &c) {
    if (c.implementationStandard != 2147483647) {
        return false;
    }
    // 关闭插帧或仅捕获时保留普通缩放链，不因保留模型选择而进入 CUDA。
    if (!c.fg || c.captureOnly) {
        return false;
    }
    if (c.model == "Chihaya-sq") {
        return true;
    } else if (c.model == "Chihaya-lemoe") {
        return true;
    } else if (c.model == "Chihaya-yaoxi") {
        return true;
    } else if (c.model == "Chihaya-tsuki") {
        return true;
    }
    return false;
}
static HMONITOR chihayaOutputMonitor(HMONITOR monitor, const std::string &screen) {
    POINT p{};
    if (sscanf_s(screen.c_str(), "%ld,%ld", &p.x, &p.y) == 2) {
        return MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST);
    }
    return monitor;
}
static void chihayaStats(ID3D11Device *d, Overlay &overlay, const Config &c, int renderer,
    const Json &report, const std::deque<double> &intervals) {
    if (!c.osd) {
        return;
    }
    if (renderer == 1) {
        updateStats(d, overlay, c, report, intervals);
    } else if (renderer == 2) {
        updateStats(nullptr, overlay, c, report, intervals);
    } else if (renderer == 3) {
        updateStats(nullptr, overlay, c, report, intervals);
    }
}
static Json chihayaRunningState(const Config &c, int w, int h, int sw, int sh,
    int frames, int generated, double elapsed, double cudaWall, Json dispatch) {
    int actualSrFusion = dispatch.value("sr_fusion", 0);
    return Json{{"state", "running"}, {"renderer", c.renderer}, {"requested_renderer", c.requestedRenderer},
        {"backend", "CUDA"}, {"compute_api", "CUDA"}, {"present_api", c.renderer},
        {"transfer_path", "GPU"}, {"frames", frames}, {"generated", generated},
        {"width", w}, {"height", h}, {"output_width", sw}, {"output_height", sh},
        {"fps", 1000. * frames / std::max(1., elapsed)},
        {"output_fps", 1000. * (frames + generated) / std::max(1., elapsed)},
        {"factor", c.factor}, {"gpu_timing_valid", false}, {"pair_ms", nullptr}, {"mid_ms", nullptr},
        {"plus_optimizations", c.plusOptimizations}, {"requested_sr_fusion", c.rtSrFusion},
        {"requested_chihaya_pipeline", c.rtPipelineRequested}, {"chihaya_pipeline", c.rtPipeline},
        {"pipeline_automatic_selection", c.rtPipelineRequested == -1},
        {"sr_fusion", actualSrFusion}, {"generation", std::move(dispatch)},
        {"cuda_wall_ms", cudaWall}, {"dropped_options", c.droppedOptions}, {"player_experience_verified", false}};
}
int chihayaStatusContractProbe() {
    Config c(Json{{"fg", false}, {"renderer", "dx11"}});
    auto s = chihayaRunningState(c, 1280, 720, 1920, 1080, 17, 16, 1000, 5, Json::object());
    Host host;
    publish(host, s);
    auto state = status(host);
    History history;
    track(history, state);
    auto text = std::format("{}x{} -> {}x{} {} -> {} FPS", state.at("width").get<int>(),
        state.at("height").get<int>(), state.at("output_width").get<int>(),
        state.at("output_height").get<int>(), state.at("fps").get<int>(), state.at("output_fps").get<int>());
    if (text != "1280x720 -> 1920x1080 17 -> 33 FPS" || history.frame != 17) {
        throw std::runtime_error("Chihaya GUI running-state contract");
    }
    std::cout << Json{{"ok", true}, {"scope", "Chihaya GUI running-state contract"},
        {"cuda_model_execution", false}}.dump() << std::endl;
    return 0;
}
int chihayaReviewProbe() {
    Config c(Json{{"fg", false}});
    c.implementationStandard = 2147483647;
    for (const char *model : {"Chihaya-sq", "Chihaya-lemoe", "Chihaya-yaoxi", "Chihaya-tsuki"}) {
        c.model = model;
        c.fg = false;
        if (useChihayaRenderer(c)) {
            throw std::runtime_error("Chihaya scaling-only dispatch");
        }
        c.fg = true;
        if (!useChihayaRenderer(c)) {
            throw std::runtime_error("Chihaya generation dispatch");
        }
        c.captureOnly = true;
        if (useChihayaRenderer(c)) {
            throw std::runtime_error("Chihaya capture-only dispatch");
        }
        c.captureOnly = false;
    }
    auto monitor = MonitorFromPoint(POINT{}, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    check(HRESULT_FROM_WIN32(!GetMonitorInfoW(monitor, &mi)));
    auto selection = std::format("{},{}", mi.rcMonitor.left + 1, mi.rcMonitor.top + 1);
    if (chihayaOutputMonitor(nullptr, selection) != monitor || chihayaOutputMonitor(monitor, "") != monitor) {
        throw std::runtime_error("Chihaya output monitor selection");
    }
    com_ptr<ID3D11Device> d;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr, 0, D3D11_SDK_VERSION, d.put(), nullptr, nullptr));
    c.osd = 2;
    Json report{{"renderer", "dx11"}, {"fps", 60}, {"output_fps", 120},
        {"gpu_timing_valid", false}, {"pair_ms", nullptr}, {"mid_ms", nullptr}};
    for (int renderer : {1, 2, 3}) {
        Overlay overlay;
        chihayaStats(d.get(), overlay, c, renderer, report, {16.7, 16.5});
        if (!overlay.stats.w || !overlay.stats.h) {
            throw std::runtime_error("Chihaya statistics layer dimensions");
        }
        if (renderer == 1) {
            if (!overlay.stats.texture || !overlay.stats.view) {
                throw std::runtime_error("Chihaya DX11 statistics texture");
            }
        } else {
            if (overlay.stats.pixels.empty() || !overlay.stats.revision) {
                throw std::runtime_error("Chihaya D3D12 statistics pixels");
            }
        }
    }
    std::cout << Json{{"ok", true}, {"scope", "PR24 fixes only"}, {"cuda_model_execution", false},
        {"scaling_only_dispatch", true}, {"selected_monitor_resolution", true},
        {"statistics_layer_backends", {"dx11", "dx11-enhanced", "dx12"}},
        {"multi_monitor_fullscreen_experience_verified", false}}.dump() << std::endl;
    return 0;
}
static double chihayaPeriod(const std::deque<double> &intervals) {
    double recent[9]{};
    int n = std::min(9, int(intervals.size()));
    if (!n) {
        return 0;
    }
    for (int i = 0; i < n; ++i) {
        recent[i] = intervals[intervals.size() - 1 - i];
    }
    std::sort(recent, recent + n);
    return std::clamp((recent[(n - 1) / 2] + recent[n / 2]) * .5, 4., 100.);
}

struct ChihayaPresentTimes {
    double last = 0;
    double gaps[240]{};
    double steps[240]{};
    int size = 0;
    int nextIndex = 0;

    void record(double now, double step) {
        if (last > 0 && step > 0) {
            gaps[nextIndex] = now - last;
            steps[nextIndex] = step;
            nextIndex = (nextIndex + 1) % 240;
            size = std::min(240, size + 1);
        }
        last = now;
    }

    Json stats() const {
        Json result{{"scope", "Present return intervals, not scanout"}, {"sample_count", size}};
        if (!size) {
            return result;
        }
        double sorted[240];
        int burst = 0;
        int slow = 0;
        for (int i = 0; i < size; ++i) {
            sorted[i] = gaps[i];
            if (gaps[i] < steps[i] * .5) {
                ++burst;
            } else if (gaps[i] > steps[i] * 1.5) {
                ++slow;
            }
        }
        std::sort(sorted, sorted + size);
        result["min_ms"] = sorted[0];
        result["p50_ms"] = sorted[(size - 1) / 2];
        result["p95_ms"] = sorted[(size * 95 - 1) / 100];
        result["max_ms"] = sorted[size - 1];
        result["under_half_step"] = burst;
        result["over_1_5_steps"] = slow;
        return result;
    }
};

struct RtDeliveryStats {
    std::deque<int> phases;
    uint64_t pairs = 0, complete = 0, degraded = 0, endpoints = 0;

    void record(Json &report, int requested, bool pair, const Json &slots, const char *fallback) {
        int delivered = 0;
        for (const auto &slot : slots) {
            if (slot.value("event", "") == "present") {
                ++delivered;
            }
        }
        bool missing = pair && delivered != requested;
        std::string reason;
        if (missing) {
            reason = fallback;
            for (const auto &slot : slots) {
                if (slot.value("event", "") == "skip") {
                    reason = slot.value("reason", reason);
                    break;
                }
            }
        }
        std::string state = "initial_or_discontinuous_endpoint";
        if (pair) {
            ++pairs;
            if (missing) {
                ++degraded;
                state = "degraded";
            } else {
                ++complete;
                state = "complete";
            }
            phases.push_back(delivered);
            if (phases.size() > 120) {
                phases.pop_front();
            }
        } else {
            ++endpoints;
        }
        int full = 0, total = 0;
        for (int value : phases) {
            total += value;
            if (value == requested) {
                ++full;
            }
        }
        report["requested_factor"] = requested;
        report["factor"] = delivered;
        report["delivered_phase_count"] = delivered;
        report["phase_degraded"] = missing;
        report["degrade_reason"] = reason;
        report["delivery_state"] = state;
        report["phase_delivery"] = {{"paired_groups", pairs}, {"complete_groups", complete},
            {"degraded_groups", degraded}, {"endpoint_groups", endpoints},
            {"window_pairs", phases.size()}, {"window_complete_pairs", full},
            {"window_delivered_phases", total}, {"window_complete_ratio", nullptr},
            {"scope", "actual Present calls per processed source pair; initial/discontinuous endpoints excluded"}};
        if (!phases.empty()) {
            report["phase_delivery"]["window_complete_ratio"] = double(full) / phases.size();
        }
    }
};

struct RtPointerWorker {
    std::atomic<bool> enabled = false;
    std::atomic<bool> failed = false;
    std::mutex statsMutex;
    ChihayaPresentTimes updateTimes;
    uint64_t updateCalls = 0, mappedDraws = 0;
    bool running = false, highResolution = false, mappedVisible = false;
    bool windowCreated = false, ownerlessWindow = false, pausedByHost = false, sourceStopped = false;
    std::jthread worker;

    RtPointerWorker(std::stop_token source, Host &host, HWND hwnd, HWND output,
        const Config &c, const Overlay &overlay, int w, int h) {
        auto crop = overlay.crop;
        int rawW = overlay.rawW;
        int rawH = overlay.rawH;
        worker = std::jthread([this, source, &host, hwnd, output, c, crop, rawW, rawH, w, h](std::stop_token stop) {
            runtimeStage(c, "pointer.enter", {{"source_hwnd", uintptr_t(hwnd)}, {"output_hwnd", uintptr_t(output)},
                {"output_thread", GetWindowThreadProcessId(output, nullptr)}});
            struct Exit {
                const Config &config;
                ~Exit() {
                    runtimeStage(config, "pointer.exit");
                }
            } exit{c};
            Overlay pointer;
            pointer.crop = crop;
            pointer.rawW = rawW;
            pointer.rawH = rawH;
            ClipGuard clip;
            clip.ownerless = true;
            auto timer = frameTimer();
            {
                std::lock_guard lock(statsMutex);
                running = true;
                highResolution = bool(timer);
            }
            try {
                bool firstUpdate = true;
                while (!stop.stop_requested() && !source.stop_requested()) {
                    bool paused = host.pause.load();
                    if (enabled.load() && !paused) {
                        if (firstUpdate) {
                            runtimeStage(c, "pointer.first_update.begin");
                        }
                        clip.update(hwnd, output, c, pointer, w, h);
                        if (firstUpdate) {
                            runtimeStage(c, "pointer.first_update.end", {{"window_created", clip.layer != nullptr}});
                            firstUpdate = false;
                        }
                        std::lock_guard lock(statsMutex);
                        ++updateCalls;
                        updateTimes.record(milliseconds(), 4.);
                        mappedDraws = pointer.draws;
                        mappedVisible = clip.hidden && clip.last.x != LONG_MIN;
                        windowCreated = clip.layer != nullptr;
                        ownerlessWindow = false;
                        if (clip.layer) {
                            ownerlessWindow = GetWindow(clip.layer, GW_OWNER) == nullptr;
                        }
                        pausedByHost = false;
                    } else {
                        clip.restore();
                        std::lock_guard lock(statsMutex);
                        updateTimes.last = 0;
                        mappedVisible = false;
                        pausedByHost = paused;
                    }
                    MSG message{};
                    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                        TranslateMessage(&message);
                        DispatchMessageW(&message);
                    }
                    waitMs(timer.get(), 4);
                }
            } catch (...) {
                runtimeStage(c, "pointer.exception");
                failed = true;
            }
            runtimeStage(c, "pointer.restore.begin");
            clip.restore();
            runtimeStage(c, "pointer.restore.end");
            {
                std::lock_guard lock(statsMutex);
                running = false;
                mappedVisible = false;
                sourceStopped = source.stop_requested();
            }
            runtimeStage(c, "pointer.body_exit", {{"source_stop", source.stop_requested()},
                {"worker_stop", stop.stop_requested()}});
        });
    }
    void restore() {
        enabled = false;
    }
    void update() {
        if (failed.load()) {
            throw std::runtime_error("engine.surface");
        }
        enabled = true;
    }
    Json stats() {
        std::lock_guard lock(statsMutex);
        auto intervals = updateTimes.stats();
        intervals["scope"] = "completed ClipGuard update return intervals; visible movements counted separately";
        return {{"enabled", enabled.load()}, {"running", running}, {"failed", failed.load()},
            {"high_resolution_timer", highResolution}, {"requested_wait_ms", 4.},
            {"update_calls_completed", updateCalls}, {"mapped_draws", mappedDraws},
            {"window_created", windowCreated}, {"mapped_visible", mappedVisible},
            {"window_ownerless", ownerlessWindow},
            {"host_paused", pausedByHost}, {"source_stopped", sourceStopped},
            {"last_update_qpc_ms", updateTimes.last}, {"update_intervals", std::move(intervals)}};
    }
};

static bool rtDx12PipelineSize(const ChihayaCudaConfig &q) {
    if (q.width < 32 || q.width > 2560) {
        return false;
    }
    if (q.height < 32 || q.height > 1440) {
        return false;
    }
    return true;
}
static bool rtDx12PipelineResources(const ChihayaCudaConfig &q) {
    if (q.standard != 2147483647) {
        return false;
    }
    if (q.renderer != "dx12") {
        return false;
    }
    if (q.backend != "cuda") {
        return false;
    }
    if (!rtDx12PipelineSize(q)) {
        return false;
    }
    // Session 在创建时继续校验各模型 catalog、精确图、motion 和 SR 摘要。
    return chihayaDx12PipelineResources(q.standard, q.plus, q.model, q.graph, q.factor,
        q.scale, q.srWeights, q.convolution, q.srFusion);
}
static int rtDx12PipelineModelPolicy(const ChihayaCudaConfig &q) {
    int mode = 0;
    if (q.model == "Chihaya-sq") {
        mode = 2;
    } else if (q.model == "Chihaya-lemoe") {
        mode = 2;
    } else if (q.model == "Chihaya-yaoxi") {
        mode = 2;
    } else if (q.model == "Chihaya-tsuki") {
        mode = 2;
    }
    if (q.scale != 2 || q.width != 1920) {
        return mode;
    }
    if (q.height != 1080 && q.height != 1117) {
        return mode;
    }
    if (q.model == "Chihaya-lemoe") {
        mode = 1;
    } else if (q.model == "Chihaya-yaoxi") {
        mode = 1;
    }
    return mode;
}
static int rtDx12PipelinePolicy(const ChihayaCudaConfig &q) {
    if (q.standard != 2147483647) {
        return 0;
    }
    if (q.renderer != "dx12") {
        return 0;
    }
    if (q.backend != "cuda") {
        return 0;
    }
    if (!q.plus) {
        return rtDx12PipelineModelPolicy(q);
    } else if (q.plus) {
        return rtDx12PipelineModelPolicy(q);
    }
    return 0;
}
static int rtDx12CadenceMode(const ChihayaCudaConfig &q, int requested) {
    // 节拍候选的体验收益尚未验收，只随已有显式流水线请求启用。
    if (requested != 1) {
        return 0;
    }
    if (rtDx12PipelinePolicy(q) == 0) {
        return 0;
    }
    return 1;
}
struct RtDx12Cadence {
    struct Sample {
        double dt;
        int frames;
    };
    std::deque<Sample> window;
    std::deque<double> changes;
    double period = 0;
    double previousEndpoint = 0;
    int gaps = 0, rejected = 0, rateChanges = 0;

    void reset() {
        window.clear();
        changes.clear();
        period = 0;
        previousEndpoint = 0;
        gaps = rejected = rateChanges = 0;
    }
    double observe(double dt, int factor) {
        if (!std::isfinite(dt) || dt < 4 || dt > 150) {
            changes.clear();
            ++rejected;
            return period;
        }
        changes.push_back(dt);
        if (changes.size() > 3) {
            changes.pop_front();
        }
        if (period > 0 && changes.size() == 3) {
            // 单独识别连续变化，避免稳定窗口拖慢真实帧率切换。
            double low = *std::min_element(changes.begin(), changes.end());
            double high = *std::max_element(changes.begin(), changes.end());
            double mean = (changes[0] + changes[1] + changes[2]) / 3.;
            double band = std::max(1.25, period * .1);
            bool changed = false;
            if (high < period - band) {
                changed = true;
            } else if (low > period + band) {
                changed = true;
            }
            if (changed && high - low <= mean * .5) {
                window.clear();
                for (int i = 0; i < 3; ++i) {
                    window.push_back({changes[i], 1});
                }
                period = std::clamp(mean, 4., 100.);
                ++rateChanges;
                return period;
            }
        }
        int frames = 1;
        if (period > 0) {
            double ratio = dt / period;
            // 首个间隔可能只跨一次显示刷新。超出原有二、三帧缺口容差时，先用两段跨度估计。
            bool shortStart = factor == 4 && window.size() == 1 && changes.size() == 2 &&
                dt <= 100 && ratio > 3.25;
            if (ratio >= 1.6 && !shortStart) {
                frames = int(std::llround(ratio));
                if (frames < 2 || frames > 3 || std::abs(dt - frames * period) > period * .25) {
                    ++rejected;
                    return period;
                }
                ++gaps;
            } else if (ratio < .5) {
                ++rejected;
                return period;
            }
        }
        window.push_back({dt, frames});
        if (window.size() > 12) {
            window.pop_front();
        }
        double elapsed = 0;
        int steps = 0;
        // WGC 的显示周期量化误差会在跨源间隔累积时抵消。
        for (int i = 0; i < int(window.size()); ++i) {
            elapsed += window[i].dt;
            steps += window[i].frames;
        }
        period = std::clamp(elapsed / steps, 4., 100.);
        return period;
    }
    double alignFour(bool pair, double due, double sourcePeriod, double ready, double now) {
        if (!pair) {
            previousEndpoint = 0;
            return 0;
        }
        double step = sourcePeriod * .25;
        double overlap = previousEndpoint - due;
        // 只参考上一组原定端点，不能把实际 Present 阻塞或本次修正逐组累加。
        previousEndpoint = due + 3 * step;
        if (overlap <= 0 || ready > due || now >= due + step) {
            return 0;
        }
        return std::min(overlap, step * .5);
    }
    Json stats() const {
        int steps = 0;
        for (int i = 0; i < int(window.size()); ++i) {
            steps += window[i].frames;
        }
        return {{"mode", 1}, {"period_ms", period}, {"window_intervals", window.size()},
            {"source_steps", steps}, {"gap_intervals", gaps}, {"rejected_intervals", rejected},
            {"rate_changes", rateChanges}, {"change_intervals", changes.size()},
            {"scope", "source PTS only; three consistent long intervals may represent a new rate or repeated drops"}};
    }
};
static void rtRequirePipelineResources(const ChihayaCudaConfig &q) {
    if (q.renderer == "dx12") {
        if (!rtDx12PipelineResources(q)) {
            throw std::runtime_error("Chihaya DX12 pipeline requires an exact base FG2/FG4 graph, SR1/SR2, cuDNN1 and fusion0");
        }
        return;
    }
    if (q.standard != 2147483647) {
        throw std::runtime_error("Chihaya pipeline requires Latest");
    }
    if (q.model != "Chihaya-tsuki") {
        throw std::runtime_error("Chihaya pipeline requires Tsuki");
    }
    if (q.renderer != "dx11-enhanced") {
        throw std::runtime_error("Chihaya pipeline requires DX11 Enhanced");
    }
    if (q.factor != 4 || q.scale != 2) {
        throw std::runtime_error("Chihaya pipeline requires FG4 SR2");
    }
    if (q.width != 1280 || q.height != 720) {
        throw std::runtime_error("Chihaya pipeline requires 1280x720 input");
    }
    if (q.graph != "swift") {
        throw std::runtime_error("Chihaya pipeline requires Swift");
    }
    if (q.srWeights != "base") {
        throw std::runtime_error("Chihaya pipeline requires base SR weights");
    }
    if (q.convolution != 1) {
        throw std::runtime_error("Chihaya pipeline requires cuDNN convolution 1");
    }
    if (q.backend != "cuda") {
        throw std::runtime_error("Chihaya pipeline requires CUDA");
    }
}
static void rtRequirePipeline(const ChihayaCudaConfig &q) {
    if (q.plus) {
        throw std::runtime_error("Chihaya pipeline requires ordinary mode");
    }
    rtRequirePipelineResources(q);
}
static void rtRequirePipelineSwitch(const ChihayaCudaConfig &q) {
    if (q.srFusion != 0) {
        throw std::runtime_error("Chihaya pipeline mode switching requires SR fusion 0");
    }
    if (!q.plus) {
        rtRequirePipeline(q);
        return;
    }
    if (q.plus) {
        rtRequirePipelineResources(q);
        return;
    }
}
static void rtRequirePipelineActive(const ChihayaCudaConfig &q) {
    if (!q.plus) {
        rtRequirePipeline(q);
    } else if (q.plus) {
        // 旧 Enhanced 配置入口拒绝 Plus 启动；这里只恢复 worker 已提交的模式。
        rtRequirePipelineSwitch(q);
    }
}
static bool rtDefaultPipelineResources(const ChihayaCudaConfig &q) {
    if (q.renderer == "dx12") {
        if (!rtDx12PipelineResources(q)) {
            return false;
        }
        // 扩展组合尚未完成实际运行验收，自动选择保留原有范围。
        if (q.scale != 2) {
            return false;
        }
        if (q.width != 1920) {
            return false;
        }
        if (q.height != 1080) {
            if (q.height != 1117) {
                return false;
            }
        }
        if (q.model == "Chihaya-lemoe") {
            return true;
        } else if (q.model == "Chihaya-yaoxi") {
            return true;
        }
        return false;
    }
    if (q.standard != 2147483647) {
        return false;
    }
    if (q.model != "Chihaya-tsuki") {
        return false;
    }
    if (q.renderer != "dx11-enhanced") {
        return false;
    }
    if (q.backend != "cuda") {
        return false;
    }
    if (q.graph != "swift") {
        return false;
    }
    if (q.srWeights != "base") {
        return false;
    }
    if (q.factor != 4) {
        return false;
    }
    if (q.scale != 2) {
        return false;
    }
    if (q.width != 1280) {
        return false;
    }
    if (q.height != 720) {
        return false;
    }
    if (q.convolution != 1) {
        return false;
    }
    if (q.srFusion != 0) {
        return false;
    }
    return true;
}
static bool rtSelectedPipeline(const ChihayaCudaConfig &q, int requested) {
    if (requested == 0) {
        return false;
    }
    if (requested == 1) {
        rtRequirePipelineActive(q);
        return true;
    }
    if (requested != -1) {
        throw std::runtime_error("Chihaya pipeline selection is unsupported");
    }
    if (!q.plus) {
        return rtDefaultPipelineResources(q);
    } else if (q.plus) {
        return rtDefaultPipelineResources(q);
    }
    return false;
}
static void rtPipelineSelectionCase(Json &cases, const char *name, const Json &request,
    int width, int height, int expectedRequest, bool expectedPipeline, int boundary = 0) {
    Config c(request);
    LUID luid{};
    auto q = rtConfig(c, width, height, luid);
    // 配置入口先拒绝这两种组合；这里只核自动选择器自身的隔离边界。
    if (boundary == 1) {
        q.standard = 103;
    } else if (boundary == 2) {
        q.srFusion = 1;
    }
    bool effective = rtSelectedPipeline(q, c.rtPipelineRequested);
    if (c.rtPipelineRequested != expectedRequest || effective != expectedPipeline) {
        throw std::runtime_error(std::string("Chihaya pipeline selection mismatch: ") + name);
    }
    cases.push_back({{"name", name}, {"requested", c.rtPipelineRequested}, {"effective", effective},
        {"selected_convolution", q.convolution}, {"plus", q.plus}, {"width", q.width}, {"height", q.height},
        {"post_config_boundary", boundary}, {"ok", true}});
}
int chihayaPipelineSelectionProbe() {
    bool available = false;
    if (cudnnBuildVersion == 90701) {
        available = true;
    }
    Json base{{"implementation_standard", 2147483647}, {"model", "Chihaya-tsuki"},
        {"renderer", "dx11-enhanced"}, {"fg", true}, {"factor", 4}, {"chihaya_scale", 2},
        {"chihaya_sr_weights", "base"}, {"plus_optimizations", false}};
    Json cases = Json::array();
    rtPipelineSelectionCase(cases, "missing-ordinary", base, 1280, 720, -1, available);
    auto request = base;
    request["plus_optimizations"] = true;
    rtPipelineSelectionCase(cases, "missing-plus", request, 1280, 720, -1, available);
    request["chihaya_pipeline"] = false;
    rtPipelineSelectionCase(cases, "explicit-false-plus", request, 1280, 720, 0, false);
    request = base;
    request["chihaya_pipeline"] = false;
    rtPipelineSelectionCase(cases, "explicit-false-ordinary", request, 1280, 720, 0, false);
    rtPipelineSelectionCase(cases, "actual-size-mismatch", base, 1280, 721, -1, false);
    request = base;
    request["chihaya_convolution"] = 0;
    rtPipelineSelectionCase(cases, "explicit-scalar", request, 1280, 720, -1, false);
    request = base;
    request["renderer"] = "dx11";
    rtPipelineSelectionCase(cases, "renderer-mismatch", request, 1280, 720, -1, false);
    request = base;
    request["model"] = "Chihaya-yaoxi";
    rtPipelineSelectionCase(cases, "model-mismatch", request, 1280, 720, -1, false);
    request = base;
    request["chihaya_sr_weights"] = "extra8";
    rtPipelineSelectionCase(cases, "weights-mismatch", request, 1280, 720, -1, false);
    rtPipelineSelectionCase(cases, "standard-boundary", base, 1280, 720, -1, false, 1);
    rtPipelineSelectionCase(cases, "fusion-boundary", base, 1280, 720, -1, false, 2);
    for (const auto &invalid : {Json(1), Json("false")}) {
        request = base;
        request["chihaya_pipeline"] = invalid;
        bool rejected = false;
        try {
            Config c(request);
        } catch (const std::runtime_error &error) {
            if (std::string_view(error.what()) != "Chihaya pipeline selection must be a boolean") {
                throw;
            }
            rejected = true;
        }
        if (!rejected) {
            throw std::runtime_error("Chihaya pipeline selection accepted an invalid type");
        }
        cases.push_back({{"name", "invalid-type"}, {"input", invalid}, {"rejected", true}, {"ok", true}});
    }
    std::cout << Json{{"ok", true}, {"cases", cases.size()}, {"results", cases},
        {"cudnn_build_version", cudnnBuildVersion}, {"cuda_model_execution", false},
        {"scope", "new pipeline request parsing and CPU route selection; no device or Session"}}.dump() << std::endl;
    return 0;
}

struct RtPipelineBank {
    Image input[2], output[4];
    std::array<ChihayaCudaImage, 2> inputs{};
    std::array<ChihayaCudaImage, 4> outputs{};
    com_ptr<ID3D11Query> retired;
    // 0 空闲，1 待生产，2 生产中，3 就绪，4 呈现中，5 等 GPU 退役。
    int state = 0;
    uint64_t sequence = 0, epoch = 0;
    bool pair = false;
    double pts = 0, received = 0, begin = 0, ready = 0, due = 0, originalDue = 0, period = 0;
    double floorDue = 0;
    double copyBegin = 0, copied = 0, flushed = 0, enqueued = 0;
    Json dispatch;
    Json cadence;
};

static void renderChihayaPipeline(std::stop_token stop, Host &host, HWND hwnd, DWORD pid, Config &c,
    ChihayaCudaConfig q, ID3D11Device *d, ID3D11DeviceContext *ctx, Capture &cap,
    Render12 &renderer, IDXGISwapChain1 *chain, const DXGI_SWAP_CHAIN_DESC1 &desc,
    Overlay &overlay, const std::shared_ptr<Surface> &surface, HWND output, HMONITOR monitor,
    const RECT &bounds) {
    runtimeStage(c, "pipeline.enter", {{"width", q.width}, {"height", q.height}, {"factor", q.factor}});
    rtRequirePipelineActive(q);
    int count = q.factor;
    int policyMode = rtDx12PipelinePolicy(q);
    int cadenceMode = rtDx12CadenceMode(q, c.rtPipelineRequested);
    RtDx12Cadence cadence;
    double receiveFloorPeriods = 1.;
    if (policyMode == 1) {
        receiveFloorPeriods = .75;
    } else if (policyMode == 2) {
        receiveFloorPeriods = 1.;
    }
    auto protection = winrt::com_ptr<ID3D11Multithread>();
    check(ctx->QueryInterface(IID_PPV_ARGS(protection.put())));
    protection->SetMultithreadProtected(TRUE);
    // 捕获、桥接、查询和 Present 都只在本线程调用；生产线程不取得 immediate context。
    RtPipelineBank banks[2];
    D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
    for (auto &bank : banks) {
        check(d->CreateQuery(&query, bank.retired.put()));
        for (int i = 0; i < 2; ++i) {
            bank.input[i] = image(d, q.width, q.height);
            bank.inputs[i].texture = bank.input[i].texture.get();
            bank.inputs[i].width = q.width;
            bank.inputs[i].height = q.height;
        }
        for (int i = 0; i < count; ++i) {
            bank.output[i] = image(d, q.width * q.scale, q.height * q.scale, true);
            bank.outputs[i].texture = bank.output[i].texture.get();
            bank.outputs[i].width = q.width * q.scale;
            bank.outputs[i].height = q.height * q.scale;
        }
    }
    Image previous = image(d, q.width, q.height);
    std::mutex mutex;
    std::exception_ptr failure;
    bool initialized = false, suspended = false;
    double initializationBegin = milliseconds(), initializedAt = 0;
    // 1 待建，2 生产者持有候选，3 已提交，4 创建失败，5 请求已过期。
    int switchState = 0;
    uint64_t switchRevision = 0;
    ChihayaCudaConfig switchConfig;
    std::string switchError;
    auto initialConfig = q;
    const Config diagnosticConfig = c;
    int producerWaitMode = 0;
    if (policyMode == 1) {
        producerWaitMode = 1;
    } else if (policyMode == 2) {
        producerWaitMode = 1;
    }
    winrt::handle producerWake(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!producerWake) {
        check(HRESULT_FROM_WIN32(GetLastError()));
    }
    auto notifyProducer = [&]() {
        SetEvent(producerWake.get());
    };
    auto waitProducer = [&]() {
        if (producerWaitMode == 0) {
            Sleep(2);
            return;
        }
        if (WaitForSingleObject(producerWake.get(), 50) == WAIT_FAILED) {
            check(HRESULT_FROM_WIN32(GetLastError()));
        }
    };
    std::stop_callback sourceStop(stop, notifyProducer);
    // Session、其统计及 CUDA 资源只归生产者。通过锁发布完整的不可变 dispatch 副本。
    std::jthread producer([&](std::stop_token token) {
        // 停止回调也覆盖异常展开时 jthread 析构，事件句柄晚于线程释放。
        std::stop_callback producerStop(token, notifyProducer);
        runtimeStage(diagnosticConfig, "producer.enter");
        try {
            RtSession session;
            runtimeStage(diagnosticConfig, "producer.session.begin");
            session.create(initialConfig);
            runtimeStage(diagnosticConfig, "producer.session.end");
            if (chihayaCudaOutputCount(session.value) != count) {
                throw std::runtime_error("Chihaya pipeline output slot ABI mismatch");
            }
            {
                std::lock_guard lock(mutex);
                initializedAt = milliseconds();
                initialized = true;
            }
            bool firstWork = true;
            while (!token.stop_requested() && !stop.stop_requested()) {
                if (host.pause) {
                    waitProducer();
                    continue;
                }
                bool change = false;
                uint64_t revision = 0;
                ChihayaCudaConfig nextConfig;
                {
                    std::lock_guard lock(mutex);
                    if (switchState == 1) {
                        switchState = 2;
                        nextConfig = switchConfig;
                        revision = switchRevision;
                        change = true;
                    }
                }
                if (change) {
                    RtSession nextSession;
                    std::string error;
                    int result = 5;
                    try {
                        nextSession.create(nextConfig);
                        if (chihayaCudaOutputCount(nextSession.value) != count) {
                            throw std::runtime_error("Chihaya pipeline output slot ABI mismatch");
                        }
                    } catch (const std::exception &e) {
                        error = e.what();
                    }
                    while (!token.stop_requested() && !stop.stop_requested()) {
                        {
                            std::scoped_lock lock(mutex, host.mutex);
                            if (token.stop_requested() || stop.stop_requested()) {
                                break;
                            }
                            if (revision != host.plusRevision || host.requestedPlus != nextConfig.plus) {
                                break;
                            }
                            if (!host.pause && !suspended) {
                                if (error.empty()) {
                                    std::swap(session.value, nextSession.value);
                                    result = 3;
                                } else {
                                    result = 4;
                                }
                                break;
                            }
                        }
                        waitProducer();
                    }
                    // 旧 Session 注销共享纹理后才通知主线程，避免新输入复制撞上注销。
                    chihayaCudaDestroy(nextSession.value);
                    nextSession.value = nullptr;
                    {
                        std::lock_guard lock(mutex);
                        switchError = error;
                        switchState = result;
                    }
                    continue;
                }
                int index = -1;
                {
                    std::lock_guard lock(mutex);
                    for (int i = 0; i < 2; ++i) {
                        if (banks[i].state != 1) {
                            continue;
                        }
                        if (index < 0) {
                            index = i;
                        } else if (banks[i].sequence < banks[index].sequence) {
                            index = i;
                        }
                    }
                    if (index >= 0) {
                        banks[index].state = 2;
                    }
                }
                if (index < 0) {
                    waitProducer();
                    continue;
                }
                if (token.stop_requested() || stop.stop_requested()) {
                    return;
                }
                auto &bank = banks[index];
                std::string error;
                bank.begin = milliseconds();
                if (firstWork) {
                    runtimeStage(diagnosticConfig, "producer.first_process.begin");
                }
                if (!chihayaCudaProcess(session.value, bank.inputs, bank.outputs, count, bank.sequence,
                    !bank.pair, {}, error, !bank.pair)) {
                    throw std::runtime_error("Chihaya pipeline CUDA " + error);
                }
                bank.ready = milliseconds();
                if (firstWork) {
                    runtimeStage(diagnosticConfig, "producer.first_process.end");
                    firstWork = false;
                }
                auto dispatch = Json::parse(chihayaCudaDispatch(session.value));
                {
                    std::lock_guard lock(mutex);
                    bank.dispatch = std::move(dispatch);
                    bank.state = 3;
                }
            }
        } catch (...) {
            runtimeStage(diagnosticConfig, "producer.exception");
            std::lock_guard lock(mutex);
            failure = std::current_exception();
        }
        runtimeStage(diagnosticConfig, "producer.body_exit");
    });
    // 映射光标是独立窗口，不能跟随整组 CUDA 推理的完成频率更新。
    RtPointerWorker clip(stop, host, hwnd, output, c, overlay, q.width * q.scale, q.height * q.scale);
    runtimeStage(c, "pipeline.pointer_started");
    auto timer = frameTimer();
    bool have = false, paused = false, captureStarted = false, switching = false;
    bool firstPresented = false;
    bool firstReceive = true, firstReceived = false;
    ChihayaCudaConfig requestedConfig;
    uint64_t requestedRevision = 0, appliedRevision = 0;
    uint64_t epoch = 0, sequence = 0;
    int active = -1, slot = 0, frames = 0, generated = 0, skipped = 0, expired = 0;
    double lastPts = 0, resumeAfter = 0, anchorPts = 0, anchorDue = 0;
    double started = milliseconds();
    double firstSubmit = 0, firstReturn = 0;
    double firstPrepare = 0, prepareEnter = 0, prepareReady = 0;
    int preparedBank = -1, preparedSlot = -1;
    std::deque<double> intervals;
    ChihayaPresentTimes times;
    RtDeliveryStats delivery;
    Json slots = Json::array();
    Json firstGroup;
    std::deque<Json> groupHistory;
    RECT client{};
    GetClientRect(hwnd, &client);
    auto retire = [&](int index) {
        ctx->End(banks[index].retired.get());
        ctx->Flush();
        std::lock_guard lock(mutex);
        banks[index].state = 5;
    };
    auto drain = [&] {
        renderer.finish();
        ctx->Flush();
        double until = milliseconds() + 5000;
        for (auto &bank : banks) {
            if (bank.state != 5) {
                continue;
            }
            auto result = ctx->GetData(bank.retired.get(), nullptr, 0, 0);
            while (result == S_FALSE) {
                check(d->GetDeviceRemovedReason());
                if (milliseconds() >= until) {
                    throw std::runtime_error("Chihaya pipeline GPU retirement timeout");
                }
                Sleep(2);
                result = ctx->GetData(bank.retired.get(), nullptr, 0, 0);
            }
            check(result);
        }
    };
    try {
        while (!stop.stop_requested() && alive(hwnd, pid) && !surface->closed) {
            bool canCapture = false;
            {
                std::lock_guard lock(mutex);
                if (failure) {
                    std::rethrow_exception(failure);
                }
                canCapture = initialized;
                for (auto &bank : banks) {
                    if (bank.state == 3 && bank.epoch != epoch) {
                        bank.state = 0;
                    }
                    if (bank.state == 5) {
                        auto result = ctx->GetData(bank.retired.get(), nullptr, 0,
                            D3D11_ASYNC_GETDATA_DONOTFLUSH);
                        check(result);
                        if (result == S_OK) {
                            bank.state = 0;
                        }
                    }
                }
            }
            bool switchFinished = false;
            {
                std::scoped_lock lock(mutex, host.mutex);
                if (switchState >= 3) {
                    if (switchState == 3) {
                        q = switchConfig;
                        c.plusOptimizations = q.plus;
                        appliedRevision = switchRevision;
                        host.switchError.clear();
                    } else if (switchState == 4 && switchRevision == host.plusRevision) {
                        host.requestedPlus = c.plusOptimizations;
                        host.switchError = switchError;
                    }
                    switchState = 0;
                    switching = false;
                    captureStarted = false;
                    switchFinished = true;
                }
            }
            if (switchFinished) {
                std::string state = "resuming";
                if (host.pause) {
                    state = "paused";
                }
                publish(host, {{"state", state}, {"chihaya_pipeline", true}, {"frames", frames},
                    {"requested_chihaya_pipeline", c.rtPipelineRequested},
                    {"pipeline_automatic_selection", c.rtPipelineRequested == -1},
                    {"plus_optimizations", c.plusOptimizations}, {"pipeline_switch_revision", appliedRevision},
                    {"pipeline_convolution", q.convolution}});
            }
            if (!canCapture) {
                waitMs(timer.get(), 2);
                continue;
            }
            if (!captureStarted) {
                runtimeStage(c, "pipeline.capture_drain.begin");
                if (cap.pending) {
                    cap.pending.Close();
                    cap.pending = nullptr;
                }
                if (cap.pool) {
                    while (auto stale = cap.pool.TryGetNextFrame()) {
                        stale.Close();
                    }
                }
                // 初始化前积压的帧不进入首个 bank，避免把建 Session 的时间变成排队延迟。
                resumeAfter = milliseconds();
                captureStarted = true;
                runtimeStage(c, "pipeline.capture_drain.end");
            }
            bool inactive = host.pause || IsIconic(hwnd) || ((c.full || c.dxgi) && GetForegroundWindow() != hwnd);
            {
                std::lock_guard lock(mutex);
                suspended = inactive;
            }
            if (inactive) {
                if (!paused) {
                    ++epoch;
                    if (active >= 0) {
                        retire(active);
                        active = -1;
                    }
                    preparedBank = preparedSlot = -1;
                    firstGroup = nullptr;
                    groupHistory.clear();
                    {
                        std::lock_guard lock(mutex);
                        for (auto &bank : banks) {
                            if (bank.state == 1 || bank.state == 3) {
                                bank.state = 0;
                            }
                        }
                    }
                    have = false;
                    anchorPts = anchorDue = 0;
                    intervals.clear();
                    cadence.reset();
                    times = {};
                    delivery = {};
                    surface->visible = false;
                    clip.restore();
                    publish(host, {{"state", "paused"}, {"chihaya_pipeline", true}, {"frames", frames},
                        {"requested_chihaya_pipeline", c.rtPipelineRequested},
                        {"pipeline_automatic_selection", c.rtPipelineRequested == -1},
                        {"plus_optimizations", c.plusOptimizations}});
                    paused = true;
                }
                if (cap.pending) {
                    cap.pending.Close();
                    cap.pending = nullptr;
                }
                if (cap.pool) {
                    while (auto stale = cap.pool.TryGetNextFrame()) {
                        stale.Close();
                    }
                }
                waitMs(timer.get(), 2);
                continue;
            }
            if (paused) {
                paused = false;
                resumeAfter = milliseconds();
                notifyProducer();
            }
            RECT current{};
            GetClientRect(hwnd, &current);
            if (!EqualRect(&client, &current) || MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != monitor) {
                throw std::runtime_error("engine.resize");
            }
            if (!switching && active < 0 && host.requestedPlus != c.plusOptimizations) {
                requestedConfig = q;
                {
                    std::lock_guard lock(host.mutex);
                    requestedConfig.plus = host.requestedPlus.load();
                    requestedRevision = host.plusRevision;
                }
                requestedConfig.convolution = rtSelectedConvolution(requestedConfig, c.rtConvolution);
                try {
                    if (requestedConfig.plus != c.plusOptimizations) {
                        rtRequirePipelineSwitch(requestedConfig);
                        switching = true;
                    }
                } catch (const std::exception &e) {
                    std::lock_guard lock(host.mutex);
                    if (requestedRevision == host.plusRevision) {
                        host.requestedPlus = c.plusOptimizations;
                        host.switchError = e.what();
                    }
                }
                if (switching) {
                    ++epoch;
                    if (active >= 0) {
                        retire(active);
                        active = -1;
                    }
                    preparedBank = preparedSlot = -1;
                    firstGroup = nullptr;
                    groupHistory.clear();
                    have = false;
                    anchorPts = anchorDue = 0;
                    intervals.clear();
                    cadence.reset();
                    times = {};
                    delivery = {};
                    captureStarted = false;
                }
            }
            if (switching) {
                bool queued = false;
                {
                    std::lock_guard lock(mutex);
                    bool idle = true;
                    for (auto &bank : banks) {
                        if (bank.state == 1 || bank.state == 3) {
                            bank.state = 0;
                        }
                        if (bank.state != 0) {
                            idle = false;
                        }
                    }
                    if (idle && switchState == 0) {
                        switchConfig = requestedConfig;
                        switchRevision = requestedRevision;
                        switchError.clear();
                        switchState = 1;
                        queued = true;
                    }
                }
                if (queued) {
                    notifyProducer();
                }
                // 先停入队并等输出查询退役，候选创建及旧 Session 销毁都只在生产者。
                waitMs(timer.get(), 2);
                continue;
            }
            if (active < 0) {
                std::lock_guard lock(mutex);
                for (int i = 0; i < 2; ++i) {
                    if (banks[i].state != 3) {
                        continue;
                    }
                    if (active < 0) {
                        active = i;
                    } else if (banks[i].sequence < banks[active].sequence) {
                        active = i;
                    }
                }
                if (active >= 0) {
                    auto &bank = banks[active];
                    bank.state = 4;
                    if (cadenceMode == 1 && count == 4) {
                        bank.due += cadence.alignFour(bank.pair, bank.floorDue, bank.period,
                            bank.ready, milliseconds());
                    }
                    slot = 0;
                    if (!bank.pair) {
                        slot = count - 1;
                    }
                    slots = Json::array();
                    firstSubmit = firstReturn = 0;
                    firstPrepare = 0;
                    preparedBank = preparedSlot = -1;
                }
            }
            if (active >= 0) {
                auto &bank = banks[active];
                double step = bank.period / count;
                double minimumStep = step * .5;
                double anchorDue = bank.due + slot * step;
                double due = anchorDue;
                double now = milliseconds();
                if (!bank.pair) {
                    due = bank.ready;
                }
                double earliest = due;
                if (times.last > 0) {
                    earliest = std::max(earliest, times.last + minimumStep);
                }
                const char *skipReason = nullptr;
                if (bank.pair && slot < count - 1 && now >= due + step) {
                    skipReason = "pipeline_late_full_slot";
                } else if (bank.pair && slot < count - 1 && earliest >= due + step) {
                    skipReason = "pipeline_cadence_conflict";
                }
                // 相位保留绝对锚点，半槽底线限制追赶时的返回连发。
                if (skipReason) {
                    slots.push_back({{"event", "skip"}, {"slot", slot}, {"phase", (slot + 1.) / count},
                        {"reason", skipReason}, {"target_submit_due_qpc_ms", due},
                        {"anchor_due_qpc_ms", anchorDue}, {"guard_submit_due_qpc_ms", earliest},
                        {"guard_delay_ms", earliest - due}, {"phase_deadline_qpc_ms", due + step},
                        {"minimum_return_step_ms", minimumStep}, {"source_step_ms", step},
                        {"qpc_ms", now}});
                    if (preparedBank == active && preparedSlot == slot) {
                        slots.back()["render_prepare_enter_qpc_ms"] = prepareEnter;
                        slots.back()["render_prepare_ready_qpc_ms"] = prepareReady;
                    }
                    // 准备后的槽仍归 active bank，整组退役查询完成前不能复用其纹理。
                    preparedBank = preparedSlot = -1;
                    ++expired;
                    ++slot;
                    continue;
                }
                if (preparedBank != active || preparedSlot != slot) {
                    if (host.pause || stop.stop_requested()) {
                        continue;
                    }
                    prepareEnter = milliseconds();
                    preparedBank = active;
                    preparedSlot = slot;
                    renderer.input(bank.output[slot].texture.get());
                    renderer.output(false, overlay, hwnd, host.hide);
                    prepareReady = milliseconds();
                    if (firstPrepare == 0) {
                        firstPrepare = prepareEnter;
                    }
                    continue;
                }
                if (now >= earliest && !host.pause && !stop.stop_requested()) {
                    double enter = milliseconds();
                    UINT flags = 0;
                    if (desc.Flags) {
                        flags = DXGI_PRESENT_ALLOW_TEARING;
                    }
                    double presentEnter = milliseconds();
                    if (!firstPresented) {
                        runtimeStage(c, "pipeline.first_present.begin");
                    }
                    check(chain->Present(UINT(!c.nosync && !c.vrr), flags), "engine.surface");
                    double returned = milliseconds();
                    if (firstSubmit == 0) {
                        firstSubmit = presentEnter;
                        firstReturn = returned;
                    }
                    if (!firstPresented) {
                        runtimeStage(c, "pipeline.first_present.end");
                        firstPresented = true;
                    }
                    Json event{{"event", "present"}, {"slot", slot}, {"phase", (slot + 1.) / count},
                        {"target_submit_due_qpc_ms", due}, {"submit_enter_qpc_ms", enter},
                        {"anchor_due_qpc_ms", anchorDue}, {"guard_submit_due_qpc_ms", earliest},
                        {"guard_delay_ms", earliest - due}, {"minimum_return_step_ms", minimumStep},
                        {"source_step_ms", step},
                        {"guard_late_submit_ms", enter - earliest},
                        {"render_prepare_enter_qpc_ms", prepareEnter},
                        {"render_prepare_ready_qpc_ms", prepareReady},
                        {"present_submit_qpc_ms", presentEnter},
                        {"present_enter_qpc_ms", presentEnter}, {"present_return_qpc_ms", returned},
                        {"late_submit_ms", enter - due}, {"previous_return_gap_ms", nullptr}};
                    if (times.last > 0) {
                        event["previous_return_gap_ms"] = returned - times.last;
                    }
                    times.record(returned, step);
                    slots.push_back(std::move(event));
                    preparedBank = preparedSlot = -1;
                    if (slot < count - 1) {
                        ++generated;
                    }
                    ++slot;
                    surface->visible = true;
                    if (slot == count) {
                        ++frames;
                        auto report = chihayaRunningState(c, q.width, q.height, bounds.right, bounds.bottom,
                            frames, generated, returned - started, bank.ready - bank.begin, bank.dispatch);
                        report["chihaya_pipeline"] = true;
                        report["pipeline_banks"] = 2;
                        report["pipeline_policy_mode"] = policyMode;
                        report["pipeline_receive_floor_periods"] = receiveFloorPeriods;
                        report["pipeline_policy_extra_floor_ms"] = 0.;
                        if (policyMode == 2) {
                            report["pipeline_policy_extra_floor_ms"] = bank.period * .25;
                        }
                        if (cadenceMode == 1) {
                            report["pipeline_source_cadence"] = bank.cadence;
                        }
                        report["pipeline_producer_wake_mode"] = producerWaitMode;
                        report["pipeline_factor"] = count;
                        report["pipeline_initialized"] = true;
                        report["pipeline_initialization_ms"] = initializedAt - initializationBegin;
                        report["pipeline_capture_epoch_start_qpc_ms"] = resumeAfter;
                        report["pipeline_epoch"] = epoch;
                        report["pipeline_sequence"] = bank.sequence;
                        report["pipeline_switch_revision"] = appliedRevision;
                        report["pipeline_original_anchor_due_qpc_ms"] = bank.originalDue;
                        report["pipeline_receive_floor_due_qpc_ms"] = bank.received + bank.period * receiveFloorPeriods;
                        report["pipeline_receive_floor_offset_ms"] = bank.floorDue - bank.originalDue;
                        if (cadenceMode == 1 && count == 4) {
                            report["pipeline_adjacent_offset_ms"] = bank.due - bank.floorDue;
                        }
                        report["pipeline_H_target_ms"] = bank.due - bank.received;
                        report["pipeline_H_original_target_ms"] = bank.originalDue - bank.received;
                        report["pipeline_first_render_prepare_qpc_ms"] = firstPrepare;
                        report["pipeline_H_actual_submit_ms"] = firstSubmit - bank.received;
                        report["pipeline_H_actual_return_ms"] = firstReturn - bank.received;
                        report["pipeline_capture_to_first_return_ms"] = firstReturn - bank.pts;
                        report["pipeline_H_scope"] = "capture dequeue to first Present submit/return; render preparation is separate; endpoint target is H+(factor-1)*step";
                        report["raw_pts_ms"] = bank.pts;
                        report["capture_dequeue_qpc_ms"] = bank.received;
                        report["capture_timestamp_valid"] = bank.pts <= bank.received;
                        report["processing_start_qpc_ms"] = bank.begin;
                        report["pipeline_ready_qpc_ms"] = bank.ready;
                        report["receive_to_present_ms"] = returned - bank.received;
                        report["capture_to_present_ms"] = returned - bank.pts;
                        report["pipeline_queue_ms"] = bank.begin - bank.received;
                        report["pipeline_receive_to_copy_ms"] = bank.copyBegin - bank.received;
                        report["pipeline_input_copy_issue_ms"] = bank.copied - bank.copyBegin;
                        report["pipeline_input_flush_ms"] = bank.flushed - bank.copied;
                        report["pipeline_enqueue_prepare_ms"] = bank.enqueued - bank.flushed;
                        report["pipeline_producer_pickup_ms"] = bank.begin - bank.enqueued;
                        report["pipeline_receive_to_enqueue_ms"] = bank.enqueued - bank.received;
                        report["pipeline_queue_scope"] = "capture dequeue to producer process call; copy issue, flush, enqueue and pickup are separate";
                        report["pipeline_ready_margin_ms"] = bank.due - bank.ready;
                        report["pipeline_endpoint_anchor_delay_ms"] = returned - (bank.due + (count - 1) * step);
                        report["pipeline_endpoint_original_anchor_delay_ms"] = returned - (bank.originalDue + (count - 1) * step);
                        report["capture_skipped"] = skipped;
                        report["pair_valid"] = bank.pair;
                        report["present_intervals"] = times.stats();
                        report["present_step_ms"] = step;
                        report["expired_phases"] = expired;
                        Json expectedPhases = Json::array();
                        Json selectedPhases = Json::array();
                        if (bank.pair) {
                            for (int i = 0; i < count; ++i) {
                                expectedPhases.push_back((i + 1.) / count);
                            }
                        } else {
                            expectedPhases.push_back(1.);
                        }
                        for (const auto &event : slots) {
                            if (event.at("event") == "present") {
                                selectedPhases.push_back(event.at("phase"));
                            }
                        }
                        delivery.record(report, count, bank.pair, slots,
                            "pipeline_phase_deadline_or_cadence_conflict");
                        groupHistory.push_back({{"epoch", bank.epoch}, {"sequence", bank.sequence},
                            {"plus_optimizations", bank.dispatch.value("plus", false)},
                            {"source_qpc_ms", bank.pts}, {"received_qpc_ms", bank.received},
                            {"period_ms", bank.period}, {"original_due_qpc_ms", bank.originalDue},
                            {"effective_due_qpc_ms", bank.due}, {"ready_qpc_ms", bank.ready},
                            {"first_submit_qpc_ms", firstSubmit}, {"first_return_qpc_ms", firstReturn},
                            {"endpoint_return_qpc_ms", returned}, {"selected_phases", selectedPhases}});
                        if (cadenceMode == 1 && count == 4) {
                            groupHistory.back()["adjacent_offset_ms"] = bank.due - bank.floorDue;
                        }
                        if (groupHistory.size() > 16) {
                            groupHistory.pop_front();
                        }
                        report["pipeline_group_history"] = Json::array();
                        for (const auto &group : groupHistory) {
                            report["pipeline_group_history"].push_back(group);
                        }
                        report["presentation_schedule"] = {{"slots", slots}, {"policy", "pipeline_source_anchor_receive_floor"},
                            {"cadence_guard", "absolute_phase_due_with_half_source_step_return_guard"},
                            {"expected_phases", expectedPhases}, {"selected_phases", selectedPhases},
                            {"deadline_qpc_ms", bank.due + (count - 1) * step}, {"ready_qpc_ms", bank.ready}};
                        if (firstGroup.is_null()) {
                            firstGroup = {{"epoch", epoch}, {"sequence", bank.sequence}, {"pair_valid", bank.pair},
                                {"source_qpc_ms", bank.pts}, {"received_qpc_ms", bank.received},
                                {"begin_qpc_ms", bank.begin}, {"ready_qpc_ms", bank.ready},
                                {"render_prepare_qpc_ms", firstPrepare}, {"present_submit_qpc_ms", firstSubmit},
                                {"first_return_qpc_ms", firstReturn}, {"endpoint_return_qpc_ms", returned},
                                {"initialization_begin_qpc_ms", initializationBegin}, {"initialized_qpc_ms", initializedAt},
                                {"receive_after_initialized_ms", bank.received - initializedAt},
                                {"begin_after_initialized_ms", bank.begin - initializedAt},
                                {"ready_after_initialized_ms", bank.ready - initializedAt},
                                {"submit_after_initialized_ms", firstSubmit - initializedAt},
                                {"return_after_initialized_ms", firstReturn - initializedAt},
                                {"endpoint_return_after_initialized_ms", returned - initializedAt},
                                {"epoch_capture_start_qpc_ms", resumeAfter}, {"period_ms", bank.period},
                                {"original_anchor_due_qpc_ms", bank.originalDue}, {"effective_due_qpc_ms", bank.due},
                                {"receive_floor_offset_ms", bank.floorDue - bank.originalDue}, {"slots", slots}};
                        }
                        report["pipeline_first_group"] = firstGroup;
                        report["pointer_worker"] = clip.stats();
                        int rendererId = 2;
                        if (q.renderer == "dx12") {
                            rendererId = 3;
                        }
                        chihayaStats(d, overlay, c, rendererId, report, intervals);
                        publish(host, std::move(report));
                        clip.update();
                        retire(active);
                        active = -1;
                    }
                }
            }
            if (active >= 0) {
                auto &bank = banks[active];
                double step = bank.period / count;
                double minimumStep = step * .5;
                double due = bank.due + slot * step;
                if (!bank.pair) {
                    due = bank.ready;
                }
                if (times.last > 0) {
                    due = std::max(due, times.last + minimumStep);
                }
                double remaining = due - milliseconds();
                if (remaining <= 2) {
                    waitMs(timer.get(), std::min(2., remaining));
                    continue;
                }
            }
            if (host.requestedPlus != c.plusOptimizations) {
                waitMs(timer.get(), 2);
                continue;
            }
            int free = -1;
            {
                std::lock_guard lock(mutex);
                for (int i = 0; i < 2; ++i) {
                    if (banks[i].state == 0) {
                        free = i;
                        break;
                    }
                }
            }
            if (free >= 0 && firstReceive) {
                runtimeStage(c, "pipeline.first_receive.begin");
                firstReceive = false;
            }
            if (free >= 0 && next(cap, hwnd, ctx, skipped, timer.get(), nullptr, true) && cap.pts >= resumeAfter) {
                if (!firstReceived) {
                    runtimeStage(c, "pipeline.first_receive.end", {{"pts_ms", cap.pts}, {"epoch", epoch}});
                    firstReceived = true;
                }
                double received = milliseconds();
                double dt = cap.pts - lastPts;
                if (have && dt < 1) {
                    continue;
                }
                bool pair = have && dt <= 150;
                if (pair) {
                    intervals.push_back(dt);
                    if (intervals.size() > 240) {
                        intervals.pop_front();
                    }
                }
                double period = chihayaPeriod(intervals);
                if (cadenceMode == 1) {
                    if (pair) {
                        period = cadence.observe(dt, count);
                    } else {
                        cadence.reset();
                        period = 0;
                    }
                }
                if (period <= 0) {
                    period = 1000. / 30;
                }
                auto &bank = banks[free];
                bank.copyBegin = milliseconds();
                ctx->CopyResource(bank.input[1].texture.get(), cap.src.texture.get());
                if (pair) {
                    ctx->CopyResource(bank.input[0].texture.get(), previous.texture.get());
                } else {
                    ctx->CopyResource(bank.input[0].texture.get(), cap.src.texture.get());
                    anchorPts = anchorDue = 0;
                }
                ctx->CopyResource(previous.texture.get(), cap.src.texture.get());
                bank.copied = milliseconds();
                // 在 CUDA map 前提交输入副本；map/unmap 与 stream sync 完成该 bank 的跨 API 交接。
                ctx->Flush();
                bank.flushed = milliseconds();
                if (pair && anchorPts == 0) {
                    anchorPts = cap.pts;
                    anchorDue = received + period * receiveFloorPeriods;
                }
                bank.pair = pair;
                bank.pts = cap.pts;
                bank.received = received;
                bank.period = period;
                if (cadenceMode == 1) {
                    bank.cadence = cadence.stats();
                }
                bank.due = received;
                if (pair) {
                    bank.due = anchorDue + cap.pts - anchorPts;
                }
                bank.originalDue = bank.due;
                if (pair) {
                    bank.due = std::max(bank.originalDue, received + period * receiveFloorPeriods);
                }
                bank.floorDue = bank.due;
                bank.sequence = sequence++;
                bank.epoch = epoch;
                lastPts = cap.pts;
                have = true;
                {
                    std::lock_guard lock(mutex);
                    bank.enqueued = milliseconds();
                    bank.state = 1;
                }
                notifyProducer();
            } else {
                waitMs(timer.get(), 1);
            }
        }
    } catch (...) {
        runtimeStage(c, "pipeline.exception.join.begin");
        producer.request_stop();
        notifyProducer();
        producer.join();
        runtimeStage(c, "pipeline.exception.join.end");
        clip.restore();
        if (active >= 0) {
            retire(active);
        }
        drain();
        throw;
    }
    runtimeStage(c, "pipeline.stop.join.begin");
    producer.request_stop();
    notifyProducer();
    producer.join();
    runtimeStage(c, "pipeline.stop.join.end");
    clip.restore();
    if (active >= 0) {
        retire(active);
    }
    drain();
    ctx->ClearState();
    ctx->Flush();
    runtimeStage(c, "pipeline.body_exit");
}

// 新模型独享捕获、输出槽、CUDA 上下文和调度，不进入已锁定模型的计算与调优。
static void renderChihaya(std::stop_token stop, Host &host, HWND hwnd, DWORD pid, Config &c) {
    runtimeStage(c, "render.enter", {{"source_hwnd", uintptr_t(hwnd)}, {"source_pid", pid}});
    if (c.implementationStandard != 2147483647 || c.hdr || !c.fg || c.captureOnly || c.fsr3() || c.frayxel) {
        throw std::runtime_error("engine.rtPending");
    }
    if (!chihayaCudaAvailable(c.model)) {
        throw std::runtime_error("engine.rtResources");
    }
    com_ptr<IDXGIFactory2> factory;
    runtimeStage(c, "render.factory.begin");
    check(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())));
    runtimeStage(c, "render.factory.end");
    auto monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    com_ptr<IDXGIAdapter1> adapter;
    com_ptr<IDXGIOutput1> desktop;
    for (UINT i = 0;; ++i) {
        com_ptr<IDXGIAdapter1> candidate;
        if (factory->EnumAdapters1(i, candidate.put()) == DXGI_ERROR_NOT_FOUND) {
            break;
        }
        for (UINT j = 0;; ++j) {
            com_ptr<IDXGIOutput> output;
            if (candidate->EnumOutputs(j, output.put()) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            DXGI_OUTPUT_DESC desc{};
            check(output->GetDesc(&desc));
            if (desc.Monitor == monitor) {
                adapter = candidate;
                desktop = output.as<IDXGIOutput1>();
                break;
            }
        }
        if (adapter) {
            break;
        }
    }
    if (!adapter) {
        throw std::runtime_error("engine.adapter");
    }
    // 显式显卡请求必须匹配捕获设备，当前独立路径不经 CPU 或异卡隐式中转。
    DXGI_ADAPTER_DESC1 gpu{};
    check(adapter->GetDesc1(&gpu));
    if (!c.gpu.empty()) {
        auto selector = c.gpu;
        if (selector == "high-performance" || selector == "low-power") {
            auto preference = DXGI_GPU_PREFERENCE_MINIMUM_POWER;
            if (selector == "high-performance") {
                preference = DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE;
            }
            auto f = factory.try_as<IDXGIFactory6>();
            if (!f) {
                throw std::runtime_error("engine.adapter");
            }
            com_ptr<IDXGIAdapter1> selected;
            check(f->EnumAdapterByGpuPreference(0, preference, IID_PPV_ARGS(selected.put())));
            DXGI_ADAPTER_DESC1 desc{};
            check(selected->GetDesc1(&desc));
            uint64_t selectedLuid{};
            std::memcpy(&selectedLuid, &desc.AdapterLuid, sizeof selectedLuid);
            selector = std::format("luid:{:016x}", selectedLuid);
        }
        for (const auto &item : adapters()) {
            if (item.at("id") == selector || item.at("pci") == selector) {
                selector = "luid:" + item.at("luid").get<std::string>();
                break;
            }
        }
        uint64_t luid{};
        std::memcpy(&luid, &gpu.AdapterLuid, sizeof luid);
        if (selector != std::format("luid:{:016x}", luid)) {
            throw std::runtime_error("Chihaya capture/CUDA adapter selection mismatch");
        }
    }
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    runtimeStage(c, "render.device.begin");
    check(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
        nullptr, 0, D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
    runtimeStage(c, "render.device.end");
    Capture cap;
    runtimeStage(c, "render.capture_open.begin");
    if (c.dxgi) {
        openDesktop(cap, hwnd, d.get(), desktop.get(), c);
    } else {
        openWgc(cap, hwnd, d.get(), c);
    }
    runtimeStage(c, "render.capture_open.end", {{"width", cap.src.w}, {"height", cap.src.h}});
    auto w = cap.src.w, h = cap.src.h;
    auto q = rtConfig(c, w, h, gpu.AdapterLuid);
    c.rtPipeline = rtSelectedPipeline(q, c.rtPipelineRequested);
    if (c.rtPipeline) {
        rtRequirePipelineActive(q);
    }
    auto surface = std::make_shared<Surface>();
    MONITORINFO mi{};
    mi.cbSize = sizeof mi;
    // 捕获适配器仍取源窗口；只把用户选择的显示器用于输出边界。
    auto outputMonitor = chihayaOutputMonitor(monitor, c.screen);
    check(HRESULT_FROM_WIN32(!GetMonitorInfoW(outputMonitor, &mi)));
    surface->bounds = mi.rcMonitor;
    surface->source = hwnd;
    surface->full = c.full;
    surface->dxgi = c.dxgi;
    surface->windowFrame = !c.dxgi;
    surface->crop = cap.crop;
    surface->ratio = c.ratio;
    surface->presentationStandard = c.implementationStandard;
    surface->presentationScale = q.scale;
    {
        std::lock_guard lock(host.mutex);
        host.surface = surface;
    }
    runtimeStage(c, "render.surface.published");
    HWND output{};
    runtimeStage(c, "render.surface_hwnd.wait");
    while (!(output = surface->hwnd.load())) {
        if (stop.stop_requested() || surface->closed) {
            return;
        }
        if (surface->failed) {
            throw std::runtime_error("engine.surface");
        }
        Sleep(1);
    }
    runtimeStage(c, "render.surface_hwnd.ready", {{"hwnd", uintptr_t(output)},
        {"thread", GetWindowThreadProcessId(output, nullptr)}});
    RECT bounds{};
    GetClientRect(output, &bounds);
    int ow = w * q.scale, oh = h * q.scale;
    auto presentation = c;
    presentation.fg = false;
    presentation.autotune = false;
    if (q.scale == 2) {
        // 神经超分已完成，呈现只按窗口尺寸线性采样，避免再执行第二套超分滤镜。
        presentation.filter = 1;
        presentation.sharp = false;
    }
    Image outputs[4];
    std::array<ChihayaCudaImage, 4> images{};
    com_ptr<IDXGISwapChain1> chain;
    Image screen{bounds.right, bounds.bottom};
    std::unique_ptr<Render12> dx12;
#ifdef CHI_VULKAN
    std::unique_ptr<ChihayaVulkan> vk;
#endif
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = bounds.right;
    desc.Height = bounds.bottom;
    desc.Format = bgra;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    BOOL tearing = FALSE;
    if (auto f = factory.try_as<IDXGIFactory5>()) {
        f->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing);
    }
    if (c.vrr && !tearing) {
        throw std::runtime_error("engine.noTearing");
    }
    if ((c.vrr || c.nosync) && tearing) {
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    }
    int renderer = 0;
    runtimeStage(c, "render.renderer.begin");
    if (c.renderer == "dx11") {
        renderer = 1;
        check(factory->CreateSwapChainForHwnd(d.get(), output, &desc, nullptr, nullptr, chain.put()));
        check(chain->GetBuffer(0, IID_PPV_ARGS(screen.texture.put())));
        check(d->CreateRenderTargetView(screen.texture.get(), nullptr, screen.target.put()));
    } else if (c.renderer == "dx11-enhanced") {
        renderer = 2;
        dx12 = std::make_unique<Render12>(factory.get(), adapter.get(), d.get(), output, desc, ow, oh, presentation);
        chain = dx12->chain;
    } else if (c.renderer == "dx12") {
        renderer = 3;
        dx12 = std::make_unique<Render12>(factory.get(), adapter.get(), d.get(), output, desc, ow, oh, presentation);
        chain = dx12->chain;
    } else if (c.renderer == "vulkan") {
        renderer = 4;
#ifdef CHI_VULKAN
        if (presentation.filter != 1 && presentation.filter != 2) {
            throw std::runtime_error("Chihaya Vulkan currently requires linear or nearest presentation filter");
        }
        vk = std::make_unique<ChihayaVulkan>(output, q.adapterLuid, ow, oh, !c.nosync && !c.vrr, c.ratio,
            presentation.filter == 2);
        images = vk->outputs();
#else
        throw std::runtime_error("Chihaya Vulkan unavailable at build time");
#endif
    }
    if (!renderer) {
        throw std::runtime_error("engine.rtPending");
    }
    runtimeStage(c, "render.renderer.end");
    if (renderer != 4 && !c.rtPipeline) {
        for (int i = 0; i < 4; ++i) {
            outputs[i] = image(d.get(), ow, oh, true);
            images[i].texture = outputs[i].texture.get();
            images[i].width = ow;
            images[i].height = oh;
        }
    }
    Image previous;
    if (!c.rtPipeline) {
        previous = image(d.get(), w, h);
    }
    // cap.src 与 previous 都是会话持有的持久纹理，不注册每次 WGC 提供的临时对象。
    RtSession session;
    int count = c.factor;
    if (!c.rtPipeline) {
        runtimeStage(c, "render.session.begin");
        session.create(q);
        runtimeStage(c, "render.session.end");
        count = chihayaCudaOutputCount(session.value);
    }
    if (count != c.factor || count < 2 || count > 4) {
        throw std::runtime_error("Chihaya output slot ABI mismatch");
    }
    auto scaling = pipeline(d.get(), presentation, ow, oh, bounds.right, bounds.bottom);
    Overlay overlay;
    overlay.crop = cap.crop;
    overlay.rawW = cap.rawW;
    overlay.rawH = cap.rawH;
    if (renderer == 1 && (c.osd || c.independent)) {
        overlay.shader = makePass(d.get(), "overlay", screen.w, screen.h, 0).ps;
        D3D11_BLEND_DESC blend{};
        auto &rt = blend.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        check(d->CreateBlendState(&blend, overlay.alpha.put()));
    }
    if (c.rtPipeline) {
        return renderChihayaPipeline(stop, host, hwnd, pid, c, q, d.get(), ctx.get(), cap,
            *dx12, chain.get(), desc, overlay, surface, output, monitor, bounds);
    }
    RtPointerWorker clip(stop, host, hwnd, output, c, overlay, ow, oh);
    runtimeStage(c, "render.pointer_started");
    auto timer = frameTimer();
    bool have = false, paused = false;
    bool firstReceive = true, firstReceived = false, firstPresented = false;
    int frames = 0, generated = 0, skipped = 0;
    uint64_t sequence = 0;
    double last = 0, resumeAfter = 0, started = milliseconds();
    double statsAt = started - 250;
    std::deque<double> intervals;
    ChihayaPresentTimes presentTimes;
    RtDeliveryStats delivery;
    int expired = 0;
    RECT client{};
    GetClientRect(hwnd, &client);
    while (!stop.stop_requested() && alive(hwnd, pid) && !surface->closed) {
        if (host.requestedPlus != c.plusOptimizations) {
            uint64_t revision{};
            {
                std::lock_guard lock(host.mutex);
                revision = host.plusRevision;
            }
            auto nextConfig = q;
            nextConfig.plus = host.requestedPlus.load();
            nextConfig.convolution = rtSelectedConvolution(nextConfig, c.rtConvolution);
            RtSession nextSession;
            try {
                nextSession.create(nextConfig);
                std::lock_guard lock(host.mutex);
                if (revision == host.plusRevision && !stop.stop_requested()) {
                    std::swap(session.value, nextSession.value);
                    q = nextConfig;
                    c.plusOptimizations = q.plus;
                    host.switchError.clear();
                    have = false;
                    intervals.clear();
                    presentTimes = {};
                    delivery = {};
                }
            } catch (const std::exception &e) {
                std::lock_guard lock(host.mutex);
                if (revision == host.plusRevision) {
                    host.requestedPlus = c.plusOptimizations;
                    host.switchError = e.what();
                }
            }
        }
        bool inactive = host.pause || IsIconic(hwnd) || ((c.full || c.dxgi) && GetForegroundWindow() != hwnd);
        if (inactive) {
            if (!paused) {
                surface->visible = false;
                clip.restore();
                have = false;
                chihayaCudaReset(session.value);
                intervals.clear();
                presentTimes = {};
                delivery = {};
                publish(host, {{"state", "paused"}, {"frames", frames}, {"plus_optimizations", c.plusOptimizations},
                    {"requested_chihaya_pipeline", c.rtPipelineRequested}, {"chihaya_pipeline", c.rtPipeline},
                    {"pipeline_automatic_selection", c.rtPipelineRequested == -1}});
                paused = true;
            }
            if (cap.pending) {
                cap.pending.Close();
                cap.pending = nullptr;
            }
            if (cap.pool) {
                while (auto stale = cap.pool.TryGetNextFrame()) {
                    stale.Close();
                }
            }
            Sleep(20);
            continue;
        }
        if (paused) {
            paused = false;
            resumeAfter = milliseconds();
            publish(host, {{"state", "resuming"}, {"requested_chihaya_pipeline", c.rtPipelineRequested},
                {"chihaya_pipeline", c.rtPipeline}, {"pipeline_automatic_selection", c.rtPipelineRequested == -1}});
        }
        RECT current{};
        GetClientRect(hwnd, &current);
        if (MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST) != monitor) {
            // 显示适配器改变时交回 worker 重建，不能继续复用原 CUDA 设备和外部句柄。
            throw std::runtime_error("engine.resize");
        }
        if (!EqualRect(&client, &current)) {
            throw std::runtime_error("engine.resize");
        }
        if (firstReceive) {
            runtimeStage(c, "render.first_receive.begin");
            firstReceive = false;
        }
        if (!next(cap, hwnd, ctx.get(), skipped, timer.get()) || cap.pts < resumeAfter) {
            continue;
        }
        if (!firstReceived) {
            runtimeStage(c, "render.first_receive.end", {{"pts_ms", cap.pts}});
            firstReceived = true;
        }
        double received = milliseconds();
        double dt = 0;
        if (have) {
            dt = cap.pts - last;
            if (dt < 1) {
                continue;
            }
        }
        last = cap.pts;
        bool pair = have && dt <= 150;
        if (pair) {
            intervals.push_back(dt);
            if (intervals.size() > 240) {
                intervals.pop_front();
            }
        }
        std::array<ChihayaCudaImage, 2> input{};
        input[0].texture = cap.src.texture.get();
        if (pair) {
            input[0].texture = previous.texture.get();
        }
        input[1].texture = cap.src.texture.get();
        for (auto &i : input) {
            i.width = w;
            i.height = h;
        }
        ChihayaCudaSync sync;
#ifdef CHI_VULKAN
        if (vk) {
            sync = vk->beginGroup();
        }
#endif
        std::string error;
        double begin = milliseconds();
        // 连续组的左端就是上一组的右端。断流后只消费末槽，避免无效插帧再次拖过配对时限。
        if (sequence == 0) {
            runtimeStage(c, "render.first_process.begin");
        }
        if (!chihayaCudaProcess(session.value, input, images, count, sequence, !pair, sync, error, !pair)) {
            throw std::runtime_error("Chihaya CUDA " + error);
        }
        if (sequence == 0) {
            runtimeStage(c, "render.first_process.end");
        }
        double ready = milliseconds();
        double cudaWall = ready - begin;
        double pacing = 0;
        double presentEnter = 0, presentReturn = 0;
        auto submitPresent = [&](int slot) {
            if (!firstPresented) {
                runtimeStage(c, "render.first_present.begin");
            }
#ifdef CHI_VULKAN
            if (vk) {
                presentEnter = milliseconds();
                vk->present(slot);
                presentReturn = milliseconds();
                if (!firstPresented) {
                    runtimeStage(c, "render.first_present.end");
                    firstPresented = true;
                }
                return;
            }
#endif
            if (dx12) {
                dx12->input(outputs[slot].texture.get());
                dx12->output(false, overlay, hwnd, host.hide);
            } else {
                draw(ctx.get(), scaling, outputs[slot], screen);
                drawOverlay(d.get(), ctx.get(), overlay, c, hwnd, screen.target.get(), screen.w, screen.h,
                    ow, oh, host.hide);
            }
            UINT flags = 0;
            if (desc.Flags) {
                flags = DXGI_PRESENT_ALLOW_TEARING;
            }
            presentEnter = milliseconds();
            check(chain->Present(UINT(!c.nosync && !c.vrr), flags), "engine.surface");
            presentReturn = milliseconds();
            if (!firstPresented) {
                runtimeStage(c, "render.first_present.end");
                firstPresented = true;
            }
        };
        double period = chihayaPeriod(intervals);
        double step = period / count;
        double deadline = begin + period;
        Json phaseDiagnostics = Json::array();
        Json expectedPhases = Json::array();
        Json selectedPhases = Json::array();
        for (int i = 0; i < count; ++i) {
            expectedPhases.push_back((i + 1.) / count);
        }
        auto skipPhase = [&](int slot, const char *reason) {
            phaseDiagnostics.push_back({{"slot", slot}, {"phase", (slot + 1.) / count},
                {"event", "skip"}, {"reason", reason}, {"qpc_ms", milliseconds()},
                {"deadline_qpc_ms", deadline}});
        };
        auto present = [&](int slot, double due, double waited) {
            double submitEnter = milliseconds();
            submitPresent(slot);
            Json event{{"slot", slot}, {"phase", (slot + 1.) / count}, {"event", "present"},
                {"target_submit_due_qpc_ms", due}, {"wait_before_submit_ms", waited},
                {"submit_enter_qpc_ms", submitEnter}, {"present_enter_qpc_ms", presentEnter},
                {"present_return_qpc_ms", presentReturn}, {"present_call_ms", presentReturn - presentEnter},
                {"deadline_qpc_ms", deadline}, {"past_deadline", presentReturn > deadline}};
            event["previous_return_gap_ms"] = nullptr;
            if (presentTimes.last > 0) {
                event["previous_return_gap_ms"] = presentReturn - presentTimes.last;
            }
            phaseDiagnostics.push_back(std::move(event));
            selectedPhases.push_back((slot + 1.) / count);
        };
        // 快推理遇到短捕获间隔时，新组不能紧跟上一组端点返回。
        double groupDue = std::min(presentTimes.last + step, deadline);
        double beforeGroupWait = milliseconds();
        double slotWait = 0;
        double slotDue = std::max(groupDue, ready);
        if (presentTimes.last > 0 && beforeGroupWait < groupDue) {
            double now = beforeGroupWait;
            while (now < groupDue && !stop.stop_requested() && !host.pause) {
                waitMs(timer.get(), std::min(2., groupDue - now));
                now = milliseconds();
            }
            slotWait = now - beforeGroupWait;
            pacing += slotWait;
        }
        auto waitForSlot = [&](double due) {
            slotDue = due;
            double waitBegin = milliseconds();
            double now = waitBegin;
            while (now < due && !stop.stop_requested() && !host.pause) {
                waitMs(timer.get(), std::min(2., due - now));
                now = milliseconds();
            }
            double waited = now - waitBegin;
            slotWait += waited;
            pacing += waited;
        };
        double selectionBudget = deadline - milliseconds();
        int budgetMode = 0;
        bool endpointBudgetConflict = false;
        const char *selectionReason = "original_phase_schedule";
        if (!pair) {
            selectionReason = "initial_or_discontinuous_endpoint";
        } else if (deadline - ready < (count - 1) * step) {
            budgetMode = 2;
            selectionReason = "ready_budget_endpoint_only";
            if (count == 4) {
                if (selectionBudget >= step) {
                    budgetMode = 1;
                    selectionReason = "ready_budget_midpoint_and_endpoint";
                }
            }
        }
        if (pair && budgetMode == 1) {
            // 欠预算时保留等分中点，不把三个相位压缩到剩余时间内。
            skipPhase(0, "ready_budget_select_midpoint");
            skipPhase(2, "ready_budget_select_midpoint");
            expired += 2;
            waitForSlot(std::max(begin + period * .5, slotDue));
            if (!stop.stop_requested() && !host.pause) {
                if (deadline - milliseconds() >= step) {
                    present(1, slotDue, slotWait);
                    ++generated;
                    presentTimes.record(presentReturn, step);
                    if (deadline - presentReturn < step) {
                        endpointBudgetConflict = true;
                    }
                    slotWait = 0;
                    waitForSlot(deadline);
                } else {
                    skipPhase(1, "midpoint_wait_exhausted_endpoint_reserve");
                    ++expired;
                    budgetMode = 2;
                    selectionReason = "midpoint_wait_endpoint_only";
                }
            }
        } else if (pair && budgetMode == 2) {
            for (int i = 0; i < count - 1; ++i) {
                skipPhase(i, "ready_budget_endpoint_only");
                ++expired;
            }
        } else if (pair) {
            // 推理结束后才有可显示的帧。留不足半槽时跳过过期相位，等待不跨入下一源帧周期。
            int first = 0;
            while (first < count - 1 && deadline - ready < (count - 1 - first) * step * .5) {
                skipPhase(first, "insufficient_half_step_capacity");
                ++first;
                ++expired;
            }
            for (int i = first; i < count - 1; ++i) {
                if (stop.stop_requested() || host.pause) {
                    break;
                }
                double before = milliseconds();
                if (deadline - before < step * .5) {
                    for (int j = i; j < count - 1; ++j) {
                        skipPhase(j, "deadline_less_than_half_step");
                    }
                    expired += count - 1 - i;
                    break;
                }
                double spacing = std::min(step, (deadline - before) / (count - 1 - i));
                present(i, slotDue, slotWait);
                ++generated;
                double beforeWait = milliseconds();
                presentTimes.record(presentReturn, step);
                double due = before + spacing;
                slotDue = due;
                slotWait = 0;
                if (due > beforeWait) {
                    waitForSlot(due);
                }
                phaseDiagnostics.back()["next_submit_due_qpc_ms"] = due;
                phaseDiagnostics.back()["next_spacing_ms"] = spacing;
                phaseDiagnostics.back()["wait_after_submit_ms"] = slotWait;
            }
        }
        const char *endpointPolicy = "original_phase_schedule";
        if (pair && budgetMode == 1) {
            endpointPolicy = "deadline_after_midpoint";
        } else if (pair && budgetMode == 2) {
            endpointPolicy = "immediate_endpoint";
            slotDue = milliseconds();
        }
        double presented = 0;
        if (!stop.stop_requested() && !host.pause) {
            present(count - 1, slotDue, slotWait);
            presented = presentReturn;
            presentTimes.record(presented, step);
        }
#ifdef CHI_VULKAN
        if (vk) {
            vk->finishGroup();
        }
#endif
        if (!presented) {
            have = false;
            continue;
        }
        surface->visible = true;
        clip.update();
        std::swap(previous, cap.src);
        have = true;
        ++sequence;
        ++frames;
        auto dispatch = Json::parse(chihayaCudaDispatch(session.value));
        double now = milliseconds();
        auto report = chihayaRunningState(c, w, h, bounds.right, bounds.bottom,
            frames, generated, now - started, cudaWall, std::move(dispatch));
        report["pointer_worker"] = clip.stats();
        // WGC 的合成时间可能领先取帧时的 QPC，保留有符号差值以便区分两种口径。
        report["capture_age_ms"] = begin - cap.pts;
        report["raw_pts_ms"] = cap.pts;
        report["capture_dequeue_qpc_ms"] = received;
        report["processing_start_qpc_ms"] = begin;
        report["present_return_qpc_ms"] = presented;
        report["capture_timestamp_valid"] = cap.pts <= received;
        report["receive_to_present_ms"] = presented - received;
        report["latency_scope"] = "next() return to final Present return, QPC";
        report["capture_interval_ms"] = dt;
        report["capture_skipped"] = skipped;
        report["pair_valid"] = pair;
        report["pacing_ms"] = pacing;
        report["present_ms"] = presented - ready - pacing;
        report["capture_to_present_ms"] = presented - cap.pts;
        report["present_intervals"] = presentTimes.stats();
        report["present_step_ms"] = step;
        report["expired_phases"] = expired;
        delivery.record(report, count, pair, phaseDiagnostics, selectionReason);
        report["presentation_schedule"] = {{"ready_qpc_ms", ready}, {"deadline_qpc_ms", deadline},
            {"ready_budget_ms", deadline - ready}, {"step_ms", step},
            {"post_group_wait_budget_ms", selectionBudget},
            {"full_phase_budget_ms", (count - 1) * step}, {"budget_mode", budgetMode},
            {"selection_reason", selectionReason}, {"endpoint_budget_conflict", endpointBudgetConflict},
            {"endpoint_policy", endpointPolicy},
            {"expected_phases", std::move(expectedPhases)}, {"selected_phases", std::move(selectedPhases)},
            {"call_scope", "DXGI Present, or complete Vulkan present path"},
            {"slots", std::move(phaseDiagnostics)}};
        if (now - statsAt >= 250) {
            chihayaStats(d.get(), overlay, c, renderer, report, intervals);
            statsAt = now;
        }
        publish(host, std::move(report));
    }
    clip.restore();
    if (dx12) {
        dx12->finish();
    }
    ctx->ClearState();
    ctx->Flush();
}
// 仅诊断输出读回到 CPU。实际游戏和探针的呈现始终读取 GPU 槽位。
static Json rtReadback(ID3D11Device *d, ID3D11DeviceContext *ctx, ID3D11Texture2D *source,
    const fs::path &path, const std::vector<unsigned char> *expected = nullptr, unsigned pitch = 0) {
    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    desc.BindFlags = desc.MiscFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc, nullptr, staging.put()));
    ctx->CopyResource(staging.get(), source);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
    std::vector<unsigned char> rgba(size_t(desc.Width) * desc.Height * 4);
    size_t mismatch = 0, alpha = 0;
    std::ofstream file;
    if (!path.empty()) {
        file.open(path, std::ios::binary);
        if (!file) {
            ctx->Unmap(staging.get(), 0);
            throw std::runtime_error("Chihaya probe image output unavailable");
        }
        file << "P6\n" << desc.Width << ' ' << desc.Height << "\n255\n";
    }
    for (UINT y = 0; y < desc.Height; ++y) {
        auto row = static_cast<const unsigned char *>(mapped.pData) + size_t(y) * mapped.RowPitch;
        for (UINT x = 0; x < desc.Width; ++x) {
            auto p = row + size_t(x) * 4;
            auto index = (size_t(y) * desc.Width + x) * 4;
            rgba[index] = p[2];
            rgba[index + 1] = p[1];
            rgba[index + 2] = p[0];
            rgba[index + 3] = p[3];
            if (file) {
                file.write(reinterpret_cast<const char *>(rgba.data() + index), 3);
            }
            if (p[3] != 255) {
                ++alpha;
            }
            if (expected) {
                for (int ci = 0; ci < 4; ++ci) {
                    if (p[ci] != (*expected)[size_t(y) * pitch + size_t(x) * 4 + ci]) {
                        ++mismatch;
                    }
                }
            }
        }
    }
    ctx->Unmap(staging.get(), 0);
    Json report{{"rgba_sha256", sha256(std::string_view(reinterpret_cast<const char *>(rgba.data()), rgba.size()))},
        {"alpha_not_255", alpha}, {"diagnostic_readback", true}, {"row_pitch", mapped.RowPitch}};
    report["source_mismatch_bytes"] = nullptr;
    if (expected) {
        report["source_mismatch_bytes"] = mismatch;
    }
    if (!path.empty()) {
        report["image"] = utf8(path.wstring());
    }
    return report;
}
int chihayaInteropProbe(const Json &request) {
    try {
        auto model = request.at("model").get<std::string>();
        int w = request.value("width", 352), h = request.value("height", 224);
        int iterations = request.value("iterations", 2);
        if (w < 32 || h < 32 || w > 2560 || h > 1440 || iterations < 1 || iterations > 64) {
            throw std::runtime_error("Chihaya probe dimensions or iteration count");
        }
        Config c(Json{{"fg", false}, {"filter", 1}});
        c.implementationStandard = executionImplementationStandard(request.value("standard", 2147483647));
        c.model = model;
        c.factor = request.value("factor", 2);
        c.rtUpscale = request.value("scale", 1);
        c.rtConvolution = request.value("convolution", 0);
        c.rtGraph = request.value("graph", "");
        c.rtSrWeights = request.value("sr_weights", "base");
        c.renderer = request.value("renderer", "dx11");
        c.plusOptimizations = request.value("plus", false);
        c.nosync = true;
        c.vrr = false;
        c.osd = 0;
        c.independent = false;
        c.ratio = 0;
        com_ptr<IDXGIFactory2> factory;
        check(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())));
        com_ptr<IDXGIAdapter1> adapter;
        DXGI_ADAPTER_DESC1 gpu{};
        for (UINT i = 0;; ++i) {
            com_ptr<IDXGIAdapter1> candidate;
            if (factory->EnumAdapters1(i, candidate.put()) == DXGI_ERROR_NOT_FOUND) {
                break;
            }
            DXGI_ADAPTER_DESC1 desc{};
            check(candidate->GetDesc1(&desc));
            if (desc.VendorId == 0x10de && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
                adapter = candidate;
                gpu = desc;
                break;
            }
        }
        if (!adapter) {
            throw std::runtime_error("Chihaya probe NVIDIA adapter unavailable");
        }
        auto q = rtConfig(c, w, h, gpu.AdapterLuid);
        if (q.scale != 1 && q.scale != 2) {
            throw std::runtime_error("Chihaya probe scale");
        }
        int ow = w * q.scale, oh = h * q.scale;
        com_ptr<ID3D11Device> d;
        com_ptr<ID3D11DeviceContext> ctx;
        check(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT,
            nullptr, 0, D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
        struct Window {
            HWND hwnd{};
            ~Window() {
                if (hwnd) {
                    DestroyWindow(hwnd);
                }
            }
        } window;
        window.hwnd = CreateWindowExW(0, L"STATIC", L"Chihaya GPU interop probe", WS_OVERLAPPEDWINDOW,
            0, 0, 400, 300, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (!window.hwnd) {
            throw std::runtime_error("Chihaya probe window unavailable");
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = 384;
        desc.Height = 256;
        desc.Format = bgra;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        com_ptr<IDXGISwapChain1> chain;
        Image screen{384, 256};
        std::unique_ptr<Render12> dx12;
#ifdef CHI_VULKAN
        std::unique_ptr<ChihayaVulkan> vk;
#endif
        if (c.renderer == "dx11") {
            check(factory->CreateSwapChainForHwnd(d.get(), window.hwnd, &desc, nullptr, nullptr, chain.put()));
            check(chain->GetBuffer(0, IID_PPV_ARGS(screen.texture.put())));
            check(d->CreateRenderTargetView(screen.texture.get(), nullptr, screen.target.put()));
        } else if (c.renderer == "dx11-enhanced") {
            dx12 = std::make_unique<Render12>(factory.get(), adapter.get(), d.get(), window.hwnd, desc, ow, oh, c);
            chain = dx12->chain;
        } else if (c.renderer == "dx12") {
            dx12 = std::make_unique<Render12>(factory.get(), adapter.get(), d.get(), window.hwnd, desc, ow, oh, c);
            chain = dx12->chain;
        } else if (c.renderer == "vulkan") {
#ifdef CHI_VULKAN
            vk = std::make_unique<ChihayaVulkan>(window.hwnd, q.adapterLuid, ow, oh, false, 0.f);
#else
            throw std::runtime_error("Chihaya Vulkan unavailable at build time");
#endif
        } else {
            throw std::runtime_error("Chihaya probe renderer");
        }
        Image inputTextures[] = {image(d.get(), w, h), image(d.get(), w, h)};
        Image outputTextures[4];
        std::array<ChihayaCudaImage, 2> input{};
        std::array<ChihayaCudaImage, 4> output{};
        for (int i = 0; i < 2; ++i) {
            input[i].texture = inputTextures[i].texture.get();
            input[i].width = w;
            input[i].height = h;
        }
#ifdef CHI_VULKAN
        if (vk) {
            output = vk->outputs();
        } else {
#endif
            for (int i = 0; i < 4; ++i) {
                outputTextures[i] = image(d.get(), ow, oh, true);
                output[i].texture = outputTextures[i].texture.get();
                output[i].width = ow;
                output[i].height = oh;
            }
#ifdef CHI_VULKAN
        }
#endif
        RtSession session;
        session.create(q);
        int count = chihayaCudaOutputCount(session.value);
        auto scaling = pipeline(d.get(), c, ow, oh, screen.w, screen.h);
        Overlay overlay;
        overlay.rawW = w;
        overlay.rawH = h;
        overlay.crop = {0, 0, w, h};
        unsigned pitch = unsigned(w) * 4 + 32;
        std::vector<unsigned char> pixels(size_t(pitch) * h);
        Json samples = Json::array();
        fs::path imageDir = wide(request.value("image_dir", ""));
        if (!imageDir.empty()) {
            fs::create_directories(imageDir);
        }
        for (int n = 0; n < iterations; ++n) {
            for (int i = 0; i < 2; ++i) {
                for (int y = 0; y < h; ++y) {
                    for (int x = 0; x < w; ++x) {
                        auto p = pixels.data() + size_t(y) * pitch + size_t(x) * 4;
                        p[0] = static_cast<unsigned char>((x * 7 + y + n * 11 + i * 9) & 255);
                        p[1] = static_cast<unsigned char>((x + y * 3 + n * 5 + i * 13) & 255);
                        p[2] = static_cast<unsigned char>((x * 2 + y * 5 + n * 7 + i * 17) & 255);
                        p[3] = 255;
                    }
                }
                ctx->UpdateSubresource(inputTextures[i].texture.get(), 0, nullptr, pixels.data(), pitch, 0);
            }
            auto actual = input;
            if (n == 0) {
                actual[0] = actual[1];
            }
            ChihayaCudaSync sync;
#ifdef CHI_VULKAN
            if (vk) {
                sync = vk->beginGroup();
            }
#endif
            std::string error;
            double begin = milliseconds();
            if (!chihayaCudaProcess(session.value, actual, output, count, n, true, sync, error)) {
                throw std::runtime_error("Chihaya CUDA " + error);
            }
            double wall = milliseconds() - begin;
            int first = 0;
            if (n == 0) {
                first = count - 1;
            }
            for (int i = first; i < count; ++i) {
#ifdef CHI_VULKAN
                if (vk) {
                    vk->present(i);
                    continue;
                }
#endif
                if (dx12) {
                    dx12->input(outputTextures[i].texture.get());
                    dx12->output(false, overlay, window.hwnd, true);
                } else {
                    draw(ctx.get(), scaling, outputTextures[i], screen);
                }
                check(chain->Present(0, 0));
            }
#ifdef CHI_VULKAN
            if (vk) {
                vk->finishGroup();
            }
#endif
            auto sample = Json::parse(chihayaCudaDispatch(session.value));
            sample["wall_ms"] = wall;
            sample["presented_slots"] = count - first;
            sample["first_frame_endpoint_only"] = n == 0;
            sample["reset"] = true;
            sample["output_checks"] = Json::array();
            if (c.renderer != "vulkan") {
                for (int i = 0; i < count; ++i) {
                    fs::path path;
                    if (!imageDir.empty()) {
                        path = imageDir / ("pair-" + std::to_string(n) + "-slot-" + std::to_string(i) + ".ppm");
                    }
                    const std::vector<unsigned char> *expected = nullptr;
                    if (q.scale == 1 && i == count - 1) {
                        expected = &pixels;
                    }
                    auto check = rtReadback(d.get(), ctx.get(), outputTextures[i].texture.get(), path, expected, pitch);
                    sample["output_checks"].push_back(check);
                    if (check.at("alpha_not_255") != 0 || (expected && check.at("source_mismatch_bytes") != 0)) {
                        throw std::runtime_error("Chihaya probe output alpha/BGRA/row pitch mismatch");
                    }
                }
            } else {
                sample["diagnostic_readback"] = "Vulkan image export unavailable";
            }
            samples.push_back(std::move(sample));
            chihayaCudaReset(session.value);
        }
        if (dx12) {
            dx12->finish();
        }
        std::cout << Json{{"ok", true}, {"scope", "new synthetic GPU texture interoperability"},
            {"renderer", c.renderer}, {"model", model}, {"width", w}, {"height", h},
            {"scale", q.scale}, {"factor", q.factor}, {"queue", 1}, {"compute_api", "CUDA"},
            {"cpu_pixel_transfer_in_render_path", false}, {"player_experience_verified", false},
            {"samples", samples}}.dump() << std::endl;
        return 0;
    } catch (const std::exception &e) {
        std::cout << Json{{"ok", false}, {"error", e.what()}}.dump() << std::endl;
        return 1;
    }
}
#endif
void render(std::stop_token stop, Host &host, HWND hwnd, DWORD pid, Config &c) {
#if defined(CHI_PREVIEW_BUILD)
    if (useChihayaRenderer(c)) {
        return renderChihaya(stop, host, hwnd, pid, c);
    }
#endif
    // 会话配置归 worker 独占。重建时沿用最近成功提交的算法，按新尺寸和设备重新查调优结果。
    c.tunedUnit = false;
#ifdef CHI_VULKAN
    if (c.renderer == "vulkan") {
        return renderVulkan(stop, host, hwnd, pid, c);
    }
#endif
    auto monitor = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    com_ptr<IDXGIFactory2> factory;
    check(CreateDXGIFactory1(__uuidof(IDXGIFactory2), factory.put_void()));
    com_ptr<IDXGIAdapter1> adapter;
    com_ptr<IDXGIOutput1> output;
    for (UINT i = 0; !output; ++i) {
        adapter = nullptr;
        check(factory->EnumAdapters1(i, adapter.put()), "engine.adapter");
        for (UINT j = 0;; ++j) {
            com_ptr<IDXGIOutput> o;
            if (FAILED(adapter->EnumOutputs(j, o.put()))) {
                break;
            }
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(o->GetDesc(&desc)) && desc.Monitor == monitor) {
                output = o.as<IDXGIOutput1>();
                break;
            }
        }
    }
    auto displayAdapter = adapter;
    DXGI_ADAPTER_DESC1 displayGpu{};
    check(displayAdapter->GetDesc1(&displayGpu));
    if (!c.gpu.empty()) {
        if (c.gpu == "high-performance" || c.gpu == "low-power") {
            auto choice = DXGI_GPU_PREFERENCE_MINIMUM_POWER;
            if (c.gpu == "high-performance") {
                choice = DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE;
            }
            auto f = factory.try_as<IDXGIFactory6>();
            if (!f) {
                throw std::runtime_error("engine.adapter");
            }
            adapter = nullptr;
            check(f->EnumAdapterByGpuPreference(0, choice, IID_PPV_ARGS(adapter.put())), "engine.adapter");
        } else {
            auto selector = c.gpu;
            // PCI 与 PCI#编号沿用旧配置；先解析成 LUID，避免同型号设备选错。
            for (const auto &item : adapters()) {
                if (item.at("id") == selector || item.at("pci") == selector) {
                    if (item.at("luid") != "0000000000000000") {
                        selector = "luid:" + item.at("luid").get<std::string>();
                    }
                    break;
                }
            }
            for (UINT i = 0;; ++i) {
                adapter = nullptr;
                check(factory->EnumAdapters1(i, adapter.put()), "engine.adapter");
                DXGI_ADAPTER_DESC1 info{};
                check(adapter->GetDesc1(&info));
                uint64_t luid = (uint64_t(uint32_t(info.AdapterLuid.HighPart)) << 32) | info.AdapterLuid.LowPart;
                if (!(info.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                    (selector == std::format("{:04x}:{:04x}", info.VendorId, info.DeviceId) ||
                     selector == std::format("luid:{:016x}", luid))) {
                    break;
                }
            }
        }
    }
    DXGI_ADAPTER_DESC1 gpu{};
    check(adapter->GetDesc1(&gpu));
    const uint64_t gpuLuid = (uint64_t(uint32_t(gpu.AdapterLuid.HighPart)) << 32) | gpu.AdapterLuid.LowPart;
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr,
                            0, D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()),
          "engine.gpuInit");
    check(d.as<IDXGIDevice1>()->SetMaximumFrameLatency(c.latency));
    bool fromDisplay = c.dxgi || c.captureGpu == 1 || (c.captureGpu == 0 && (c.transfer == 2 || c.limit));
    bool cross = fromDisplay && (gpu.AdapterLuid.LowPart != displayGpu.AdapterLuid.LowPart ||
                                 gpu.AdapterLuid.HighPart != displayGpu.AdapterLuid.HighPart);
    com_ptr<ID3D11Device> source;
    com_ptr<ID3D11DeviceContext> captureCtx;
    if (cross) {
        check(D3D11CreateDevice(displayAdapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr,
                                D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, source.put(), nullptr,
                                captureCtx.put()),
              "engine.transfer");
    } else {
        source = d;
        captureCtx = ctx;
    }
    Capture cap;
    // WGC and the swap chain may share the same device. Drain deferred D3D11
    // references before closing the frame pool on every exit, including resize.
    struct Unbind {
        ID3D11DeviceContext *capture, *output;
        ~Unbind() {
            output->ClearState();
            output->Flush();
            if (capture != output) {
                capture->ClearState();
                capture->Flush();
            }
        }
    } unbind{captureCtx.get(), ctx.get()};
    if (c.dxgi) {
        openDesktop(cap, hwnd, source.get(), output.get(), c);
    } else {
        openWgc(cap, hwnd, source.get(), c);
    }
    Transfer link;
    Image remote, remoteHdr, resized;
    auto *rawFrame = &cap.src;
    auto *remoteFrame = &remote;
    auto frameFormat = bgra;
    if (c.hdr) {
        rawFrame = &cap.hdr;
        remoteFrame = &remoteHdr;
        frameFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
    }
    auto &raw = *rawFrame;
    auto *transferSource = rawFrame;
    Scaling resize{};
    if (cross) {
        int w = raw.w, h = raw.h;
        if (c.limit && h > c.limit) {
            w = std::max(2, (w * c.limit / h) & ~1);
            h = c.limit;
            resized = image(source.get(), w, h, true, frameFormat);
            transferSource = &resized;
            resize = pipeline(source.get(), Config(Json::object()), raw.w, raw.h, w, h);
        }
        remote = image(d.get(), w, h, c.hdr);
        if (c.hdr) {
            remoteHdr = image(d.get(), w, h, false, DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        int transferImplementation = 0;
        if (c.implementationStandard == 103) {
            transferImplementation = 1;
        } else if (c.implementationStandard == 2147483647) {
            transferImplementation = 1;
        }
        prepare(link, source.get(), d.get(), transferSource->texture.get(), c.transfer == 2, transferImplementation);
    }
    POINT location{};
    if (sscanf_s(c.screen.c_str(), "%ld,%ld", &location.x, &location.y) == 2) {
        monitor = MonitorFromPoint(location, MONITOR_DEFAULTTONEAREST);
    }
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(monitor, &mi)) {
        throw std::runtime_error("engine.surface");
    }
    DEVMODEW display{};
    display.dmSize = sizeof display;
    EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &display);
    double hz = c.target, target = c.target;
    if (display.dmDisplayFrequency > 1) {
        hz = display.dmDisplayFrequency;
    }
    if (c.followRefresh) {
        target = std::max(24., hz - 3 * int(c.vrr));
    }
    auto surfaceRequest = std::make_shared<Surface>();
    surfaceRequest->bounds = mi.rcMonitor;
    surfaceRequest->full = c.full;
    surfaceRequest->dxgi = c.dxgi;
    surfaceRequest->source = hwnd;
    surfaceRequest->crop = cap.crop;
    surfaceRequest->windowFrame = !c.dxgi;
    surfaceRequest->ratio = c.ratio;
    {
        std::lock_guard lock(host.mutex);
        host.surface = surfaceRequest;
    }
    HWND outputWindow = nullptr;
    while (!(outputWindow = surfaceRequest->hwnd.load())) {
        if (stop.stop_requested() || surfaceRequest->closed) {
            return;
        }
        if (surfaceRequest->failed) {
            throw std::runtime_error("engine.surface");
        }
        Sleep(1);
    }
    RECT r{};
    GetClientRect(outputWindow, &r);
    Image dst{r.right, r.bottom};
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = dst.w;
    desc.Height = dst.h;
    desc.Format = frameFormat;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    BOOL tearing = FALSE;
    if (auto f = factory.try_as<IDXGIFactory5>()) {
        f->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof tearing);
    }
    if (c.vrr && !tearing) {
        throw std::runtime_error("engine.noTearing");
    }
    if ((c.vrr || c.nosync) && tearing) {
        desc.Flags = DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING;
    }
    com_ptr<IDXGISwapChain1> chain;
    auto *hdrFrame = &cap.hdr;
    auto *input = &cap.src;
    if (cross) {
        hdrFrame = &remoteHdr;
        input = &remote;
    }
    if (c.nativeHdr) {
        input = hdrFrame;
    }
    auto &a = *input;
    const bool packedHdr = c.hdr && !c.nativeHdr;
    bool native = c.renderer == "dx12";
    std::unique_ptr<Render12> output12;
    if (c.renderer != "dx11") {
        output12 = std::make_unique<Render12>(factory.get(), adapter.get(), d.get(), outputWindow, desc, a.w, a.h, c);
        chain = output12->chain;
    } else {
        check(factory->CreateSwapChainForHwnd(d.get(), outputWindow, &desc, nullptr, nullptr, chain.put()),
              "engine.surface");
        check(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), dst.texture.put_void()));
        check(d->CreateRenderTargetView(dst.texture.get(), nullptr, dst.target.put()));
    }
    factory->MakeWindowAssociation(outputWindow, DXGI_MWA_NO_ALT_ENTER);
    if (c.hdr) {
        check(chain.as<IDXGISwapChain3>()->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709));
    }
    Scaling scaling{};
    if (!native) {
        scaling = pipeline(d.get(), c, a.w, a.h, dst.w, dst.h);
    }
    Scaling pack{}, unpack{};
    Image encoded;
    if (packedHdr && !native) {
        pack.vs = unpack.vs = scaling.vs;
        pack.sampler = unpack.sampler = scaling.sampler;
        pack.scale = makePass(d.get(), "packHDR", a.w, a.h, 0);
        unpack.scale = makePass(d.get(), "unpackHDR", dst.w, dst.h, 0);
        encoded = image(d.get(), dst.w, dst.h, true);
    }
    ClipGuard clip;
    Overlay overlay;
    overlay.crop = cap.crop;
    overlay.rawW = cap.rawW;
    overlay.rawH = cap.rawH;
    if (!output12 && (c.osd || c.independent)) {
        overlay.shader = makePass(d.get(), "overlay", dst.w, dst.h, 0).ps;
        D3D11_BLEND_DESC blend{};
        auto &rt = blend.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        check(d->CreateBlendState(&blend, overlay.alpha.put()));
    }
    Meter meter;
    Governor gov;
    gov.lowRes = isFsfg(c.model);
    PassThrough recovery;
    const bool staged = gov.lowRes && c.responsive && !c.pacer && !c.hdr && !c.cursorWarp;
    unsigned pairSamples = 0;
    Config motion = c;
    if (motion.smart) {
        motion.internal = 360;
        if (gov.lowRes && c.fast) {
            motion.internal = 240;
        } else if (a.h >= 480) {
            motion.internal = 480;
        }
    }
    int adjustments = 0, prevGenerated = 0, prevFrames = 0, prevDropped = 0;
    bool late = false;
    Network net;
    Image previous, middle;
    auto loadGraph = [&] {
        auto *graphDevice = d.get();
        if (native) {
            graphDevice = nullptr;
        }
        auto next = loadNetwork(graphDevice, a.w, a.h, motion, &gpu);
        if (native) {
            output12->model(next);
        }
        net = std::move(next);
    };
    auto resetHistory = [&] {
        if (native) {
            output12->reset();
        }
        resetHud(ctx.get(), net);
    };
    double warmupMs = 0;
    bool cacheHit = false;
    fs::path tuneFile;
    if (c.autotune && c.fg && !c.plusOptimizations) {
        fs::path root;
        if (c.tuneCache.empty()) {
            root = profilesDir().parent_path() / "TuneCache";
        } else {
            root = wide(c.tuneCache);
        }
        // 缓存按驱动和工作负载隔离。协议里的任意模型名不得参与文件路径拼接。
        const char *model = "1";
        if (c.model == "flyhighfg2s") {
            model = "2s";
        } else if (c.model == "flyhighfg2") {
            model = "2";
        } else if (c.model == "fsfg-base") {
            model = "fsfg-r3";
        } else if (c.model == "fsfg-lite" || c.model == "fsfg-pro" || isRife(c.model)) {
            model = c.model.c_str();
        }
        LARGE_INTEGER driver{};
        adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &driver);
        tuneFile =
            root / std::format("fh025-{:x}-{:x}-{:016x}-{}-{}-{}-{}x{}-{}-{}-{}.yml", gpu.VendorId, gpu.DeviceId,
                               gpuLuid, driver.QuadPart, c.renderer, model, a.w, a.h, motion.internal, c.fast, c.nativeHdr);
    }
    if (c.fg && !c.frayxel && !c.fsrGenerate) {
        loadGraph();
        if (!tuneFile.empty()) {
            if (net.draftFsfg) {
                tuneFile.replace_extension("fsfg-best.yml");
            }
            try {
                auto saved = readDocument(tuneFile, 4096);
                if (saved.contains("unit") && saved["unit"].is_boolean() &&
                    saved.value("weight_hash", "") == net.weightHash &&
                    saved.contains("gpu_ms") && saved["gpu_ms"].is_number() &&
                    std::isfinite(saved["gpu_ms"].get<double>()) && saved["gpu_ms"].get<double>() > 0) {
                    motion.tunedUnit = saved["unit"];
                    cacheHit = true;
                    if (motion.tunedUnit) {
                        loadGraph();
                    }
                }
            } catch (const std::exception &) {
            }
        }
        auto format = bgra;
        if (c.nativeHdr) {
            format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }
        if (!native) {
            previous = image(d.get(), a.w, a.h, packedHdr, format);
            middle = image(d.get(), a.w, a.h, true, format);
        }
        if (c.warmup || (!tuneFile.empty() && !cacheHit)) {
            // 预热使用私有纹理，避免捕获池回收首帧或把预热画面送到屏幕。
            auto sample = image(d.get(), a.w, a.h, true, format);
            float black[4]{0, 0, 0, 1};
            ctx->ClearRenderTargetView(sample.target.get(), black);
            if (native) {
                output12->input(sample.texture.get());
                output12->input(sample.texture.get());
            }
            com_ptr<ID3D11Query> event;
            if (!native) {
                D3D11_QUERY_DESC desc{D3D11_QUERY_EVENT, 0};
                check(d->CreateQuery(&desc, event.put()));
            }
            bool measuredGpu = false;
            auto measure = [&] {
                measuredGpu = false;
                Meter probe;
                FsfgTiming *timing = nullptr;
                if (net.draftFsfg) {
                    timing = &probe.timing;
                }
                double elapsed = 0;
                for (int i = 0; i < 6 && !stop.stop_requested(); ++i) {
                    double begin = milliseconds();
                    if (native) {
                        output12->generate(net, 1, c.factor, probe.pair, probe.mid, nullptr, true, timing);
                        output12->finish();
                        if (timing) {
                            output12->readTimings(probe.pair, probe.mid, nullptr, timing);
                        }
                    } else {
                        auto q = sampleGpu(probe, d.get(), ctx.get(), timing);
                        ID3D11Query *split = nullptr;
                        if (q) {
                            split = q->split.get();
                        }
                        interpolate(ctx.get(), net, sample.view.get(), sample.view.get(), scaling.vs.get(),
                                    middle.target.get(), a.w, a.h, 1, c.factor, split);
                        if (q) {
                            ctx->End(q->end.get());
                            ctx->End(q->clock.get());
                            q->pending = true;
                        }
                        ctx->End(event.get());
                        ctx->Flush();
                        HRESULT hr;
                        while ((hr = ctx->GetData(event.get(), nullptr, 0, 0)) == S_FALSE) {
                            if (stop.stop_requested()) {
                                return 0.;
                            }
                            if (milliseconds() - begin > 5000) {
                                throw std::runtime_error("engine.timeout");
                            }
                            Sleep(1);
                        }
                        check(hr);
                        if (timing) {
                            sampleGpu(probe, d.get(), ctx.get(), timing, true);
                        }
                    }
                    if (timing && i == 1) {
                        *timing = {};
                    }
                    if (i >= 2) {
                        elapsed += milliseconds() - begin;
                    }
                }
                if (timing) {
                    measuredGpu = timing->best > 0;
                    warmupMs = timing->pair;
                    return timing->best;
                }
                if (std::isfinite(probe.pair) && std::isfinite(probe.mid) && probe.pair > 0 && probe.mid > 0) {
                    measuredGpu = true;
                    warmupMs = probe.pair;
                    return probe.pair + probe.mid;
                }
                warmupMs = elapsed / 4;
                return elapsed / 4;
            };
            double cost = measure();
            if (stop.stop_requested()) {
                return;
            }
            if (!tuneFile.empty() && !cacheHit && measuredGpu) {
                const double originalPair = warmupMs;
                motion.tunedUnit = true;
                loadGraph();
                double unitCost = measure();
                if (stop.stop_requested()) {
                    return;
                }
                if (!measuredGpu || unitCost >= cost) {
                    motion.tunedUnit = false;
                    loadGraph();
                    warmupMs = originalPair;
                } else {
                    cost = unitCost;
                }
                try {
                    if (measuredGpu) {
                        fs::create_directories(tuneFile.parent_path());
                        saveDocument(tuneFile, {{"unit", motion.tunedUnit}, {"gpu_ms", cost},
                                                {"weight_hash", net.weightHash}});
                    }
                } catch (const std::exception &) {
                }
            }
            if (c.ladder) {
                double outputRate = 60. * c.factor;
                if (c.pacer || c.adaptive) {
                    outputRate = target;
                }
                double budget = .7 * 1000 * c.factor / outputRate;
                if (cost > budget) {
                    motion.model = "flyhighfg2s";
                    motion.passes = 1;
                    loadGraph();
                    measure();
                } else if (cost * 2 < budget) {
                    motion.passes = 2;
                    loadGraph();
                    if (measure() > budget && !stop.stop_requested()) {
                        motion.passes = 1;
                        loadGraph();
                        measure();
                    }
                }
            }
            if (stop.stop_requested()) {
                return;
            }
            resetHistory();
        }
    }
    Usage usage;
    monitorGpu(usage, gpu.AdapterLuid);
    int interpolated = 0;
    Budget budget;
    Guard guard;
    int previousSkipped = 0, cuts = 0;
    double surface = 0;
    std::vector<double> captureAge, fetchTimes, presentTimes;
    int invalidAge = 0, invalidDelay = 0;
    double workMs = 0, maxWorkMs = 0, pacingMs = 0, copyMs = 0, queueMs = 0;
    double minDelta = 0;
    auto resetStats = [&] {
        captureAge.clear();
        fetchTimes.clear();
        presentTimes.clear();
        invalidAge = 0;
        invalidDelay = 0;
        workMs = maxWorkMs = pacingMs = copyMs = queueMs = 0;
        minDelta = 0;
    };
    double last = 0, delay = 0, previousSubmit = 0, resumeAfter = 0;
    std::deque<double> intervals;
    bool havePair = false;
    int generated = 0, submitted = 0;
    int frames = 0, skipped = 0, count = 0, pacedFactor = 1, pairsSliced = 0;
    double pastHalf = 0;
    auto present = [&](const Image &frame) {
        if (output12) {
            if (!native) {
                output12->input(frame.texture.get());
            }
            output12->output(native && &frame == &middle, overlay, hwnd, host.hide);
        } else {
            if (packedHdr) {
                draw(ctx.get(), scaling, frame, encoded);
                draw(ctx.get(), unpack, encoded, dst);
            } else {
                draw(ctx.get(), scaling, frame, dst);
            }
            drawOverlay(d.get(), ctx.get(), overlay, c, hwnd, dst.target.get(), dst.w, dst.h, a.w, a.h, host.hide);
        }
        double begin = milliseconds();
        UINT flags = 0;
        if (desc.Flags) {
            flags = DXGI_PRESENT_ALLOW_TEARING;
        }
        check(chain->Present(UINT(!c.nosync && !c.vrr), flags), "engine.surface");
        double current = milliseconds();
        surface = std::max(surface, current - begin);
        presentTimes.push_back(current - begin);
        if (previousSubmit && current - previousSubmit < 500) {
            if (intervals.size() == 240) {
                intervals.pop_front();
            }
            intervals.push_back(current - previousSubmit);
        }
        previousSubmit = current;
        ++submitted;
    };
    bool paused = false, visible = false, manual = false;
    auto start = Clock::now(), focus = start, observe = start, lastFrame = start;
    auto timer = frameTimer();
    Cadence cadence;
    int pacingMode = draftPacer(c, net);
    EvenPacer even;
    double displayMs = 0, lastArrival = 0, lastPointer = 0;
    DXGI_FRAME_STATISTICS previousStats{};
    const bool direct = native && c.fg && !c.frayxel && !cross && !c.dxgi && !c.hdr && !c.pacer;
    auto scaleName = [&]() -> const char * {
        if (c.fsrUpscale) {
            return "fsr3-3.1.6";
        }
        return c.scaleShader();
    };
    Render12 *captureOutput = nullptr;
    if (direct) {
        captureOutput = output12.get();
    }
    auto inactive = [&] {
        return host.pause || IsIconic(hwnd) || ((c.full || c.dxgi) && GetForegroundWindow() != hwnd);
    };
    // R3 的紧凑图会改变通道和权重，RIFE 的打包输入地址和显存大小也随模式变化。
    // 使用当前调度过的 motion.internal，避免切换时意外恢复初始分辨率。
    const bool rebuildGraph = c.fg && !c.frayxel && !c.fsrGenerate && (isFsfg(c.model) || isRife(c.model));
    int rebuildFg2 = fg2ModeRebuild(c, net);
    std::unique_ptr<Network> pendingGraph;
    Pass alternate;
    c.tunedUnit = motion.tunedUnit;
    auto prepare = [&](const Config &next) {
        if (output12) {
            output12->prepareMode(next);
        } else if ((c.filter == 3 || c.filter == 4) && !alternate.ps) {
            alternate = makePass(d.get(), next.scaleShader(), a.w, a.h, next.strength, next.nativeHdr);
        }
        if (rebuildGraph) {
            auto options = motion;
            options.plusOptimizations = next.plusOptimizations;
            auto *device = d.get();
            if (native) {
                device = nullptr;
            }
            pendingGraph = std::make_unique<Network>(loadNetwork(device, a.w, a.h, options, &gpu));
            if (native) {
                output12->prepareModel(*pendingGraph);
            }
        } else if (rebuildFg2) {
            // 份额地址与像素入口成对切换，不能只替换卷积内核。
            pendingGraph = std::make_unique<Network>(
                loadFg2ModeGraph(d.get(), a.w, a.h, motion, next.plusOptimizations, &gpu));
        } else if (!native && c.fg) {
            prepareKernel(d.get(), net, convolutionMode(next));
        }
    };
    auto commit = [&](const Config &next) {
        if (pendingGraph) {
            if (native) {
                output12->commitModel();
            }
            net = std::move(*pendingGraph);
            pacingMode = draftPacer(next, net);
            even = {};
            pendingGraph.reset();
            havePair = false;
            meter = {};
            guard = {};
            budget = {};
        }
        if (output12) {
            output12->switchMode();
        } else if (c.filter == 3 || c.filter == 4) {
            std::swap(scaling.scale, alternate);
        }
        motion.plusOptimizations = next.plusOptimizations;
    };
    while (!stop.stop_requested() && alive(hwnd, pid) && !surfaceRequest->closed) {
        bool switched = updateMode(host, stop, c, net, prepare, commit);
        if (pendingGraph) {
            // 用户再次点击、发出停止或者准备失败，当前会话仍持有完整的旧图。
            if (native) {
                output12->discardModel();
            }
            pendingGraph.reset();
        }
        if (inactive()) {
            focus = Clock::now();
            if (!paused || switched || manual != host.pause.load()) {
                surfaceRequest->visible = false;
                clip.restore();
                paused = true;
                visible = false;
                manual = host.pause.load();
                publish(host, {{"state", "paused"},
                               {"manual", manual},
                               {"frames", frames},
                               {"plus_optimizations", c.plusOptimizations},
                               {"scale_shader", scaleName()}});
            }
            // 暂停期间直接归还池里的旧帧，恢复后的第一秒不累计这段丢帧。
            if (cap.pending) {
                cap.pending.Close();
                cap.pending = nullptr;
            }
            if (cap.pool) {
                while (auto stale = cap.pool.TryGetNextFrame()) {
                    stale.Close();
                }
            }
            Sleep(20);
            continue;
        }
        if (paused) {
            if ((c.full || c.dxgi) && Clock::now() - focus < std::chrono::milliseconds(60)) {
                Sleep(5);
                continue;
            }
            paused = false;
            resumeAfter = milliseconds();
            even = {};
            resetHistory();
            havePair = false;
            previousSubmit = 0;
            intervals.clear();
            resetStats();
            delay = 0;
            interpolated = 0;
            budget = {};
            guard = {};
            last = 0;
            previousSkipped = skipped;
            submitted = 0;
            start = observe = lastFrame = Clock::now();
            prevFrames = frames;
            prevGenerated = generated;
            prevDropped = skipped;
            late = false;
            gov = {};
            gov.lowRes = isFsfg(c.model);
            recovery = {};
            meter = {};
            count = 0;
            publish(host, {{"state", "resuming"}});
        }
        // Desktop duplication can legitimately stay idle until a desktop change.
        if (!c.dxgi && Clock::now() - lastFrame >= std::chrono::seconds(10)) {
            throw std::runtime_error("engine.noFrames");
        }
        if (c.full && surfaceRequest->visible && milliseconds() - lastPointer >= 4) {
            lastPointer = milliseconds();
            clip.update(hwnd, outputWindow, c, overlay, a.w, a.h);
        }
        int beforeCapture = skipped;
        double fetchStart = milliseconds();
        if (!next(cap, hwnd, captureCtx.get(), skipped, timer.get(), captureOutput)) {
            continue;
        }
        double fetched = milliseconds();
        lastFrame = Clock::now();
        if (inactive() || stop.stop_requested()) {
            continue;
        }
        // Drop frames buffered before pause, as in FluxScale's resume_after check.
        if (resumeAfter) {
            skipped = beforeCapture;
            if (cap.pts < resumeAfter) {
                continue;
            }
            resumeAfter = 0;
        }
        if (c.adaptive && !c.frayxel && last && cap.pts < last + 950. / target) {
            ++skipped;
            ++previousSkipped; // Intentional throttling is not a capture drop.
            continue;
        }
        if (!visible) {
            start = lastFrame;
        }
        if (cross) {
            if (resized.texture) {
                draw(captureCtx.get(), resize, raw, resized);
            }
            transferFrame(link, captureCtx.get(), ctx.get(), transferSource->texture.get(), remoteFrame->texture.get());
        }
        if (native && !c.captureOnly) {
            ID3D11Texture2D *texture = nullptr;
            if (c.hdr) {
                texture = hdrFrame->texture.get();
            } else if (!direct) {
                texture = a.texture.get();
            }
            output12->input(texture);
        } else if (!native && packedHdr) {
            draw(ctx.get(), pack, *hdrFrame, a);
        }
        auto now = Clock::now();
        double dt = cap.pts - last;
        last = cap.pts;
        int dropped = skipped - previousSkipped;
        previousSkipped = skipped;
        double arrival = milliseconds();
        double age = std::max(0., arrival - cap.pts);
        bool missing = pacingMode && havePair && dropped > 0 && dt >= 1 && dt <= 150;
        if (missing) {
            // 丢弃跨缺口的图像和输出时隙，保留显示时钟及已有的延迟样本。
            resetHistory();
            havePair = false;
            guard.resetTiming();
        } else if (c.fg && (!havePair || !(dt >= 1 && dt <= 150))) {
            if (havePair) {
                resetHistory();
            }
            havePair = false;
            guard.resetTiming();
            budget.credit = 0;
            if (!even.grid) {
                cadence = {};
                displayMs = 0;
            } else {
                displayMs = even.tick;
            }
            pastHalf = 0;
            previousStats = {};
        }
        double tolerance = 1.;
        if (!c.responsive) {
            tolerance = 1.4;
        }
        double period = guard.sample(dt, dropped) * tolerance;
        double captureStep = dt;
        if (c.arrival) {
            captureStep = arrival - lastArrival;
        }
        if (missing) {
            // 漏采帧不进入下方的插帧分支，仍须按跨过的间隔数估计源帧周期。
            cadence.push(captureStep / (1. + dropped), arrival - lastArrival);
        }
        if (even.grid && !havePair) {
            even.advance(arrival, captureStep, false, 0);
        }
        double slept = 0;
        int before = generated;
        bool missedMid = false;
        bool probeMid = false;
        bool drain = staged && havePair && recovery.direct(surface, age, dt, dropped);
        surface = 0;
        // FlyHigh 有帧对时需要先判切镜，Frayxel 独立插帧时只对真实帧执行一次重建。
        if (c.fsr3() && (c.frayxel || !c.fg || !havePair)) {
            output12->temporal(dt);
        }
        bool presentReal = true;
        if (c.frayxel) {
            auto mask = output12->frayxel(cap.pts, !havePair, meter.pair, meter.mid, target);
            slept = presentFrayxel(
                c, mask, dt, arrival, age, timer.get(), generated, output12->frayxelPlan(),
                [&](int phase) {
                    output12->selectPhase(phase);
                    present(middle);
                    // WGC 的 TryGetNextFrame 会从队列取走一帧。留给下次 next，避免探测时吞帧。
                    if (c.responsive && cap.pool) {
                        cap.pending = cap.pool.TryGetNextFrame();
                    }
                    return bool(cap.pending);
                },
                [&] {
                    return inactive() || stop.stop_requested();
                });
            presentReal = !c.adaptive || output12->frayxelPlan().presentReal || generated == before;
        } else if (c.fg && havePair && !drain) {
            int factor = c.factor;
            if (staged && !c.adaptive) {
                factor = recovery.limit(factor);
            }
            if (c.pacer) {
                bool changed = cadence.push(captureStep / (1. + dropped), arrival - lastArrival);
                // Use refresh counts, since two presents may span many display ticks.
                DXGI_FRAME_STATISTICS stats{};
                HRESULT statsResult = E_FAIL;
                if (chain) {
                    statsResult = chain->GetFrameStatistics(&stats);
                }
                if (SUCCEEDED(statsResult)) {
                    auto ticks = stats.SyncQPCTime.QuadPart - previousStats.SyncQPCTime.QuadPart;
                    if (previousStats.SyncQPCTime.QuadPart && ticks > 0 &&
                        stats.SyncRefreshCount > previousStats.SyncRefreshCount) {
                        double ms = milliseconds(ticks) / (stats.SyncRefreshCount - previousStats.SyncRefreshCount);
                        if (ms > 0.9 && ms < 90) {
                            if (pacingMode) {
                                even.observeDisplay(ms);
                                even.refresh(arrival, cadence.decoded);
                                displayMs = even.tick;
                                if (even.previousTick > 0 && std::abs(even.previousTick / displayMs - 1.) > 0.1) {
                                    guard.resetTiming();
                                    pastHalf = 0;
                                }
                            } else if (displayMs) {
                                displayMs = displayMs * 0.8 + ms * 0.2;
                            } else {
                                displayMs = ms;
                            }
                        }
                    }
                    previousStats = stats;
                } else {
                    previousStats = {};
                    if (pacingMode && FAILED(statsResult)) {
                        // 不支持统计时沿用原估计，只有设备确实丢失才交回 worker 重建。
                        if (statsResult == DXGI_ERROR_DEVICE_REMOVED || statsResult == DXGI_ERROR_DEVICE_RESET ||
                            statsResult == DXGI_ERROR_DEVICE_HUNG) {
                            throw std::runtime_error("engine.lost");
                        }
                    }
                }
                factor = 1;
                if (!changed || even.grid) {
                    factor = autoFactor(cadence.budgetMs(), displayMs, std::min(hz, target), meter.pair, meter.mid);
                    if (pacingMode && even.probeDue(arrival, factor, cadence.budgetMs(), std::min(hz, target))) {
                        probeMid = true;
                        factor = 2;
                    }
                }
                if (displayMs > 0 && c.halfFast) {
                    double ticks = cadence.budgetMs() / displayMs;
                    if (ticks < 2.5) {
                        pastHalf = 0;
                    } else if (!pastHalf) {
                        pastHalf = arrival;
                    }
                    if (pacedFactor <= 1 && ticks <= 3 && (!pastHalf || arrival - pastHalf < 1000)) {
                        factor = 1;
                    }
                }
                // TODO: 当前只分两次提交。补齐上游按时隙排队的调度后，用慢卡核对每次呈现时间。
                net.pairSlices = 1;
                if (c.slicePair && net.phaseStart >= 2) {
                    double refresh = displayMs;
                    if (!(refresh > 0)) {
                        refresh = 1000. / hz;
                    }
                    if (meter.pair > refresh) {
                        net.pairSlices = 2;
                    }
                }
                if (pacingMode && c.evenSource) {
                    if (even.vote(cadence, factor, target, hz)) {
                        guard.resetTiming();
                    }
                    if (even.grid) {
                        double mid = meter.mid;
                        if (!(mid > 0)) {
                            mid = 3;
                        }
                        double work = meter.pair + mid;
                        if (!even.advance(arrival, captureStep, true, work)) {
                            factor = 1;
                        }
                    }
                }
                if (pacingMode) {
                    factor = std::max(1, factor - even.penalty - even.strainPenalty);
                }
                pacedFactor = factor;
            } else if (c.adaptive) {
                factor = fitPhases(budget.choose(dt, target), period, meter.pair, meter.mid);
            }
            if (factor > 1 && guard.skip(age)) {
                factor = 1;
                late = true;
            }
            if (gov.shed) {
                if (frames % 2) {
                    factor = std::min(factor, 2);
                } else {
                    factor = 1;
                }
            }
            double sceneBudget = std::clamp((period * 1.1 - age) * 0.15, 0., 1.5);
            bool cut = false;
            if (factor > 1 && !c.fsrGenerate) {
                if (native) {
                    cut = output12->cut(net, sceneBudget);
                } else {
                    cut = sceneCut(ctx.get(), net, previous.view.get(), a.view.get(), sceneBudget);
                }
            }
            if (cut) {
                ++cuts;
                resetHistory();
                factor = 1;
            }
            if (c.fsr3()) {
                output12->temporal(dt);
            }
            // 这里的帧对已经通过 1 至 150 毫秒的连续性检查。
            double interval = dt;
            if (dropped) {
                interval = std::min(interval, period);
            }
            double spread = 1.;
            if (c.responsive) {
                spread = 0.55;
                if (c.pacer) {
                    spread = 0.65;
                }
            }
            if (c.evenSource) {
                interval = std::clamp(cadence.budgetMs(), 1., 150.);
            }
            if (c.autoSpread) {
                spread = std::clamp(1. - (age + meter.mid) / interval, .5, 1.);
            }
            double endAt = even.stamp + even.delay;
            double slots[4]{};
            if (even.grid && factor > 1) {
                // 本机相位是固定的 i / factor。先排除过期时隙，仍须用第一相位建立后续相位的帧对。
                double mid = meter.mid;
                if (!(mid > 0)) {
                    mid = 3;
                }
                double ready = milliseconds() + meter.pair + mid;
                int available = 0;
                for (int i = 1; i < factor; ++i) {
                    double startAt = endAt - captureStep * (factor - i) / factor;
                    double at = even.slot(startAt, even.tick);
                    if (at >= endAt) {
                        break;
                    }
                    if (at >= ready) {
                        slots[i] = at;
                        ++available;
                    }
                }
                if (!available) {
                    if (even.delayTarget > even.delay + 1.) {
                        even.exemptUntil = std::max(even.exemptUntil, arrival + even.delay + 2 * cadence.decoded);
                    }
                    factor = 1;
                }
            }
            bool sample = factor > 1 && (probeMid || pairSamples++ % 5 == 0);
            for (int i = 1; i < factor; ++i) {
                double due = interval * i * spread / factor;
                if (even.grid && i > 1 && slots[i] < milliseconds()) {
                    if (slots[i] > 0) {
                        missedMid = true;
                    }
                    continue;
                }
                double work = std::chrono::duration<double, std::milli>(Clock::now() - now).count();
                if (!even.grid && i > 1 && work > interval * i / factor) {
                    if (pacingMode) {
                        missedMid = true;
                    }
                    continue;
                }
                if (!even.grid && work + age > period * 1.1) {
                    if (pacingMode && generated > before) {
                        missedMid = true;
                    }
                    if (generated == before) {
                        ++guard.bypassed;
                    }
                    break;
                }
                FrameTime *query = nullptr;
                ID3D11Query *split = nullptr;
                FsfgTiming *timing = nullptr;
                if (net.draftFsfg) {
                    timing = &meter.timing;
                }
                if (!native && sample && (i == 1 || (i == 2 && net.linear))) {
                    query = sampleGpu(meter, d.get(), ctx.get(), timing);
                    if (query) {
                        query->extra = i == 2;
                        if (query->extra) {
                            ctx->End(query->split.get());
                        } else {
                            split = query->split.get();
                        }
                    }
                }
                if (native && !c.fsrGenerate) {
                    output12->generate(net, i, factor, meter.pair, meter.mid, &meter.extra, sample, timing);
                } else if (!native) {
                    interpolate(ctx.get(), net, previous.view.get(), a.view.get(), scaling.vs.get(),
                                middle.target.get(), a.w, a.h, i, factor, split);
                }
                if (query) {
                    ctx->End(query->end.get());
                    ctx->End(query->clock.get());
                    query->pending = true;
                }
                if (inactive() || stop.stop_requested()) {
                    break;
                }
                if (even.grid) {
                    double wait = milliseconds();
                    if (wait >= endAt) {
                        missedMid = true;
                        break;
                    }
                    if (!slots[i]) {
                        continue;
                    }
                    waitMs(timer.get(), slots[i] - wait);
                    slept += milliseconds() - wait;
                    if (inactive() || stop.stop_requested()) {
                        break;
                    }
                    if (milliseconds() >= endAt) {
                        missedMid = true;
                        break;
                    }
                }
                present(middle);
                if (pacingMode) {
                    if (probeMid) {
                        even.probeSubmitted(previousSubmit);
                    }
                    even.control(previousSubmit, presentTimes.back(), missedMid);
                    missedMid = false;
                }
                if (i == 1 && net.pairSlices > 1) {
                    ++pairsSliced;
                }
                ++generated;
                if (even.grid) {
                    continue;
                }
                // Space phases within the source interval without accumulating delay.
                if (c.responsive) {
                    due -= age;
                }
                auto deadline = now + std::chrono::duration<double, std::milli>(due);
                double wait = milliseconds();
                waitMs(timer.get(), std::chrono::duration<double, std::milli>(deadline - Clock::now()).count());
                slept += milliseconds() - wait;
            }
        }
        if (inactive() || stop.stop_requested()) {
            continue;
        }
        if (!c.captureOnly && presentReal) {
            if (pacingMode) {
                pacedFactor = generated - before + 1;
            }
            if (even.grid && generated > before) {
                double wait = milliseconds();
                waitMs(timer.get(), even.stamp + even.delay - wait);
                slept += milliseconds() - wait;
                if (inactive() || stop.stop_requested()) {
                    continue;
                }
            }
            present(a);
            if (pacingMode) {
                even.control(previousSubmit, presentTimes.back(), missedMid);
            }
        }
        // 主动等待与实际工作分开统计。只捕获时没有渲染工作。
        double cost = 0;
        if (!c.captureOnly) {
            cost = std::max(0., std::chrono::duration<double, std::milli>(Clock::now() - now).count() - slept);
        }
        workMs += cost;
        maxWorkMs = std::max(maxWorkMs, cost);
        pacingMs += slept;
        copyMs += cap.copyMs;
        if (generated > before) {
            ++interpolated;
            if (staged) {
                recovery.generated(cost > 55 || surface > 45);
            }
            double gpuMs = 0;
            if (meter.pair > 0 && meter.mid > 0) {
                gpuMs = meter.pair + meter.phaseCost(generated - before);
            }
            guard.account(cost / tolerance, age / tolerance, surface / tolerance, gpuMs);
            if (c.adaptive && !c.pacer) {
                budget.account(cost, dt, generated - before);
            }
        }
        // 仅计入被采用帧的成功调用，包含等待，不含异步 GPU 完成耗时。
        fetchTimes.push_back(fetched - fetchStart);
        double deltaMs = fetched - cap.pts;
        if (cap.pts > 0 && std::isfinite(deltaMs) && deltaMs >= 0) {
            captureAge.push_back(deltaMs);
            queueMs += std::max(0., deltaMs - cap.copyMs);
        } else {
            ++invalidAge;
            if (std::isfinite(deltaMs) && deltaMs < 0) {
                minDelta = std::min(minDelta, deltaMs);
            }
        }
        double rawDelay = deltaMs;
        if (!c.captureOnly) {
            rawDelay = milliseconds() - cap.pts;
        }
        if (cap.pts > 0 && std::isfinite(rawDelay) && rawDelay >= 0) {
            delay += rawDelay;
        } else {
            ++invalidDelay;
        }
        if (c.fg) {
            net.previousPair = generated > before;
            lastArrival = arrival;
            if (!native) {
                std::swap(previous, a);
            }
            havePair = true;
        }
        ++frames;
        ++count;
        double seconds = std::chrono::duration<double>(Clock::now() - observe).count();
        if (c.fg && motion.smart && seconds >= 1) {
            int inputs = frames - prevFrames, extra = generated - prevGenerated;
            double load = 0;
            if (inputs && meter.pair > 0 && meter.mid > 0 && (extra || gov.shed)) {
                load = (meter.pair + meter.phaseCost(double(extra) / inputs)) * inputs / (seconds * 1000);
            }
            if (gov.lowRes && inputs >= 10 && guard.bypassed >= inputs / 2 && load > .82) {
                load = std::max(load, 1.5);
            }
            int busy = usage.busy.load();
            auto capacity = gpu.DedicatedVideoMemory >> 20;
            if ((capacity > 0 && usage.dedicated.load() >= capacity * 0.95) ||
                (busy >= 95 && (late || skipped - prevDropped > inputs))) {
                load = std::max(1., load);
            } else if (busy >= 85 && load > 0) {
                load = std::max(0.4, load);
            }
            int nextSize = gov.step(a.h, motion.internal, load);
            if (nextSize) {
                // Keep the existing graph until the new one is completely initialized.
                int old = std::exchange(motion.internal, nextSize);
                try {
                    loadGraph();
                    pacingMode = draftPacer(motion, net);
                    even = {};
                    ++adjustments;
                } catch (...) {
                    motion.internal = old;
                    motion.smart = false;
                    gov.shed = false;
                }
                meter = {};
                guard = {};
                budget = {};
                last = 0;
                havePair = false;
            }
            late = false;
            observe = Clock::now();
            prevFrames = frames;
            prevDropped = skipped;
            prevGenerated = generated;
        }
        double elapsed = std::chrono::duration<double>(Clock::now() - start).count();
        if (!visible || elapsed >= 0.5) {
            int fps = 0, outputFps = 0;
            if (elapsed >= 0.5) {
                fps = int(std::round(count / elapsed));
                outputFps = int(std::round(submitted / elapsed));
            }
            if (!c.full && c.show) {
                auto title = tr("previewTitle");
                if (!host.hide) {
                    title += std::format("    {} {}  /  {} {} FPS", tr("input"), fps, tr("output"), outputFps);
                }
                std::lock_guard lock(host.mutex);
                surfaceRequest->title = std::move(title);
            }
            if (!visible && !c.captureOnly) {
                surfaceRequest->visible = true;
            }
            visible = true;
            auto sorted = intervals;
            std::sort(sorted.begin(), sorted.end(), std::greater<>());
            double mean = 0, low = 0;
            if (!sorted.empty()) {
                mean = std::accumulate(sorted.begin(), sorted.end(), 0.) / sorted.size();
            }
            size_t slow = (sorted.size() + 99) / 100;
            if (sorted.size() >= 100) {
                low = 1000. * slow / std::accumulate(sorted.begin(), sorted.begin() + slow, 0.);
            }
            const char *computeApi = "D3D11";
            const char *presentApi = "D3D11";
            const char *captureApi = "WGC";
            if (native) {
                computeApi = "D3D12";
            }
            if (output12) {
                presentApi = "D3D12";
            }
            if (c.dxgi) {
                captureApi = "DXGI";
            }
            const char *transferPath = captureApi;
            const char *transferType = "local";
            auto captureName = gpu.Description;
            if (cross) {
                captureName = displayGpu.Description;
                transferPath = "CPU";
                transferType = "cpu";
                if (link.direct) {
                    transferPath = "D3D12";
                    transferType = "d3d12";
                }
            }
            Json draws = nullptr;
            if (c.independent) {
                draws = overlay.draws;
            }
            const char *backend = "DX11";
            if (native) {
                backend = "DX12";
            }
            Json report = {{"state", "running"},
                           {"renderer", c.renderer},
                           {"backend", backend},
                           {"coop", false},
                           {"direct_input", direct},
                           {"autotune", !tuneFile.empty() && !c.plusOptimizations},
                           {"tune_cache_hit", cacheHit && !c.plusOptimizations},
                           {"tuned_unit", motion.tunedUnit && !c.plusOptimizations},
                           {"requested_renderer", c.requestedRenderer},
                           {"plus_optimizations", c.plusOptimizations},
                           {"compute_api", computeApi},
                           {"present_api", presentApi},
                           {"factor", double(submitted) / count},
                           {"capture_api", captureApi},
                           {"cursor_draws", draws},
                           {"cursor_mapped", clip.hidden},
                           {"transfer_path", transferPath},
                           {"gpu_fallback", c.recovered},
                           {"hdr", c.hdr},
                           {"gpu_pair_ms", meter.pair},
                           {"gpu_mid_ms", meter.mid},
                           {"gpu_extra_ms", meter.phaseCost(2) - meter.mid},
                           {"width", a.w},
                           {"height", a.h},
                           {"frames", frames},
                           {"generated", generated},
                           {"adapter_busy", usage.busy.load()},
                           {"dedicated_mib", usage.dedicated.load()},
                           {"capacity_mib", gpu.DedicatedVideoMemory >> 20},
                           {"pair_ms", meter.pair},
                           {"mid_ms", meter.mid},
                           {"adjustments", adjustments},
                           {"shed", gov.shed},
                           {"internal", motion.internal},
                           {"smart", motion.smart},
                           {"generation_rate", 100. * interpolated / count},
                           {"monitor_hz", hz},
                           {"target_fps", target},
                           {"interval_ms", mean},
                           {"low_fps", low},
                           {"cross_gpu", cross},
                           {"transfer", transferType},
                           {"recovered", c.recovered},
                           {"capture_gpu", utf8(captureName)},
                           {"cuts", cuts},
                           {"overload", std::exchange(guard.bypassed, 0)},
                           {"regions", c.regions.size()},
                           {"delay_ms", nullptr},
                           {"queue_ms", nullptr},
                           {"max_capture_ms", nullptr},
                           {"invalid_capture_samples", invalidAge},
                           {"invalid_delay_samples", invalidDelay},
                           {"work_ms", workMs / count},
                           {"max_work_ms", maxWorkMs},
                           {"pacing_ms", pacingMs / count},
                           {"copy_ms", copyMs / count},
                           {"generated_fps", std::max(0, outputFps - fps)},
                           {"fps", fps},
                           {"output_fps", outputFps},
                           {"skipped", skipped},
                           {"gpu", utf8(gpu.Description)},
                           {"gpu_id", std::format("luid:{:016x}", gpuLuid)},
                           {"output_width", dst.w},
                           {"output_height", dst.h},
                           {"output_scale", fitScale(float(dst.w), float(dst.h), float(a.w), float(a.h), c.ratio)},
                           {"filter", c.filter}};
            // 帧龄、取帧和呈现的样本数可能不同，空集没有均值和分位数。
            auto summarize = [&](std::vector<double> &values, const char *mean, const char *p95) {
                if (values.empty()) {
                    report[mean] = nullptr;
                    report[p95] = nullptr;
                    return;
                }
                std::sort(values.begin(), values.end());
                report[mean] = std::accumulate(values.begin(), values.end(), 0.) / values.size();
                report[p95] = values[(95 * values.size() - 1) / 100];
            };
            summarize(captureAge, "capture_ms", "capture_p95_ms");
            summarize(fetchTimes, "fetch_ms", "fetch_p95_ms");
            summarize(presentTimes, "surface_ms", "surface_p95_ms");
            if (count > invalidDelay) {
                report["delay_ms"] = delay / (count - invalidDelay);
            }
            if (!captureAge.empty()) {
                report["queue_ms"] = queueMs / captureAge.size();
                report["max_capture_ms"] = captureAge.back();
            }
            if (meter.mid > 0 && meter.pair > 0) {
                for (int factor = 2; factor <= 4; ++factor) {
                    double capFps = std::min(hz / factor, 900. / (meter.pair + meter.phaseCost(factor - 1)));
                    report["suggested_cap_fps"][std::to_string(factor)] = std::floor(capFps);
                }
            }
            report["p95_ms"] = report["capture_p95_ms"];
            report["capture_valid"] = captureAge.size();
            report["capture_invalid"] = invalidAge;
            if (minDelta < 0) {
                report["capture_min_negative_ms"] = minDelta;
            }
            report["scale_shader"] = scaleName();
            if (c.fsr3()) {
                report["fsr3"] = {{"version", "3.1.6"},    {"upscale", c.fsrUpscale}, {"generate", c.fsrGenerate},
                                  {"motion", "block-sad"}, {"depth", "plane"},        {"jitter", false}};
            }
            report["pacer"] = nullptr;
            if (c.fg && c.pacer) {
                report["pacer"] = {{"factor", pacedFactor},
                                   {"source_ms", cadence.budgetMs()},
                                   {"pair_ms", meter.pair},
                                   {"mid_ms", meter.mid}};
                if (pacingMode) {
                    report["pacer"]["dispatch"] = pacingMode;
                    report["pacer"]["even_grid"] = even.grid;
                    report["pacer"]["delay_ms"] = even.delay;
                    report["pacer"]["penalty"] = even.penalty;
                    report["pacer"]["strain_penalty"] = even.strainPenalty;
                }
            }
            if (c.frayxel) {
                report["generation"] = c.frayxelStats(a.w, a.h, output12->frayxelBytes(),
                                                      output12->frayxelBalancedActive());
                report["generation"]["input_path"] = output12->frayxelInput();
            } else if (c.fsrGenerate) {
                report["generation"] = {{"model", "fsr3"}, {"width", a.w}, {"height", a.h}, {"factor", 2}};
            } else if (c.fg) {
                Json warmup = nullptr;
                if (warmupMs > 0) {
                    warmup = warmupMs;
                }
                report["generation"] = Json{{"model", net.model},
                                            {"width", net.width},
                                            {"height", net.height},
                                            {"plus_nodes", net.plusNodes},
                                            {"winograd_nodes", net.winogradNodes},
                                            {"r3_row4_nodes", net.r3Row4Nodes},
                                            {"r3_unit_nodes", net.r3UnitNodes},
                                            {"r3_tile_nodes", net.r3TileNodes},
                                            {"r3_tile_mode", net.r3TileMode},
                                            {"r3_refine", net.r3Refine},
                                            {"rife_carry", net.rifeCarry},
                                            {"crosswind", c.crosswind},
                                            {"vernier", c.vernier},
                                            {"anchor", c.anchor},
                                            {"native_hdr", c.nativeHdr},
                                            {"pair_slices", net.pairSlices},
                                            {"pairs_sliced", pairsSliced},
                                            {"memory_mib", (net.streamBytes + 1048575) / 1048576},
                                            {"warmup_pair_ms", warmup},
                                            {"k", net.passes},
                                            {"pin", c.pin},
                                            {"contrail", net.trajectory},
                                            {"blend", blendName(c)},
                                            {"linear", net.linear}};
                if (net.draftFsfg && c.implementationStandard == 2147483647 && c.model == net.model) {
                    report["generation"]["dropped"] = c.droppedOptions;
                    if (c.staticHud && c.anchor != "off") {
                        report["generation"]["anchor"] = "off";
                        report["generation"]["dropped"].push_back(
                            {{"option", "static_protection.anchor"},
                             {"needs", Json::array({"four-channel pair motion (flow or flowf)"})}});
                    }
                    if (net.hudWords) {
                        report["generation"]["hud_bitplane_bytes"] = net.hudWords * 4;
                    }
                    if (net.pinWords) {
                        report["generation"]["lite_pin_bytes"] = net.pinWords * 4;
                    }
                    report["gpu_timing_valid"] = meter.timing.valid;
                    report["gpu_timing_invalid"] = meter.timing.invalid;
                    if (!meter.extra) {
                        report["gpu_extra_ms"] = nullptr;
                    }
                    if (!meter.pair || !meter.mid) {
                        for (auto key : {"gpu_pair_ms", "gpu_mid_ms", "pair_ms", "mid_ms"}) {
                            report[key] = nullptr;
                        }
                        if (report["pacer"].is_object()) {
                            report["pacer"]["pair_ms"] = nullptr;
                            report["pacer"]["mid_ms"] = nullptr;
                        }
                    }
                }
                if (net.model == "fsfg-lite") {
                    int nodes = 0;
                    int spatial = 0;
                    int enhanced = 0;
                    int dx12 = 0;
                    for (const auto &step : net.plan) {
                        if (step.shader == liteCo8Kernel) {
                            ++nodes;
                        }
                        if (step.shader == liteSpatialKernel) {
                            ++spatial;
                        }
                        if (step.shader == liteEnhancedKernel) {
                            ++enhanced;
                        }
                        if (step.shader == liteDx12Kernel) {
                            ++dx12;
                        }
                    }
                    report["generation"]["lite_co8_nodes"] = nodes;
                    report["generation"]["lite_spatial_nodes"] = spatial;
                    report["generation"]["lite_enhanced_nodes"] = enhanced;
                    report["generation"]["lite_dx12_nodes"] = dx12;
                }
                if (net.model == "fsfg-base") {
                    int nodes = 0;
                    int direct = 0;
                    int direct2d = 0;
                    int rows = 0;
                    int blocks = 0;
                    for (const auto &step : net.plan) {
                        if (step.shader == baseBlockKernel) {
                            ++blocks;
                        }
                        if (step.shader == baseX8Kernel) {
                            ++nodes;
                        }
                        if (step.shader == baseDirectLdsKernel) {
                            ++direct;
                        }
                        if (step.shader == baseDirectLds2dKernel) {
                            ++direct2d;
                        }
                        if (step.shader == baseDirectLdsRowsKernel) {
                            ++rows;
                        }
                    }
                    report["generation"]["base_x8_nodes"] = nodes;
                    report["generation"]["base_direct_lds_nodes"] = direct;
                    report["generation"]["base_direct_lds_2d_nodes"] = direct2d;
                    report["generation"]["base_direct_lds_rows_nodes"] = rows;
                    if (blocks > 0) {
                        report["generation"]["base_block_nodes"] = blocks;
                    }
                }
                if (net.draftHead) {
                    report["generation"]["draft_head5"] = net.draftHead;
                }
                if (net.draftPacked) {
                    report["generation"]["draft_packed"] = net.draftPacked;
                }
                if (net.draftScratch) {
                    report["generation"]["draft_scratch"] = net.draftScratch;
                    report["generation"]["scratch_saved_bytes"] = net.scratchSavedBytes;
                }
                if (net.model == "fsfg-pro") {
                    int nodes = 0;
                    for (const auto &step : net.plan) {
                        if (step.shader == proDirectLds2dKernel) {
                            ++nodes;
                        }
                    }
                    report["generation"]["pro_direct_lds_2d_nodes"] = nodes;
                }
                if (net.renderMode > 0) {
                    report["generation"]["render_mode"] = net.renderMode;
                    if (net.renderMode == 1) {
                        report["generation"]["render_shader"] = "generateFg2Normal";
                        report["generation"]["visibility_kernel"] = "packFg2Normal";
                    }
                    if (net.renderMode == 2) {
                        report["generation"]["render_shader"] = "generateFg2Plus";
                        report["generation"]["visibility_kernel"] = "packFg2Plus";
                    }
                    if (net.renderMode == 3) {
                        report["generation"]["render_shader"] = "generateFg2TwoNormal";
                        report["generation"]["visibility_kernel"] = "packFg2TwoNormal";
                    }
                    if (net.renderMode == 4) {
                        report["generation"]["render_shader"] = "generateFg2TwoPlus";
                        report["generation"]["visibility_kernel"] = "packFg2TwoPlus";
                    }
                }
                if (net.rife) {
                    report["generation"]["arena_bytes"] = net.arenaBytes;
                }
                if (net.model == "fsfg-base" || net.model == "fsfg-pro") {
                    auto &generation = report["generation"];
                    generation["r3_merged_adds"] = net.r3MergedAdds;
                    generation["r3_pyramid_fusions"] = net.r3PyramidFusions;
                    generation["r3_head5"] = net.r3Head5;
                    generation["r3_shared_tail"] = net.r3SharedTail;
                }
            } else {
                report["generation"] = nullptr;
            }
            if (c.osd) {
                auto *statsDevice = d.get();
                if (output12) {
                    statsDevice = nullptr;
                }
                updateStats(statsDevice, overlay, c, report, intervals);
            }
            publish(host, std::move(report));
            resetStats();
            delay = 0;
            interpolated = 0;
            start = Clock::now();
            count = 0;
            submitted = 0;
        }
    }
}

// Read only the test engine's visible preview. Cropping the non-client frame
// keeps the comparison independent of titles, focus and system accent color.
int samplePreview() {
    DWORD pid = 0;
    if (!(std::cin >> pid)) {
        return 62;
    }
    std::string mode;
    std::getline(std::cin, mode);
    auto exe = program(pid).filename();
    if (exe != wide(PRODUCT_NAME ".exe") && exe != L"fluxscale-engine.exe") {
        return 63;
    }
    HWND win = nullptr;
    for (auto h = GetTopWindow(nullptr); h; h = GetWindow(h, GW_HWNDNEXT)) {
        if (alive(h, pid) && IsWindowVisible(h) && (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) {
            win = h;
            break;
        }
    }
    RECT outer{}, client{};
    POINT origin{};
    if (!win || !GetClientRect(win, &client) || !ClientToScreen(win, &origin) ||
        FAILED(DwmGetWindowAttribute(win, DWMWA_EXTENDED_FRAME_BOUNDS, &outer, sizeof outer))) {
        return 64;
    }
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    struct Cleanup {
        ~Cleanup() {
            winrt::uninit_apartment();
        }
    } cleanup;
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0,
                            D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
    Capture cap;
    if (!alive(win, pid)) {
        return 65;
    }
    openWgc(cap, win, d.get(), Config(Json::object()));
    int x = origin.x - outer.left, y = origin.y - outer.top, w = client.right, h = client.bottom;
    if (w <= 0 || h <= 0 || x < 0 || y < 0 || x + w > cap.src.w || y + h > cap.src.h) {
        return 66;
    }
    int skipped = 0;
    auto start = Clock::now();
    auto timer = frameTimer();
    while (!next(cap, win, ctx.get(), skipped, timer.get())) {
        if (Clock::now() - start > std::chrono::seconds(3)) {
            return 67;
        }
    }
    D3D11_TEXTURE2D_DESC desc{};
    cap.src.texture->GetDesc(&desc);
    bool motion = mode == " motion", clip = mode == " clip" || mode == " cadence";
    if (motion || clip) {
        // Sample the middle 48 scanlines of the 256x160 test clip at native scale.
        if (w < 256 || h < 160) {
            return 66;
        }
        x += (w - 256) / 2;
        int rows = 48;
        if (clip) {
            rows = 160;
        }
        y += (h - rows) / 2;
        w = desc.Width = 256;
        h = desc.Height = rows;
    }
    desc.BindFlags = 0;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    com_ptr<ID3D11Texture2D> copy;
    check(d->CreateTexture2D(&desc, nullptr, copy.put()));
    if (motion || clip) {
        D3D11_BOX region{UINT(x), UINT(y), 0, UINT(x + w), UINT(y + h), 1};
        int duration = 6;
        if (mode == " clip") {
            duration = 3;
        }
        auto end = Clock::now() + std::chrono::seconds(duration);
        std::vector<BYTE> luma;
        if (clip) {
            luma.resize(w * h);
        }
        HANDLE output = GetStdHandle(STD_OUTPUT_HANDLE);
        if (clip && GetFileType(output) != FILE_TYPE_PIPE) {
            return 68;
        }
        do {
            if (!next(cap, win, ctx.get(), skipped, timer.get())) {
                continue;
            }
            ctx->CopySubresourceRegion(copy.get(), 0, 0, 0, 0, cap.src.texture.get(), 0, &region);
            D3D11_MAPPED_SUBRESOURCE data{};
            check(ctx->Map(copy.get(), 0, D3D11_MAP_READ, 0, &data));
            if (clip) {
                // The scene tests use neutral grayscale and compare a single plane.
                for (int j = 0; j < h; ++j) {
                    auto row = static_cast<BYTE *>(data.pData) + j * data.RowPitch;
                    for (int i = 0; i < w; ++i) {
                        luma[j * w + i] = row[4 * i + 1];
                    }
                }
                ctx->Unmap(copy.get(), 0);
                DWORD count = 0;
                if (!WriteFile(output, luma.data(), DWORD(luma.size()), &count, nullptr) || count != luma.size()) {
                    return 68;
                }
                continue;
            }
            // The compositor can apply a color transform. Use the background
            // and solid interior of this same scanline as the two endpoints.
            int sum = 0, weight = 0, solid = 0;
            for (int j = 0; j < h; ++j) {
                auto row = static_cast<BYTE *>(data.pData) + j * data.RowPitch;
                int base = row[2], range = row[4 * 128 + 2] - base;
                if (range < 80) {
                    continue;
                }
                for (int i = 0; i < w; ++i) {
                    int amount = std::max(0, row[4 * i + 2] - base);
                    sum += amount * i;
                    weight += amount;
                    solid += 8 * amount >= 7 * range;
                }
            }
            ctx->Unmap(copy.get(), 0);
            std::cout << double(sum) / std::max(1, weight) << ' ' << double(solid) / h << '\n';
        } while (Clock::now() < end);
        std::cout.flush();
        return 0;
    }
    ctx->CopyResource(copy.get(), cap.src.texture.get());
    D3D11_MAPPED_SUBRESOURCE map{};
    check(ctx->Map(copy.get(), 0, D3D11_MAP_READ, 0, &map));
    std::vector<BYTE> rgb(size_t(w) * h * 3);
    for (int j = 0; j < h; ++j) {
        auto row = static_cast<BYTE *>(map.pData) + (j + y) * map.RowPitch + 4 * x;
        for (int i = 0; i < w; ++i) {
            std::memcpy(rgb.data() + 3 * (j * w + i), row + 4 * i, 3);
        }
    }
    ctx->Unmap(copy.get(), 0);
    DWORD count = 0;
    int header[] = {w, h};
    HANDLE pipe = GetStdHandle(STD_OUTPUT_HANDLE);
    if (GetFileType(pipe) != FILE_TYPE_PIPE || !WriteFile(pipe, header, sizeof header, &count, nullptr) ||
        count != sizeof header || !WriteFile(pipe, rgb.data(), DWORD(rgb.size()), &count, nullptr) ||
        count != rgb.size()) {
        return 68;
    }
    return 0;
}

static bool testOldGeneration(const wchar_t *path) {
    HMODULE old = LoadLibraryExW(path, nullptr, LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
    if (!old) {
        return false;
    }
    bool same = true;
    for (auto entry : {"generate", "evaluate", "matchCells", "inputPlanes", "convolution", "convolutionUnit",
                       "convolutionLitePair", "rifeGenerate", "rifeInput", "rifeConv", "rifePack", "rifeUnpack",
                       "rifePair", "rifeCarry", "convolutionR3Tile", "convolutionR3Wide", "convolutionR3Quad"}) {
        com_ptr<ID3DBlob> codes[2];
        HMODULE modules[] = {old, GetModuleHandleW(nullptr)};
        bool pixel = std::string_view(entry) == "generate" || std::string_view(entry) == "rifeGenerate";
        for (int i = 0; i < 2; ++i) {
            auto res = FindResourceW(modules[i], MAKEINTRESOURCEW(IDR_GENERATION), RT_RCDATA);
            if (!res) {
                same = false;
                break;
            }
            const char *target = "cs_5_0";
            const D3D_SHADER_MACRO options[] = {{"OUTPUT_PIXEL", "1"}, {nullptr, nullptr}};
            const D3D_SHADER_MACRO *defines = nullptr;
            if (pixel) {
                target = "ps_5_0";
                defines = options;
            }
            com_ptr<ID3DBlob> errors;
            auto hr = D3DCompile(LockResource(LoadResource(modules[i], res)), SizeofResource(modules[i], res), entry,
                                 defines, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
                                 codes[i].put(), errors.put());
            if (FAILED(hr)) {
                same = false;
                break;
            }
        }
        bool match = codes[0] && codes[1] && codes[0]->GetBufferSize() == codes[1]->GetBufferSize();
        if (match) {
            match = std::memcmp(codes[0]->GetBufferPointer(), codes[1]->GetBufferPointer(),
                                codes[0]->GetBufferSize()) == 0;
        }
        std::cout << Json{{"kind", "legacy_shader"}, {"entry", entry}, {"identical", match}}.dump() << std::endl;
        if (!match) {
            same = false;
        }
    }
    FreeLibrary(old);
    return same;
}

static int testFg2Preview() {
    wchar_t baseline[32768]{};
    if (GetEnvironmentVariableW(L"CHIHAYA_FG2_BASELINE_EXE", baseline, 32768)) {
        if (!testOldGeneration(baseline)) {
            return 99;
        }
    }
    com_ptr<IDXGIFactory1> factory;
    check(CreateDXGIFactory1(__uuidof(IDXGIFactory1), factory.put_void()));
    com_ptr<IDXGIAdapter1> adapter;
    DXGI_ADAPTER_DESC1 gpu{};
    for (UINT i = 0;; ++i) {
        auto hr = factory->EnumAdapters1(i, adapter.put());
        if (hr == DXGI_ERROR_NOT_FOUND) {
            return 91;
        }
        check(hr);
        check(adapter->GetDesc1(&gpu));
        if (gpu.VendorId == 0x10de && gpu.DeviceId == 0x2f04) {
            break;
        }
        adapter = nullptr;
    }
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                            d.put(), nullptr, ctx.put()));
    for (int mode = 1; mode <= 4; ++mode) {
        if (!testPackedVisibility(d.get(), ctx.get(), mode)) {
            return 92;
        }
    }
    std::cout << Json{{"kind", "device"}, {"vendor", gpu.VendorId}, {"device", gpu.DeviceId},
                       {"luid_low", gpu.AdapterLuid.LowPart}, {"luid_high", gpu.AdapterLuid.HighPart},
                       {"pack_oracle", true}}.dump() << std::endl;
    int w = 1280;
    int h = 720;
    auto a = image(d.get(), w, h);
    auto b = image(d.get(), w, h);
    auto out = image(d.get(), w, h, true);
    D3D11_TEXTURE2D_DESC td{};
    out.texture->GetDesc(&td);
    td.Usage = D3D11_USAGE_STAGING;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    td.BindFlags = 0;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&td, nullptr, staging.put()));
    auto pixels = [&](int scene, int shift) {
        std::vector<UINT> data(w * h);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                int q = (x - shift + 4 * w) % w;
                int r = 24;
                int g = 32;
                int b = 48;
                if (scene == 0) {
                    if (q >= 288 && q < 672 && y >= 192 && y < 528) {
                        r = 255;
                        g = 152;
                        b = 32;
                    }
                } else if (scene == 1) {
                    int v = ((q / 24 + y / 24) % 2) * 144 + 40;
                    r = v;
                    g = v;
                    b = v;
                    if (q % 48 < 2 || y % 48 < 2) {
                        r = 240;
                        g = 180;
                        b = 80;
                    }
                    double dx = (2.0 * x + 1 - w) / w;
                    double dy = (2.0 * y + 1 - h) / h;
                    double vignet = std::max(0.15, 1 - 0.75 * (dx * dx + dy * dy));
                    r = int(std::round(r * vignet));
                    g = int(std::round(g * vignet));
                    b = int(std::round(b * vignet));
                } else {
                    if ((q + 3 * y) % 64 < 3) {
                        r = 240;
                        g = 220;
                        b = 240;
                    }
                    if (q >= 384 && q < 704 && y >= 256 && y < 464) {
                        r = 60;
                        g = 210;
                        b = 100;
                    }
                }
                data[y * w + x] = 0xff000000u | (UINT(r) << 16) | (UINT(g) << 8) | UINT(b);
            }
        }
        return data;
    };
    auto upload = [&](int scene, int shift) {
        auto first = pixels(scene, shift);
        auto second = pixels(scene, shift + 16);
        ctx->UpdateSubresource(a.texture.get(), 0, nullptr, first.data(), w * 4, 0);
        ctx->UpdateSubresource(b.texture.get(), 0, nullptr, second.data(), w * 4, 0);
    };
    auto read = [&] {
        std::vector<BYTE> data(w * h * 4);
        ctx->CopyResource(staging.get(), out.texture.get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        for (int y = 0; y < h; ++y) {
            std::memcpy(data.data() + y * w * 4, static_cast<BYTE *>(mapped.pData) + y * mapped.RowPitch, w * 4);
        }
        ctx->Unmap(staging.get(), 0);
        return data;
    };
    // GPU 上预存八张连续源图，整对计时包含真实纹理复制，避免 CPU 图样生成使 GPU 反复降频。
    std::vector<Image> motion;
    for (int i = 0; i < 8; ++i) {
        motion.push_back(image(d.get(), w, h));
        auto data = pixels(1, i * 16);
        ctx->UpdateSubresource(motion.back().texture.get(), 0, nullptr, data.data(), w * 4, 0);
    }
    int renderBase = 1;
    if (GetEnvironmentVariableW(L"CHIHAYA_TEST_FG2_PACK_TWO", nullptr, 0)) {
        renderBase = 3;
    }
    for (bool plus : {false, true}) {
        Config old(Json{{"fg", true}, {"model", "flyhighfg2"}, {"renderer", "dx11-enhanced"}, {"passes", 1},
                        {"fast", true}, {"linear", true}, {"contrail", "off"}, {"static_hud", false},
                        {"pin", false}, {"blend", "soft"}, {"internal", 240}, {"factor", 4},
                        {"implementation_standard", 102}});
        old.plusOptimizations = plus;
        auto preview = old;
        preview.implementationStandard = 2147483647;
        auto baseline = loadNetwork(d.get(), w, h, old, &gpu);
        auto candidate = loadNetwork(d.get(), w, h, preview, &gpu);
        if (baseline.renderMode || candidate.renderMode != renderBase + int(plus)) {
            return 93;
        }
        for (int standard : {100, 101, 102}) {
            auto c = preview;
            c.implementationStandard = standard;
            if (loadNetwork(nullptr, w, h, c, &gpu).renderMode) {
                return 94;
            }
        }
        for (auto backend : {"dx11", "dx12", "vulkan"}) {
            auto c = preview;
            c.renderer = backend;
            if (loadNetwork(nullptr, w, h, c, &gpu).renderMode) {
                return 95;
            }
        }
        auto unknown = gpu;
        unknown.DeviceId = 0;
        if (loadNetwork(nullptr, w, h, preview, &unknown).renderMode) {
            return 96;
        }
        auto other = preview;
        other.model = "flyhighfg2s";
        if (loadNetwork(nullptr, w, h, other, &gpu).renderMode) {
            return 97;
        }
        for (int option = 0; option < 9; ++option) {
            auto c = preview;
            if (option == 0) {
                c.factor = 2;
            } else if (option == 1) {
                c.internal = 192;
            } else if (option == 2) {
                c.fast = false;
            } else if (option == 3) {
                c.linear = false;
            } else if (option == 4) {
                c.pin = true;
            } else if (option == 5) {
                c.staticHud = true;
            } else if (option == 6) {
                c.contrail = true;
            } else if (option == 7) {
                c.regions = Json::array({Json{0, 0, 100, 100}});
            } else if (option == 8) {
                c.passes = 2;
            }
            if (loadNetwork(nullptr, w, h, c, &gpu).renderMode) {
                return 98;
            }
        }
        auto s = pipeline(d.get(), old, w, h, w, h);
        auto generate = [&](Network &net, int phase) {
            interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), out.target.get(), w, h, phase, 4);
        };
        for (int scene = 0; scene < 3; ++scene) {
            resetHud(ctx.get(), baseline);
            resetHud(ctx.get(), candidate);
            upload(scene, 0);
            for (int phase = 1; phase < 4; ++phase) {
                generate(baseline, phase);
                auto first = read();
                generate(candidate, phase);
                auto second = read();
                auto truth = pixels(scene, phase * 4);
                double es[2]{};
                int maxError = 0;
                int changed = 0;
                for (int i = 0; i < w * h; ++i) {
                    for (int c = 0; c < 3; ++c) {
                        int x = first[i * 4 + c];
                        int y = second[i * 4 + c];
                        int z = (truth[i] >> (c * 8)) & 255;
                        es[0] += double(x - z) * (x - z);
                        es[1] += double(y - z) * (y - z);
                        maxError = std::max(maxError, std::abs(x - y));
                        changed += std::abs(x - y) > 8;
                    }
                }
                double n = double(w) * h * 3;
                double oldPsnr = 10 * std::log10(255.0 * 255 * n / std::max(es[0], 1e-12));
                double newPsnr = 10 * std::log10(255.0 * 255 * n / std::max(es[1], 1e-12));
                std::cout << Json{{"kind", "pixels"}, {"plus", plus}, {"scene", scene}, {"phase", phase},
                                   {"old_psnr", oldPsnr}, {"new_psnr", newPsnr}, {"max_error", maxError},
                                   {"channels_over_8", changed}, {"render_mode", candidate.renderMode}}.dump()
                          << std::endl;
            }
        }
        com_ptr<ID3D11Query> clock;
        com_ptr<ID3D11Query> begin;
        com_ptr<ID3D11Query> end;
        D3D11_QUERY_DESC qd{D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
        check(d->CreateQuery(&qd, clock.put()));
        qd.Query = D3D11_QUERY_TIMESTAMP;
        check(d->CreateQuery(&qd, begin.put()));
        check(d->CreateQuery(&qd, end.put()));
        auto measure = [&](Network &net, bool pair) {
            int batch = 64;
            if (pair) {
                batch = 8;
            }
            ctx->Begin(clock.get());
            ctx->End(begin.get());
            for (int i = 0; i < batch; ++i) {
                if (pair) {
                    ctx->CopyResource(a.texture.get(), motion[i].texture.get());
                    ctx->CopyResource(b.texture.get(), motion[(i + 1) % 8].texture.get());
                    for (int phase = 1; phase < 4; ++phase) {
                        generate(net, phase);
                    }
                    net.previousPair = true;
                } else {
                    generate(net, 2);
                }
            }
            ctx->End(end.get());
            ctx->End(clock.get());
            ctx->Flush();
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT time{};
            double start = milliseconds();
            HRESULT hr;
            while ((hr = ctx->GetData(clock.get(), &time, sizeof(time), 0)) == S_FALSE) {
                check(d->GetDeviceRemovedReason());
                if (milliseconds() - start > 5000) {
                    throw std::runtime_error("engine.timeout");
                }
                Sleep(1);
            }
            check(hr);
            UINT64 x = 0;
            UINT64 y = 0;
            check(ctx->GetData(begin.get(), &x, sizeof(x), 0));
            check(ctx->GetData(end.get(), &y, sizeof(y), 0));
            if (time.Disjoint || !time.Frequency || y <= x) {
                throw std::runtime_error("engine.gpuError");
            }
            return 1000.0 * (y - x) / time.Frequency / batch;
        };
        for (bool pair : {false, true}) {
            for (int group = 0; group < 8; ++group) {
                bool useNew = group % 4 == 1 || group % 4 == 2;
                auto *net = &baseline;
                if (useNew) {
                    net = &candidate;
                }
                resetHud(ctx.get(), *net);
                upload(1, 0);
                generate(*net, 1);
                for (int i = 0; i < 10; ++i) {
                    double ms = measure(*net, pair);
                    net->previousPair = pair;
                    if (i >= 3) {
                        std::cout << Json{{"kind", "timing"}, {"plus", plus}, {"pair", pair}, {"group", group},
                                           {"candidate", useNew}, {"sample", i - 3}, {"gpu_ms", ms},
                                           {"copy_included", pair}, {"render_base", renderBase}}.dump()
                                  << std::endl;
                    }
                }
            }
        }
    }
    return 0;
}

int testModels() {
    if (GetEnvironmentVariableW(L"CHIHAYA_TEST_FG2_SWITCH", nullptr, 0)) {
        return testFg2ModeSwitch();
    }
    if (GetEnvironmentVariableW(L"CHIHAYA_TEST_FG2_PACK", nullptr, 0)) {
        return testFg2Preview();
    }
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, d.put(),
                            nullptr, ctx.put()));
    if (!testMatch(d.get(), ctx.get())) {
        return 60;
    }
    constexpr int w = 256, h = 160;
    auto a = image(d.get(), w, h), b = image(d.get(), w, h), result = image(d.get(), w, h, true);
    auto pattern = [&](Image &out, int left) {
        std::vector<UINT> pixels(w * h, 0xff182030);
        for (int y = 48; y < 112; ++y) {
            for (int x = left; x < left + 64; ++x) {
                pixels[y * w + x] = 0xffff9820;
            }
        }
        ctx->UpdateSubresource(out.texture.get(), 0, nullptr, pixels.data(), w * 4, 0);
    };
    pattern(a, 88);
    pattern(b, 104);
    D3D11_TEXTURE2D_DESC desc{};
    a.texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = 0;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc, nullptr, staging.put()));
    int id = 0;
    std::vector<std::pair<const char *, bool>> models{
        {"flyhighfg", false}, {"flyhighfg2", false}, {"flyhighfg2s", false}};
    wchar_t exe[32768];
    if (GetModuleFileNameW(nullptr, exe, 32768) && fs::exists(fs::path(exe).parent_path() / "models/fsfg-base")) {
        models.emplace_back("fsfg-base", true);
        models.emplace_back("fsfg-base", false);
        // 仅模拟适配器建图，不要求本机安装 RTX 5070。手动实验由下方实际执行测试覆盖。
        bool defaultR3 = true;
        for (auto key : {L"CHIHAYA_R3_TILE", L"CHIHAYA_R3_PLUS_TILE", L"CHIHAYA_R3_UNIT2", L"CHIHAYA_R3_ADD5",
                         L"CHIHAYA_R3_REFINE", L"CHIHAYA_R3_PYRAMID", L"CHIHAYA_R3_HEAD5", L"CHIHAYA_R3_ROW4",
                         L"CHIHAYA_R3_WINOGRAD", L"CHIHAYA_R3_SHARE"}) {
            if (GetEnvironmentVariableW(key, nullptr, 0)) {
                defaultR3 = false;
            }
        }
        if (defaultR3) {
            DXGI_ADAPTER_DESC1 gpu{};
            gpu.VendorId = 0x10de;
            gpu.DeviceId = 0x2f04;
            Config r3(Json{{"model", "fsfg-base"}, {"renderer", "dx12"}, {"fast", true},
                           {"internal", 240}, {"factor", 2}, {"static_hud", true}, {"linear", true}});
            for (bool plus : {false, true}) {
                r3.plusOptimizations = plus;
                auto plan = loadNetwork(nullptr, 1280, 720, r3, &gpu);
                if (plan.r3TileMode != 3 || plan.r3TileNodes != 25 - 4 * int(plus) || plan.r3Refine != plus ||
                    plan.r3MergedAdds != 2 || plan.r3PyramidFusions != 2 * int(plus)) {
                    return 84;
                }
                auto fallback = [&](Config options, DXGI_ADAPTER_DESC1 device) {
                    auto other = loadNetwork(nullptr, 1280, 720, options, &device);
                    return !other.r3TileMode && !other.r3Refine && !other.r3MergedAdds && !other.r3PyramidFusions;
                };
                auto unknown = gpu;
                unknown.DeviceId = 0;
                auto multi = r3;
                multi.factor = 3;
                auto smaller = r3;
                smaller.internal = 192;
                if (!fallback(r3, unknown) || !fallback(multi, gpu) || !fallback(smaller, gpu)) {
                    return 85;
                }
            }
        }
    }
    if (fs::exists(fs::path(exe).parent_path() / "models/fsfg-lite")) {
        models.emplace_back("fsfg-lite", false);
    }
    if (fs::exists(fs::path(exe).parent_path() / "models/fsfg-pro")) {
        models.emplace_back("fsfg-pro", false);
    }
    // 四倍输出会多次读取同一中点图。跳过一对后，旧编码特征和轨迹都不能泄漏到下一对。
    for (int mode = 0; mode < 4; ++mode) {
        bool plus = mode % 2 != 0;
        bool fast = mode >= 2;
        Config c(Json{{"model", "flyhighfg2"}, {"renderer", "dx11-enhanced"}, {"passes", 1},
                      {"fast", fast}, {"linear", true}, {"contrail", "mouse"}, {"static_hud", false}});
        c.plusOptimizations = plus;
        auto net = loadNetwork(d.get(), w, h, c);
        auto fresh = loadNetwork(d.get(), w, h, c);
        auto s = pipeline(d.get(), c, w, h, w, h);
        if (!net.linear || !net.trajectory || !net.phaseStart) {
            return 88;
        }
        if (fast && net.carried.empty()) {
            return 90;
        }
        for (int i = 0; i < 2; ++i) {
            pattern(a, 88 + 16 * i);
            pattern(b, 104 + 16 * i);
            for (int phase = 1; phase < 4; ++phase) {
                interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h,
                            phase, 4);
            }
            net.previousPair = true;
        }
        // 与产品循环相同，未生成的一对仅使 previousPair 失效，不清空整块模型内存。
        net.previousPair = false;
        pattern(a, 40);
        pattern(b, 56);
        for (int phase = 1; phase < 4; ++phase) {
            interpolate(ctx.get(), fresh, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, phase, 4);
            ctx->CopyResource(staging.get(), result.texture.get());
            D3D11_MAPPED_SUBRESOURCE data{};
            check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
            std::vector<BYTE> reference(w * h * 4);
            for (int y = 0; y < h; ++y) {
                std::memcpy(reference.data() + y * w * 4, static_cast<BYTE *>(data.pData) + y * data.RowPitch, w * 4);
            }
            ctx->Unmap(staging.get(), 0);
            interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, phase, 4);
            ctx->CopyResource(staging.get(), result.texture.get());
            check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
            bool same = true;
            for (int y = 0; y < h; ++y) {
                auto row = static_cast<BYTE *>(data.pData) + y * data.RowPitch;
                if (std::memcmp(row, reference.data() + y * w * 4, w * 4) != 0) {
                    same = false;
                }
            }
            ctx->Unmap(staging.get(), 0);
            if (!same) {
                return 89;
            }
        }
    }
    pattern(a, 88);
    pattern(b, 104);
    for (auto name : {"rife-v4.22-lite", "rife-v4.26"}) {
        if (!fs::exists(fs::path(exe).parent_path() / "models" / name)) {
            continue;
        }
        // 移动色块的左边缘受保护，右边缘仍应经过 RIFE 形变。
        Config c(Json{{"fg", true}, {"model", name}, {"renderer", "dx11"}, {"internal", 1},
                      {"regions", Json::array({Json{0, 0, 5000, 10000}})}});
        auto net = loadNetwork(d.get(), w, h, c);
        auto s = pipeline(d.get(), c, w, h, w, h);
        interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, 1, 2);
        ctx->CopyResource(staging.get(), result.texture.get());
        D3D11_MAPPED_SUBRESOURCE data{};
        check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
        bool protectedEdge = true, warpedEdge = false;
        for (int y = 56; y < 104; ++y) {
            auto row = static_cast<BYTE *>(data.pData) + y * data.RowPitch;
            for (int x = 88; x < 104; ++x) {
                // 红色通道在两帧中分别为 255 和 24，中点允许 UNORM 舍入。
                int red = row[x * 4 + 2];
                protectedEdge &= red == 139 || red == 140;
                warpedEdge |= std::abs(row[(x + 64) * 4 + 2] - 140) > 8;
            }
        }
        ctx->Unmap(staging.get(), 0);
        if (!protectedEdge || !warpedEdge) {
            return 86;
        }
    }
    for (auto [name, plus] : models) {
        Config c(Json{{"model", name}, {"static_hud", true}, {"renderer", "dx11-enhanced"}});
        pattern(a, 88);
        pattern(b, 104);
        auto net = loadNetwork(d.get(), w, h, c);
        // 两套 DX11 卷积对同一输入计算三个相位，逐通道核对最终画面。
        if (c.model == "fsfg-pro") {
            auto options = c;
            options.plusOptimizations = true;
            auto fallback = loadNetwork(nullptr, w, h, options);
            if (fallback.plusNodes || fallback.arenaBytes != net.arenaBytes ||
                fallback.plan.size() != net.plan.size() || fallback.r3TileMode || fallback.r3Refine) {
                return 87;
            }
        }
        Config pure = c;
        pure.renderer = "dx11";
        pure.plusOptimizations = plus;
        // 在同一 DX11 设备上验证 DX12 选中的 R3 兼容核，避免跨设备读回差异。
        const bool exact = isFsfg(c.model) && !plus;
        wchar_t addOption[2]{};
        const bool add5 = c.model == "fsfg-base" &&
                          GetEnvironmentVariableW(L"CHIHAYA_R3_ADD5", addOption, 2) == 1 && addOption[0] == L'1';
        if (exact || add5) {
            pure.renderer = "dx12";
        }
        auto unit = loadNetwork(d.get(), w, h, pure);
        // 兼容图最后一层可见度直接写入拼接区，只有 Plus 的紧凑图能合并第三对。
        if (add5 && unit.r3MergedAdds != 2 + int(plus && !unit.r3Refine)) {
            return 82;
        }
        if (pure.plusOptimizations) {
            if (!unit.plusNodes || unit.arenaBytes >= net.arenaBytes) {
                return 80;
            }
            wchar_t option[2]{};
            if (GetEnvironmentVariableW(L"CHIHAYA_R3_PYRAMID", option, 2) == 1 && option[0] == L'1' &&
                unit.r3PyramidFusions < 3 - int(unit.r3Refine)) {
                return 83;
            }
            int channels = 13;
            if (GetEnvironmentVariableW(L"CHIHAYA_R3_HEAD5", option, 2) == 1 && option[0] == L'1') {
                channels = 5;
            }
            auto head = std::find_if(unit.plan.rbegin(), unit.plan.rend(), [](const Dispatch &step) {
                return step.shader == plusKernel;
            });
            // 光流修正替换末级解码，前三层只剩两次跨层融合。
            if (unit.r3Refine) {
                if (std::count_if(unit.plan.begin(), unit.plan.end(), [](const Dispatch &step) {
                    return step.shader == r3RefineKernel;
                }) != 1) {
                    return 81;
                }
            } else if (head == unit.plan.rend() || head->constants.count != channels || head->z != (channels + 3) / 4) {
                return 81;
            }
        } else if (!unit.kernels[unitStrideKernel] || net.kernels[unitStrideKernel]) {
            return 71 + id;
        }
        auto s = pipeline(d.get(), c, w, h, w, h);
        if (sceneCut(ctx.get(), net, a.view.get(), a.view.get(), 1000)) {
            return 26;
        }
        std::vector<UINT> white(w * h, 0xffffffff);
        ctx->UpdateSubresource(result.texture.get(), 0, nullptr, white.data(), w * 4, 0);
        if (!sceneCut(ctx.get(), net, a.view.get(), result.view.get(), 1000)) {
            return 27;
        }
        double last = 0;
        std::vector<BYTE> reference(w * h * 4);
        for (int phase = 1; phase <= 3; ++phase) {
            interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, phase, 4);
            ctx->CopyResource(staging.get(), result.texture.get());
            D3D11_MAPPED_SUBRESOURCE data{};
            check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
            for (int y = 0; y < h; ++y) {
                std::memcpy(reference.data() + y * w * 4, static_cast<BYTE *>(data.pData) + y * data.RowPitch, w * 4);
            }
            ctx->Unmap(staging.get(), 0);
            interpolate(ctx.get(), unit, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, phase, 4);
            ctx->CopyResource(staging.get(), result.texture.get());
            check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
            int maxError = 0;
            for (int y = 0; y < h; ++y) {
                auto row = static_cast<BYTE *>(data.pData) + y * data.RowPitch;
                for (int x = 0; x < w * 4; ++x) {
                    maxError = std::max(maxError, std::abs(row[x] - reference[y * w * 4 + x]));
                }
            }
            double sum = 0, weight = 0;
            int solid = 0;
            for (int y = 56; y < 104; ++y) {
                auto row = static_cast<BYTE *>(data.pData) + y * data.RowPitch;
                for (int x = 0; x < w; ++x) {
                    int r = row[x * 4 + 2];
                    int amount = std::max(0, r - 32);
                    sum += amount * x;
                    weight += amount;
                    solid += r > 225;
                }
            }
            ctx->Unmap(staging.get(), 0);
            if (exact && maxError != 0) {
                return 72 + id;
            }
            if (!unit.r3Refine && maxError > 1) {
                return 74 + id;
            }
            // 淡入淡出会留下暗色双边。除运动轨迹外，还要检查色块的实心部分。
            double center = sum / std::max(1., weight);
            if (solid < 48 * 54 || std::abs(center - (119.5 + 4 * phase)) > 3 || center < last + 1) {
                return 40 + id * 4 + phase;
            }
            last = center;
        }
        // 背景变化时，静止的高对比度笔画应在四对输入帧后锁定。
        auto caption = [&](Image &out, int offset) {
            std::vector<UINT> pixels(w * h);
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    UINT gray = (x + offset) % 128 + 32;
                    pixels[y * w + x] = 0xff000000 | gray * 0x10101;
                    if (y >= 72 && y < 88 && x >= 68 && x < 160 && ((x % 8) < 2 || y == 80)) {
                        pixels[y * w + x] = 0xffffffff;
                    }
                }
            }
            ctx->UpdateSubresource(out.texture.get(), 0, nullptr, pixels.data(), w * 4, 0);
        };
        resetHud(ctx.get(), net);
        for (int i = 0; i < 5; ++i) {
            caption(a, i * 17);
            caption(b, (i + 1) * 17);
            interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, 1, 2);
        }
        ctx->CopyResource(staging.get(), result.texture.get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        int whitePixels = 0;
        for (int x = 68; x < 160; ++x) {
            auto row = reinterpret_cast<UINT *>(static_cast<BYTE *>(mapped.pData) + 80 * mapped.RowPitch);
            whitePixels += row[x] == 0xffffffff;
        }
        ctx->Unmap(staging.get(), 0);
        com_ptr<ID3D11Resource> resource;
        net.history->GetResource(resource.put());
        auto state = resource.as<ID3D11Buffer>();
        D3D11_BUFFER_DESC bd{};
        state->GetDesc(&bd);
        bd.BindFlags = bd.MiscFlags = bd.StructureByteStride = 0;
        bd.Usage = D3D11_USAGE_STAGING;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        com_ptr<ID3D11Buffer> copy;
        check(d->CreateBuffer(&bd, nullptr, copy.put()));
        for (int i = 0; i < 2; ++i) {
            if (i) {
                resetHud(ctx.get(), net);
            }
            ctx->CopyResource(copy.get(), state.get());
            check(ctx->Map(copy.get(), 0, D3D11_MAP_READ, 0, &mapped));
            auto values = static_cast<UINT *>(mapped.pData);
            bool locked = (values[80 * w + 90] & 512) != 0;
            bool clean = values[30 * w + 90] == 0;
            if (i == 1) {
                for (UINT j = 0; j < bd.ByteWidth / sizeof(UINT); ++j) {
                    if (values[j] != 0) {
                        clean = false;
                    }
                }
            }
            ctx->Unmap(copy.get(), 0);
            if (!clean || locked != (i == 0)) {
                return 57 + id;
            }
        }
        if (whitePixels != 92) {
            return 54 + id;
        }
        ++id;
    }
    return 0;
}

int testRenderer() {
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, d.put(), nullptr,
                            ctx.put()));
    if (!testMatch(d.get(), ctx.get())) {
        return 60;
    }
    auto src = image(d.get(), 8, 8), dst = image(d.get(), 24, 16, true);
    UINT pixels[64];
    std::fill_n(pixels, 64, 0xff4080c0u);
    ctx->UpdateSubresource(src.texture.get(), 0, nullptr, pixels, 32, 0);
    D3D11_TEXTURE2D_DESC desc{};
    dst.texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = 0;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc, nullptr, staging.put()));
    for (int i = 0; i < 7; ++i) {
        Config c(request({{"Filter", i}, {"Generate", false}}));
        auto s = pipeline(d.get(), c, 8, 8, 24, 16);
        draw(ctx.get(), s, src, dst);
        ctx->CopyResource(staging.get(), dst.texture.get());
        D3D11_MAPPED_SUBRESOURCE data{};
        check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
        auto row = static_cast<BYTE *>(data.pData) + 8 * data.RowPitch;
        bool ok =
            row[0] == 0 && std::abs(row[48] - 192) <= 1 && std::abs(row[49] - 128) <= 1 && std::abs(row[50] - 64) <= 1;
        ctx->Unmap(staging.get(), 0);
        if (!ok) {
            return 30 + i;
        }
    }
    // 同一幅图覆盖纯色、边界和高频纹理，比较 EASU 和 RCAS 两遍后的完整输出。
    for (int i = 0; i < 64; ++i) {
        if (i % 8 >= 4) {
            pixels[i] = 0xff000000u | ((i * 0x314159u) & 0xffffffu);
        }
    }
    ctx->UpdateSubresource(src.texture.get(), 0, nullptr, pixels, 32, 0);
    BYTE reference[16][24 * 4]{};
    for (bool plus : {false, true}) {
        Config config(Json{{"filter", 4}, {"strength", 0.8}, {"plus_optimizations", plus}});
        auto passes = pipeline(d.get(), config, 8, 8, 24, 16);
        draw(ctx.get(), passes, src, dst);
        ctx->CopyResource(staging.get(), dst.texture.get());
        D3D11_MAPPED_SUBRESOURCE mapped{};
        check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &mapped));
        bool match = true;
        for (int y = 0; y < 16; ++y) {
            auto row = static_cast<const BYTE *>(mapped.pData) + y * mapped.RowPitch;
            if (plus) {
                if (memcmp(reference[y], row, sizeof(reference[y])) != 0) {
                    match = false;
                }
            } else {
                memcpy(reference[y], row, sizeof(reference[y]));
            }
        }
        ctx->Unmap(staging.get(), 0);
        if (!match || reference[8][6 * 4] != 192 || reference[8][16 * 4] == 192) {
            return 99;
        }
    }
    return 0;
}

// 独立合成场景，不调用通用模型测试，也不读取其他模型权重。
static std::string rife426QualityHash(const fs::path &path) {
    std::string data(size_t(fs::file_size(path)), '\0');
    std::ifstream file(path, std::ios::binary);
    if (!file.read(data.data(), std::streamsize(data.size()))) {
        throw std::runtime_error("Cannot read RIFE quality input");
    }
    return sha256(data);
}

static std::vector<UINT> rife426QualityPixels(int w, int h, int scene, double shift) {
    std::vector<UINT> pixels(w * h);
    if (scene == 0) {
        shift = 0;
    }
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            double r = 24;
            double g = 32;
            double b = 48;
            if (scene == 2) {
                int cell = int(std::floor((x - shift) / 12)) + y / 12;
                if (cell % 2 == 0) {
                    r = 170;
                    g = 190;
                    b = 210;
                }
                double dx = (x + 0.5 - w * 0.5) / (w * 0.5);
                double dy = (y + 0.5 - h * 0.5) / (h * 0.5);
                double v = std::clamp(1.0 - 0.35 * (dx * dx + dy * dy), 0.2, 1.0);
                r *= v;
                g *= v;
                b *= v;
            } else {
                // 四个水平子像素给分数位移真值做覆盖率积分，端点仍精确对齐整数像素。
                int covered = 0;
                for (int k = 0; k < 4; ++k) {
                    double u = x + (k + 0.5) / 4;
                    if (u >= 64 + shift && u < 112 + shift && y >= 64 && y < 128) {
                        ++covered;
                    }
                }
                double a = covered / 4.0;
                r += a * (240 - r);
                g += a * (180 - g);
                b += a * (32 - b);
            }
            pixels[y * w + x] = 0xff000000u | (UINT(std::lround(r)) << 16) |
                                 (UINT(std::lround(g)) << 8) | UINT(std::lround(b));
        }
    }
    return pixels;
}

static std::vector<float> rife426QualityRead(ID3D11DeviceContext *ctx, ID3D11Texture2D *source,
                                            ID3D11Texture2D *staging, int w, int h) {
    std::vector<float> pixels(size_t(w) * h * 4);
    ctx->CopyResource(staging, source);
    D3D11_MAPPED_SUBRESOURCE data{};
    check(ctx->Map(staging, 0, D3D11_MAP_READ, 0, &data));
    for (int y = 0; y < h; ++y) {
        std::memcpy(pixels.data() + size_t(y) * w * 4,
                    static_cast<const BYTE *>(data.pData) + y * data.RowPitch, size_t(w) * 16);
    }
    ctx->Unmap(staging, 0);
    return pixels;
}

static void rife426QualityImage(const fs::path &path, const std::vector<float> &pixels, int w, int h) {
    std::ofstream file(path, std::ios::binary);
    file << "P6\n" << w << ' ' << h << "\n255\n";
    for (int i = 0; i < w * h; ++i) {
        for (int k = 0; k < 3; ++k) {
            float value = pixels[size_t(i) * 4 + k];
            if (!std::isfinite(value)) {
                value = 0;
            }
            BYTE byte = BYTE(std::lround(std::clamp(value, 0.0f, 1.0f) * 255));
            file.write(reinterpret_cast<const char *>(&byte), 1);
        }
    }
    if (!file) {
        throw std::runtime_error("Cannot write RIFE quality image");
    }
}

static Json rife426QualityMetrics(const std::vector<float> &pixels, const std::vector<UINT> &truth, int w, int h) {
    double error = 0;
    double absolute = 0;
    double sum = 0;
    double weight = 0;
    double center = 0;
    double expectedWeight = 0;
    double expectedCenter = 0;
    double minimum = 1;
    double maximum = 0;
    int nonfinite = 0;
    int outside = 0;
    int alphaError = 0;
    int intersection = 0;
    int combined = 0;
    for (int i = 0; i < w * h; ++i) {
        for (int k = 0; k < 4; ++k) {
            float value = pixels[size_t(i) * 4 + k];
            if (!std::isfinite(value)) {
                ++nonfinite;
                continue;
            }
            if (k == 3) {
                if (std::abs(value - 1) > 1e-6f) {
                    ++alphaError;
                }
                continue;
            }
            minimum = std::min(minimum, double(value));
            maximum = std::max(maximum, double(value));
            if (value < -1e-6f || value > 1.000001f) {
                ++outside;
            }
            double expected = double((truth[i] >> (16 - 8 * k)) & 255) / 255;
            double delta = value - expected;
            absolute += std::abs(delta);
            error += delta * delta;
            sum += value;
        }
        float red = pixels[size_t(i) * 4];
        float green = pixels[size_t(i) * 4 + 1];
        bool predicted = red > 0.6f && green > 0.3f;
        bool expected = ((truth[i] >> 16) & 255) > 153 && ((truth[i] >> 8) & 255) > 76;
        if (predicted && expected) {
            ++intersection;
        }
        if (predicted || expected) {
            ++combined;
        }
        if (expected) {
            expectedWeight += 1;
            expectedCenter += i % w + 0.5;
        }
        if (predicted) {
            weight += 1;
            center += i % w + 0.5;
        }
    }
    double n = double(w) * h * 3;
    Json psnr = nullptr;
    if (error > 0 && nonfinite == 0) {
        psnr = 10 * std::log10(n / error);
    }
    Json centroid = nullptr;
    if (weight > 0) {
        centroid = center / weight;
    }
    Json expectedCentroid = nullptr;
    Json centroidError = nullptr;
    Json centroidAbsoluteError = nullptr;
    if (expectedWeight > 0) {
        expectedCentroid = expectedCenter / expectedWeight;
        if (weight > 0) {
            double delta = center / weight - expectedCenter / expectedWeight;
            centroidError = delta;
            centroidAbsoluteError = std::abs(delta);
        }
    }
    Json iou = nullptr;
    if (combined > 0) {
        iou = double(intersection) / combined;
    }
    return Json{{"nonfinite", nonfinite}, {"outside_0_1", outside}, {"alpha_error", alphaError},
                 {"minimum", minimum}, {"maximum", maximum}, {"mean_rgb", sum / n},
                 {"all_black", maximum <= 1e-6}, {"mae", absolute / n}, {"psnr_db", psnr},
                 {"exact_truth", error == 0 && nonfinite == 0}, {"mask_iou", iou}, {"centroid_x", centroid},
                 {"expected_centroid_x", expectedCentroid}, {"centroid_error_px", centroidError},
                 {"centroid_abs_error_px", centroidAbsoluteError}};
}

// FP16 被两个一组存入 float 槽；不能把槽的 32 位原码直接当作浮点数检查。
static Json rife426QualityMaps(ID3D11Device *d, ID3D11DeviceContext *ctx, const Network &net) {
    com_ptr<ID3D11Resource> source;
    net.arena->GetResource(source.put());
    int n = net.width * net.height;
    UINT begin = UINT(net.render.a) * 8;
    UINT end = UINT(net.render.b + 3 * n) * 8;
    com_ptr<ID3D11Buffer> staging;
    D3D11_BUFFER_DESC desc{};
    desc.ByteWidth = end - begin;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(d->CreateBuffer(&desc, nullptr, staging.put()));
    D3D11_BOX box{begin, 0, 0, end, 1, 1};
    ctx->CopySubresourceRegion(staging.get(), 0, 0, 0, 0, source.get(), 0, &box);
    D3D11_MAPPED_SUBRESOURCE data{};
    check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
    auto values = static_cast<const uint16_t *>(data.pData);
    int nonfinite = 0;
    for (UINT i = 0; i < desc.ByteWidth / 2; ++i) {
        if ((values[i] & 0x7c00) == 0x7c00) {
            ++nonfinite;
        }
    }
    ctx->Unmap(staging.get(), 0);
    return Json{{"fp16_values", desc.ByteWidth / 2}, {"nonfinite", nonfinite},
                 {"scope", "final flow and three mask groups only; not all hidden activations"}};
}

int testConvolutionCandidate(int mode) {
    int w = 1280;
    int h = 720;
    wchar_t directory[32768]{};
    DWORD length = GetEnvironmentVariableW(L"CHIHAYA_QUALITY_DIR", directory, 32768);
    if (!length || length >= 32768 || fs::exists(directory)) {
        throw std::runtime_error("Lite quality requires a new CHIHAYA_QUALITY_DIR");
    }
    fs::path output = directory;
    fs::create_directories(output);
    std::ofstream file(output / "results.jsonl");
    auto emit = [&](Json row) {
        file << row.dump() << '\n';
        file.flush();
        if (!file) {
            throw std::runtime_error("Cannot write Lite quality report");
        }
        std::cout << row.dump() << std::endl;
    };
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
    auto device = d.as<IDXGIDevice>();
    com_ptr<IDXGIAdapter> adapter;
    check(device->GetAdapter(adapter.put()));
    DXGI_ADAPTER_DESC1 gpu{};
    check(adapter.as<IDXGIAdapter1>()->GetDesc1(&gpu));
    if (gpu.VendorId != 0x10de || gpu.DeviceId != 0x2f04) {
        throw std::runtime_error("Lite candidate requires the verified RTX 5070");
    }
    const char *model = "fsfg-lite";
    const char *backend = "dx11";
    if (mode == 2 || mode == 5 || mode == 6 || mode == 7) {
        model = "fsfg-base";
    } else if (mode == 3) {
        backend = "dx11-enhanced";
    } else if (mode == 4) {
        backend = "dx12";
    } else if (mode == 8) {
        model = "fsfg-pro";
        backend = "dx12";
    }
    Config c(Json{{"fg", true}, {"model", model}, {"renderer", backend},
                  {"internal", 240}, {"factor", 2}, {"fast", true}, {"linear", true},
                  {"static_hud", true}, {"anchor", "contours"}, {"contrail", "off"},
                  {"pin", true}, {"autotune", false}, {"adaptive", false},
                  {"hdr", false}, {"native_hdr", false}});
    c.implementationStandard = 2147483647;
    c.plusOptimizations = false;
    int selected = liteCo8Kernel;
    int expectedNodes = 6;
    const wchar_t *option = L"CHIHAYA_LITE_DX11_CO8";
    const char *name = "co8";
    if (mode == 1) {
        selected = liteSpatialKernel;
        expectedNodes = 17;
        option = L"CHIHAYA_LITE_DX11_SPATIAL";
        name = "spatial";
    } else if (mode == 2) {
        selected = baseX8Kernel;
        expectedNodes = 26;
        option = L"CHIHAYA_BASE_DX11_X8_NORMAL";
        name = "base-x8";
    } else if (mode == 3) {
        selected = liteEnhancedKernel;
        expectedNodes = 17;
        option = L"CHIHAYA_LITE_ENHANCED_SPATIAL";
        name = "enhanced-spatial";
    } else if (mode == 4) {
        selected = liteDx12Kernel;
        expectedNodes = 17;
        option = L"CHIHAYA_LITE_DX12_SPATIAL";
        name = "dx12-spatial";
    } else if (mode == 5) {
        selected = baseDirectLdsKernel;
        expectedNodes = 26;
        option = L"CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL";
        name = "base-direct-lds";
    } else if (mode == 6) {
        selected = baseDirectLds2dKernel;
        expectedNodes = 26;
        option = L"CHIHAYA_BASE_DX11_DIRECT_LDS_2D_NORMAL";
        name = "base-direct-lds-2d";
    } else if (mode == 7) {
        selected = baseDirectLdsRowsKernel;
        expectedNodes = 26;
        option = L"CHIHAYA_BASE_DX11_DIRECT_LDS_ROWS_NORMAL";
        name = "base-direct-lds-rows";
    } else if (mode == 8) {
        selected = proDirectLds2dKernel;
        expectedNodes = 30;
        option = L"CHIHAYA_PRO_DX12_DIRECT_LDS_2D_NORMAL";
        name = "pro-direct-lds-2d";
    }
    // 两图只差当次新候选；另一候选固定关闭，不进入已达标 Plus 或其他模型。
    if (!SetEnvironmentVariableW(L"CHIHAYA_LITE_DX11_CO8", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_LITE_DX11_SPATIAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_BASE_DX11_X8_NORMAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_LITE_ENHANCED_SPATIAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_LITE_DX12_SPATIAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_BASE_DX11_DIRECT_LDS_NORMAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_BASE_DX11_DIRECT_LDS_2D_NORMAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_BASE_DX11_DIRECT_LDS_ROWS_NORMAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_PRO_DX12_DIRECT_LDS_2D_NORMAL", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_PRO_720P_TILE", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_PRO_720P_PLUS", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_PRO_720P_FLOW", L"0")) {
        throw std::runtime_error("Cannot isolate Lite candidate");
    }
    if (!SetEnvironmentVariableW(option, L"0")) {
        throw std::runtime_error("Cannot select stable Lite control");
    }
    auto stable = loadNetwork(d.get(), w, h, c, &gpu);
    if (!SetEnvironmentVariableW(option, L"1")) {
        throw std::runtime_error("Cannot select Lite candidate");
    }
    auto candidate = loadNetwork(d.get(), w, h, c, &gpu);
    int nodes = 0;
    int oldNodes = 0;
    for (const auto &step : stable.plan) {
        if (step.shader == selected) {
            ++oldNodes;
        }
    }
    for (const auto &step : candidate.plan) {
        if (step.shader == selected) {
            ++nodes;
        }
    }
    emit(Json{{"kind", "scope"}, {"model", c.model}, {"renderer", c.renderer},
               {"gpu", utf8(gpu.Description)}, {"w", w}, {"h", h}, {"factor", 2},
               {"internal_w", candidate.width}, {"internal_h", candidate.height},
               {"weight_hash", candidate.weightHash}, {"plus", false},
               {"stable_weight_hash", stable.weightHash},
               {"candidate", name}, {"stable_candidate_nodes", oldNodes}, {"candidate_nodes", nodes},
               {"max_abs_limit", 0.00001}, {"models_executed", Json::array({c.model})},
               {"scope", "three synthetic midpoints; no player-experience or performance verdict"}});
    int differentWeights = stable.weightHash != candidate.weightHash;
    if (mode == 5 || mode == 6 || mode == 7 || mode == 8) {
        // 新 pack 只附加重排副本，canonical hash 必然变化；原始三文件仍由准入逐项核验。
        if (!SetEnvironmentVariableW(option, L"0")) {
            throw std::runtime_error("Cannot select original Base weights");
        }
        auto original = loadNetwork(nullptr, w, h, c, &gpu);
        if (!SetEnvironmentVariableW(option, L"1")) {
            throw std::runtime_error("Cannot select packed Base weights");
        }
        auto packed = loadNetwork(nullptr, w, h, c, &gpu);
        differentWeights = packed.rawWeights.size() <= original.rawWeights.size();
        if (!differentWeights) {
            differentWeights = std::memcmp(original.rawWeights.data(), packed.rawWeights.data(),
                                            original.rawWeights.size() * sizeof(float)) != 0;
        }
        emit(Json{{"kind", "pack-prefix"}, {"original_floats", original.rawWeights.size()},
                  {"packed_floats", packed.rawWeights.size()}, {"original_unchanged", !differentWeights}});
    }
    if (oldNodes != 0 || nodes != expectedNodes || stable.plan.size() != candidate.plan.size() ||
        differentWeights) {
        throw std::runtime_error("Lite candidate did not select the exact changed nodes");
    }
    auto a = image(d.get(), w, h);
    auto b = image(d.get(), w, h);
    auto result = image(d.get(), w, h, true, DXGI_FORMAT_R32G32B32A32_FLOAT);
    D3D11_TEXTURE2D_DESC desc{};
    result.texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = 0;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc, nullptr, staging.put()));
    auto s = pipeline(d.get(), c, w, h, w, h);
    bool valid = true;
    for (int scene = 0; scene < 3; ++scene) {
        auto first = rife426QualityPixels(w, h, scene, 0);
        auto second = rife426QualityPixels(w, h, scene, 16);
        ctx->UpdateSubresource(a.texture.get(), 0, nullptr, first.data(), w * 4, 0);
        ctx->UpdateSubresource(b.texture.get(), 0, nullptr, second.data(), w * 4, 0);
        resetHud(ctx.get(), stable);
        resetHud(ctx.get(), candidate);
        stable.previousPair = false;
        candidate.previousPair = false;
        interpolate(ctx.get(), stable, a.view.get(), b.view.get(), s.vs.get(),
                    result.target.get(), w, h, 1, 2);
        auto expected = rife426QualityRead(ctx.get(), result.texture.get(), staging.get(), w, h);
        interpolate(ctx.get(), candidate, a.view.get(), b.view.get(), s.vs.get(),
                    result.target.get(), w, h, 1, 2);
        auto actual = rife426QualityRead(ctx.get(), result.texture.get(), staging.get(), w, h);
        int nonfinite = 0;
        int outside = 0;
        int alpha = 0;
        double maximum = 0;
        double sum = 0;
        for (size_t i = 0; i < actual.size(); ++i) {
            if (!std::isfinite(actual[i]) || !std::isfinite(expected[i])) {
                ++nonfinite;
                continue;
            }
            double error = std::abs(double(actual[i]) - expected[i]);
            maximum = std::max(maximum, error);
            sum += error;
            if (actual[i] < -0.000001f || actual[i] > 1.000001f) {
                ++outside;
            }
            if (i % 4 == 3 && std::abs(actual[i] - 1) > 0.000001f) {
                ++alpha;
            }
        }
        bool ok = nonfinite == 0 && outside == 0 && alpha == 0 && maximum <= 0.00001;
        valid = valid && ok;
        emit(Json{{"kind", "frame"}, {"scene", scene}, {"max_abs", maximum},
                   {"mean_abs", sum / actual.size()}, {"nonfinite", nonfinite},
                   {"outside", outside}, {"alpha_errors", alpha}, {"pass", ok}});
        rife426QualityImage(output / ("stable-" + std::to_string(scene) + ".ppm"), expected, w, h);
        rife426QualityImage(output / ("candidate-" + std::to_string(scene) + ".ppm"), actual, w, h);
    }
    emit(Json{{"kind", "summary"}, {"pass", valid}, {"frames", 3},
               {"plus_executed", false}, {"other_models_executed", false},
               {"performance_measured", false}});
    if (!valid) {
        return 106;
    }
    return 0;
}

int testRife426Quality(int sceneOnly) {
    int w = 256;
    int h = 192;
    wchar_t exe[32768]{};
    DWORD size = GetModuleFileNameW(nullptr, exe, 32768);
    if (!size || size >= 32768) {
        throw std::runtime_error("Cannot resolve RIFE quality executable");
    }
    auto root = fs::path(exe).parent_path();
    auto weights = root / "models/rife-v4.26/weights.bin";
    auto manifest = root / "models/rife-v4.26/manifest.json";
    if (!fs::exists(weights) || !fs::exists(manifest)) {
        throw std::runtime_error("RIFE v4.26 weights/manifest are required; no model fallback");
    }
    wchar_t directory[32768]{};
    fs::path output = root / "quality-rife426" / std::to_string(GetCurrentProcessId());
    DWORD length = GetEnvironmentVariableW(L"CHIHAYA_QUALITY_DIR", directory, 32768);
    if (length > 0 && length < 32768) {
        output = directory;
    }
    if (fs::exists(output)) {
        throw std::runtime_error("RIFE quality output directory must be new");
    }
    fs::create_directories(output);
    std::ofstream report(output / "results.jsonl");
    auto emit = [&](Json row) {
        report << row.dump() << '\n';
        report.flush();
        if (!report) {
            throw std::runtime_error("Cannot write RIFE quality report");
        }
        std::cout << row.dump() << std::endl;
    };
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, d.put(), nullptr, ctx.put()));
    auto device = d.as<IDXGIDevice>();
    com_ptr<IDXGIAdapter> adapter;
    check(device->GetAdapter(adapter.put()));
    DXGI_ADAPTER_DESC1 gpu{};
    check(adapter.as<IDXGIAdapter1>()->GetDesc1(&gpu));
    if (sceneOnly > 0) {
        const char *selector = "preview-default-uint";
        wchar_t choice[2]{};
        DWORD choiceLength = GetEnvironmentVariableW(L"CHIHAYA_RIFE426_SCENE_UINT", choice, 2);
        if (choiceLength == 1 && choice[0] == L'0') {
            selector = "explicit-legacy";
        }
        if (choiceLength == 1 && choice[0] == L'1') {
            selector = "explicit-uint";
        }
        emit(Json{{"kind", "scope"}, {"model", "rife-v4.26"}, {"renderer", "dx11"},
                   {"gpu", utf8(gpu.Description)}, {"vendor", gpu.VendorId}, {"device", gpu.DeviceId},
                   {"scene_only", true}, {"scene_rounding_only", sceneOnly == 2},
                   {"oracle", "D3D f32tof16 round-to-zero; positive normal UNORM8 or zero"},
                   {"implementation_standard", 2147483647},
                   {"manifest_sha256", rife426QualityHash(manifest)}, {"weights_sha256", rife426QualityHash(weights)},
                   {"quality_verdict", "scene UINT transport correctness only; no interpolation or image-quality verdict"}});
        bool valid = true;
        for (int shape = 0; shape < 2; ++shape) {
            int factor = 4;
            if (shape == 1) {
                w = 1280;
                h = 720;
                factor = 2;
            }
            auto a = image(d.get(), w, h);
            auto b = image(d.get(), w, h);
            std::vector<UINT> black(w * h, 0xff000000u);
            ctx->UpdateSubresource(a.texture.get(), 0, nullptr, black.data(), w * 4, 0);
            for (int mode = 0; mode < 2; ++mode) {
                Config c(Json{{"fg", true}, {"model", "rife-v4.26"}, {"renderer", "dx11"}, {"internal", 1},
                              {"factor", factor}, {"scene", true}, {"autotune", false}, {"static_hud", false},
                              {"contrail", "off"}, {"linear", false}, {"hdr", false},
                              {"native_hdr", false}, {"adaptive", false}});
                c.implementationStandard = 2147483647;
                c.plusOptimizations = mode != 0;
                auto net = loadNetwork(d.get(), w, h, c, &gpu);
                const GUID tag{0x56460261, 0x820a, 0x4535, {0x97, 0xac, 0x41, 0x2e, 0x83, 0x42, 0x22, 0x01}};
                char name[64] = "rifeDiff";
                UINT length = sizeof name;
                if (FAILED(net.detector[0]->GetPrivateData(tag, &length, name))) {
                    std::copy_n("rifeDiff", 9, name);
                }
                D3D11_BUFFER_DESC stats{};
                net.stats->GetDesc(&stats);
                bool selected = std::string(name) == "rife426DiffUint";
                valid = valid && selected && stats.StructureByteStride == 4;
                emit(Json{{"kind", "dispatch"}, {"plus", c.plusOptimizations}, {"w", w}, {"h", h}, {"factor", factor},
                           {"internal_w", net.width}, {"internal_h", net.height}, {"detector", name},
                           {"selector", selector}, {"candidate_selected", selected},
                           {"weight_hash", net.weightHash}, {"uav_stride_bytes", stats.StructureByteStride}});
                const int levels[] = {0, 255, 1, 71, 72};
                for (int level : levels) {
                    if (sceneOnly == 2 && level != 72) {
                        continue;
                    }
                    UINT color = 0xff000000u | UINT(level) | (UINT(level) << 8) | (UINT(level) << 16);
                    std::vector<UINT> pixels(w * h, color);
                    ctx->UpdateSubresource(b.texture.get(), 0, nullptr, pixels.data(), w * 4, 0);
                    bool cut = sceneCut(ctx.get(), net, a.view.get(), b.view.get(), 1000);
                    D3D11_MAPPED_SUBRESOURCE mapped{};
                    check(ctx->Map(net.readback.get(), 0, D3D11_MAP_READ, 0, &mapped));
                    UINT observed = *static_cast<const UINT *>(mapped.pData);
                    ctx->Unmap(net.readback.get(), 0);
                    // D3D f32tof16 向零舍入；本例正 UNORM8 非零值都在 half 正规范围。
                    // 23 位尾数截去低 13 位，随后 256 项相等二进制数的树形求和无舍入误差。
                    float value = float(level) / 255;
                    UINT bits = std::bit_cast<UINT>(value);
                    value = std::bit_cast<float>(bits & 0xffffe000u);
                    UINT expected = UINT(value * 1000000.f);
                    bool expectedCut = expected > 280000;
                    bool ok = observed == expected && cut == expectedCut && net.mean == observed / 1000000.;
                    valid = valid && ok;
                    emit(Json{{"kind", "scene_case"}, {"plus", c.plusOptimizations}, {"w", w}, {"h", h},
                               {"factor", factor}, {"gray_unorm8", level}, {"expected_uint", expected},
                               {"observed_uint", observed}, {"expected_cut", expectedCut}, {"observed_cut", cut},
                               {"mean", net.mean}, {"pass", ok}});
                }
            }
        }
        emit(Json{{"kind", "summary"}, {"scene_transport_pass", valid}, {"frames", 0},
                   {"models_executed", Json::array({"rife-v4.26"})}, {"performance_measured", false}});
        if (!valid) {
            return 105;
        }
        return 0;
    }
    emit(Json{{"kind", "scope"}, {"model", "rife-v4.26"}, {"renderer", "dx11"},
               {"gpu", utf8(gpu.Description)}, {"vendor", gpu.VendorId}, {"device", gpu.DeviceId},
               {"w", w}, {"h", h}, {"factor", 4}, {"output_format", "R32G32B32A32_FLOAT"},
               {"production_color", "sRGB encoded SDR UNORM inputs; unchanged rifeGenerate saturates RGB"},
               {"manifest_sha256", rife426QualityHash(manifest)}, {"weights_sha256", rife426QualityHash(weights)},
               {"quality_verdict", "synthetic diagnostics only; no calibrated image-quality threshold"}});
    auto a = image(d.get(), w, h);
    auto b = image(d.get(), w, h);
    auto result = image(d.get(), w, h, true, DXGI_FORMAT_R32G32B32A32_FLOAT);
    D3D11_TEXTURE2D_DESC desc{};
    result.texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.BindFlags = 0;
    com_ptr<ID3D11Texture2D> staging;
    check(d->CreateTexture2D(&desc, nullptr, staging.put()));
    bool valid = true;
    std::vector<std::vector<float>> ordinary;
    for (int mode = 0; mode < 2; ++mode) {
        Config c(Json{{"fg", true}, {"model", "rife-v4.26"}, {"renderer", "dx11"}, {"internal", 1},
                      {"factor", 4}, {"scene", true}, {"autotune", false}, {"static_hud", false},
                      {"contrail", "off"}, {"linear", false}});
        c.implementationStandard = 2147483647;
        c.plusOptimizations = mode != 0;
        auto net = loadNetwork(d.get(), w, h, c, &gpu);
        auto fresh = loadNetwork(d.get(), w, h, c, &gpu);
        auto s = pipeline(d.get(), c, w, h, w, h);
        if (!net.rife || net.model != "rife-v4.26" || net.width != w || net.height != h) {
            throw std::runtime_error("Unexpected RIFE v4.26 dispatch");
        }
        emit(Json{{"kind", "dispatch"}, {"plus", c.plusOptimizations}, {"model", net.model},
                   {"weight_hash", net.weightHash}, {"plus_nodes", net.plusNodes}, {"carry", net.rifeCarry},
                   {"plan_nodes", net.plan.size()}, {"carried_nodes", net.carried.size()},
                   {"arena_bytes", net.arenaBytes}, {"internal_w", net.width}, {"internal_h", net.height}});
        for (int scene = 0; scene < 3; ++scene) {
            auto first = rife426QualityPixels(w, h, scene, 0);
            auto second = rife426QualityPixels(w, h, scene, 16);
            ctx->UpdateSubresource(a.texture.get(), 0, nullptr, first.data(), w * 4, 0);
            ctx->UpdateSubresource(b.texture.get(), 0, nullptr, second.data(), w * 4, 0);
            net.previousPair = false;
            for (int phase = 1; phase < 4; ++phase) {
                interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(),
                            w, h, phase, 4);
                auto pixels = rife426QualityRead(ctx.get(), result.texture.get(), staging.get(), w, h);
                auto truth = rife426QualityPixels(w, h, scene, 4 * phase);
                Json metrics = rife426QualityMetrics(pixels, truth, w, h);
                Json maps = rife426QualityMaps(d.get(), ctx.get(), net);
                bool ok = metrics["nonfinite"] == 0 && metrics["outside_0_1"] == 0 &&
                          metrics["alpha_error"] == 0 && !metrics["all_black"].get<bool>() &&
                          maps["nonfinite"] == 0;
                valid = valid && ok;
                auto name = std::format("mode{}-scene{}-phase{}.ppm", mode, scene, phase);
                rife426QualityImage(output / name, pixels, w, h);
                Json difference = nullptr;
                int index = scene * 3 + phase - 1;
                if (mode == 0) {
                    ordinary.push_back(pixels);
                } else {
                    double maximum = 0;
                    for (size_t i = 0; i < pixels.size(); ++i) {
                        maximum = std::max(maximum, std::abs(double(pixels[i]) - ordinary[index][i]));
                    }
                    difference = maximum;
                }
                emit(Json{{"kind", "frame"}, {"plus", c.plusOptimizations}, {"scene", scene}, {"phase", phase},
                           {"metrics", metrics}, {"final_maps", maps}, {"numeric_pass", ok},
                           {"max_difference_from_ordinary", difference}, {"image", name},
                           {"float_sha256", sha256(std::string_view(reinterpret_cast<const char *>(pixels.data()),
                                                                    pixels.size() * sizeof(float)))}});
            }
            net.previousPair = true;
        }
        // 旧场景运行两对后，使上一帧复用失效；与全新图比较同一新场景的三个相位。
        for (int pair = 0; pair < 2; ++pair) {
            auto first = rife426QualityPixels(w, h, 1, 16 * pair);
            auto second = rife426QualityPixels(w, h, 1, 16 * (pair + 1));
            ctx->UpdateSubresource(a.texture.get(), 0, nullptr, first.data(), w * 4, 0);
            ctx->UpdateSubresource(b.texture.get(), 0, nullptr, second.data(), w * 4, 0);
            interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, 1, 4);
            net.previousPair = true;
        }
        std::vector<UINT> black(w * h, 0xff000000u);
        std::vector<UINT> white(w * h, 0xffffffffu);
        ctx->UpdateSubresource(a.texture.get(), 0, nullptr, black.data(), w * 4, 0);
        ctx->UpdateSubresource(b.texture.get(), 0, nullptr, white.data(), w * 4, 0);
        bool cut = sceneCut(ctx.get(), net, a.view.get(), b.view.get(), 1000);
        bool still = sceneCut(ctx.get(), net, a.view.get(), a.view.get(), 1000);
        valid = valid && cut && !still;
        emit(Json{{"kind", "scene_detector"}, {"plus", c.plusOptimizations},
                   {"black_to_white_cut", cut}, {"identical_cut", still}});
        auto first = rife426QualityPixels(w, h, 2, 0);
        auto second = rife426QualityPixels(w, h, 2, 16);
        ctx->UpdateSubresource(a.texture.get(), 0, nullptr, first.data(), w * 4, 0);
        ctx->UpdateSubresource(b.texture.get(), 0, nullptr, second.data(), w * 4, 0);
        net.previousPair = false;
        for (int phase = 1; phase < 4; ++phase) {
            interpolate(ctx.get(), fresh, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, phase, 4);
            auto expected = rife426QualityRead(ctx.get(), result.texture.get(), staging.get(), w, h);
            interpolate(ctx.get(), net, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, phase, 4);
            auto actual = rife426QualityRead(ctx.get(), result.texture.get(), staging.get(), w, h);
            bool same = std::memcmp(expected.data(), actual.data(), expected.size() * sizeof(float)) == 0;
            valid = valid && same;
            emit(Json{{"kind", "history_reset"}, {"plus", c.plusOptimizations}, {"phase", phase},
                       {"bit_identical_to_fresh", same}, {"reset", "previousPair=false"}});
        }
    }
    emit(Json{{"kind", "summary"}, {"numeric_and_reset_pass", valid}, {"frames", 18},
               {"models_executed", Json::array({"rife-v4.26"})}, {"performance_measured", false},
               {"other_backends_tested", false}});
    if (!valid) {
        return 105;
    }
    return 0;
}
} // namespace chihaya
