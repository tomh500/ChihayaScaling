#pragma once
#include <nlohmann/json.hpp>
#include <filesystem>
#include <deque>

namespace chihaya {
using Json = nlohmann::json;
namespace fs = std::filesystem;
inline constexpr int firstLsfg = 3, lsfg2Index = 4, retiredLsfg = 5, lsfg4Id = 6;
inline bool isFsfg(std::string_view model) {
    return model == "fsfg-base" || model == "fsfg-lite" || model == "fsfg-pro";
}
inline bool isRife(std::string_view model) {
    return model == "rife-v4.22-lite" || model == "rife-v4.26";
}
// 只描述 chihaya.rt.motion.v2 的采样网格，不表示训练权重已经可用。
struct RtGrid {
    int w = 0, h = 0, stride = 0;
};
inline int rtScale(int standard, std::string_view model) {
    if (standard != 2147483647) {
        return 0;
    }
    if (model == "Chihaya-sq") {
        return 2;
    } else if (model == "Chihaya-lemoe") {
        return 3;
    } else if (model == "Chihaya-yaoxi") {
        return 4;
    } else if (model == "Chihaya-tsuki") {
        return 5;
    }
    return 0;
}
inline RtGrid rtGrid(int standard, std::string_view model, int w, int h) {
    int scale = rtScale(standard, model);
    if (!scale || w < 2 || h < 2 || w > 16384 || h > 16384) {
        return {};
    }
    int stride = 2;
    if (scale == 5) {
        stride = 1;
    }
    auto axis = [scale](int n) {
        int groups = (n * scale + 128) / 256;
        if (groups < 1) {
            groups = 1;
        }
        return groups * 32;
    };
    return {axis(w), axis(h), stride};
}
inline bool isLsfg(std::string_view model) {
    return model == "lsfg" || model == "lsfg2" || model == "lsfg4";
}
// Keep the original seven filter IDs stable in saved profiles.
struct LosslessFilter {
    const char* name;
    int type, subtype, sharpness;
};
inline constexpr LosslessFilter lsFilters[] = {
    {"LS1", 1, 0, 4},          {"LS1 Performance", 1, 1, 4}, {"LS FSR", 2, 0, 10},
    {"LS NIS", 3, 0, 10},      {"LS SGSR", 4, 0, 0},         {"LS Bicubic CAS", 5, 0, 10},
    {"LS Anime4K M", 6, 1, 0}, {"LS xBR", 7, 0, 0},          {"LS Sharp Bilinear", 8, 0, 0},
    {"LS Integer", 9, 0, 0},   {"LS Nearest", 10, 0, 0}};
inline constexpr int firstLsFilter = 7, lastLsFilter = firstLsFilter + int(std::size(lsFilters)) - 1;
inline const LosslessFilter* lsFilter(int id) {
    if (id < firstLsFilter || id > lastLsFilter) {
        return nullptr;
    }
    return &lsFilters[id - firstLsFilter];
}

// FluxScale UI schema 1 and engine protocol 1 have different names and units.
Json settings(const Json& profile = Json::object());
int defaultImplementationStandard();
Json preset(Json profile, int index, int standard = defaultImplementationStandard());
Json request(const Json& profile, int standard = defaultImplementationStandard());
int readImplementationStandard(const Json& value, int fallback);
Json standardSettings(const Json& profile, int standard);
Json restoreStandardSettings(const Json& original, const Json& shown, const Json& edited);
Json readDocument(const fs::path& path, size_t limit);
void saveDocument(const fs::path& path, const Json& document);
std::string profileYaml(const Json& profile);
Json readProfile(const fs::path& path);
Json loadProfile(const fs::path& path);
void saveProfile(const fs::path& path, const Json& profile);

struct CropRect {
    int x, y, w, h;
    bool operator==(const CropRect&) const = default;
};
CropRect resolveCrop(const Json& crop, int w, int h);

struct Config {
    std::string renderer, requestedRenderer;
    Json regions, crop;
    Json droppedOptions;
    bool scene, captureOnly, full, fg, sharp, nearest, dxgi, hdr, cursor, show, nosync, vrr, autoCrop;
    bool plusOptimizations;
    int implementationStandard;
    bool frayxel=false, fx11=false, fxAi=false, fxPerformance=false, fxWide=false, fxPixel=false;
    bool fxBalanced=false;
    bool fsrUpscale, fsrGenerate;
    bool fsr3() const { return fsrUpscale || fsrGenerate; }
    bool autotune, crosswind, vernier, nativeHdr, ladder, warmup, slicePair;
    bool tunedUnit = false;
    bool evenSource, halfFast, autoSpread, arrival;
    std::string anchor, tuneCache;
    int filter, factor, queue, latency, lsFlowScale;
    bool lsFill{};
    const LosslessFilter* scaling{};
    bool lossless() const {
        return scaling || (fg && isLsfg(model));
    }
    std::string model;
    // 只在 Latest 的 Chihaya 会话使用；基础资源和追加候选独立选择。
    std::string rtGraph, rtSrWeights = "base";
    int rtUpscale = 1;
    bool pin, staticHud, decisive, coherent, contrail, linear;
    bool smart, fast, adaptive, pacer, followRefresh, responsive, clip, independent, cursorWarp;
    int osd, font, corner, opacity, color;
    float cursorScale;
    std::string screen, gpu;
    int captureGpu, transfer, limit;
    bool fallback, recovered = false, automaticRenderer = false;
    std::vector<int> rows;
    int internal, passes;
    double target;
    float strength, ratio;
    explicit Config(const Json&);
    const char* scaleShader() const;
    Json frayxelStats(int w, int h, uint64_t bytes, bool balancedActive=false) const;
};

float fitScale(float width, float height, float sourceWidth, float sourceHeight, float ratio);
// Called once per second, with the measured GPU cost per input interval.
struct Governor {
    bool lowRes = false;
    int hot = 0, cool = 0, wait = 0;
    bool shed = false;
    int step(int h, int size, double load) {
        if (lowRes && std::isfinite(load) && load >= 1.5 && !wait && size > 128) {
            hot = cool = 0;
            wait = 2;
            if (size > 288) {
                return 192;
            }
            return 128;
        }
        if (wait) {
            --wait;
            return 0;
        }
        if (!std::isfinite(load) || load <= 0) {
            hot = cool = 0;
            return 0;
        }
        if (load > 0.82) {
            ++hot;
        } else {
            hot = 0;
        }
        if (load < 0.34) {
            ++cool;
        } else {
            cool = 0;
        }
        int next = 0;
        if (hot >= 3) {
            hot = 0;
            if (size == 800) {
                next = 600;
            } else if (size == 600) {
                next = 480;
            } else if (size == 480) {
                next = 360;
            } else if (lowRes && size == 360) {
                next = 288;
            } else if (size == 288) {
                next = 240;
            } else if (size == 240) {
                next = 192;
            } else if (lowRes && size == 192) {
                next = 128;
            } else {
                shed = true;
            }
        } else if (cool >= 12) {
            cool = 0;
            if (shed) {
                shed = false;
            } else if (lowRes && size == 128 && h >= 192) {
                next = 192;
            } else if (size == 192 && h >= 240) {
                next = 240;
            } else if (size == 240 && h >= 288) {
                next = 288;
            } else if (size == 288 && h >= 360) {
                next = 360;
            } else if (size == 360 && h >= 480) {
                next = 480;
            } else if (size == 480 && h >= 600) {
                next = 600;
            } else if (size == 600 && h >= 800) {
                next = 800;
            }
        }
        if (next) {
            wait = 5;
        }
        return next;
    }
};
struct Budget {
    double credit = 0;
    int factor = 4, stable = 0;
    int choose(double dt, double target);
    void account(double cost, double dt, int produced);
};
struct PhasePlan {
    std::vector<float> times;
    bool presentReal = true;
};
// 输出时钟跨源帧对连续运行；时间均为毫秒，times 为当前帧对内的归一化相位。
struct PhaseScheduler {
    double next = 0;
    PhasePlan plan(double dt, double target, unsigned maximum = 5);
};
int fitPhases(int n, double period, double pair, double mid);
struct Cadence {
    std::deque<double> recent, samples;
    double decoded = 42, wall = 42;
    int transition = 0;
    bool push(double dt, double arrival);
    double budgetMs() const;
};
int autoFactor(double period, double displayMs, double limitHz, double pair, double mid);
// FlyHigh 75edb9a。只由草案的同步 Pacer 会话持有，时刻和时长均为毫秒。
struct EvenPacer {
    std::deque<double> waits;
    double stamp = 0, late = 0, delay = 0, next = 0;
    double tick = 0, previousTick = 0, pendingTick = 0;
    int slowTicks = 0, votes = 0;
    bool grid = false;
    int penalty = 0, strainPenalty = 0;
    double pressure = 0, strain = 0, stallLoad = 0, stallAtPenalty = 0;
    double lastControl = -1, lastPenalty = 0, lastStall = -100, lastStrain = 0;
    double exemptUntil = 0, hostUntil = 0, penaltyTick = 0, delayTarget = 0;
    double probeAt = 0, probeGap = 2500;
    bool probeDue(double now, int factor, double period, double limitHz);
    void probeSubmitted(double now);
    void control(double now, double service, bool missed);
    void refresh(double now, double pairMs);
    void observeDisplay(double ms);
    bool vote(const Cadence& source, int factor, double limit, double hz);
    bool advance(double now, double dt, bool pair, double work);
    double slot(double start, double step);
};
std::pair<int, int> motionSize(int w, int h, bool fast, int internal);
std::vector<unsigned char> protectionMask(const Json& regions, int w, int h);
// Render guard, matching FluxScale engine/render/guard.rs.
struct Guard {
    double period = 0;
    double excess = 0;
    int cooldown = 0, strikes = 0, bypassed = 0;

    void resetTiming() {
        period = 0;
        excess = 0;
        cooldown = strikes = 0;
    }
    double sample(double dt, int dropped) {
        if (dt >= 2 && dt <= 150) {
            double x = std::clamp(dt / (1 + std::min(8, dropped)), 6., 80.);
            if (period == 0) {
                period = x;
            } else {
                period = 0.8 * period + 0.2 * x;
            }
        }
        return std::max(8., period);
    }
    bool skip(double age) {
        bool bypass = cooldown > 0 || (period > 0 && age > period * 0.95);
        if (cooldown) {
            --cooldown;
        }
        bypassed += bypass;
        return bypass;
    }
    void account(double cost, double age, double surface, double gpu) {
        double p = std::max(8., period);
        if (cost > p * 1.15 || cost + age > p * 1.55 || surface > p * 0.9) {
            // 呈现等待与计算会重叠。轻微超时累计满一个源帧周期才跳过一次。
            if (gpu > 0 && gpu <= p * 1.4 && cost <= p * 1.5 && cost + age <= p * 1.9 && surface <= p * 1.3) {
                double demand = std::max({gpu, cost, surface, cost + age - p * .55});
                excess += std::clamp(demand / p - 1., .1, .5);
                strikes = std::max(0, strikes - 1);
                if (excess >= 1) {
                    cooldown = 1;
                    excess -= 1;
                }
                return;
            }
            excess = 0;
            strikes = std::min(4, strikes + 1);
            bool spare = gpu > 0 && gpu <= p * 0.8;
            cooldown = strikes - (spare && cost < p * 1.5 && surface < p * 1.5);
        } else {
            excess = std::max(0., excess - .25);
            strikes = std::max(0, strikes - 1);
        }
    }
};
struct PassThrough {
    int remaining = 0, failures = 0, timely = 0, clean = 0;
    bool bypass = false, probe = false;

    int limit(int factor) const {
        if (!failures) {
            return factor;
        }
        return std::min(factor, 2 + int(timely >= 2));
    }
    void generated(bool stalled) {
        if (!stalled) {
            if (++timely >= 4) {
                failures = timely = 0;
            }
            return;
        }
        timely = clean = 0;
        failures = std::min(5, failures + 1);
        remaining = 12 << std::max(0, failures - 2);
    }
    bool direct(double wait, double age, double dt, int lost) {
        if (!probe && !bypass && !remaining && (wait > 45 || (lost && age > 35 && dt > 45))) {
            remaining = 12;
            clean = 0;
        }
        if (remaining && !probe) {
            if (!lost && dt >= 2 && dt <= 45 && std::max(age, wait) < std::min(dt, 22.)) {
                ++clean;
                if (failures < 2 && clean >= 2 && bypass) {
                    remaining = 0;
                }
            } else {
                clean = 0;
            }
        }
        if (remaining && !probe) {
            --remaining;
            bypass = true;
            return true;
        }
        probe = std::exchange(bypass, false);
        return probe;
    }
};
} // namespace chihaya
