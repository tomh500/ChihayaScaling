#pragma once
#ifdef _WIN32
#include "Settings.h"
#include "build/frayxel-src/native/frayxel_rt.h"
#include <bit>
#include <stdexcept>

namespace chihaya {
// Frayxel dev13 的 SDK 表只在所属 DLL 存活时有效。仅加载程序同目录下的运行库。
struct Frayxel {
    HMODULE library{};
    uint64_t id{};
    uint32_t factor{};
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
    void load(const wchar_t* file, const char* name, auto& api) {
        library = LoadLibraryExW((root() / file).c_str(), nullptr,
                                 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        using GetApi = int32_t (*)(uint32_t, decltype(&api));
        if (!library) {
            throw std::runtime_error("engine.frayxelLoad");
        }
        auto get = reinterpret_cast<GetApi>(GetProcAddress(library, name));
        api.structSize = sizeof api;
        if (!get || get(FXRT_ABI_V1, &api) != FXRT_OK || api.abiVersion != FXRT_ABI_V1 || api.structSize < sizeof api ||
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
        if (c.fxWide) {
            cfg.options |= FXRT_WIDE_MOTION;
        }
        if (c.fxPixel) {
            cfg.options |= FXRT_PIXEL_ART;
        }
        if (caps.flags & FXRT_CAP_TIMING) {
            cfg.options |= FXRT_TIMING;
        }
        return cfg;
    }
    void input(auto& frame, double pts, bool reset) {
        frame.structSize = sizeof frame;
        frame.flags = 0;
        if (reset) {
            frame.flags = FXRT_RESET_BEFORE;
        }
        frame.multiplier = factor;
        frame.outputMask = (1u << (factor - 1)) - 1;
        frame.frameId = ++id;
        frame.timestampNs = uint64_t(pts * 1e6);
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
