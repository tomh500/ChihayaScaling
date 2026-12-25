#pragma once
#ifdef _WIN32
#include "Settings.h"
#include "build/frayxel081-src/native/frayxel_rt.h"
#include "build/Frayxel081Hashes.h"
#include <fstream>
#include <bit>
#include <algorithm>
#include <type_traits>
#include <stdexcept>

namespace chihaya {
std::string sha256(std::string_view);
inline bool frayxelFineFile(const fs::path &path, std::string_view expected) {
    std::ifstream input(path, std::ios::binary | std::ios::ate);
    if (!input) {
        return false;
    }
    auto size = input.tellg();
    if (size <= 0 || size > 32 * 1024 * 1024) {
        return false;
    }
    std::string bytes(size_t(size), '\0');
    input.seekg(0);
    if (!input.read(bytes.data(), std::streamsize(size))) {
        return false;
    }
    return sha256(bytes) == expected;
}

static_assert(FX_MAX_OUTPUTS == 5);
#ifdef _WIN64
static_assert(sizeof(FxRtConfig) == 32);
#endif
// SDK 表只在所属 DLL 存活时有效。V2 的五个输出槽必须与 DLL 同版。
struct Frayxel {
    static constexpr uint32_t legacyAbi = 0x00010000u;
    HMODULE library{};
    int sdk = 0;
    bool balancedRequested = false;
    bool balancedActive = false;
    uint64_t id{};
    uint32_t factor{};
    bool adaptive = false;
    double previousPts = 0;
    PhaseScheduler scheduler;
    PhasePlan plan;
    FxRtPhases phases{};
    double pair{}, mid{};
    Frayxel() = default;
    Frayxel(const Frayxel&) = delete;
    ~Frayxel() {
        if (library) {
            FreeLibrary(library);
        }
    }
    static fs::path root() {
        wchar_t file[32768];
        auto n = GetModuleFileNameW(nullptr, file, 32768);
        if (!n || n >= 32768) {
            throw std::runtime_error("engine.frayxelLoad");
        }
        return fs::path(file).parent_path();
    }
    static int sdkFor(int standard) {
        if (standard == 100) {
            return 75;
        } else if (standard == 101) {
            return 75;
        } else if (standard == 102) {
            return 75;
        } else if (standard == 103) {
            return 75;
        } else if (standard == 2147483647) {
            return 81;
        }
        throw std::runtime_error("engine.frayxelMode");
    }
    fs::path sdkRoot() const {
        if (sdk == 75) {
            return root();
        } else if (sdk == 81) {
            return root() / "frayxel081";
        }
        throw std::runtime_error("engine.frayxelLoad");
    }
    void load(const wchar_t* file, const char* name, auto& api) {
        auto path = sdkRoot() / file;
        if (sdk == 81) {
            std::string_view expected;
            if (std::wstring_view(file) == L"frayxel_gpu.dll") {
                expected = frayxel_gpu_081;
            } else if (std::wstring_view(file) == L"frayxel_d3d12.dll") {
                expected = frayxel_d3d12_081;
            } else if (std::wstring_view(file) == L"frayxel_vk.dll") {
                expected = frayxel_vk_081;
            }
            if (expected.empty() || !frayxelFineFile(path, expected)) {
                throw std::runtime_error("engine.frayxelLoad");
            }
        }
        library = LoadLibraryExW(path.c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        using GetApi = int32_t (*)(uint32_t, decltype(&api));
        if (!library) {
            throw std::runtime_error("engine.frayxelLoad");
        }
        auto get = reinterpret_cast<GetApi>(GetProcAddress(library, name));
        api.structSize = sizeof api;
        if (!get || get(FXRT_ABI_V2, &api) != FXRT_OK || api.abiVersion != FXRT_ABI_V2 || api.structSize < sizeof api ||
            !api.create || !api.destroy || !api.getCaps || !api.queryFormat) {
            throw std::runtime_error("engine.frayxelLoad");
        }
        if constexpr (requires { api.record; }) {
            if (!api.record || !api.submitted || !api.cancel || !api.retire) {
                throw std::runtime_error("engine.frayxelLoad");
            }
        } else if (!api.submit) {
            throw std::runtime_error("engine.frayxelLoad");
        }
    }
    static void check(int code) {
        if (code == FXRT_DEVICE_LOST) {
            throw std::runtime_error("engine.lost");
        }
        if (code != FXRT_OK) {
            throw std::runtime_error("engine.frayxelLoad");
        }
    }
    FxRtConfig options(const Config& c, const FxRtCaps& caps, int w, int h) {
        factor = c.factor;
        adaptive = c.adaptive;
        if (sdk == 81) {
            balancedRequested = c.fxBalanced;
            if (balancedRequested && (c.fxAi || c.fxPerformance || c.fxPixel || factor < 2 || factor > 6)) {
                throw std::runtime_error("engine.frayxelMode");
            }
        }
        if (adaptive && !(caps.flags & FXRT_CAP_PHASES)) {
            throw std::runtime_error("engine.frayxelMode");
        }
        if (w < 32 || h < 32) {
            throw std::runtime_error("engine.frayxelMode");
        }
        FxRtConfig cfg{sizeof cfg};
        if (c.fxAi) {
            if (!(caps.flags & FXRT_CAP_MODEL_2X) || caps.maxModelMultiplier < 2) {
                throw std::runtime_error("engine.frayxelMode");
            }
            cfg.algorithm = FXRT_MODEL_2X;
        } else {
            if (!(caps.flags & FXRT_CAP_FLOW) || caps.maxFlowMultiplier < factor) {
                throw std::runtime_error("engine.frayxelMode");
            }
            cfg.algorithm = FXRT_FLOW;
        }
        cfg.shaderVariant = FXRT_STANDARD;
        if (c.fxPerformance) {
            cfg.shaderVariant = FXRT_PERFORMANCE;
            cfg.options |= FXRT_HALF_FLOW;
        }
        if (sdk == 81) {
            if (balancedRequested) {
                cfg.shaderVariant = FXRT_BALANCED;
            }
        }
        if (c.fxWide) {
            cfg.options |= FXRT_WIDE_MOTION;
        }
        if (c.fxPixel) {
            cfg.options |= FXRT_PIXEL_ART;
        }
        if (c.nativeHdr) {
            if (!(caps.flags & FXRT_CAP_SCRGB)) {
                throw std::runtime_error("engine.frayxelMode");
            }
            cfg.options |= FXRT_SCRGB;
        }
        if (caps.flags & FXRT_CAP_TIMING) {
            cfg.options |= FXRT_TIMING;
        }
        return cfg;
    }
    bool retryStandard(int code, FxRtConfig& cfg, const char* message) {
        if (sdk == 81 && cfg.shaderVariant == FXRT_BALANCED && code == FXRT_UNSUPPORTED) {
            cfg.shaderVariant = FXRT_STANDARD;
            OutputDebugStringA(message);
            return true;
        }
        return false;
    }
    void created(int code, const FxRtConfig& cfg, const void* stream) {
        check(code);
        if (!stream) {
            throw std::runtime_error("engine.frayxelLoad");
        }
        balancedActive = sdk == 81 && cfg.shaderVariant == FXRT_BALANCED;
    }
    void input(auto& frame, double pts, bool reset) {
        frame.structSize = sizeof frame;
        frame.flags = 0;
        if (reset) {
            frame.flags = FXRT_RESET_BEFORE;
        }
        frame.multiplier = factor;
        frame.outputMask = (1u << (factor - 1)) - 1;
        if (adaptive) {
            frame.multiplier = frame.outputMask = 0;
        }
        frame.frameId = ++id;
        frame.timestampNs = uint64_t(pts * 1e6);
    }
    void schedule(double pts, bool reset, double target) {
        if (!adaptive) {
            return;
        }
        // 重建历史的首帧只建立时间基准，不能用旧会话间隔推进输出时钟。
        if (reset || previousPts == 0) {
            scheduler = {};
            plan = {};
        } else {
            plan = scheduler.plan(pts - previousPts, target);
        }
        previousPts = pts;
        phases = {};
        phases.count = uint32_t(plan.times.size());
        std::copy(plan.times.begin(), plan.times.end(), phases.times);
    }
    unsigned outputs() const {
        if (adaptive) {
            return phases.count;
        }
        return factor - 1;
    }
    unsigned mask() const {
        return (1u << outputs()) - 1;
    }
    void phaseFunction(const char* name, auto& function) {
        if (adaptive) {
            function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(GetProcAddress(library, name));
            if (!function) {
                throw std::runtime_error("engine.frayxelMode");
            }
        }
    }
    void timing(auto& api, auto stream) {
        if (!api.pollTiming) {
            return;
        }
        FxRtTiming t{sizeof t};
        while (api.pollTiming(stream, &t) == FXRT_OK && t.validMask) {
            pair = t.flowMs;
            mid = t.fusionMs / std::popcount(t.validMask);
        }
    }
};
}
#endif
