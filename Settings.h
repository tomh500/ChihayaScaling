#pragma once
#include <nlohmann/json.hpp>
#include <filesystem>
#include <deque>

namespace chihaya {
using Json = nlohmann::json;
namespace fs = std::filesystem;
inline constexpr int firstLsfg = 3, lsfg2Index = 4, retiredLsfg = 5, lsfg4Id = 6;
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
Json preset(Json profile, int index);
Json request(const Json& profile);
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
    bool scene, captureOnly, full, fg, sharp, nearest, dxgi, hdr, cursor, show, nosync, vrr, autoCrop;
    bool plusOptimizations;
    bool frayxel=false, fx11=false, fxAi=false, fxPerformance=false, fxWide=false, fxPixel=false;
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
    Json frayxelStats(int w, int h, uint64_t bytes) const;
};

float fitScale(float width, float height, float sourceWidth, float sourceHeight, float ratio);
// Called once per second, with the measured GPU cost per input interval.
struct Governor {
    int hot = 0, cool = 0, wait = 0;
    bool shed = false;
    int step(int h, int size, double load) {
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
            } else {
                shed = true;
            }
        } else if (cool >= 12) {
            cool = 0;
            if (shed) {
                shed = false;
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
int fitPhases(int n, double period, double pair, double mid);
struct Cadence {
    std::deque<double> recent, samples;
    double decoded = 42, wall = 42;
    int transition = 0;
    bool push(double dt, double arrival);
    double budgetMs() const;
};
int autoFactor(double period, double displayMs, double limitHz, double pair, double mid);
std::pair<int, int> motionSize(int w, int h, bool fast, int internal);
std::vector<unsigned char> protectionMask(const Json& regions, int w, int h);
// Render guard, matching FluxScale engine/render/guard.rs.
struct Guard {
    double period = 0;
    int cooldown = 0, strikes = 0, bypassed = 0;

    void resetTiming() {
        period = 0;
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
            strikes = std::min(4, strikes + 1);
            bool spare = gpu > 0 && gpu <= p * 0.8;
            cooldown = strikes - (spare && cost < p * 1.5 && surface < p * 1.5);
        } else if (strikes) {
            --strikes;
    }
    }
};
} // namespace chihaya
