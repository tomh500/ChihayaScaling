#pragma once
#include <deque>
#include <optional>
#include <vector>

namespace chihaya {
struct Motion {
    double x = 0, y = 0;
};

// Times are on the host QPC clock in milliseconds, not swap-chain timestamps.
struct Camera {
    struct Input {
        double t;
        Motion sum;
    };
    struct Pair {
        double start, end;
        Motion pixels;
    };
    std::deque<Input> input;
    std::deque<Pair> pairs;
    double lag = 0, correlation = 0, previous = -1, fitted = -100;
    Motion gain;
    bool active = false, captured = false;
    int misses = 0;
    double limit, focal;
    Camera(int w, int h, double fov, double strength);
    void mouse(double t, double dx, double dy);
    void capture(bool enabled);
    void frame(double t, std::optional<Motion> pixels);
    Motion shift(double t, double now) const;
    Motion middle(double a, double b, double phase) const;

  private:
    Motion cumulative(double t) const;
    Motion counts(double a, double b) const;
    Motion clamp(Motion counts) const;
    void fit();
};
} // namespace chihaya
