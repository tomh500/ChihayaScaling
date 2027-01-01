// FluxScale render/usage.rs and UI History.cs
#include "pch.h"
#include "ChihayaScaling.h"
#include "Monitor.h"
#include <pdh.h>
#include <pdhmsg.h>
#include <format>
#include <map>

namespace chihaya {
void runtimeStage(const char* stage, const Json& details) noexcept {
    wchar_t enabled[2]{};
    if (GetEnvironmentVariableW(L"CHI_RT_STAGE_LOG", enabled, 2) != 1 || enabled[0] != L'1') {
        return;
    }
    try {
        LARGE_INTEGER counter{}, frequency{};
        QueryPerformanceCounter(&counter);
        QueryPerformanceFrequency(&frequency);
        auto root = profilesDir();
        if (root.empty()) {
            return;
        }
        auto directory = root.parent_path() / L"Logs";
        fs::create_directories(directory);
        auto path = directory / std::format(L"runtime-stage-{}.jsonl", GetCurrentProcessId());
        Json event = {{"stage", stage}, {"pid", GetCurrentProcessId()},
            {"tid", GetCurrentThreadId()}, {"qpc", counter.QuadPart},
            {"qpc_frequency", frequency.QuadPart}, {"details", details}};
        static std::mutex writeMutex;
        std::lock_guard lock(writeMutex);
        std::ofstream file(path, std::ios::app);
        file << event.dump(-1, ' ', false, Json::error_handler_t::replace) << '\n';
        file.flush();
    } catch (...) {
        // 诊断失败不能改变会话的执行和停止路径。
    }
}
void runtimeStage(const Config& cfg, const char* stage, const Json& details) noexcept {
    wchar_t enabled[2]{};
    if (GetEnvironmentVariableW(L"CHI_RT_STAGE_LOG", enabled, 2) != 1 || enabled[0] != L'1') {
        return;
    }
    if (rtScale(cfg.implementationStandard, cfg.model) == 0) {
        return;
    }
    try {
        Json event = details;
        event["model"] = cfg.model;
        event["renderer"] = cfg.renderer;
        event["factor"] = cfg.factor;
        event["plus"] = cfg.plusOptimizations;
        runtimeStage(stage, event);
    } catch (...) {
    }
}
void monitorGpu(Usage &out, LUID id) {
    auto key = std::format(L"luid_0x{:08x}_0x{:08x}_phys_", DWORD(id.HighPart), id.LowPart);
    out.thread = std::jthread([key, &out](std::stop_token stop) {
        PDH_HQUERY query{};
        if (PdhOpenQueryW(nullptr, 0, &query) != ERROR_SUCCESS) {
            return;
        }
        PDH_HCOUNTER engines{}, memory{};
        PdhAddEnglishCounterW(query, LR"(\GPU Engine(*)\Utilization Percentage)", 0, &engines);
        PdhAddEnglishCounterW(query, LR"(\GPU Adapter Memory(*)\Dedicated Usage)", 0, &memory);
        PdhCollectQueryData(query);
        while (!stop.stop_requested()) {
            for (int i = 0; i < 20 && !stop.stop_requested(); ++i) {
                Sleep(50);
            }
            if (stop.stop_requested() || PdhCollectQueryData(query) != ERROR_SUCCESS) {
                continue;
            }
            for (auto counter : {engines, memory}) {
                DWORD size = 0, n = 0;
                if (!counter ||
                    PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &n, nullptr) != PDH_MORE_DATA) {
                    continue;
                }
                std::vector<BYTE> bytes(size);
                auto data = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(bytes.data());
                if (PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE, &size, &n, data) != ERROR_SUCCESS) {
                    continue;
                }
                std::map<std::wstring, double> nodes;
                double total = 0;
                for (DWORD i = 0; i < n; ++i) {
                    auto &v = data[i];
                    if (!v.szName || v.FmtValue.CStatus > 1 || !std::isfinite(v.FmtValue.doubleValue)) {
                        continue;
                    }
                    std::wstring name = v.szName;
                    for (auto &ch : name) {
                        ch = towlower(ch);
                    }
                    size_t pos = name.find(key);
                    if (pos == name.npos) {
                        continue;
                    }
                    if (counter == memory) {
                        total += v.FmtValue.doubleValue;
                    } else {
                        pos += key.size();
                        size_t end = name.find(L"_engtype_", pos);
                        if (end != name.npos) {
                            nodes[name.substr(pos, end - pos)] += v.FmtValue.doubleValue;
                        }
                    }
                }
                if (counter == memory) {
                    out.dedicated = int(total / 1048576.);
                } else if (!nodes.empty()) {
                    for (auto &[_, load] : nodes) {
                        total = std::max(total, load);
                    }
                    out.busy = int(std::min(100., std::round(total)));
                }
            }
        }
        PdhCloseQuery(query);
    });
}
static constexpr const char *columns[] = {"fps",      "output_fps",   "interval_ms",
                                          "delay_ms", "adapter_busy", "generation_rate"};
static void write(std::ofstream &file, const Sample &s) {
    if (!file.tellp()) {
        file << "utc";
        for (auto key : columns) {
            file << ',' << key;
        }
        file << '\n';
    }
    file << std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::milliseconds>(s.time));
    for (double v : s.values) {
        file << ',';
        if (std::isfinite(v)) {
            file << v;
        }
    }
    file << '\n';
}
void track(History &h, const Json &report) {
    int frame = report.at("frames");
    if (frame == h.frame) {
        return;
    }
    h.frame = frame;
    Sample sample{std::chrono::system_clock::now()};
    for (int i = 0; i < 6; ++i) {
        auto value = report.find(columns[i]);
        sample.values[i] = std::numeric_limits<double>::quiet_NaN();
        if (value != report.end() && value->is_number()) {
            sample.values[i] = value->get<double>();
        }
    }
    if (sample.values[4] < 0) {
        sample.values[4] = NAN;
    }
    h.samples.push_back(sample);
    while (h.samples.size() > 60 || sample.time - h.samples.front().time > std::chrono::seconds(60)) {
        h.samples.pop_front();
    }
    if (!h.file.empty()) {
        fs::create_directories(h.file.parent_path());
        std::ofstream file(h.file, std::ios::app);
        file.exceptions(std::ios::failbit | std::ios::badbit);
        file.seekp(0, std::ios::end);
        write(file, sample);
        auto generation = report.find("generation");
        if (generation == report.end() || !generation->is_object()) {
            return;
        }
        if (generation->value("standard", 0) != 2147483647) {
            return;
        }
        int model = 0;
        auto name = generation->value("model", "");
        if (name == "Chihaya-sq") {
            model = 1;
        } else if (name == "Chihaya-lemoe") {
            model = 2;
        } else if (name == "Chihaya-yaoxi") {
            model = 3;
        } else if (name == "Chihaya-tsuki") {
            model = 4;
        }
        if (!model) {
            return;
        }
        auto path = h.file;
        path.replace_extension(".jsonl");
        std::ofstream state(path, std::ios::app);
        state.exceptions(std::ios::failbit | std::ios::badbit);
        state << Json{{"utc", std::format("{:%FT%T}Z", std::chrono::floor<std::chrono::milliseconds>(sample.time))},
                      {"status", report}}.dump() << '\n';
    }
}
void exportHistory(const History &h, const fs::path &path) {
    fs::create_directories(path.parent_path());
    std::ofstream file(path);
    file.exceptions(std::ios::failbit | std::ios::badbit);
    auto *samples = &h.samples;
    if (h.paused) {
        samples = &h.frozen;
    }
    for (auto &sample : *samples) {
        write(file, sample);
    }
}
} // namespace chihaya
