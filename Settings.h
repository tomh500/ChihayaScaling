#pragma once
#include <nlohmann/json.hpp>
#include <filesystem>
#include <deque>

namespace chihaya {
using Json = nlohmann::json;
namespace fs = std::filesystem;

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
    int filter, factor, queue, latency;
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
        hot = load > 0.82 ? hot + 1 : 0;
        cool = load < 0.34 ? cool + 1 : 0;
        int next = 0;
        if (hot >= 3) {
            hot = 0;
            if (size == 800)
                next = 600;
            else if (size == 600)
                next = 480;
            else if (size == 480)
                next = 360;
            else
                shed = true;
        } else if (cool >= 12) {
            cool = 0;
            if (shed)
                shed = false;
            else if (size == 360 && h >= 480)
                next = 480;
            else if (size == 480 && h >= 600)
                next = 600;
            else if (size == 600 && h >= 800)
                next = 800;
        }
        if (next) wait = 5;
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
            period = period == 0 ? x : 0.8 * period + 0.2 * x;
        }
        return std::max(8., period);
    }
    bool skip(double age) {
        bool bypass = cooldown > 0 || (period > 0 && age > period * 0.95);
        if (cooldown) --cooldown;
        bypassed += bypass;
        return bypass;
    }
    void account(double cost, double age, double surface, double gpu) {
        double p = std::max(8., period);
        if (cost > p * 1.15 || cost + age > p * 1.55 || surface > p * 0.9) {
            strikes = std::min(4, strikes + 1);
            bool spare = gpu > 0 && gpu <= p * 0.8;
            cooldown = strikes - (spare && cost < p * 1.5 && surface < p * 1.5);
        } else if (strikes)
            --strikes;
    }
};
} // namespace chihaya
