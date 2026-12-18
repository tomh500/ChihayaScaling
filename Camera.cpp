#include "pch.h"
#include "Camera.h"
#include <algorithm>
#include <cmath>
#include <numbers>

namespace chihaya {
// Port of FlyHigh warp/calib.rs, with the crop margin used by FluxScale.
Camera::Camera(int w, int h, double fov, double strength) {
    double tangent = std::tan(fov * std::numbers::pi / 360.);
    focal = w * 0.5 / tangent;
    double radius = tangent * std::hypot(1., double(h) / w);
    limit = std::max(0., 0.015 * std::min(w, h) - 3.) * 0.85 * strength / (1 + radius * radius);
}

void Camera::mouse(double t, double dx, double dy) {
    if (!std::isfinite(t) || !std::isfinite(dx) || !std::isfinite(dy)) return;
    if (input.empty()) input.push_back({t - 1, {}});
    if (t < input.back().t) return;
    auto sum = input.back().sum;
    input.push_back({t, {sum.x + dx, sum.y + dy}});
    while (input.size() > 2 && input[1].t < t - 3200) input.pop_front();
}

void Camera::capture(bool enabled) {
    captured = enabled;
    if (!captured) active = false;
}

Motion Camera::cumulative(double t) const {
    if (input.empty()) return {};
    if (t <= input.front().t) return input.front().sum;
    if (t >= input.back().t) return input.back().sum;
    auto b = std::upper_bound(input.begin(), input.end(), t, [](double v, const Input& p) { return v < p.t; });
    auto& a = *(b - 1);
    double f = (t - a.t) / (b->t - a.t);
    return {std::lerp(a.sum.x, b->sum.x, f), std::lerp(a.sum.y, b->sum.y, f)};
}

Motion Camera::counts(double a, double b) const {
    auto start = cumulative(a), end = cumulative(b);
    return {end.x - start.x, end.y - start.y};
}

void Camera::frame(double t, std::optional<Motion> pixels) {
    if (previous >= 0 && t > previous && pixels) {
        pairs.push_back({previous, t, *pixels});
        if (active) {
            double expected = std::abs(gain.x * counts(previous - lag, t - lag).x);
            misses = expected > 5 && std::abs(pixels->x) < 0.3 * expected ? misses + 1 : 0;
            if (misses >= 2) {
                active = false;
                misses = 0;
                pairs.clear();
            }
        }
    }
    previous = t;
    while (!pairs.empty() && pairs.front().end < t - 2000) pairs.pop_front();
    if (t - fitted >= 100) {
        fitted = t;
        if (pairs.size() >= 30 && captured && !input.empty() && input.back().t >= t - 2200) fit();
    }
}

namespace {
struct Sample {
    double counts, pixels;
};
struct Fit {
    double r, gain;
};
std::optional<Fit> regress(const std::vector<Sample>& samples) {
    double xx = 0, xy = 0, total = 0;
    for (auto [x, y] : samples) {
        total += std::abs(x);
        xx += x * x;
        xy += x * y;
    }
    if (total < 50 || xx <= 1e-9) return {};
    double slope = xy / xx;
    std::vector<double> errors;
    for (auto [x, y] : samples) errors.push_back(std::abs(y - slope * x));
    auto mid = errors.begin() + errors.size() / 2;
    std::nth_element(errors.begin(), mid, errors.end());
    double cutoff = 3 * *mid + 0.5;
    double sx = 0, sy = 0, yy = 0, n = 0;
    xx = xy = 0;
    for (auto [x, y] : samples) {
        if (std::abs(y - slope * x) >= cutoff) continue;
        sx += x;
        sy += y;
        xx += x * x;
        yy += y * y;
        xy += x * y;
        ++n;
    }
    if (n < 10) return {};
    double vx = xx - sx * sx / n, vy = yy - sy * sy / n;
    double r = vx > 1e-12 && vy > 1e-12 ? std::abs(xy - sx * sy / n) / std::sqrt(vx * vy) : 0;
    return Fit{r, xy / std::max(xx, 1e-9)};
}
} // namespace

void Camera::fit() {
    std::vector<Sample> samples, best;
    std::vector<std::pair<double, double>> slopes;
    double error = HUGE_VAL, delay = 0;
    for (int ms = 0; ms <= 200; ms += 2) {
        samples.clear();
        slopes.clear();
        double total = 0;
        for (auto& p : pairs) {
            double x = counts(p.start - ms, p.end - ms).x;
            samples.push_back({x, p.pixels.x});
            if (std::abs(x) > 1e-9) slopes.emplace_back(p.pixels.x / x, std::abs(x));
            total += std::abs(x);
        }
        if (total < 50) continue;
        // Rank delays on all pairs. Rejecting outliers here would favour wrong delays.
        std::sort(slopes.begin(), slopes.end());
        double weight = 0;
        for (auto [slope, w] : slopes) {
            weight += w;
            if (weight < total / 2) continue;
            double residual = 0;
            for (auto [x, y] : samples) residual += std::abs(y - slope * x);
            if (residual < error) {
                best = samples;
                error = residual;
                delay = ms;
            }
            break;
        }
    }
    auto horizontal = regress(best);
    if (!horizontal) return;
    lag = delay;
    correlation = horizontal->r;
    gain.x = horizontal->gain;
    samples.clear();
    for (auto& p : pairs) samples.push_back({counts(p.start - lag, p.end - lag).y, p.pixels.y});
    if (auto vertical = regress(samples); vertical && vertical->r > 0.82)
        gain.y = vertical->gain;
    else if (gain.y == 0)
        gain.y = gain.x;
    if (correlation > 0.9 && captured) active = true;
    if (correlation < 0.82) active = false;
}

Motion Camera::clamp(Motion delta) const {
    double x = delta.x * gain.x, y = delta.y * gain.y;
    double length = std::hypot(x, y);
    double k = length > limit ? limit / length : 1;
    return {x * k, y * k};
}
Motion Camera::shift(double t, double now) const {
    if (!active || !captured) return {};
    return clamp(counts(t - lag, now));
}
Motion Camera::middle(double a, double b, double phase) const {
    if (!active || !captured) return {};
    auto partial = counts(a - lag, std::lerp(a, b, phase) - lag);
    auto full = counts(a - lag, b - lag);
    return clamp({partial.x - phase * full.x, partial.y - phase * full.y});
}
} // namespace chihaya
