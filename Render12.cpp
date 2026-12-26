#include "pch.h"
#include "ChihayaScaling.h"
#include "Render12.h"
#include "Fsr3.h"
#include "Generation.h"
#include "Overlay.h"
#include "Phases.h"
#include "Resource.h"
#include <d3d11_4.h>
#include <d3d12.h>
#include <d3d11on12.h>
#include "Frayxel.h"
#include "build/frayxel081-src/native/frayxel_rt_d3d11.h"
#include "build/frayxel081-src/native/frayxel_rt_d3d12.h"
#ifdef _WIN64
static_assert(sizeof(FxRtInput11) == 80);
static_assert(sizeof(FxRtInput12) == 96);
#endif
#include <d3d12sdklayers.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>
#include <cstring>
#include <iostream>
#include "FrayxelStandardRing.h"
#include "FrayxelStandardFine.h"
#include "FrayxelPerformanceAnchor.h"

namespace chihaya {
namespace {
using Resource = com_ptr<ID3D12Resource>;
using Pipeline = com_ptr<ID3D12PipelineState>;
constexpr auto bgra = DXGI_FORMAT_B8G8R8A8_UNORM;
constexpr auto common = D3D12_RESOURCE_STATE_COMMON;
constexpr auto target = D3D12_RESOURCE_STATE_RENDER_TARGET;
constexpr auto pixels = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
constexpr auto uav = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
constexpr auto dest = D3D12_RESOURCE_STATE_COPY_DEST;
constexpr auto direct = D3D12_COMMAND_LIST_TYPE_DIRECT;
void check(HRESULT hr) {
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET || hr == DXGI_ERROR_DEVICE_HUNG) {
        throw std::runtime_error("engine.lost");
    }
    if (FAILED(hr)) {
        OutputDebugStringA(std::format("DX12 HRESULT 0x{:08X}\n", unsigned(hr)).c_str());
        throw std::runtime_error("engine.dx12");
    }
}
com_ptr<ID3DBlob> compile(int id, const char *name, const char *profile) {
    auto res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    com_ptr<ID3DBlob> blob, errors;
    const D3D_SHADER_MACRO options[] = {{"OUTPUT_PIXEL", "1"}, {nullptr, nullptr}};
    const D3D_SHADER_MACRO *defines = nullptr;
    if (id == IDR_GENERATION && profile[0] == 'p') {
        defines = options;
    }
    auto hr = D3DCompile(LockResource(LoadResource(nullptr, res)), SizeofResource(nullptr, res), name, defines, nullptr,
                         name, profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob.put(), errors.put());
    if (errors) {
        OutputDebugStringA(static_cast<const char *>(errors->GetBufferPointer()));
        if (FAILED(hr)) {
            fprintf(stderr, "%s\n", static_cast<const char *>(errors->GetBufferPointer()));
        }
    }
    check(hr);
    return blob;
}
struct Texture {
    Resource res;
    int w = 0, h = 0, index = 0;
};
struct FrayxelDx : Frayxel {
    FxRtApi11 api11{};
    FxRtApi12 api12{};
    FxRtSubmitPhases11Fn submitPhases{};
    FxRtRecordPhases12Fn recordPhases{};
    FxRtStream11 *s11{};
    FxRtStream12 *s12{};
    com_ptr<ID3D11DeviceContext> ctx;
    com_ptr<ID3D11On12Device> bridge;
    com_ptr<ID3D11Resource> wrapped[FX_MAX_OUTPUTS + 1];
    ID3D11Resource *resources[FX_MAX_OUTPUTS + 1]{};
    com_ptr<ID3D11ShaderResourceView> srv;
    com_ptr<ID3D11UnorderedAccessView> views[FX_MAX_OUTPUTS];
    Texture images[FX_MAX_OUTPUTS + 1];
    Pipeline convert;
    bool fullCopy{}, directInput{}, queued{};
    bool midpoint4608{};
    bool trial{};
    int standardRing = 0;
    int standardFine = 0;
    int performanceAnchor = 0;
    bool draftGpu = false;
    int draftInput = 0;
    int standardSlot = 0;
    UINT64 standardFences[3]{};
    static wchar_t option(const wchar_t *key) {
        wchar_t value[2]{};
        if (GetEnvironmentVariableW(key, value, 2) == 1) {
            return value[0];
        }
        return L'0';
    }
    bool wantsTrial(const Config &c, int w, int h) const {
        if (sdk == 81 || c.fxBalanced) {
            return false;
        }
        if (!c.plusOptimizations || c.renderer != "dx12" || factor != 2 || c.hdr || c.fxWide ||
            c.fxPixel || w < 64 || h < 64) {
            return false;
        }
        std::string_view model = "standard";
        if (c.fxAi) {
            model = "ai";
        } else if (c.fxPerformance) {
            model = "performance";
        }
        if (model == "standard") {
            return !c.fx11 && w == 1280 && h == 720 && api12.abiVersion == FXRT_ABI_V2 &&
                   option(L"CHIHAYA_FRAY_STANDARD_V2") == L'5';
        } else if (model == "performance") {
            // 原版已经使用半分辨率光流，试验仅减少输入复制和同步等待。
            return !c.fx11 && api12.abiVersion == legacyAbi && option(L"CHIHAYA_FRAY_PERFORMANCE") == L'5';
        } else if (model == "ai") {
            return c.fx11 && api11.abiVersion == legacyAbi && midpoint4608 && !c.fxPerformance &&
                   option(L"CHIHAYA_FRAY_AI") == L'5';
        }
        return false;
    }
    UINT64 pendingFence{};
    // 0.8.1 的二进制在 load 中校验，AI 还须通过 motion.json 校验和 4608 步检查。
    // 固定本次候选的 DLL 摘要，依赖换版时不继承其输入策略。
    int inputMode081(const Config &c, int w, int h) const {
        if (c.implementationStandard != 2147483647 || sdk != 81 || !draftGpu ||
            !c.fg || !c.frayxel || c.renderer != "dx12" || w != 1280 || h != 720 ||
            c.factor != 2 || c.adaptive || c.hdr || c.nativeHdr || c.fxWide || c.fxPixel || c.fxBalanced) {
            return 0;
        }
        if (c.fxAi) {
            if (!c.fx11 || c.fxPerformance || !midpoint4608 || api11.abiVersion != FXRT_ABI_V2 ||
                std::string_view(frayxel_gpu_081) != "9B155BF274B1E8031F2E2A7B04671F5ECB9F50D001A1E38D520C460482FDC70C") {
                return 0;
            }
            if (c.plusOptimizations) {
                if (option(L"CHIHAYA_FRAY081_AI_COPY_PLUS") == L'1') {
                    return 6;
                }
            } else if (option(L"CHIHAYA_FRAY081_AI_COPY_NORMAL") == L'1') {
                return 5;
            }
        } else if (c.fxPerformance) {
            if (c.fx11 || api12.abiVersion != FXRT_ABI_V2 ||
                std::string_view(frayxel_d3d12_081) != "103BA7CECA22A717C9433B61D86E2E4D25DAE2094AEBA722E87BEEE07B3A6F22") {
                return 0;
            }
            if (c.plusOptimizations) {
                if (option(L"CHIHAYA_FRAY081_PERFORMANCE_DIRECT_PLUS") == L'1') {
                    return 4;
                }
            } else if (option(L"CHIHAYA_FRAY081_PERFORMANCE_DIRECT_NORMAL") == L'1') {
                return 3;
            }
        } else if (!c.fxAi && !c.fxPerformance && !c.fxBalanced) {
            if (c.fx11 || api12.abiVersion != FXRT_ABI_V2 ||
                std::string_view(frayxel_d3d12_081) != "103BA7CECA22A717C9433B61D86E2E4D25DAE2094AEBA722E87BEEE07B3A6F22") {
                return 0;
            }
            if (c.plusOptimizations) {
                if (option(L"CHIHAYA_FRAY081_STANDARD_DIRECT_PLUS") == L'1') {
                    return 2;
                }
            } else if (option(L"CHIHAYA_FRAY081_STANDARD_DIRECT_NORMAL") == L'1') {
                return 1;
            }
        }
        return 0;
    }
    com_ptr<ID3D11Resource> capture[2];
    com_ptr<ID3D11ShaderResourceView> captureView[2];
    // 分模型试验。未验证前不改默认路径，也不把某个模型的结果套到其他模型上。
    void selectInput(const Config &c, const Texture (&frames)[2]) {
        if (sdk == 81) {
            draftInput = inputMode081(c, frames[0].w, frames[0].h);
            if (!draftInput) {
                return;
            }
            if (c.fxAi) {
                // On12 仍使用原 RGBA8 包装。Plus 将转换和 SDK Flush 共用一次围栏。
                fullCopy = true;
                queued = draftInput == 6;
                return;
            }
            // 两张捕获纹理在同一队列中轮换。只有驱动与 SDK 都支持输入时才跳过转换。
            auto format = frames[0].res->GetDesc().Format;
            if (format != bgra && format != DXGI_FORMAT_R8G8B8A8_UNORM) {
                return;
            }
            uint32_t flags{};
            if (s12 && frames[1].res->GetDesc().Format == format &&
                api12.queryFormat(s12, format, &flags) == FXRT_OK && (flags & FX_SDR_INPUT)) {
                directInput = true;
                queued = c.plusOptimizations;
            }
            return;
        }
        if (c.fxBalanced) {
            return;
        }
        // Frayxel 的模型由两个标志编码，c.model 保存的是另一套插帧器的名称。
        std::string_view model = "standard";
        if (c.fxAi) {
            model = "ai";
        } else if (c.fxPerformance) {
            model = "performance";
        }
        if (c.hdr || c.fxWide || c.fxPixel || factor != 2) {
            return;
        }
        // 1、2 保持原有试验语义。3 在两种模式下均直读并排队，4 仅直读。
        // dev13 的两种 Flow 无外部权重，AI 走 On12，限定随包模型。
        wchar_t mode = L'0';
        bool eligible = false;
        if (model == "standard") {
            mode = option(L"CHIHAYA_FRAY_STANDARD");
            eligible = c.renderer == "dx12" && s12 && api12.abiVersion == legacyAbi;
            if (trial && s12 && api12.abiVersion == FXRT_ABI_V2 &&
                option(L"CHIHAYA_FRAY_STANDARD_V2") == L'5') {
                eligible = true;
            }
        } else if (model == "performance") {
            mode = option(L"CHIHAYA_FRAY_PERFORMANCE");
            eligible = c.renderer == "dx12" && s12 && api12.abiVersion == legacyAbi;
        } else if (model == "ai") {
            mode = option(L"CHIHAYA_FRAY_AI");
            eligible = c.renderer == "dx12" && s11 && api11.abiVersion == legacyAbi && midpoint4608;
        }
        if (trial) {
            mode = L'3';
        }
        const bool directTrial = eligible && (mode == L'3' || mode == L'4');
        if (mode != L'1' && mode != L'2' && !directTrial) {
            return;
        }
        queued = mode == L'2' || mode == L'3';
        fullCopy = true;
        if (!directTrial && !c.plusOptimizations) {
            return;
        }
        // dev13 的 midpoint.hlsl 只读 RGB，跳过 copyFrame 写入的常量 alpha。
        // BGRA8 和 RGBA8 输入都配 RGBA8 输出，其他格式保留转换。
        auto format = frames[0].res->GetDesc().Format;
        if (format != bgra && format != DXGI_FORMAT_R8G8B8A8_UNORM) {
            if (trial && api12.abiVersion == FXRT_ABI_V2) {
                queued = false;
                fullCopy = false;
            }
            return;
        }
        uint32_t flags{};
        if (s12) {
            directInput = api12.queryFormat(s12, format, &flags) == FXRT_OK && (flags & 1);
            if (!directInput && trial && api12.abiVersion == FXRT_ABI_V2) {
                queued = false;
                fullCopy = false;
            }
            return;
        }
        if (api11.queryFormat(s11, format, &flags) != FXRT_OK || !(flags & 1)) {
            return;
        }
        // On12 在建流时包装两张轮换纹理。部分失败时仍有原来的转换纹理可用。
        com_ptr<ID3D11Device> dev;
        ctx->GetDevice(dev.put());
        D3D11_RESOURCE_FLAGS bind{};
        bind.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        for (int i = 0; i < 2; ++i) {
            if (FAILED(bridge->CreateWrappedResource(frames[i].res.get(), &bind, common, common,
                                                     IID_PPV_ARGS(capture[i].put()))) ||
                FAILED(dev->CreateShaderResourceView(capture[i].get(), nullptr, captureView[i].put()))) {
                for (int j = 0; j <= i; ++j) {
                    captureView[j] = nullptr;
                    capture[j] = nullptr;
                }
                return;
            }
        }
        directInput = true;
    }
    int phase{};
    ~FrayxelDx() {
        if (s11) {
            api11.destroy(s11);
        }
        if (s12) {
            // Data 析构已等到队列完成或设备移除。异常退出时也尝试归还最后一个槽。
            if (standardRing == 1) {
                for (int i = 0; i < 3; ++i) {
                    if (standardFences[i]) {
                        api12.retire(s12, UINT(i));
                    }
                }
            }
            if (pendingFence) {
                api12.retire(s12, 0);
            }
            api12.destroy(s12);
        }
    }
    void open(ID3D12Device *d, ID3D12CommandQueue *queue, const Config &c, int w, int h) {
        sdk = sdkFor(c.implementationStandard);
        FxRtCaps caps{sizeof caps};
        uint32_t flags{};
        auto rgba = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (c.nativeHdr) {
            rgba = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }
        if (!c.fx11) {
            if (sdk == 75) {
                standardFine = frayxelStandardFineMode(c, d, root(), w, h);
                performanceAnchor = frayxelPerformanceAnchorMode(c, d, root(), w, h);
            }
            if (standardFine == 1 || performanceAnchor == 1) {
                try {
                    if (performanceAnchor == 1) {
                        load(L"frayxel_performance_anchor.dll", "fxGetRealtimeApiD3D12", api12);
                    } else {
                        load(L"frayxel_standard_anchor.dll", "fxGetRealtimeApiD3D12", api12);
                    }
                } catch (...) {
                    if (library) {
                        FreeLibrary(library);
                        library = nullptr;
                    }
                    api12 = {};
                    standardFine = 0;
                    performanceAnchor = 0;
                }
            }
            if (standardFine == 0 && performanceAnchor == 0) {
                load(L"frayxel_d3d12.dll", "fxGetRealtimeApiD3D12", api12);
            }
            Frayxel::check(api12.getCaps(queue, &caps));
            auto cfg = options(c, caps, w, h);
            phaseFunction("fxRecordPhasesD3D12", recordPhases);
            trial = wantsTrial(c, w, h);
            if (trial && !c.fxPerformance) {
                // 保留标准搜索核，仅缩小光流网格，细线与遮挡边界需另验。
                cfg.options |= FXRT_HALF_FLOW;
            }
            int rc = api12.create(queue, &cfg, 0, &s12);
            if (retryStandard(rc, cfg, "Frayxel Balanced unsupported on DX12 GPU; falling back to Standard\n")) {
                rc = api12.create(queue, &cfg, 0, &s12);
            }
            created(rc, cfg, s12);
            Frayxel::check(api12.queryFormat(s12, rgba, &flags));
            if (sdk == 75 && api12.abiVersion == FXRT_ABI_V2) {
                standardRing = frayxelStandardRingMode(c, d, library, w, h);
            }
        } else {
            load(L"frayxel_gpu.dll", "fxGetRealtimeApiD3D11", api11);
            com_ptr<ID3D11Device> dev;
            IUnknown *queues[] = {queue};
            winrt::check_hresult(D3D11On12CreateDevice(d, 0, nullptr, 0, queues, 1, 0, dev.put(), ctx.put(), nullptr));
            bridge = dev.as<ID3D11On12Device>();
            Frayxel::check(api11.getCaps(dev.get(), &caps));
            auto cfg = options(c, caps, w, h);
            phaseFunction("fxSubmitPhasesD3D11", submitPhases);
            std::vector<float> weights;
            if (c.fxAi) {
                try {
                    auto path = sdkRoot() / "models/frayxel/motion.json";
                    if (sdk == 81) {
                        if (!frayxelFineFile(path, "4CE11857B4AD32590DD545B908399BB71D8D4AFAC4078461C24F98286959CA50")) {
                            throw std::runtime_error("weight");
                        }
                    }
                    auto model = readDocument(path, 65536);
                    auto &values = model.at("weights");
                    if (model.at("schema") != "frayxel-dis-midpoint-v1" || values.at("w").size() != 8) {
                        throw std::runtime_error("schema");
                    }
                    auto append = [&](const Json &row, size_t n) {
                        if (!row.is_array() || row.size() != n) {
                            throw std::runtime_error("shape");
                        }
                        for (auto &x : row) {
                            auto value = x.get<float>();
                            if (!std::isfinite(value)) {
                                throw std::runtime_error("weight");
                            }
                            weights.push_back(value);
                        }
                    };
                    for (auto &row : values.at("w")) {
                        append(row, 12);
                    }
                    append(values.at("b"), 12);
                    append(values.at("out"), 12);
                    append(values.at("bias"), 1);
                    auto meta = model.find("metadata");
                    if (meta != model.end() && meta->is_object()) {
                        midpoint4608 = meta->contains("backend") && meta->at("backend") == "d3d11-block-v4" &&
                                       meta->contains("step") && meta->at("step") == 4608;
                    }
                } catch (const std::exception &) {
                    throw std::runtime_error("engine.frayxelModel");
                }
                cfg.weights = weights.data();
                cfg.weightCount = UINT(weights.size());
            }
            trial = wantsTrial(c, w, h);
            if (trial && c.fxAi) {
                // dev13 模型禁止 HALF_FLOW，保留 121 个参数并切换运动搜索核。
                cfg.shaderVariant = FXRT_PERFORMANCE;
            }
            int rc = api11.create(dev.get(), &cfg, &s11);
            if (retryStandard(rc, cfg, "Frayxel Balanced unsupported on DX11 GPU; falling back to Standard\n")) {
                rc = api11.create(dev.get(), &cfg, &s11);
            }
            created(rc, cfg, s11);
            Frayxel::check(api11.queryFormat(s11, rgba, &flags));
            for (unsigned i = 0; i < factor; ++i) {
                D3D11_RESOURCE_FLAGS bind{};
                if (i == 0) {
                    bind.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                } else {
                    bind.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
                }
                winrt::check_hresult(bridge->CreateWrappedResource(images[i].res.get(), &bind, common, common,
                                                                   IID_PPV_ARGS(wrapped[i].put())));
                resources[i] = wrapped[i].get();
                if (i) {
                    winrt::check_hresult(dev->CreateUnorderedAccessView(resources[i], nullptr, views[i - 1].put()));
                } else {
                    winrt::check_hresult(dev->CreateShaderResourceView(resources[i], nullptr, srv.put()));
                }
            }
        }
        if ((flags & 3) != 3) {
            throw std::runtime_error("engine.frayxelMode");
        }
    }
    int submit11(double pts, bool reset, unsigned &mask, int index) {
        FxRtInput11 in{};
        input(in, pts, reset);
        resources[0] = wrapped[0].get();
        in.current = srv.get();
        if (directInput) {
            resources[0] = capture[index].get();
            in.current = captureView[index].get();
        }
        for (unsigned i = 1; i <= outputs(); ++i) {
            in.outputs[i - 1] = views[i - 1].get();
        }
        FxRtResult out{sizeof out};
        bridge->AcquireWrappedResources(resources, factor);
        int rc = FXRT_OK;
        if (adaptive) {
            rc = submitPhases(s11, &in, &phases, &out);
        } else {
            rc = api11.submit(s11, &in, &out);
        }
        bridge->ReleaseWrappedResources(resources, factor);
        ctx->Flush();
        mask = out.validMask & this->mask();
        return rc;
    }
};
struct Slot {
    com_ptr<ID3D12CommandAllocator> allocator;
    UINT64 done = 0;
    std::vector<Resource> uploads;
    Texture layers[2];
    unsigned revisions[2]{};
    Resource timing;
    bool pending = false;
    bool extra = false;
};
} // 匿名命名空间

struct Render12::Data {
    Config c;
    int w, h, ow, oh;
    // 创建队列前就确认能在超时后终止它。缺少 Device5 的系统走已有 DX11 回退。
    com_ptr<ID3D12Device5> d;
    com_ptr<ID3D12InfoQueue> debug;
    com_ptr<ID3D12CommandQueue> queue;
    com_ptr<ID3D12GraphicsCommandList> cmd;
    com_ptr<IDXGISwapChain3> swap;
    com_ptr<ID3D12DescriptorHeap> views, targets;
    UINT stride = 0, rtvStride = 0;
    com_ptr<ID3D12RootSignature> graph, blit;
    com_ptr<ID3DBlob> vs;
    Pipeline scale, alternate, rcas, pack, unpack, overlay, generate, kernels[std::size(graphKernels)], detector[4],
        hud[2], bits[3];
    Texture input[2], encoded[2], middle, temp, hdr, back[2], mask;
    Resource weights, arena, history, stats, zeros, readback, coefficients;
    Resource nextWeights, nextArena;
    com_ptr<ID3D12QueryHeap> timestamps;
    UINT64 frequency = 0;
    bool clear = true;
    com_ptr<ID3D11DeviceContext4> ctx;
    com_ptr<ID3D11Texture2D> bridge[2];
    com_ptr<ID3D11Fence> ready11, done11;
    com_ptr<ID3D12Fence> ready, done;
    UINT64 serial = 0, copies = 0, used[2]{};
    int current = 0, index = 0;
    Slot slots[6];
    std::unique_ptr<FrayxelDx> fx;
    std::unique_ptr<FrayxelDx> pendingFx;
    std::unique_ptr<Fsr3> fsr;
    Pipeline estimate, convert;
    Texture vectors, depth, scaled;
    bool resetFsr = true;
    UINT64 fsrFence[2]{};
    winrt::handle event;
    Data(const Config &cfg, int width, int height, int outW, int outH)
        : c(cfg), w(width), h(height), ow(outW), oh(outH) {}
    ~Data() {
        // output 的围栏早于 DXGI Present。最后一次呈现也交给队列后，补一个结束标记。
        if (queue && done && SUCCEEDED(d->GetDeviceRemovedReason())) {
            if (SUCCEEDED(queue->Signal(done.get(), serial + 1))) {
                ++serial;
            } else {
                d->RemoveDevice();
            }
        }
        // 若先前的等待超时，旧事件可能迟到。析构只认队列围栏的实际进度。
        // 设备移除时围栏变成 UINT64_MAX，此后队列不会再读取这些资源。
        const auto end = GetTickCount64() + 5000;
        while (serial && done && done->GetCompletedValue() < serial && SUCCEEDED(d->GetDeviceRemovedReason())) {
            if (GetTickCount64() >= end) {
                // 队列一直不动时，终止本进程的 D3D12 设备，避免停止捕获卡在等待中。
                d->RemoveDevice();
                break;
            }
            Sleep(1);
        }
        if (debug) {
            auto count = debug->GetNumStoredMessages();
            for (UINT64 i = 0; i < std::min(count, UINT64(25)); ++i) {
                SIZE_T bytes = 0;
                debug->GetMessage(i, nullptr, &bytes);
                std::vector<BYTE> temp(bytes);
                auto message = reinterpret_cast<D3D12_MESSAGE *>(temp.data());
                if (SUCCEEDED(debug->GetMessage(i, message, &bytes))) {
                    fprintf(stderr, "%s\n", message->pDescription);
                }
            }
        }
    }
    void wait(UINT64 value) {
        if (done->GetCompletedValue() < value) {
            check(done->SetEventOnCompletion(value, event.get()));
            if (WaitForSingleObject(event.get(), 5000) != WAIT_OBJECT_0 || done->GetCompletedValue() < value) {
                throw std::runtime_error("engine.timeout");
            }
        }
        if (done->GetCompletedValue() == UINT64_MAX) {
            throw std::runtime_error("engine.lost");
        }
    }
    void retireFrayxel(int index = -1) {
        if (fx && fx->standardRing == 1) {
            // 普通推进只归还将复用的槽；停止、重置和模式切换归还全部三个槽。
            for (int i = 0; i < 3; ++i) {
                if ((index < 0 || index == i) && fx->standardFences[i]) {
                    wait(fx->standardFences[i]);
                    Frayxel::check(fx->api12.retire(fx->s12, UINT(i)));
                    fx->standardFences[i] = 0;
                    fx->timing(fx->api12, fx->s12);
                }
            }
            return;
        }
        if (fx && fx->pendingFence) {
            wait(fx->pendingFence);
            Frayxel::check(fx->api12.retire(fx->s12, 0));
            fx->pendingFence = 0;
            fx->timing(fx->api12, fx->s12);
        }
    }
    void begin() {
        index = (index + 1) % 6;
        auto &slot = slots[index];
        wait(slot.done);
        slot.uploads.clear();
        check(slot.allocator->Reset());
        check(cmd->Reset(slot.allocator.get(), nullptr));
        auto heap = views.get();
        cmd->SetDescriptorHeaps(1, &heap);
        cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    }
    void execute() {
        check(cmd->Close());
        ID3D12CommandList *list = cmd.get();
        queue->ExecuteCommandLists(1, &list);
    }
    void submit() {
        execute();
        signal();
        slots[index].done = serial;
    }
    void signal() {
        auto hr = queue->Signal(done.get(), serial + 1);
        if (FAILED(hr)) {
            // Execute 已把命令交给 GPU，Signal 失败时没有可等待的完成值。
            d->RemoveDevice();
            check(hr);
        }
        ++serial;
    }
    void transition(const Resource &resource, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {resource.get(), D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
        cmd->ResourceBarrier(1, &b);
    }
    void barrier(const Resource &resource) {
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_UAV;
        b.UAV.pResource = resource.get();
        cmd->ResourceBarrier(1, &b);
    }
    Resource buffer(UINT64 size, D3D12_HEAP_TYPE type, D3D12_RESOURCE_STATES state, bool writable = false) {
        D3D12_HEAP_PROPERTIES heap{type};
        D3D12_RESOURCE_DESC desc{D3D12_RESOURCE_DIMENSION_BUFFER, 0, size, 1, 1, 1, DXGI_FORMAT_UNKNOWN, {1, 0},
                                 D3D12_TEXTURE_LAYOUT_ROW_MAJOR};
        if (writable) {
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        }
        Resource res;
        check(d->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state, nullptr, IID_PPV_ARGS(res.put())));
        return res;
    }
    Resource upload(const void *src, size_t bytes, size_t rows = 1, size_t pitch = 0) {
        if (!pitch) {
            pitch = bytes;
        }
        auto res = buffer(rows * pitch, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
        void *ptr;
        D3D12_RANGE empty{};
        check(res->Map(0, &empty, &ptr));
        for (size_t y = 0; y < rows; ++y) {
            memcpy(static_cast<char *>(ptr) + y * pitch, static_cast<const char *>(src) + y * bytes, bytes);
        }
        res->Unmap(0, nullptr);
        return res;
    }
    D3D12_GPU_DESCRIPTOR_HANDLE srv(const Texture &t) {
        return {views->GetGPUDescriptorHandleForHeapStart().ptr + stride * t.index};
    }
    D3D12_GPU_DESCRIPTOR_HANDLE view(int i) {
        return {views->GetGPUDescriptorHandleForHeapStart().ptr + stride * i};
    }
    // 结构化视图提供元素边界，供着色器读取可选的 HUD 数据时检查。
    void structured(int i, const Resource &res, bool writable, UINT elementBytes = 4) {
        UINT count = UINT(res->GetDesc().Width / elementBytes);
        D3D12_CPU_DESCRIPTOR_HANDLE handle{views->GetCPUDescriptorHandleForHeapStart().ptr + stride * i};
        if (writable) {
            D3D12_UNORDERED_ACCESS_VIEW_DESC desc{};
            desc.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            desc.Buffer.NumElements = count;
            desc.Buffer.StructureByteStride = elementBytes;
            d->CreateUnorderedAccessView(res.get(), nullptr, &desc, handle);
        } else {
            D3D12_SHADER_RESOURCE_VIEW_DESC desc{};
            desc.ViewDimension = D3D12_SRV_DIMENSION_BUFFER;
            desc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            desc.Buffer.NumElements = count;
            desc.Buffer.StructureByteStride = elementBytes;
            d->CreateShaderResourceView(res.get(), &desc, handle);
        }
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv(const Texture &t) {
        return {targets->GetCPUDescriptorHandleForHeapStart().ptr + rtvStride * t.index};
    }
    Texture texture(int id, int width, int height, DXGI_FORMAT format = bgra, bool shared = false,
                    const void *data = nullptr, bool storage = false) {
        Texture t{{}, width, height, id};
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT};
        D3D12_RESOURCE_DESC desc{
            D3D12_RESOURCE_DIMENSION_TEXTURE2D, 0, UINT64(width), UINT(height), 1, 1, format, {1, 0},
            D3D12_TEXTURE_LAYOUT_UNKNOWN};
        if (!data) {
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        }
        if (storage) {
            desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
        }
        if (shared) {
            desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        }
        auto flags = D3D12_HEAP_FLAG_NONE;
        if (shared) {
            flags = D3D12_HEAP_FLAG_SHARED;
        }
        auto initial = common;
        if (data) {
            initial = dest;
        }
        check(d->CreateCommittedResource(&heap, flags, &desc, initial, nullptr, IID_PPV_ARGS(t.res.put())));
        d->CreateShaderResourceView(t.res.get(), nullptr,
                                    {views->GetCPUDescriptorHandleForHeapStart().ptr + stride * id});
        if (!data) {
            d->CreateRenderTargetView(t.res.get(), nullptr, rtv(t));
        }
        if (data) {
            UINT bytes = width;
            if (format == bgra) {
                bytes *= 4;
            }
            UINT pitch = (bytes + 255) & ~255u;
            auto src = upload(data, bytes, height, pitch);
            D3D12_TEXTURE_COPY_LOCATION a{src.get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            a.PlacedFootprint.Footprint = {format, UINT(width), UINT(height), 1, pitch};
            D3D12_TEXTURE_COPY_LOCATION b{t.res.get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            cmd->CopyTextureRegion(&b, 0, 0, 0, &a, nullptr);
            transition(t.res, dest, pixels);
            slots[index].uploads.push_back(std::move(src));
        }
        return t;
    }
    com_ptr<ID3D12RootSignature> signature(bool motion) {
        // b0 存放计算图步骤或缩放选项，b1 存放插帧相位或 NIS 系数。
        D3D12_ROOT_PARAMETER params[10]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants = {0, 0, 4};
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        UINT count = 3;
        if (motion) {
            count = 10;
            params[0].Constants.Num32BitValues = 20;
            params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        }
        params[1].Constants = {1, 0, 4};
        D3D12_DESCRIPTOR_RANGE ranges[8]{};
        UINT regs[] = {0, 1, 4, 2, 3, 5, 0, 1};
        for (int i = 0; i < 8; ++i) {
            auto &p = params[i + 2];
            auto type = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
            if (i >= 6) {
                type = D3D12_DESCRIPTOR_RANGE_TYPE_UAV;
            }
            ranges[i] = {type, 1, regs[i], 0, 0};
            p.ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
            p.DescriptorTable = {1, ranges + i};
        }
        D3D12_STATIC_SAMPLER_DESC s{};
        s.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
        if (!motion && c.nearest) {
            s.Filter = D3D12_FILTER_MIN_MAG_MIP_POINT;
        }
        s.AddressU = s.AddressV = s.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
        s.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
        s.MaxLOD = D3D12_FLOAT32_MAX;
        D3D12_ROOT_SIGNATURE_DESC desc{count, params, 1, &s};
        com_ptr<ID3DBlob> blob, errors;
        check(D3D12SerializeRootSignature(&desc, D3D_ROOT_SIGNATURE_VERSION_1, blob.put(), errors.put()));
        com_ptr<ID3D12RootSignature> result;
        check(d->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), IID_PPV_ARGS(result.put())));
        return result;
    }
    Pipeline graphics(const char *name, DXGI_FORMAT format = bgra, bool motion = false, bool blend = false) {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC p{};
        int shader = IDR_SHADER;
        p.pRootSignature = blit.get();
        if (motion) {
            shader = IDR_GENERATION;
            p.pRootSignature = graph.get();
        }
        auto ps = compile(shader, name, "ps_5_0");
        p.VS = {vs->GetBufferPointer(), vs->GetBufferSize()};
        p.PS = {ps->GetBufferPointer(), ps->GetBufferSize()};
        p.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        p.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        p.RasterizerState.DepthClipEnable = TRUE;
        p.BlendState.RenderTarget[0] = {blend,
                                        FALSE,
                                        D3D12_BLEND_ONE,
                                        D3D12_BLEND_INV_SRC_ALPHA,
                                        D3D12_BLEND_OP_ADD,
                                        D3D12_BLEND_ONE,
                                        D3D12_BLEND_INV_SRC_ALPHA,
                                        D3D12_BLEND_OP_ADD,
                                        D3D12_LOGIC_OP_NOOP,
                                        D3D12_COLOR_WRITE_ENABLE_ALL};
        p.SampleMask = ~0u;
        p.SampleDesc.Count = p.NumRenderTargets = 1;
        p.RTVFormats[0] = format;
        p.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        Pipeline result;
        check(d->CreateGraphicsPipelineState(&p, IID_PPV_ARGS(result.put())));
        return result;
    }
    Pipeline compute(const char *name, int id = IDR_GENERATION) {
        auto cs = compile(id, name, "cs_5_0");
        D3D12_COMPUTE_PIPELINE_STATE_DESC p{};
        p.pRootSignature = graph.get();
        p.CS = {cs->GetBufferPointer(), cs->GetBufferSize()};
        Pipeline result;
        check(d->CreateComputePipelineState(&p, IID_PPV_ARGS(result.put())));
        return result;
    }
    Texture &frame(int i) {
        if (pack) {
            return encoded[i];
        }
        return input[i];
    }
    Texture &outputFrame(bool generated) {
        if (!generated) {
            if (c.fsrUpscale) {
                return scaled;
            }
            return frame(current);
        }
        if (fx) {
            return fx->images[fx->phase];
        }
        return middle;
    }
    void viewport(const Texture &dst, float x, float y, float width, float height) {
        D3D12_VIEWPORT vp{x, y, width, height, 0, 1};
        D3D12_RECT clip{0, 0, dst.w, dst.h};
        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &clip);
        auto view = rtv(dst);
        cmd->OMSetRenderTargets(1, &view, FALSE, nullptr);
    }
    void draw(const Pipeline &pipeline, const Texture &src, const Texture &dst, float ratio = 0,
              bool fullCopy = false, bool keepTarget = false) {
        transition(dst.res, common, target);
        if (fullCopy && src.w == dst.w && src.h == dst.h) {
            // copyFrame 逐像素写满颜色与 alpha，无需先清屏或计算黑边。
            viewport(dst, 0, 0, float(dst.w), float(dst.h));
        } else {
            const float black[] = {0, 0, 0, 1};
            cmd->ClearRenderTargetView(rtv(dst), black, 0, nullptr);
            float k = fitScale(float(dst.w), float(dst.h), float(src.w), float(src.h), ratio);
            float rw = std::min(float(dst.w), src.w * k), rh = std::min(float(dst.h), src.h * k);
            viewport(dst, (dst.w - rw) / 2, (dst.h - rh) / 2, rw, rh);
        }
        cmd->SetGraphicsRootSignature(blit.get());
        cmd->SetPipelineState(pipeline.get());
        float options[] = {float(src.w), float(src.h), c.strength, float(c.nativeHdr)};
        cmd->SetGraphicsRoot32BitConstants(0, 4, options, 0);
        if (coefficients) {
            cmd->SetGraphicsRootConstantBufferView(1, coefficients->GetGPUVirtualAddress());
        }
        cmd->SetGraphicsRootDescriptorTable(2, srv(src));
        cmd->DrawInstanced(3, 1, 0, 0);
        if (!keepTarget) {
            transition(dst.res, target, common);
        }
    }
};

Render12::~Render12() = default;
Render12::Render12(IDXGIFactory2 *factory, IDXGIAdapter *adapter, ID3D11Device *source, HWND window,
                   DXGI_SWAP_CHAIN_DESC1 &desc, int w, int h, const Config &cfg)
    : data(std::make_unique<Data>(cfg, w, h, desc.Width, desc.Height)) {
    auto &a = *data;
    if (!GetModuleHandleW(L"d3d12.dll") && !LoadLibraryExW(L"d3d12.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        throw std::runtime_error("engine.dx12");
    }
    if (GetEnvironmentVariableW(L"CHIHAYA_DX12_DEBUG", nullptr, 0)) {
        static std::once_flag enabled;
        std::call_once(enabled, [] {
            com_ptr<ID3D12Debug> debug;
            check(D3D12GetDebugInterface(IID_PPV_ARGS(debug.put())));
            debug->EnableDebugLayer();
        });
    }
    check(D3D12CreateDevice(adapter, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(a.d.put())));
    auto d = a.d.get();
    a.debug = a.d.try_as<ID3D12InfoQueue>();
    D3D12_COMMAND_QUEUE_DESC q{direct};
    check(d->CreateCommandQueue(&q, IID_PPV_ARGS(a.queue.put())));
    a.event.attach(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!a.event) {
        throw std::runtime_error("engine.dx12");
    }
    for (auto &slot : a.slots) {
        check(d->CreateCommandAllocator(direct, IID_PPV_ARGS(slot.allocator.put())));
    }
    check(d->CreateCommandList(0, direct, a.slots[0].allocator.get(), nullptr, IID_PPV_ARGS(a.cmd.put())));
    check(a.cmd->Close());
    D3D12_DESCRIPTOR_HEAP_DESC heap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 36,
                                    D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE};
    check(d->CreateDescriptorHeap(&heap, IID_PPV_ARGS(a.views.put())));
    a.stride = d->GetDescriptorHandleIncrementSize(heap.Type);
    heap = {D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 36};
    check(d->CreateDescriptorHeap(&heap, IID_PPV_ARGS(a.targets.put())));
    a.rtvStride = d->GetDescriptorHandleIncrementSize(heap.Type);

    // 原生渲染只用 D3D11 捕获输入。捕获和渲染各用独立时间线，避免一条队列提前推进另一条的围栏值。
    com_ptr<ID3D11Device5> dev;
    check(source->QueryInterface(IID_PPV_ARGS(dev.put())));
    com_ptr<ID3D11DeviceContext> ctx;
    source->GetImmediateContext(ctx.put());
    check(ctx->QueryInterface(IID_PPV_ARGS(a.ctx.put())));
    auto fence = [&](auto &native, auto &other) {
        check(d->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(native.put())));
        winrt::handle handle;
        check(d->CreateSharedHandle(native.get(), nullptr, GENERIC_ALL, nullptr, handle.put()));
        check(dev->OpenSharedFence(handle.get(), IID_PPV_ARGS(other.put())));
    };
    fence(a.ready, a.ready11);
    fence(a.done, a.done11);
    bool native = cfg.renderer == "dx12";
    auto inputFormat = bgra;
    if (native || cfg.nativeHdr) {
        inputFormat = desc.Format;
    }
    for (int i = 0; i < 2; ++i) {
        a.input[i] = a.texture(i, w, h, inputFormat, true);
        winrt::handle handle;
        check(d->CreateSharedHandle(a.input[i].res.get(), nullptr, GENERIC_ALL, nullptr, handle.put()));
        check(dev->OpenSharedResource1(handle.get(), IID_PPV_ARGS(a.bridge[i].put())));
    }
    a.blit = a.signature(false);
    a.vs = compile(IDR_SHADER, "screen", "vs_5_0");
    auto format = bgra;
    if (cfg.nativeHdr) {
        format = desc.Format;
    }
    a.scale = a.graphics(cfg.scaleShader(), format);
    if (cfg.frayxel) {
        auto &fx = *(a.fx = std::make_unique<FrayxelDx>());
        auto rgba = DXGI_FORMAT_R8G8B8A8_UNORM;
        if (cfg.nativeHdr) {
            rgba = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }
        fx.convert = a.graphics("copyFrame", rgba);
        // 10..21 留给轮换叠加纹理，32..33 留给场景检测；新增输出独占末端槽位。
        constexpr int ids[] = {2, 3, 4, 7, 34, 35};
        for (int i = 0; i < cfg.factor; ++i) {
            fx.images[i] = a.texture(ids[i], w, h, rgba, false, nullptr, i != 0);
        }
        fx.open(d, a.queue.get(), cfg, w, h);
        if (cfg.implementationStandard == 2147483647 && fx.sdk == 81 && adapter) {
            DXGI_ADAPTER_DESC descGpu{};
            fx.draftGpu = SUCCEEDED(adapter->GetDesc(&descGpu)) && descGpu.VendorId == 0x10de &&
                          descGpu.DeviceId == 0x2f04;
        }
        fx.selectInput(cfg, a.input);
    }
    if (cfg.fsr3()) {
        // 桌面预览可能比源窗口小。此时运行原生尺寸的时域重建，再由呈现阶段缩小。
        float k = 1.f;
        if (cfg.fsrUpscale) {
            k = std::max(1.f, fitScale(float(a.ow), float(a.oh), float(w), float(h), cfg.ratio));
        }
        int sw = int(std::round(w * k)), sh = int(std::round(h * k));
        a.fsr = std::make_unique<Fsr3>(d, w, h, sw, sh, cfg.fsrUpscale, cfg.fsrGenerate);
        a.graph = a.signature(true);
        a.estimate = a.compute("estimate", IDR_FSR_MOTION);
        a.vectors = a.texture(28, w, h, DXGI_FORMAT_R16G16_FLOAT, false, nullptr, true);
        a.depth = a.texture(29, w, h, DXGI_FORMAT_R32_FLOAT, false, nullptr, true);
        for (auto *t : {&a.vectors, &a.depth}) {
            d->CreateUnorderedAccessView(
                t->res.get(), nullptr, nullptr,
                {a.views->GetCPUDescriptorHandleForHeapStart().ptr + a.stride * (t->index + 4)});
        }
        constexpr auto rgba = DXGI_FORMAT_R8G8B8A8_UNORM;
        a.scaled = a.texture(30, sw, sh, rgba, false, nullptr, true);
        if (cfg.fsrGenerate) {
            a.middle = a.texture(31, sw, sh, rgba, false, nullptr, true);
        }
        if (!cfg.fsrUpscale) {
            a.convert = a.graphics("copyFrame", rgba);
        }
    }
    if (cfg.filter == 4) {
        float k = fitScale(float(a.ow), float(a.oh), float(w), float(h), cfg.ratio);
        a.temp = a.texture(5, std::max(1, int(std::round(w * k))), std::max(1, int(std::round(h * k))), format);
        a.rcas = a.graphics("rcas", format);
    }
    if (cfg.filter == 5) {
        float table[128][8]{};
        for (int i = 0; i < 128; ++i) {
            for (int j = 0; j < 6; ++j) {
                table[i][j] = phases[i][j] / 10000.f;
            }
        }
        a.coefficients = a.upload(table, sizeof table);
    }
    if (cfg.hdr && !cfg.nativeHdr) {
        if (native) {
            a.pack = a.graphics("packHDR");
            for (int i = 0; i < 2; ++i) {
                a.encoded[i] = a.texture(2 + i, w, h);
            }
        }
        a.hdr = a.texture(6, a.ow, a.oh);
        a.unpack = a.graphics("unpackHDR", desc.Format);
    }
    if (cfg.independent || cfg.osd) {
        a.overlay = a.graphics("overlay", desc.Format, false, true);
    }
    if (!window) {
        return; // 离屏回读测试不创建交换链。
    }
    check(factory->CreateSwapChainForHwnd(a.queue.get(), window, &desc, nullptr, nullptr, chain.put()));
    a.swap = chain.as<IDXGISwapChain3>();
    for (int i = 0; i < 2; ++i) {
        auto &b = a.back[i];
        b = {{}, a.ow, a.oh, 8 + i};
        check(a.swap->GetBuffer(i, IID_PPV_ARGS(b.res.put())));
        d->CreateRenderTargetView(b.res.get(), nullptr, a.rtv(b));
    }
}

void Render12::model(Network &net) {
    prepareModel(net);
    commitModel();
}

void Render12::prepareModel(Network &net) {
    auto &a = *data;
    auto &c = a.c;
    // 热切换可能首次引入新的计算核。提交新图之前补齐管线，编译失败仍可使用旧图。
    if (a.generate) {
        auto prepare = [&](const auto &plan) {
            for (const auto &step : plan) {
                const auto i = step.shader;
                if (!a.kernels[i]) {
                    a.kernels[i] = a.compute(graphKernels[i].name, graphKernels[i].resource);
                }
            }
        };
        prepare(net.plan);
        prepare(net.carried);
    }
    if (!a.generate) {
        if (!a.graph) {
            a.graph = a.signature(true);
        }
        auto format = bgra;
        if (c.nativeHdr) {
            format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }
        a.middle = a.texture(4, a.w, a.h, format);
        const char *entry = "generate";
        if (net.rife) {
            entry = "rifeGenerate";
        }
        a.generate = a.graphics(entry, format, true);
        // 调优重建计算图时沿用管线，第一次就准备好兼容卷积的两种线程分组。
        auto count = net.kernelCount;
        if (!net.rife && c.autotune && !c.plusOptimizations) {
            count = std::max<size_t>(count, unitStrideKernel + 1);
        }
        for (size_t i = 0; i < count; ++i) {
            if (net.rife && i < rifeInputKernel) {
                continue;
            }
            if (!net.rife && i >= rifeInputKernel && i <= rifeUnpackKernel) {
                continue;
            }
            // 候选内核只在当前模型显式选择时创建，避免旧模型额外编译。
            if ((i == winogradKernel || i == litePairKernel || i >= rifePairKernel) && !net.usesCandidate(i)) {
                continue;
            }
            if (i == plusKernel && !c.plusOptimizations) {
                continue;
            }
            a.kernels[i] = a.compute(graphKernels[i].name, graphKernels[i].resource);
        }
        if (c.staticHud) {
            a.hud[0] = a.compute("detectHud");
            a.hud[1] = a.compute("lockHud");
            if (net.hudWords) {
                a.bits[0] = a.compute("fsfgChanges");
                a.bits[1] = a.compute("fsfgAges");
                a.bits[2] = a.compute("fsfgLock");
            }
        }
        if (c.scene) {
            const char *steps[] = {"compare", "cells", "movement", "summarize"};
            if (net.rife) {
                a.detector[0] = a.compute("rifeDiff");
            } else {
                for (int i = 0; i < 4; ++i) {
                    a.detector[i] = a.compute(steps[i], IDR_SCENE);
                }
            }
            a.stats = a.buffer(4 * (10 + 96 * 54 * 2 + 216), D3D12_HEAP_TYPE_DEFAULT, dest, true);
            a.readback = a.buffer(40, D3D12_HEAP_TYPE_READBACK, dest);
        }
        UINT cells = 1;
        if (c.staticHud) {
            cells = a.w * a.h + ((a.w + 7) / 8) * ((a.h + 7) / 8) + net.hudWords;
        }
        a.history = a.buffer(cells * 4, D3D12_HEAP_TYPE_DEFAULT, uav, true);
        a.zeros = a.upload(std::vector<UINT>(std::max(10u, cells)).data(), std::max(10u, cells) * 4);
        D3D12_QUERY_HEAP_DESC desc{D3D12_QUERY_HEAP_TYPE_TIMESTAMP, 18};
        check(a.d->CreateQueryHeap(&desc, IID_PPV_ARGS(a.timestamps.put())));
        check(a.queue->GetTimestampFrequency(&a.frequency));
        for (auto &s : a.slots) {
            s.timing = a.buffer(24, D3D12_HEAP_TYPE_READBACK, dest);
        }
    }
    auto arena = a.buffer(net.arenaBytes, D3D12_HEAP_TYPE_DEFAULT, uav, true);
    auto bytes = net.rawWeights.size() * sizeof(float);
    auto weights = a.buffer(bytes, D3D12_HEAP_TYPE_DEFAULT, dest);
    auto upload = a.upload(net.rawWeights.data(), bytes);
    a.wait(a.serial);
    // 已运行的会话复用历史缓冲，热切换不能扩大它。
    if (net.hudWords && !a.bits[0]) {
        net.streamBytes -= net.hudWords * 4;
        net.hudWords = 0;
    }
    a.begin();
    if (!a.mask.res) {
        if (c.regions.empty()) {
            unsigned char zero = 0;
            a.mask = a.texture(7, 1, 1, DXGI_FORMAT_R8_UNORM, false, &zero);
        } else {
            auto mask = protectionMask(c.regions, a.w, a.h);
            a.mask = a.texture(7, a.w, a.h, DXGI_FORMAT_R8_UNORM, false, mask.data());
        }
    }
    a.cmd->CopyBufferRegion(weights.get(), 0, upload.get(), 0, bytes);
    a.transition(weights, dest, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
    // 提交前将复制两端交给槽位持有，即使 wait 抛错也要等 GPU 读完才能释放。
    a.slots[a.index].uploads.push_back(std::move(upload));
    a.slots[a.index].uploads.push_back(weights);
    a.submit();
    a.wait(a.serial);
    // 此槽的上传已经完成。即使暂停中撤销切换，也不必等下一次复用槽位。
    a.slots[a.index].uploads.clear();
    // 上传完成后保留旧描述符，帧边界确认最新请求时才一起替换。
    a.nextWeights = std::move(weights);
    a.nextArena = std::move(arena);
    net.rawWeights = {};
}

void Render12::discardModel() {
    data->nextWeights = nullptr;
    data->nextArena = nullptr;
}

void Render12::commitModel() {
    auto &a = *data;
    a.weights = std::move(a.nextWeights);
    a.arena = std::move(a.nextArena);
    a.structured(22, a.weights, false, 16);
    a.structured(23, a.arena, false);
    a.structured(24, a.history, false);
    a.structured(25, a.arena, true);
    a.structured(26, a.history, true);
    if (a.stats) {
        a.structured(27, a.stats, true);
    }
    for (auto &slot : a.slots) {
        slot.pending = false;
    }
    a.clear = true;
}

void Render12::reset() {
    data->clear = data->resetFsr = true;
}
void Render12::finish() {
    data->wait(data->serial);
    data->retireFrayxel();
}

// 缓存两套 PSO。上一帧可能还在显卡队列里，只交换引用就不用等 GPU 停下来。
void Render12::prepareMode(const Config &cfg) {
    auto &a = *data;
    a.pendingFx.reset();
    int ring = 0;
    int fine = 0;
    int performance = 0;
    if (a.fx && a.fx->sdk == 75 && a.fx->s12 && a.fx->api12.abiVersion == FXRT_ABI_V2) {
        ring = frayxelStandardRingMode(cfg, a.d.get(), a.fx->library, a.w, a.h);
        fine = frayxelStandardFineMode(cfg, a.d.get(), Frayxel::root(), a.w, a.h);
        performance = frayxelPerformanceAnchorMode(cfg, a.d.get(), Frayxel::root(), a.w, a.h);
    }
    if (a.fx && (a.fx->trial != a.fx->wantsTrial(cfg, a.w, a.h) ||
                 a.fx->standardRing != ring || a.fx->standardFine != fine ||
                 a.fx->performanceAnchor != performance ||
                 a.fx->draftInput != a.fx->inputMode081(cfg, a.w, a.h))) {
        // 复用纹理，不重写正在使用的描述符。建流失败时旧会话仍然完整。
        a.retireFrayxel();
        a.wait(a.serial);
        auto next = std::make_unique<FrayxelDx>();
        next->convert = a.fx->convert;
        for (unsigned i = 0; i < a.fx->factor; ++i) {
            next->images[i] = a.fx->images[i];
        }
        next->open(a.d.get(), a.queue.get(), cfg, a.w, a.h);
        next->draftGpu = a.fx->draftGpu;
        next->selectInput(cfg, a.input);
        a.pendingFx = std::move(next);
    }
    if ((cfg.filter == 3 || cfg.filter == 4) && !a.alternate) {
        auto format = bgra;
        if (cfg.nativeHdr) {
            format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        }
        a.alternate = a.graphics(cfg.scaleShader(), format);
    }
    if (!cfg.fg || cfg.frayxel || cfg.fsrGenerate || isRife(cfg.model) || cfg.renderer != "dx12") {
        return;
    }
    int i = convolutionMode(cfg);
    if (!a.kernels[i]) {
        a.kernels[i] = a.compute(graphKernels[i].name, graphKernels[i].resource);
    }
}
void Render12::switchMode() {
    if (data->pendingFx) {
        data->fx = std::move(data->pendingFx);
    }
    if (data->c.filter == 3 || data->c.filter == 4) {
        std::swap(data->scale, data->alternate);
    }
}

ID3D11Texture2D *Render12::captureTarget() {
    auto &a = *data;
    int i = 1 - a.current;
    if (a.used[i]) {
        check(a.ctx->Wait(a.done11.get(), a.used[i]));
    }
    return a.bridge[i].get();
}

void Render12::input(ID3D11Texture2D *frame) {
    auto &a = *data;
    if (frame) {
        a.ctx->CopyResource(captureTarget(), frame);
    }
    int i = a.current ^= 1;
    check(a.ctx->Signal(a.ready11.get(), ++a.copies));
    a.ctx->Flush();
    check(a.queue->Wait(a.ready.get(), a.copies));
    if (a.pack) {
        a.begin();
        a.draw(a.pack, a.input[i], a.encoded[i]);
        a.submit();
        a.used[i] = a.serial;
    }
}

void Render12::temporal(double dt) {
    auto &a = *data;
    const bool reset = a.resetFsr || !(dt >= 1 && dt <= 150);
    // 限制 SDK 内部描述符和帧常量的在途数量。D3D11 捕获端也必须等两张输入都读完。
    a.wait(a.fsrFence[a.current]);
    a.begin();
    auto cmd = a.cmd.get();
    auto &current = a.frame(a.current);
    auto *previous = &current;
    float delta = 16.67f;
    if (!reset) {
        previous = &a.frame(1 - a.current);
        delta = float(dt);
    }
    constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
    a.transition(a.vectors.res, common, uav);
    a.transition(a.depth.res, common, uav);
    cmd->SetComputeRootSignature(a.graph.get());
    cmd->SetPipelineState(a.estimate.get());
    const int params[] = {a.w, a.h, int(reset)};
    cmd->SetComputeRoot32BitConstants(0, 3, params, 0);
    cmd->SetComputeRootDescriptorTable(2, a.srv(*previous));
    cmd->SetComputeRootDescriptorTable(3, a.srv(current));
    cmd->SetComputeRootDescriptorTable(8, a.view(32));
    cmd->SetComputeRootDescriptorTable(9, a.view(33));
    cmd->Dispatch((a.w + 7) / 8, (a.h + 7) / 8, 1);
    a.transition(a.vectors.res, uav, read);
    a.transition(a.depth.res, uav, read);
    if (a.convert) {
        a.draw(a.convert, current, a.scaled);
        a.transition(a.scaled.res, common, read);
    } else {
        a.transition(a.scaled.res, common, uav);
    }
    if (a.c.fsrGenerate) {
        a.transition(a.middle.res, common, uav);
    }
    a.fsr->dispatch(cmd, current.res.get(), a.depth.res.get(), a.vectors.res.get(), a.scaled.res.get(),
                    a.middle.res.get(), delta, a.c.strength, reset);
    a.transition(a.vectors.res, read, common);
    a.transition(a.depth.res, read, common);
    a.transition(a.scaled.res, read, common);
    if (a.c.fsrGenerate) {
        a.transition(a.middle.res, uav, common);
    }
    a.submit();
    a.used[0] = a.used[1] = a.fsrFence[a.current] = a.serial;
    a.resetFsr = false;
}

bool Render12::cut(Network &net, double budgetMs) {
    auto &a = *data;
    if (!a.stats || budgetMs <= 0) {
        return false;
    }
    a.begin();
    auto cmd = a.cmd.get();
    cmd->CopyBufferRegion(a.stats.get(), 0, a.zeros.get(), 0, 40);
    a.transition(a.stats, dest, uav);
    cmd->SetComputeRootSignature(a.graph.get());
    cmd->SetComputeRootDescriptorTable(2, a.srv(a.frame(1 - a.current)));
    cmd->SetComputeRootDescriptorTable(3, a.srv(a.frame(a.current)));
    cmd->SetComputeRootDescriptorTable(8, a.view(27));
    constexpr UINT groups[][3] = {{6, 3, 1}, {12, 9, 1}, {12, 9, 2}, {4, 1, 1}};
    if (net.rife) {
        cmd->SetComputeRoot32BitConstants(0, 20, &net.render, 0);
        cmd->SetPipelineState(a.detector[0].get());
        cmd->Dispatch(1, 1, 1);
    } else {
        for (int i = 0; i < 4; ++i) {
            cmd->SetPipelineState(a.detector[i].get());
            cmd->Dispatch(groups[i][0], groups[i][1], groups[i][2]);
            a.barrier(a.stats);
        }
    }
    a.transition(a.stats, uav, D3D12_RESOURCE_STATE_COPY_SOURCE);
    cmd->CopyBufferRegion(a.readback.get(), 0, a.stats.get(), 0, 40);
    a.transition(a.stats, D3D12_RESOURCE_STATE_COPY_SOURCE, dest);
    a.submit();
    a.used[0] = a.used[1] = a.serial;
    auto start = std::chrono::steady_clock::now();
    while (a.done->GetCompletedValue() < a.serial) {
        if (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() > budgetMs) {
            return false;
        }
        std::this_thread::yield();
    }
    void *ptr;
    check(a.readback->Map(0, nullptr, &ptr));
    bool result = classifyScene(net, static_cast<UINT *>(ptr));
    a.readback->Unmap(0, nullptr);
    return result;
}

void Render12::readTimings(double &pair, double &mid, double *extra, FsfgTiming *timing) {
    auto &a = *data;
    for (auto &slot : a.slots) {
        if (!slot.pending) {
            continue;
        }
        auto done = a.done->GetCompletedValue();
        if (timing && done == UINT64_MAX) {
            throw std::runtime_error("engine.lost");
        }
        if (slot.done > done) {
            continue;
        }
        slot.pending = false;
        if (timing && !a.frequency) {
            ++timing->invalid;
            continue;
        }
        void *ptr;
        check(slot.timing->Map(0, nullptr, &ptr));
        auto ticks = static_cast<UINT64 *>(ptr);
        if (timing) {
            timing->record(ticks[0], ticks[1], ticks[2], a.frequency, slot.extra);
        }
        auto smooth = [&](double &old, UINT64 delta) {
            double value = 1000. * delta / a.frequency;
            if (old) {
                old = old * .8 + value * .2;
            } else {
                old = value;
            }
        };
        if (slot.extra && extra && ticks[0] < ticks[2]) {
            smooth(*extra, ticks[2] - ticks[0]);
        } else if (!slot.extra && ticks[0] < ticks[1] && ticks[1] < ticks[2]) {
            smooth(pair, ticks[1] - ticks[0]);
            smooth(mid, ticks[2] - ticks[1]);
        }
        slot.timing->Unmap(0, nullptr);
    }
}

void Render12::generate(Network &net, int phase, int factor, double &pair, double &mid, double *extra, bool sample,
                        FsfgTiming *timing) {
    auto &a = *data;
    a.begin();
    auto cmd = a.cmd.get();
    readTimings(pair, mid, extra, timing);
    // 两张命令列表共用一段时间戳，等第二张画完中间帧才读回。
    const bool sliced = phase == 1 && net.pairSlices > 1;
    const int timingIndex = (a.index + int(sliced)) % 6;
    const bool measure = sample && (phase == 1 || (phase == 2 && net.linear && extra));
    auto mark = [&](int offset) {
        if (measure) {
            cmd->EndQuery(a.timestamps.get(), D3D12_QUERY_TYPE_TIMESTAMP, timingIndex * 3 + offset);
        }
    };
    mark(0);
    if (measure && phase == 2) {
        mark(1);
    }
    float time[] = {.5f, float(bool(net.previousPair)), 0.f, 0.f};
    if (!net.linear) {
        time[0] = float(phase) / factor;
    }
    auto first = a.srv(a.frame(1 - a.current)), second = a.srv(a.frame(a.current));
    auto bind = [&] {
        cmd->SetComputeRootSignature(a.graph.get());
        cmd->SetComputeRoot32BitConstants(1, 4, time, 0);
        cmd->SetComputeRootDescriptorTable(2, first);
        cmd->SetComputeRootDescriptorTable(3, second);
        cmd->SetComputeRootDescriptorTable(5, a.view(22));
        cmd->SetComputeRootDescriptorTable(8, a.view(25));
    };
    bind();
    if (a.c.staticHud && phase == 1) {
        if (a.clear) {
            a.transition(a.history, uav, dest);
            cmd->CopyBufferRegion(a.history.get(), 0, a.zeros.get(), 0, a.history->GetDesc().Width);
            a.transition(a.history, dest, uav);
            a.clear = false;
        }
        cmd->SetComputeRoot32BitConstants(0, 20, &net.render, 0);
        cmd->SetComputeRootDescriptorTable(9, a.view(26));
        auto dispatch = [&](Pipeline &pipeline, int cols) {
            cmd->SetPipelineState(pipeline.get());
            cmd->Dispatch((a.w + cols - 1) / cols, (a.h + 7) / 8, 1);
            a.barrier(a.history);
        };
        if (net.hudWords) {
            dispatch(a.bits[0], 32);
            dispatch(a.bits[1], 256);
            dispatch(a.bits[2], 8);
        } else {
            dispatch(a.hud[0], 8);
            dispatch(a.hud[1], 8);
        }
    }
    size_t begin = 0;
    if (phase != 1) {
        begin = net.phaseStart;
        if (net.linear) {
            begin = net.plan.size();
        }
    }
    int previous = -1;
    for (size_t i = begin; i < net.plan.size(); ++i) {
        if (sliced && int(i) == net.phaseStart / 2) {
            a.submit();
            a.begin();
            bind();
            previous = -1;
        }
        if (int(i) == net.phaseStart) {
            mark(1);
        }
        auto &step = net.step(i);
        if (!step.x) {
            continue;
        }
        if (step.shader != previous) {
            cmd->SetPipelineState(a.kernels[step.shader].get());
        }
        previous = step.shader;
        cmd->SetComputeRoot32BitConstants(0, 20, &step.constants, 0);
        cmd->Dispatch(step.x, step.y, step.z);
        if (i + 1 < net.plan.size()) {
            a.barrier(a.arena);
        }
    }
    if (net.phaseStart == int(net.plan.size()) && (!timing || phase == 1)) {
        mark(1);
    }
    if (net.linear) {
        time[0] = float(phase) / factor;
        time[2] = 1;
    }
    a.transition(a.arena, uav, pixels);
    a.transition(a.history, uav, pixels);
    a.transition(a.middle.res, common, target);
    a.viewport(a.middle, 0, 0, float(a.w), float(a.h));
    cmd->SetGraphicsRootSignature(a.graph.get());
    cmd->SetPipelineState(a.generate.get());
    cmd->SetGraphicsRoot32BitConstants(0, 20, &net.render, 0);
    cmd->SetGraphicsRoot32BitConstants(1, 4, time, 0);
    cmd->SetGraphicsRootDescriptorTable(2, first);
    cmd->SetGraphicsRootDescriptorTable(3, second);
    cmd->SetGraphicsRootDescriptorTable(4, a.srv(a.mask));
    cmd->SetGraphicsRootDescriptorTable(6, a.view(23));
    cmd->SetGraphicsRootDescriptorTable(7, a.view(24));
    cmd->DrawInstanced(3, 1, 0, 0);
    a.transition(a.middle.res, target, common);
    a.transition(a.history, pixels, uav);
    a.transition(a.arena, pixels, uav);
    if (measure) {
        mark(2);
        auto &slot = a.slots[a.index];
        slot.extra = phase == 2;
        cmd->ResolveQueryData(a.timestamps.get(), D3D12_QUERY_TYPE_TIMESTAMP, a.index * 3, 3, slot.timing.get(), 0);
        slot.pending = true;
    }
    a.submit();
    a.used[0] = a.used[1] = a.serial;
}

unsigned Render12::frayxel(double pts, bool reset, double &pair, double &mid, double target) {
    auto &a = *data;
    auto &fx = *a.fx;
    fx.schedule(pts, reset, target);
    int slot = 0;
    if (fx.standardRing == 1) {
        if (reset) {
            a.retireFrayxel();
            fx.standardSlot = 0;
        }
        slot = fx.standardSlot;
        a.retireFrayxel(slot);
    } else {
        a.retireFrayxel();
    }
    auto *source = &fx.images[0];
    if (fx.directInput) {
        source = &a.input[a.current];
        if (fx.s12) {
            a.begin();
        }
    } else {
        a.begin();
        a.draw(fx.convert, a.frame(a.current), fx.images[0], 1, fx.fullCopy);
    }
    unsigned mask = 0;
    if (fx.s11) {
        auto submit = [&](bool restart) {
            // On12 与转换命令共用队列。Flush 后的同一个信号可覆盖两次提交，
            // 即使 SDK 返回失败，也要先登记分配器的安全复用时间。
            bool combined = fx.queued && !fx.directInput;
            if (combined) {
                a.execute();
            } else if (!fx.directInput) {
                a.submit();
            }
            int result = fx.submit11(pts, restart, mask, a.current);
            a.signal();
            if (combined) {
                a.slots[a.index].done = a.serial;
            }
            return result;
        };
        int rc = submit(reset);
        if (fx.directInput && (rc == FXRT_INVALID || rc == FXRT_UNSUPPORTED)) {
            // 格式查询通过后，驱动仍可能拒绝共享纹理。Release 和 Flush 已完成，
            // 在同一队列重画一次并重置历史，后续帧继续使用原来的 RGBA8 包装。
            fx.directInput = false;
            a.begin();
            a.draw(fx.convert, a.frame(a.current), fx.images[0], 1, fx.fullCopy);
            rc = submit(true);
        }
        if (rc < 0) {
            Frayxel::check(rc);
        }
        fx.timing(fx.api11, fx.s11);
    } else {
        FxRtInput12 in{};
        fx.input(in, pts, reset);
        in.slot = UINT(slot);
        in.commands = a.cmd.get();
        in.current = source->res.get();
        constexpr auto read = D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE;
        a.transition(source->res, common, read);
        for (unsigned i = 1; i <= fx.outputs(); ++i) {
            in.outputs[i - 1] = fx.images[i].res.get();
            a.transition(fx.images[i].res, common, uav);
        }
        FxRtResult out{sizeof out};
        int rc = FXRT_OK;
        if (fx.adaptive) {
            rc = fx.recordPhases(fx.s12, &in, &fx.phases, &out);
        } else {
            rc = fx.api12.record(fx.s12, &in, &out);
        }
        if (fx.directInput && (rc == FXRT_INVALID || rc == FXRT_UNSUPPORTED)) {
            // SDK 校验失败时尚未占用槽位。丢弃未提交的屏障，改用转换纹理重新建历史。
            // 本会话关闭直读，重试失败时直接上报。
            check(a.cmd->Close());
            fx.directInput = false;
            if (fx.draftInput) {
                fx.queued = false;
            }
            return frayxel(pts, true, pair, mid, target);
        }
        if (rc < 0) {
            Frayxel::check(rc);
        }
        a.transition(source->res, read, common);
        for (unsigned i = 1; i <= fx.outputs(); ++i) {
            a.transition(fx.images[i].res, uav, common);
        }
        try {
            a.submit();
        } catch (...) {
            if (rc != FXRT_NOT_READY && SUCCEEDED(a.d->GetDeviceRemovedReason())) {
                fx.api12.cancel(fx.s12, UINT(slot));
            }
            throw;
        }
        // 呈现和生成在同一队列有序执行。旧试验下次输入前等槽 0，
        // 三槽候选仅在复用时归还；纹理与围栏都由会话持有。
        if (rc != FXRT_NOT_READY) {
            if (fx.standardRing == 1) {
                // Execute/Signal 已成功。先保留围栏，即使 SDK 登记失败，析构也不能漏掉该槽。
                fx.standardFences[slot] = a.serial;
                Frayxel::check(fx.api12.submitted(fx.s12, UINT(slot), a.done.get(), a.serial));
                fx.standardSlot = (slot + 1) % 3;
            } else {
                Frayxel::check(fx.api12.submitted(fx.s12, 0, a.done.get(), a.serial));
                fx.pendingFence = a.serial;
                if (!fx.queued) {
                    a.retireFrayxel();
                }
            }
            mask = out.validMask & fx.mask();
        }
    }
    a.used[a.current] = a.serial;
    pair = fx.pair;
    mid = fx.mid;
    return mask;
}
const PhasePlan &Render12::frayxelPlan() const {
    return data->fx->plan;
}
void Render12::selectPhase(int phase) {
    data->fx->phase = phase;
}
const char *Render12::frayxelInput() const {
    auto &fx = *data->fx;
    if (fx.draftInput) {
        if (fx.directInput) {
            if (fx.queued) {
                return "081-direct-deferred";
            }
            return "081-direct-sync";
        }
        if (fx.fullCopy) {
            if (fx.queued) {
                return "081-ai-copy-combined";
            }
            return "081-ai-copy";
        }
        return "081-converted-fallback";
    }
    if (fx.performanceAnchor == 1) {
        return "performance-sparse-anchor-converted-sync";
    }
    if (fx.standardFine == 1) {
        return "standard-fine-anchor-converted-sync";
    }
    if (fx.standardRing == 1) {
        return "standard-v2-three-slot-converted";
    }
    if (fx.trial && fx.s11) {
        if (fx.directInput) {
            return "ai-performance-direct";
        }
        return "ai-performance-full-copy-combined";
    }
    if (fx.trial && !data->c.fxPerformance) {
        // HALF_FLOW 在建流时选定，格式回退只改变输入和同步路径。
        if (fx.queued) {
            if (fx.directInput) {
                return "standard-half-direct-deferred";
            }
            if (fx.fullCopy) {
                return "standard-half-full-copy-deferred";
            }
        }
        return "standard-half-converted-sync";
    }
    if (fx.queued && fx.s12) {
        if (fx.directInput) {
            return "direct-deferred";
        }
        return "full-copy-deferred";
    }
    if (fx.queued && !fx.directInput) {
        return "full-copy-combined";
    }
    if (fx.directInput) {
        return "direct";
    }
    if (fx.fullCopy) {
        return "full-copy";
    }
    return "legacy";
}
uint64_t Render12::frayxelBytes() const {
    auto &fx = *data->fx;
    if (fx.s12 && fx.api12.imageBytes) {
        return fx.api12.imageBytes(fx.s12);
    }
    return 0;
}
bool Render12::frayxelBalancedActive() const {
    return data->fx->balancedActive;
}
void Render12::output(bool generated, Overlay &overlay, HWND hwnd, bool hide) {
    auto &a = *data;
    a.begin();
    auto &src = a.outputFrame(generated);
    auto &screen = a.back[a.swap->GetCurrentBackBufferIndex()];
    auto *dst = &screen;
    if (a.unpack) {
        dst = &a.hdr;
    }
    // 最后一次写入后备缓冲区后保持 RT，叠加层绘完才切回 Present。
    bool finalPass = dst == &screen;
    if (a.rcas) {
        a.draw(a.scale, src, a.temp);
        a.draw(a.rcas, a.temp, *dst, 1, false, finalPass);
    } else {
        float ratio = a.c.ratio;
        if (a.c.fsrUpscale && (!generated || a.c.fsrGenerate)) {
            ratio = 1.f;
        }
        a.draw(a.scale, src, *dst, ratio, false, finalPass);
    }
    if (a.unpack) {
        a.draw(a.unpack, a.hdr, screen, 0, false, true);
    }
    if (a.overlay) {
        auto draw = [&](const Layer &layer, float x, float y, float w, float h) {
            if (layer.pixels.empty()) {
                return;
            }
            int id = &layer == &overlay.stats;
            auto &slot = a.slots[a.index];
            auto &image = slot.layers[id];
            if (slot.revisions[id] != layer.revision) {
                image = a.texture(10 + a.index * 2 + id, layer.w, layer.h, bgra, false, layer.pixels.data());
                slot.revisions[id] = layer.revision;
            }
            a.viewport(screen, x, y, w, h);
            a.cmd->SetPipelineState(a.overlay.get());
            a.cmd->SetGraphicsRootDescriptorTable(2, a.srv(image));
            a.cmd->DrawInstanced(3, 1, 0, 0);
        };
        layoutOverlay(nullptr, overlay, a.c, hwnd, a.ow, a.oh, a.w, a.h, hide, draw);
    }
    a.transition(screen.res, target, common);
    a.submit();
    a.used[a.current] = a.serial;
}

int testFrayxelStandardRing(bool anchor, bool performance) {
    int w = 1280;
    int h = 720;
    int count = 9;
    wchar_t directory[32768]{};
    DWORD length = GetEnvironmentVariableW(L"CHIHAYA_QUALITY_DIR", directory, 32768);
    if (!length || length >= 32768 || fs::exists(directory)) {
        throw std::runtime_error("Frayxel quality requires a new CHIHAYA_QUALITY_DIR");
    }
    fs::path output = directory;
    fs::create_directories(output);
    std::ofstream file(output / "results.jsonl");
    auto emit = [&](Json row) {
        file << row.dump() << '\n';
        file.flush();
        if (!file) {
            throw std::runtime_error("Cannot write Frayxel quality report");
        }
        std::cout << row.dump() << std::endl;
    };
    if (!SetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD", nullptr) ||
        !SetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_V2", nullptr) ||
        !SetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_ANCHOR", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_FRAY_PERFORMANCE", nullptr) ||
        !SetEnvironmentVariableW(L"CHIHAYA_FRAY_PERFORMANCE_ANCHOR", L"0") ||
        !SetEnvironmentVariableW(L"CHIHAYA_FRAY_STANDARD_RING3", L"0")) {
        throw std::runtime_error("Cannot isolate Frayxel three-slot quality");
    }
    com_ptr<IDXGIFactory6> factory;
    com_ptr<IDXGIAdapter1> adapter;
    check(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())));
    check(factory->EnumAdapterByGpuPreference(0, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE,
                                              IID_PPV_ARGS(adapter.put())));
    DXGI_ADAPTER_DESC1 gpu{};
    check(adapter->GetDesc1(&gpu));
    if (gpu.VendorId != 0x10de || gpu.DeviceId != 0x2f04) {
        throw std::runtime_error("Frayxel quality requires the verified RTX 5070");
    }
    com_ptr<ID3D11Device> dev;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0,
                            D3D11_SDK_VERSION, dev.put(), nullptr, ctx.put()));
    Config c(Json{{"fg", true}, {"renderer", "dx12"}, {"fg_engine", "frayxel"}, {"filter", 1},
                  {"factor", 2}, {"fx_ai", false}, {"fx_dx11", false}, {"fx_performance", performance},
                  {"fx_wide", false}, {"fx_pixel", false}, {"native_hdr", false}, {"hdr", false},
                  {"adaptive", false}, {"autotune", false}});
    c.implementationStandard = 2147483647;
    c.plusOptimizations = false;
    unsigned masks[2][9]{};
    int slots[2][9]{};
    int expectedSlots[9]{0, 1, 2, 0, 1, 0, 1, 2, 0};
    std::vector<std::vector<BYTE>> pixels[2];
    bool valid = true;
    std::string model = "Frayxel Standard";
    if (performance) {
        model = "Frayxel Performance";
    }
    emit(Json{{"kind", "scope"}, {"model", model}, {"renderer", "dx12"},
               {"api", "dx12"}, {"gpu", utf8(gpu.Description)}, {"w", w}, {"h", h},
               {"factor", 2}, {"plus_executed", false}, {"inputs_per_mode", count},
               {"candidate", anchor},
               {"reset_index", 5}, {"max_byte_error_limit", 0},
               {"scope", "production input/record/readback, reset, finish and mode-drain; no performance verdict"}});
    for (int mode = 0; mode < 2; ++mode) {
        const wchar_t *option = L"0";
        if (mode == 1) {
            option = L"1";
        }
        const wchar_t *key = L"CHIHAYA_FRAY_STANDARD_RING3";
        if (anchor) {
            key = L"CHIHAYA_FRAY_STANDARD_ANCHOR";
        }
        if (performance) {
            key = L"CHIHAYA_FRAY_PERFORMANCE_ANCHOR";
        }
        if (!SetEnvironmentVariableW(key, option)) {
            throw std::runtime_error("Cannot select Frayxel quality mode");
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = UINT(w);
        desc.Height = UINT(h);
        desc.Format = bgra;
        Render12 renderer(factory.get(), adapter.get(), dev.get(), nullptr, desc, w, h, c);
        auto &a = *renderer.data;
        int expectedRing = mode;
        int expectedFine = 0;
        if (anchor) {
            expectedRing = 0;
            expectedFine = mode;
        }
        int expectedPerformance = 0;
        if (performance) {
            expectedFine = 0;
            expectedPerformance = mode;
        }
        if (a.fx->standardRing != expectedRing || a.fx->standardFine != expectedFine ||
            a.fx->performanceAnchor != expectedPerformance ||
            a.fx->trial || a.fx->directInput || a.fx->queued) {
            throw std::runtime_error("Frayxel quality did not isolate the requested three-slot path");
        }
        emit(Json{{"kind", "dispatch"}, {"mode", mode}, {"fine_anchor", a.fx->standardFine},
                   {"performance_anchor", a.fx->performanceAnchor},
                   {"ring3", a.fx->standardRing}, {"input_path", renderer.frayxelInput()}});
        std::vector<Resource> copies(count);
        std::vector<UINT> input(w * h);
        UINT pitch = (UINT(w) * 4 + 255) & ~255u;
        for (int i = 0; i < count; ++i) {
            for (int y = 0; y < h; ++y) {
                for (int x = 0; x < w; ++x) {
                    UINT color = 0xff101010u;
                    int left = 96 + i * 8;
                    if (anchor) {
                        color = 0xff000000u | UINT((x * 3 + y * 5) % 96) * 0x010101u;
                        left = 96;
                        if (i >= 3) {
                            left += (i - 2) * 13;
                        }
                    }
                    if (x >= left && x < left + 128 && y >= 200 && y < 456) {
                        UINT red = 160 + UINT(((x - left) * 17 + y * 31) % 96);
                        UINT green = UINT((x * 13 + y * 7) % 128);
                        color = 0xff000040u | red << 16 | green << 8;
                    }
                    input[y * w + x] = color;
                }
            }
            ctx->UpdateSubresource(renderer.captureTarget(), 0, nullptr, input.data(), UINT(w * 4), 0);
            renderer.input(nullptr);
            bool reset = i == 0 || i == 5;
            int slot = a.fx->standardSlot;
            if (reset) {
                slot = 0;
            }
            slots[mode][i] = slot;
            if (!anchor && mode == 1 && slot != expectedSlots[i]) {
                valid = false;
            } else if ((anchor || mode == 0) && slot != 0) {
                valid = false;
            }
            double pair = 0;
            double mid = 0;
            masks[mode][i] = renderer.frayxel(10. + i * 32., reset, pair, mid, 60.);
            unsigned expected = 1;
            if (reset) {
                expected = 0;
            }
            if (masks[mode][i] != expected) {
                valid = false;
            }
            if (!anchor && mode == 1 && (a.fx->standardSlot != (slot + 1) % 3 || !a.fx->standardFences[slot])) {
                valid = false;
            }
            if (!masks[mode][i]) {
                continue;
            }
            auto copy = a.buffer(UINT64(pitch) * h, D3D12_HEAP_TYPE_READBACK, dest);
            auto &image = a.fx->images[1];
            a.begin();
            a.transition(image.res, common, D3D12_RESOURCE_STATE_COPY_SOURCE);
            D3D12_TEXTURE_COPY_LOCATION dst{copy.get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            dst.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, UINT(w), UINT(h), 1, pitch};
            D3D12_TEXTURE_COPY_LOCATION src{image.res.get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            a.cmd->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            a.transition(image.res, D3D12_RESOURCE_STATE_COPY_SOURCE, common);
            a.submit();
            copies[i] = std::move(copy);
        }
        renderer.finish();
        for (int i = 0; i < 3; ++i) {
            if (a.fx->standardFences[i]) {
                valid = false;
            }
        }
        pixels[mode].resize(count);
        for (int i = 0; i < count; ++i) {
            if (!copies[i]) {
                continue;
            }
            void *data = nullptr;
            check(copies[i]->Map(0, nullptr, &data));
            pixels[mode][i].resize(size_t(w) * h * 4);
            for (int y = 0; y < h; ++y) {
                std::memcpy(pixels[mode][i].data() + size_t(y) * w * 4,
                            static_cast<const BYTE *>(data) + size_t(y) * pitch, size_t(w) * 4);
            }
            copies[i]->Unmap(0, nullptr);
        }
        if (mode == 1) {
            // 先留下队列工作，再验证 Plus 只做 prepare/drain，不执行 Plus 帧。
            ctx->UpdateSubresource(renderer.captureTarget(), 0, nullptr, input.data(), UINT(w * 4), 0);
            renderer.input(nullptr);
            double pair = 0;
            double mid = 0;
            renderer.frayxel(330., false, pair, mid, 60.);
            Config plus = c;
            plus.plusOptimizations = true;
            renderer.prepareMode(plus);
            for (int i = 0; i < 3; ++i) {
                if (a.fx->standardFences[i]) {
                    valid = false;
                }
            }
            renderer.switchMode();
            bool plusStable = a.fx->standardRing == 0 && a.fx->standardFine == 0 && a.fx->performanceAnchor == 0;
            renderer.prepareMode(c);
            renderer.switchMode();
            bool restarted = a.fx->standardRing == 1 && a.fx->standardSlot == 0 && a.fx->id == 0;
            if (anchor) {
                restarted = a.fx->standardRing == 0 && a.fx->standardFine == 1 && a.fx->id == 0;
            }
            if (performance) {
                restarted = a.fx->standardRing == 0 && a.fx->performanceAnchor == 1 && a.fx->id == 0;
            }
            ctx->UpdateSubresource(renderer.captureTarget(), 0, nullptr, input.data(), UINT(w * 4), 0);
            renderer.input(nullptr);
            unsigned mask = renderer.frayxel(362., true, pair, mid, 60.);
            renderer.finish();
            bool drained = true;
            for (int i = 0; i < 3; ++i) {
                if (a.fx->standardFences[i]) {
                    drained = false;
                }
            }
            bool ok = plusStable && restarted && mask == 0 && drained;
            valid = valid && ok;
            emit(Json{{"kind", "mode_drain"}, {"plus_stream_stable", plusStable},
                       {"ordinary_restarted", restarted}, {"restart_warmup_mask", mask},
                       {"finish_drained", drained}, {"plus_frames_executed", 0}, {"pass", ok}});
        }
        emit(Json{{"kind", "slots"}, {"mode", mode}, {"slots", slots[mode]},
                   {"masks", masks[mode]}, {"finish_completed", true}});
    }
    int frames = 0;
    for (int i = 0; i < count; ++i) {
        if (pixels[0][i].empty() && pixels[1][i].empty()) {
            continue;
        }
        if (pixels[0][i].size() != pixels[1][i].size()) {
            throw std::runtime_error("Frayxel quality output sizes differ");
        }
        int maximum = 0;
        int alpha = 0;
        for (size_t j = 0; j < pixels[0][i].size(); ++j) {
            maximum = std::max(maximum, std::abs(int(pixels[0][i][j]) - int(pixels[1][i][j])));
            if (j % 4 == 3 && (pixels[0][i][j] != 255 || pixels[1][i][j] != 255)) {
                ++alpha;
            }
        }
        bool ok = maximum == 0 && alpha == 0 && masks[0][i] == masks[1][i];
        valid = valid && ok;
        ++frames;
        emit(Json{{"kind", "frame"}, {"input_index", i}, {"max_abs_byte", maximum},
                   {"alpha_errors", alpha}, {"mask", masks[1][i]}, {"pass", ok}});
    }
    valid = valid && frames == 7;
    emit(Json{{"kind", "summary"}, {"pass", valid}, {"compared_frames", frames},
               {"models_executed", Json::array({model})}, {"plus_frames_executed", 0},
               {"performance_measured", false}, {"player_experience_tested", false}});
    if (!valid) {
        return 107;
    }
    return 0;
}

int testFsr3(bool lowPower) {
    com_ptr<IDXGIFactory6> factory;
    check(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())));
    com_ptr<IDXGIAdapter1> adapter;
    auto preference = DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE;
    if (lowPower) {
        preference = DXGI_GPU_PREFERENCE_MINIMUM_POWER;
    }
    check(factory->EnumAdapterByGpuPreference(0, preference, IID_PPV_ARGS(adapter.put())));
    DXGI_ADAPTER_DESC1 info{};
    check(adapter->GetDesc1(&info));
    fprintf(stderr, "GPU %04x:%04x\n", info.VendorId, info.DeviceId);
    com_ptr<ID3D11Device> dev;
    com_ptr<ID3D11DeviceContext> ctx;
    check(D3D11CreateDevice(adapter.get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION,
                            dev.put(), nullptr, ctx.put()));
    constexpr int w = 384, h = 216;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = w * 2;
    desc.Height = h * 2;
    desc.Format = bgra;
    std::vector<UINT> image(w * h);
    for (int mode : {3, 2, 1}) {
        bool sr = mode & 1, fg = mode & 2;
        int scale = 1 + int(sr);
        Config cfg(Json{{"renderer", "dx12"}, {"fsr3_upscale", sr}, {"fsr3_generate", fg}, {"fg", fg}, {"filter", 1}});
        Render12 renderer(factory.get(), adapter.get(), dev.get(), nullptr, desc, w, h, cfg);
        auto &a = *renderer.data;
        auto center = [&](const Texture &t, int left) {
            UINT pitch = (t.w * 4 + 255) & ~255u;
            auto copy = a.buffer(pitch * t.h, D3D12_HEAP_TYPE_READBACK, dest);
            a.begin();
            D3D12_TEXTURE_COPY_LOCATION out{copy.get(), D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT};
            out.PlacedFootprint.Footprint = {DXGI_FORMAT_R8G8B8A8_UNORM, UINT(t.w), UINT(t.h), 1, pitch};
            D3D12_TEXTURE_COPY_LOCATION src{t.res.get(), D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX};
            a.cmd->CopyTextureRegion(&out, 0, 0, 0, &src, nullptr);
            a.slots[a.index].uploads.push_back(copy);
            a.submit();
            renderer.finish();
            void *ptr;
            check(copy->Map(0, nullptr, &ptr));
            double sum = 0, weight = 0, contrast = 0;
            int samples = 0;
            for (int y = 0; y < t.h; ++y) {
                for (int x = 0; x < t.w; ++x) {
                    int red = static_cast<BYTE *>(ptr)[y * pitch + 4 * x];
                    sum += (x + .5) * red;
                    weight += red;
                    // 取棋盘格内部，检查条纹相位。单纯叠加前后帧也能得到正确的质心。
                    int dx = x / scale - left, dy = y / scale;
                    if (dx >= 10 && dx < 70 && dy >= 74 && dy < 134 && dx % 5 == 2 && dy % 5 == 2) {
                        contrast += (2 * ((dx / 5 + dy / 5) % 2) - 1) * red;
                        ++samples;
                    }
                }
            }
            copy->Unmap(0, nullptr);
            if (weight < 200000) {
                throw std::runtime_error("empty FSR output");
            }
            return std::pair{sum / weight, contrast / samples};
        };
        double previous = 0;
        int mids = 0;
        for (int i = 0; i < 8; ++i) {
            const int left = 64 + 8 * i;
            std::fill(image.begin(), image.end(), 0xff000000u);
            constexpr UINT colors[] = {0xffc05010u, 0xffff8020u};
            for (int y = 64; y < 144; ++y) {
                for (int x = left; x < left + 80; ++x) {
                    image[y * w + x] = colors[((x - left) / 5 + y / 5) % 2];
                }
            }
            ctx->UpdateSubresource(renderer.captureTarget(), 0, nullptr, image.data(), w * 4, 0);
            renderer.input(nullptr);
            renderer.temporal(16.67);
            auto [real, detail] = center(a.scaled, left);
            double mid = 0, midDetail = 0;
            if (fg && i) {
                std::tie(mid, midDetail) = center(a.middle, left - 4);
            }
            fprintf(stderr, "mode=%d frame=%d size=%dx%d real=%.2f mid=%.2f contrast=%.2f/%.2f\n", mode, i, a.scaled.w,
                    a.scaled.h, real, mid, detail, midDetail);
            if (std::abs(real - (left + 40) * scale) > 4) {
                return 71;
            }
            if (i && mid > previous + 1 && mid < real - 1 && midDetail > 5) {
                ++mids;
            }
            previous = real;
        }
        if (fg && mids < 4) {
            return 72;
        }
    }
    return 0;
}
} // 命名空间 chihaya
