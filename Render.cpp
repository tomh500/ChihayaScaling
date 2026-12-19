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
#include "Overlay.h"
#include "Transfer.h"
#include "Monitor.h"
#include <numeric>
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

namespace chihaya {
namespace {
using winrt::com_ptr;
namespace capture = winrt::Windows::Graphics::Capture;
namespace dx = winrt::Windows::Graphics::DirectX;
using Clock = std::chrono::steady_clock;
constexpr auto bgra = DXGI_FORMAT_B8G8R8A8_UNORM;

void check(HRESULT hr, const char* error = "engine.gpuError") {
    if (FAILED(hr)) {
        throw std::runtime_error(error);
    }
}

// Three timestamps separate motion estimation from the first generated frame.
// Query results arrive later. Never stall capture for timing data.
struct FrameTime {
    com_ptr<ID3D11Query> clock, begin, split, end;
    bool pending = false;
};
struct Meter {
    FrameTime slots[6];
    double pair = 0, mid = 0;
};
static FrameTime* sampleGpu(Meter& m, ID3D11Device* device, ID3D11DeviceContext* ctx) {
    FrameTime* free = nullptr;
    constexpr UINT flags = D3D11_ASYNC_GETDATA_DONOTFLUSH;
    for (auto& q : m.slots) {
        if (q.pending) {
            D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock{};
            UINT64 a = 0, b = 0, c = 0;
            auto ready = ctx->GetData(q.clock.get(), &clock, sizeof clock, flags);
            if (ready == S_FALSE) {
                continue;
            }
            q.pending = false;
            if (ready == S_OK && !clock.Disjoint && clock.Frequency &&
                ctx->GetData(q.begin.get(), &a, sizeof a, flags) == S_OK &&
                ctx->GetData(q.split.get(), &b, sizeof b, flags) == S_OK &&
                ctx->GetData(q.end.get(), &c, sizeof c, flags) == S_OK && a < b && b < c) {
                auto smooth = [&](double& old, UINT64 delta) {
                    double v = 1000.0 * delta / clock.Frequency;
                    if (old) {
                        old = 0.8 * old + 0.2 * v;
                    } else {
                        old = v;
                    }
                };
                smooth(m.pair, b - a);
                smooth(m.mid, c - b);
            }
        }
        if (!free) {
            free = &q;
        }
    }
    if (!free) {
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
Image image(ID3D11Device* d, int w, int h, bool output = false, DXGI_FORMAT format = bgra) {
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

com_ptr<ID3DBlob> compile(const char* entry, const char* target = "ps_5_0") {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_SHADER), RT_RCDATA);
    auto code = LockResource(LoadResource(nullptr, res));
    com_ptr<ID3DBlob> blob, errors;
    auto hr = D3DCompile(code, SizeofResource(nullptr, res), "Scaling.hlsl", nullptr, nullptr, entry, target,
                         D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob.put(), errors.put());
    if (errors) {
        OutputDebugStringA(static_cast<const char*>(errors->GetBufferPointer()));
    }
    check(hr);
    return blob;
}

struct Pass {
    com_ptr<ID3D11PixelShader> ps;
    com_ptr<ID3D11Buffer> options;
};
Pass makePass(ID3D11Device* d, const char* entry, int w, int h, float strength) {
    Pass pass;
    auto blob = compile(entry);
    check(d->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, pass.ps.put()));
    float values[] = {float(w), float(h), strength, 0};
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
Scaling pipeline(ID3D11Device* d, const Config& c, int w, int h, int ow, int oh) {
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
        s.temp = image(d, tw, th, true);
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
    s.scale = makePass(d, c.scaleShader(), w, h, c.strength);
    return s;
}

void draw(ID3D11DeviceContext* ctx, const Scaling& s, const Image& src, const Image& dst) {
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(s.vs.get(), nullptr, 0);
    auto sampler = s.sampler.get();
    ctx->PSSetSamplers(0, 1, &sampler);
    auto blit = [&](const Pass& pass, const Image& a, const Image& b, float ratio) {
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
        ID3D11Buffer* buffers[] = {pass.options.get(), s.coefficients.get()};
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
    capture::GraphicsCaptureSession session{nullptr};
    com_ptr<IDXGIOutputDuplication> desktop;
    RECT bounds{};
    double pts = 0;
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
            if (pool) {
                pool.Close();
            }
        } catch (...) {
        }
    }
};

void openWgc(Capture& cap, HWND hwnd, ID3D11Device* d, const Config& c) {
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
    auto format = dx::DirectXPixelFormat::B8G8R8A8UIntNormalized;
    if (c.hdr) {
        format = dx::DirectXPixelFormat::R16G16B16A16Float;
    }
    cap.pool = capture::Direct3D11CaptureFramePool::CreateFreeThreaded(device, format, std::max(2, c.queue), size);
    cap.session = cap.pool.CreateCaptureSession(item);
    cap.session.IsCursorCaptureEnabled(c.cursor && !c.independent);
    // FluxScale requests every available frame. Older WGC versions have
    // no interval control and retain their system default.
    if (auto session = cap.session.try_as<capture::IGraphicsCaptureSession5>()) {
        try {
            session.MinUpdateInterval({});
        } catch (const winrt::hresult_error&) {
            // The optional interval hint can be rejected by the compositor.
        }
    }
    cap.session.StartCapture();
}

void openDesktop(Capture& cap, HWND hwnd, ID3D11Device* d, IDXGIOutput1* output, const Config& c) {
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
bool next(Capture& cap, HWND hwnd, ID3D11DeviceContext* ctx, int& skipped, HANDLE timer) {
    auto& a = cap.src;
    com_ptr<ID3D11Texture2D> frame;
    if (!cap.desktop) {
        auto f = cap.pool.TryGetNextFrame();
        if (!f) {
            waitMs(timer, 1);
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
        auto dest = a.texture.get();
        if (cap.hdr.texture) {
            dest = cap.hdr.texture.get();
        }
        if (a.w == cap.rawW && a.h == cap.rawH) {
            ctx->CopyResource(dest, frame.get());
        } else {
            UINT x = cap.crop.x, y = cap.crop.y;
            D3D11_BOX box{x, y, 0, x + a.w, y + a.h, 1};
            ctx->CopySubresourceRegion(dest, 0, 0, 0, 0, frame.get(), 0, &box);
        }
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
    auto hr = cap.desktop->AcquireNextFrame(8, &info, resource.put());
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
        return false;
    }
    check(hr, "engine.capture");
    struct Release {
        IDXGIOutputDuplication* output;
        ~Release() {
            output->ReleaseFrame();
        }
    } release{cap.desktop.get()};
    if (!info.LastPresentTime.QuadPart || GetForegroundWindow() != hwnd) {
        return false;
    }
    frame = resource.as<ID3D11Texture2D>();
    cap.pts = milliseconds(info.LastPresentTime.QuadPart);
    ctx->CopySubresourceRegion(a.texture.get(), 0, 0, 0, 0, frame.get(), 0, &box);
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
        auto src = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(data.pData) + row * data.RowPitch);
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
    auto write = [&](const void* p, DWORD length) {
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

void render(std::stop_token stop, Host& host, HWND hwnd, DWORD pid, const Config& c) {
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
            for (UINT i = 0;; ++i) {
                adapter = nullptr;
                check(factory->EnumAdapters1(i, adapter.put()), "engine.adapter");
                DXGI_ADAPTER_DESC1 info{};
                check(adapter->GetDesc1(&info));
                if (!(info.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) &&
                    c.gpu == std::format("{:04x}:{:04x}", info.VendorId, info.DeviceId)) {
                    break;
                }
            }
        }
    }
    DXGI_ADAPTER_DESC1 gpu{};
    check(adapter->GetDesc1(&gpu));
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
    auto format = bgra;
    Image* captured = &cap.src;
    if (c.hdr) {
        format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        captured = &cap.hdr;
    }
    auto& raw = *captured;
    auto* transferSource = &raw;
    auto* transferTarget = &remote;
    if (c.hdr) {
        transferTarget = &remoteHdr;
    }
    Scaling resize{};
    if (cross) {
        int w = raw.w, h = raw.h;
        if (c.limit && h > c.limit) {
            w = std::max(2, (w * c.limit / h) & ~1);
            h = c.limit;
            resized = image(source.get(), w, h, true, format);
            transferSource = &resized;
            resize = pipeline(source.get(), Config(Json::object()), raw.w, raw.h, w, h);
        }
        remote = image(d.get(), w, h, c.hdr);
        if (c.hdr) {
            remoteHdr = image(d.get(), w, h, false, DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        prepare(link, source.get(), d.get(), transferSource->texture.get(), c.transfer == 2);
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
    double hz = c.target;
    if (display.dmDisplayFrequency > 1) {
        hz = display.dmDisplayFrequency;
    }
    double target = c.target;
    if (c.followRefresh) {
        target = hz;
        if (c.vrr) {
            target -= 3;
        }
        target = std::max(24., target);
    }
    auto surfaceRequest = std::make_shared<Surface>();
    surfaceRequest->bounds = mi.rcMonitor;
    surfaceRequest->full = c.full;
    surfaceRequest->dxgi = c.dxgi;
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
    desc.Format = format;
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
    auto* input = &cap.src;
    auto* hdrInput = &cap.hdr;
    if (cross) {
        input = &remote;
        hdrInput = &remoteHdr;
    }
    auto& a = *input;
    bool native = c.renderer == "dx12";
    std::unique_ptr<Render12> output12;
#ifdef CHI_VULKAN
    std::unique_ptr<VulkanOutput> vk;
    com_ptr<ID3D11Texture2D> readback;
    if (c.renderer == "vulkan") {
        static const auto loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!loader || c.hdr) {
            throw std::runtime_error("engine.surface");
        }
        vk = std::make_unique<VulkanOutput>(nullptr, reinterpret_cast<uintptr_t>(outputWindow), dst.w, dst.h,
                                            !c.nosync && !c.vrr);
        dst = image(d.get(), dst.w, dst.h, true);
        D3D11_TEXTURE2D_DESC staging{};
        dst.texture->GetDesc(&staging);
        staging.Usage = D3D11_USAGE_STAGING;
        staging.BindFlags = staging.MiscFlags = 0;
        staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(d->CreateTexture2D(&staging, nullptr, readback.put()));
    } else
#endif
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
    if (c.hdr && !native) {
        pack.vs = unpack.vs = scaling.vs;
        pack.sampler = unpack.sampler = scaling.sampler;
        pack.scale = makePass(d.get(), "packHDR", a.w, a.h, 0);
        unpack.scale = makePass(d.get(), "unpackHDR", dst.w, dst.h, 0);
        encoded = image(d.get(), dst.w, dst.h, true);
    }
    ClipGuard clip;
    Overlay overlay;
    overlay.crop = cap.crop;
    if (!output12 && (c.osd || c.independent)) {
        overlay.shader = makePass(d.get(), "overlay", dst.w, dst.h, 0).ps;
        D3D11_BLEND_DESC blend{};
        auto& rt = blend.RenderTarget[0];
        rt.BlendEnable = TRUE;
        rt.SrcBlend = rt.SrcBlendAlpha = D3D11_BLEND_ONE;
        rt.DestBlend = rt.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        rt.BlendOp = rt.BlendOpAlpha = D3D11_BLEND_OP_ADD;
        rt.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        check(d->CreateBlendState(&blend, overlay.alpha.put()));
    }
    Meter meter;
    Governor gov;
    Config motion = c;
    if (motion.smart) {
        motion.internal = 360;
        if (a.h >= 480) {
            motion.internal = 480;
        }
    }
    int adjustments = 0, prevGenerated = 0, prevFrames = 0, prevDropped = 0;
    bool late = false;
    Network net;
    Image previous, middle;
    const char* computeApi = "D3D11";
    const char* presentApi = "D3D11";
    if (c.renderer == "vulkan") {
        presentApi = "Vulkan";
    } else if (output12) {
        presentApi = "D3D12";
    }
    if (native) {
        computeApi = "D3D12";
    }
    auto loadGraph = [&] {
        auto* networkDevice = d.get();
        if (native) {
            networkDevice = nullptr;
        }
        auto next = loadNetwork(networkDevice, a.w, a.h, motion);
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
    if (c.fg) {
        loadGraph();
        if (!native) {
            previous = image(d.get(), a.w, a.h, c.hdr);
            middle = image(d.get(), a.w, a.h, true);
        }
    }
    Usage usage;
    monitorGpu(usage, gpu.AdapterLuid);
    int interpolated = 0;
    Budget budget;
    Guard guard;
    int previousSkipped = 0, cuts = 0;
    double surface = 0, presentTime = 0;
    std::vector<double> captureAge;
    double last = 0, delay = 0, previousSubmit = 0, resumeAfter = 0;
    std::deque<double> intervals;
    bool havePair = false;
    int generated = 0, submitted = 0;
    int frames = 0, skipped = 0, count = 0, pacedFactor = 1;
    auto present = [&](const Image& frame) {
        if (output12) {
            if (!native) {
                output12->input(frame.texture.get());
            }
            output12->output(native && &frame == &middle, overlay, hwnd, host.hide);
        } else {
            if (c.hdr) {
                draw(ctx.get(), scaling, frame, encoded);
            } else {
                draw(ctx.get(), scaling, frame, dst);
            }
            if (c.hdr) {
                draw(ctx.get(), unpack, encoded, dst);
            }
            drawOverlay(d.get(), ctx.get(), overlay, c, hwnd, dst.target.get(), dst.w, dst.h, a.w, a.h, host.hide);
        }
        double begin = milliseconds();
#ifdef CHI_VULKAN
        if (vk) {
            ctx->CopyResource(readback.get(), dst.texture.get());
            D3D11_MAPPED_SUBRESOURCE data{};
            check(ctx->Map(readback.get(), 0, D3D11_MAP_READ, 0, &data));
            try {
                vk->present(data.pData, data.RowPitch, false);
            } catch (...) {
                ctx->Unmap(readback.get(), 0);
                throw;
            }
            ctx->Unmap(readback.get(), 0);
        }
#endif
        if (chain) {
            UINT flags = 0;
            if (desc.Flags) {
                flags = DXGI_PRESENT_ALLOW_TEARING;
            }
            check(chain->Present(UINT(!c.nosync && !c.vrr), flags), "engine.surface");
        }
        double current = milliseconds();
        surface = std::max(surface, current - begin);
        presentTime += current - begin;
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
    double displayMs = 0, lastArrival = 0;
    DXGI_FRAME_STATISTICS previousStats{};
    auto inactive = [&] {
        return host.pause || IsIconic(hwnd) || ((c.full || c.dxgi) && GetForegroundWindow() != hwnd);
    };
    while (!stop.stop_requested() && alive(hwnd, pid) && !surfaceRequest->closed) {
        if (inactive()) {
            focus = Clock::now();
            if (!paused || manual != host.pause.load()) {
                surfaceRequest->visible = false;
                clip.restore();
                paused = true;
                visible = false;
                manual = host.pause.load();
                publish(host, {{"state", "paused"}, {"manual", manual}, {"frames", frames}});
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
            resetHistory();
            havePair = false;
            previousSubmit = 0;
            intervals.clear();
            captureAge.clear();
            presentTime = 0;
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
            meter = {};
            count = 0;
            publish(host, {{"state", "resuming"}});
        }
        // Desktop duplication can legitimately stay idle until a desktop change.
        if (!c.dxgi && Clock::now() - lastFrame >= std::chrono::seconds(10)) {
            throw std::runtime_error("engine.noFrames");
        }
        if (!next(cap, hwnd, captureCtx.get(), skipped, timer.get())) {
            continue;
        }
        lastFrame = Clock::now();
        if (inactive() || stop.stop_requested()) {
            continue;
        }
        // Drop frames buffered before pause, as in FluxScale's resume_after check.
        if (cap.pts < resumeAfter) {
            ++skipped;
            continue;
        }
        if (c.adaptive && last && cap.pts < last + 950. / target) {
            ++skipped;
            ++previousSkipped; // Intentional throttling is not a capture drop.
            continue;
        }
        if (!visible) {
            start = lastFrame;
        }
        if (c.clip && c.full) {
            clip.apply(hwnd);
        }
        if (cross) {
            if (resized.texture) {
                draw(captureCtx.get(), resize, raw, resized);
            }
            transferFrame(link, captureCtx.get(), ctx.get(), transferSource->texture.get(),
                          transferTarget->texture.get());
        }
        if (native && !c.captureOnly) {
            if (c.hdr) {
                output12->input(hdrInput->texture.get());
            } else {
                output12->input(a.texture.get());
            }
        } else if (!native && c.hdr) {
            draw(ctx.get(), pack, *hdrInput, a);
        }
        auto now = Clock::now();
        double dt = cap.pts - last;
        last = cap.pts;
        int dropped = skipped - previousSkipped;
        previousSkipped = skipped;
        double arrival = milliseconds();
        double age = std::max(0., arrival - cap.pts);
        if (c.fg && (!havePair || !(dt >= 1 && dt <= 150))) {
            if (havePair) {
                resetHistory();
            }
            havePair = false;
            guard.resetTiming();
            budget.credit = 0;
            cadence = {};
            previousStats = {};
            displayMs = 0;
        }
        double tolerance = 1.4;
        if (c.responsive) {
            tolerance = 1.;
        }
        double period = guard.sample(dt, dropped) * tolerance;
        double slept = 0;
        int before = generated;
        surface = 0;
        if (c.fg && havePair) {
            int factor = c.factor;
            if (c.pacer) {
                bool changed = cadence.push(dt / (1. + dropped), arrival - lastArrival);
                // Use refresh counts, since two presents may span many display ticks.
                DXGI_FRAME_STATISTICS stats{};
                if (chain && SUCCEEDED(chain->GetFrameStatistics(&stats))) {
                    auto ticks = stats.SyncQPCTime.QuadPart - previousStats.SyncQPCTime.QuadPart;
                    if (previousStats.SyncQPCTime.QuadPart && ticks > 0 &&
                        stats.SyncRefreshCount > previousStats.SyncRefreshCount) {
                        double ms = milliseconds(ticks) / (stats.SyncRefreshCount - previousStats.SyncRefreshCount);
                        if (ms > 0.9 && ms < 90) {
                            if (displayMs) {
                                ms = displayMs * 0.8 + ms * 0.2;
                            }
                            displayMs = ms;
                        }
                    }
                    previousStats = stats;
                } else {
                    previousStats = {};
                }
                factor = 1;
                if (!changed) {
                    factor = autoFactor(cadence.budgetMs(), displayMs, std::min(hz, target), meter.pair, meter.mid);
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
            if (factor > 1) {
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
            double interval = std::min(40., dt);
            if (dropped) {
                interval = std::min(interval, period);
            }
            double spread = 1.;
            double ageOffset = 0;
            if (c.responsive) {
                ageOffset = age;
                spread = 0.55;
                if (c.pacer) {
                    spread = 0.65;
                }
            }
            for (int i = 1; i < factor; ++i) {
                double due = interval * i * spread / factor;
                double work = std::chrono::duration<double, std::milli>(Clock::now() - now).count();
                if (i > 1 && work > due) {
                    continue;
                }
                if (work + age > period * 1.1) {
                    if (generated == before) {
                        ++guard.bypassed;
                    }
                    break;
                }
                FrameTime* query = nullptr;
                if (!native && i == 1) {
                    query = sampleGpu(meter, d.get(), ctx.get());
                }
                ID3D11Query* split = nullptr;
                if (query) {
                    split = query->split.get();
                }
                if (native) {
                    output12->generate(net, i, factor, meter.pair, meter.mid);
                } else {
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
                present(middle);
                ++generated;
                // Space phases within the source interval without accumulating delay.
                auto deadline = now + std::chrono::duration<double, std::milli>(due - ageOffset);
                double wait = milliseconds();
                waitMs(timer.get(), std::chrono::duration<double, std::milli>(deadline - Clock::now()).count());
                slept += milliseconds() - wait;
            }
        }
        if (inactive() || stop.stop_requested()) {
            continue;
        }
        if (!c.captureOnly) {
            present(a);
        }
        if (generated > before) {
            ++interpolated;
            double cost = std::chrono::duration<double, std::milli>(Clock::now() - now).count() - slept;
            guard.account(cost / tolerance, age / tolerance, surface / tolerance,
                          meter.pair + meter.mid * (generated - before));
            if (c.adaptive && !c.pacer) {
                budget.account(cost, dt, generated - before);
            }
        }
        captureAge.push_back(age);
        delay += std::max(0., milliseconds() - cap.pts);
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
            if (meter.pair > 0 && meter.mid > 0 && (extra || gov.shed)) {
                load = (meter.pair * inputs + meter.mid * std::max(inputs, extra)) / (seconds * 1000);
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
            double mean = 0;
            if (!sorted.empty()) {
                mean = std::accumulate(sorted.begin(), sorted.end(), 0.) / sorted.size();
            }
            size_t slow = (sorted.size() + 99) / 100;
            double low = 0;
            if (sorted.size() >= 100) {
                low = 1000. * slow / std::accumulate(sorted.begin(), sorted.begin() + slow, 0.);
            }
            const char* captureApi = "WGC";
            if (c.dxgi) {
                captureApi = "DXGI";
            }
            const char* path = captureApi;
            const char* transfer = "local";
            auto* captureName = gpu.Description;
            if (cross) {
                captureName = displayGpu.Description;
                if (link.direct) {
                    transfer = "d3d12";
                    path = "D3D12";
                } else {
                    transfer = "cpu";
                    path = "CPU";
                }
            }
            Json cursorDraws = nullptr;
            if (c.independent) {
                cursorDraws = overlay.draws;
            }
            std::sort(captureAge.begin(), captureAge.end());
            Json report = {{"state", "running"},
                           {"renderer", c.renderer},
                           {"requested_renderer", c.requestedRenderer},
                           {"plus_optimizations", c.plusOptimizations},
                           {"compute_api", computeApi},
                           {"present_api", presentApi},
                           {"capture_ms", std::accumulate(captureAge.begin(), captureAge.end(), 0.) / count},
                           {"p95_ms", captureAge[(95 * count - 1) / 100]},
                           {"surface_ms", presentTime / std::max(1, submitted)},
                           {"factor", double(submitted) / count},
                           {"capture_api", captureApi},
                           {"cursor_draws", cursorDraws},
                           {"transfer_path", path},
                           {"gpu_fallback", c.recovered},
                           {"hdr", c.hdr},
                           {"gpu_pair_ms", meter.pair},
                           {"gpu_mid_ms", meter.mid},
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
                           {"transfer", transfer},
                           {"recovered", c.recovered},
                           {"capture_gpu", utf8(captureName)},
                           {"cuts", cuts},
                           {"overload", std::exchange(guard.bypassed, 0)},
                           {"regions", c.regions.size()},
                           {"delay_ms", delay / count},
                           {"generated_fps", std::max(0, outputFps - fps)},
                           {"fps", fps},
                           {"output_fps", outputFps},
                           {"skipped", skipped},
                           {"gpu", utf8(gpu.Description)},
                           {"output_width", dst.w},
                           {"output_height", dst.h},
                           {"output_scale", fitScale(float(dst.w), float(dst.h), float(a.w), float(a.h), c.ratio)},
                           {"filter", c.filter}};
            report["scale_shader"] = c.scaleShader();
            report["pacer"] = nullptr;
            if (c.fg && c.pacer) {
                report["pacer"] = {{"factor", pacedFactor},
                                   {"source_ms", cadence.budgetMs()},
                                   {"pair_ms", meter.pair},
                                   {"mid_ms", meter.mid}};
            }
            report["generation"] = nullptr;
            if (c.fg) {
                const char* blend = "soft";
                if (c.coherent) {
                    blend = "fh_v1";
                } else if (c.decisive) {
                    blend = "decisive";
                }
                report["generation"] = {{"model", net.model}, {"width", net.width},     {"height", net.height},
                                        {"k", net.passes},    {"pin", c.pin}, {"contrail", net.trajectory},
                                        {"blend", blend},     {"linear", net.linear}};
            }
            if (c.osd) {
                auto* osdDevice = d.get();
                if (output12) {
                    osdDevice = nullptr;
                }
                updateStats(osdDevice, overlay, c, report, intervals);
            }
            publish(host, std::move(report));
            captureAge.clear();
            presentTime = 0;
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
                    auto row = static_cast<BYTE*>(data.pData) + j * data.RowPitch;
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
                auto row = static_cast<BYTE*>(data.pData) + j * data.RowPitch;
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
        auto row = static_cast<BYTE*>(map.pData) + (j + y) * map.RowPitch + 4 * x;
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

int testModels() {
    com_ptr<ID3D11Device> d;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, d.put(),
                            nullptr, ctx.put()));
    if (!testMatch(d.get(), ctx.get())) {
        return 60;
    }
    constexpr int w = 256, h = 160;
    auto a = image(d.get(), w, h), b = image(d.get(), w, h), result = image(d.get(), w, h, true);
    auto pattern = [&](Image& out, int left) {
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
    for (auto name : {"flyhighfg", "flyhighfg2", "flyhighfg2s"}) {
        Config c(Json{{"model", name}, {"static_hud", true}, {"renderer", "dx11-enhanced"}});
        pattern(a, 88);
        pattern(b, 104);
        auto net = loadNetwork(d.get(), w, h, c);
        // 两套 DX11 卷积对同一输入计算三个相位，逐通道核对最终画面。
        Config pure = c;
        pure.renderer = "dx11";
        auto unit = loadNetwork(d.get(), w, h, pure);
        if (!unit.kernels[unitStrideKernel] || net.kernels[unitStrideKernel]) {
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
                std::memcpy(reference.data() + y * w * 4, static_cast<BYTE*>(data.pData) + y * data.RowPitch, w * 4);
            }
            ctx->Unmap(staging.get(), 0);
            interpolate(ctx.get(), unit, a.view.get(), b.view.get(), s.vs.get(), result.target.get(), w, h, phase, 4);
            ctx->CopyResource(staging.get(), result.texture.get());
            check(ctx->Map(staging.get(), 0, D3D11_MAP_READ, 0, &data));
            int maxError = 0;
            for (int y = 0; y < h; ++y) {
                auto row = static_cast<BYTE*>(data.pData) + y * data.RowPitch;
                for (int x = 0; x < w * 4; ++x) {
                    maxError = std::max(maxError, std::abs(row[x] - reference[y * w * 4 + x]));
                }
            }
            double sum = 0, weight = 0;
            int solid = 0;
            for (int y = 56; y < 104; ++y) {
                auto row = static_cast<BYTE*>(data.pData) + y * data.RowPitch;
                for (int x = 0; x < w; ++x) {
                    int r = row[x * 4 + 2];
                    int amount = std::max(0, r - 32);
                    sum += amount * x;
                    weight += amount;
                    solid += r > 225;
                }
            }
            ctx->Unmap(staging.get(), 0);
            if (maxError > 1) {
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
        auto caption = [&](Image& out, int offset) {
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
            auto row = reinterpret_cast<UINT*>(static_cast<BYTE*>(mapped.pData) + 80 * mapped.RowPitch);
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
            auto values = static_cast<UINT*>(mapped.pData);
            bool locked = (values[80 * w + 90] & 512) != 0;
            bool clean = values[30 * w + 90] == 0;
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
        auto row = static_cast<BYTE*>(data.pData) + 8 * data.RowPitch;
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
            auto row = static_cast<const BYTE*>(mapped.pData) + y * mapped.RowPitch;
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
} // namespace chihaya
