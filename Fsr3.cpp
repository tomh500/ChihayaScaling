#include "pch.h"
#include "Fsr3.h"
#include <stdexcept>
#include <string_view>
#include <vector>
#ifdef CHI_FSR3
#include <api/include/dx12/ffx_api_dx12.h>
#include <api/include/ffx_api_loader.h>
#include <framegeneration/include/ffx_framegeneration.h>
#include <upscalers/include/ffx_upscale.h>

namespace chihaya {
namespace {
void checkFsr(ffxReturnCode_t code, const char *stage) {
    if (!code) {
        return;
    }
    fprintf(stderr, "FSR3 %s failed: %u\n", stage, unsigned(code));
    throw std::runtime_error("engine.fsrFailed");
}
struct Effect {
    HMODULE dll{};
    ffxFunctions api{};
    ffxContext context{};
    ~Effect() {
        if (context) {
            api.DestroyContext(&context, nullptr);
        }
        if (dll) {
            FreeLibrary(dll);
        }
    }
    void create(ID3D12Device *device, const wchar_t *name, ffxApiHeader &desc) {
        dll = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll) {
            throw std::runtime_error("engine.fsrMissing");
        }
        ffxLoadFunctions(&api, dll);
        if (!api.Query || !api.CreateContext || !api.DestroyContext || !api.Configure || !api.Dispatch) {
            throw std::runtime_error("engine.fsrMissing");
        }
        // 同一个签名 DLL 可提供多个算法。显式选择并再次核对，避免驱动自动替换为 ML 版本。
        uint64_t count = 0;
        ffxQueryDescGetVersions versions{{FFX_API_QUERY_DESC_TYPE_GET_VERSIONS}, desc.type, device, &count};
        checkFsr(api.Query(nullptr, &versions.header), "count");
        std::vector<uint64_t> ids(count);
        std::vector<const char *> names(count);
        versions.versionIds = ids.data();
        versions.versionNames = names.data();
        checkFsr(api.Query(nullptr, &versions.header), "versions");
        for (size_t i = 0; i < count; ++i) {
            if (!names[i] || std::string_view(names[i]) != "3.1.6") {
                continue;
            }
            ffxOverrideVersion version{{FFX_API_DESC_TYPE_OVERRIDE_VERSION, desc.pNext}, ids[i]};
            ffxCreateBackendDX12Desc backend{{FFX_API_CREATE_CONTEXT_DESC_TYPE_BACKEND_DX12, &version.header}, device};
            desc.pNext = &backend.header;
            checkFsr(api.CreateContext(&context, &desc, nullptr), "create");
            ffxQueryGetProviderVersion actual{{FFX_API_QUERY_DESC_TYPE_GET_PROVIDER_VERSION}};
            checkFsr(api.Query(&context, &actual.header), "provider");
            if (actual.versionId != ids[i]) {
                break;
            }
            fprintf(stderr, "FSR3 provider %s 0x%llx\n", names[i], (unsigned long long)actual.versionId);
            return;
        }
        throw std::runtime_error("engine.fsrMissing");
    }
};
}

struct Fsr3::Data {
    Effect sr, fg;
    FfxApiDimensions2D input, display;
    uint64_t frame = 0;
};
Fsr3::~Fsr3() = default;
Fsr3::Fsr3(ID3D12Device *d, UINT w, UINT h, UINT ow, UINT oh, bool upscale, bool generate)
    : data(std::make_unique<Data>()) {
    auto &a = *data;
    a.input = {w, h};
    a.display = {ow, oh};
    if (upscale) {
        ffxCreateContextDescUpscaleVersion ver{{FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE_VERSION},
                                               FFX_UPSCALER_VERSION};
        ffxCreateContextDescUpscale desc{{FFX_API_CREATE_CONTEXT_DESC_TYPE_UPSCALE, &ver.header}};
        desc.maxRenderSize = a.input;
        desc.maxUpscaleSize = a.display;
        desc.flags = FFX_UPSCALE_ENABLE_NON_LINEAR_COLORSPACE;
        a.sr.create(d, L"amd_fidelityfx_upscaler_dx12.dll", desc.header);
    }
    if (generate) {
        ffxCreateContextDescFrameGenerationVersion ver{{FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION_VERSION},
                                                       FFX_FRAMEGENERATION_VERSION};
        ffxCreateContextDescFrameGeneration desc{{FFX_API_CREATE_CONTEXT_DESC_TYPE_FRAMEGENERATION, &ver.header}};
        desc.maxRenderSize = a.input;
        desc.displaySize = a.display;
        desc.backBufferFormat = FFX_API_SURFACE_FORMAT_R8G8B8A8_UNORM;
        a.fg.create(d, L"amd_fidelityfx_framegeneration_dx12.dll", desc.header);
    }
}
void Fsr3::dispatch(ID3D12GraphicsCommandList *cmd, ID3D12Resource *input, ID3D12Resource *depth,
                    ID3D12Resource *motion, ID3D12Resource *scaled, ID3D12Resource *middle, float ms, float sharpness,
                    bool reset) {
    auto &a = *data;
    // 桌面捕获没有相机数据。平面深度、固定投影、零抖动仅用于实验，向量单位为输入像素。
    auto fill = [&](auto &desc) {
        desc.commandList = cmd;
        desc.renderSize = a.input;
        desc.depth = ffxApiGetResourceDX12(depth);
        desc.motionVectors = ffxApiGetResourceDX12(motion);
        desc.motionVectorScale = {1, 1};
        desc.frameTimeDelta = ms;
        desc.reset = reset;
        desc.cameraNear = .1f;
        desc.cameraFar = 1000.f;
        desc.cameraFovAngleVertical = 1.04719755f;
        desc.viewSpaceToMetersFactor = 1;
    };
    if (a.sr.context) {
        ffxDispatchDescUpscale desc{{FFX_API_DISPATCH_DESC_TYPE_UPSCALE}};
        fill(desc);
        desc.color = ffxApiGetResourceDX12(input);
        desc.output = ffxApiGetResourceDX12(scaled, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
        desc.upscaleSize = a.display;
        desc.preExposure = 1;
        desc.enableSharpening = sharpness > 0;
        desc.sharpness = std::min(1.f, sharpness);
        desc.flags = FFX_UPSCALE_FLAG_NON_LINEAR_COLOR_SRGB;
        checkFsr(a.sr.api.Dispatch(&a.sr.context, &desc.header), "upscale");
        D3D12_RESOURCE_BARRIER b{};
        b.Transition = {scaled, 0, D3D12_RESOURCE_STATE_UNORDERED_ACCESS,
                        D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE};
        cmd->ResourceBarrier(1, &b);
    }
    if (!a.fg.context) {
        return;
    }
    auto &fg = a.fg;
    ffxConfigureDescFrameGeneration cfg{{FFX_API_CONFIGURE_DESC_TYPE_FRAMEGENERATION}};
    cfg.frameID = ++a.frame;
    cfg.frameGenerationEnabled = true;
    cfg.flags = FFX_FRAMEGENERATION_FLAG_NO_SWAPCHAIN_CONTEXT_NOTIFY;
    cfg.generationRect = {0, 0, int(a.display.width), int(a.display.height)};
    checkFsr(fg.api.Configure(&fg.context, &cfg.header), "configure");
    ffxDispatchDescFrameGenerationPrepareV2 prep{{FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION_PREPARE_V2}};
    fill(prep);
    prep.frameID = a.frame;
    prep.cameraRight[0] = prep.cameraUp[1] = prep.cameraForward[2] = 1;
    checkFsr(fg.api.Dispatch(&fg.context, &prep.header), "prepare");
    ffxDispatchDescFrameGeneration desc{{FFX_API_DISPATCH_DESC_TYPE_FRAMEGENERATION}};
    desc.frameID = a.frame;
    desc.commandList = cmd;
    desc.presentColor = ffxApiGetResourceDX12(scaled);
    desc.outputs[0] = ffxApiGetResourceDX12(middle, FFX_API_RESOURCE_STATE_UNORDERED_ACCESS);
    desc.numGeneratedFrames = 1;
    desc.reset = reset;
    desc.backbufferTransferFunction = FFX_API_BACKBUFFER_TRANSFER_FUNCTION_SRGB;
    desc.minMaxLuminance[1] = 100;
    desc.generationRect = cfg.generationRect;
    checkFsr(fg.api.Dispatch(&fg.context, &desc.header), "interpolate");
}
}
#else
namespace chihaya {
struct Fsr3::Data {};
Fsr3::~Fsr3() = default;
Fsr3::Fsr3(ID3D12Device *, UINT, UINT, UINT, UINT, bool, bool) { throw std::runtime_error("engine.fsrMissing"); }
void Fsr3::dispatch(ID3D12GraphicsCommandList *, ID3D12Resource *, ID3D12Resource *, ID3D12Resource *, ID3D12Resource *,
                    ID3D12Resource *, float, float, bool) {
    throw std::runtime_error("engine.fsrMissing");
}
}
#endif
