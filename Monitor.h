#pragma once
#include <deque>
#include <thread>
#include <fstream>
#include <atomic>

namespace chihaya {
struct Config;
void runtimeStage(const char*, const Json& = Json::object()) noexcept;
void runtimeStage(const Config&, const char*, const Json& = Json::object()) noexcept;
struct Usage {
    std::atomic<int> busy{-1}, dedicated{-1};
    std::jthread thread;
};
void monitorGpu(Usage&, LUID);
struct Sample {
    std::chrono::system_clock::time_point time;
    double values[6];
};
struct History {
    std::deque<Sample> samples, frozen;
    bool paused = false;
    int frame = -1;
    fs::path file;
};
void track(History&, const Json&);
void exportHistory(const History&, const fs::path&);
} // namespace chihaya
