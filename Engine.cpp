// FluxScale protocol 1. The NinaUI front end uses the same dispatcher in-process.
#include "pch.h"
#include "Ui.h"
#include "Monitor.h"
#include <charconv>
#include <iostream>
#include <winrt/base.h>

namespace chihaya {
Json status(Host& host) {
    std::lock_guard lock(host.mutex);
    return host.state;
}
void publish(Host& host, Json s) {
    std::lock_guard lock(host.mutex);
    auto& state = s.at("state");
    if (state == "idle" || state == "error") {
        host.surface.reset();
    }
    if (s.contains("plus_optimizations") && !host.switchError.empty()) {
        s["switch_error"] = host.switchError;
    }
    s["implementation_standard"] = host.implementationStandard;
    s["execution_implementation_standard"] = executionImplementationStandard(host.implementationStandard);
    host.state = std::move(s);
}

static void worker(std::stop_token stop, Host& host, HWND hwnd, DWORD pid, Config cfg) {
    runtimeStage(cfg, "engine.worker.enter");
    try {
        if (cfg.lossless()) {
            runLsfg(stop, host, hwnd, pid, cfg);
            publish(host, {{"state", "idle"}});
            return;
        }
        runtimeStage(cfg, "engine.apartment.before");
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        runtimeStage(cfg, "engine.apartment.after");
        struct Apartment {
            ~Apartment() {
                // Drop cached WGC activation factories before the last MTA exits.
                winrt::clear_factory_cache();
                winrt::uninit_apartment();
            }
        } apartment;
        int retries = 0;
        while (!stop.stop_requested() && alive(hwnd, pid)) {
            try {
                runtimeStage(cfg, "engine.render.before");
                render(stop, host, hwnd, pid, cfg);
                runtimeStage(cfg, "engine.render.after");
                break;
            } catch (const std::runtime_error& e) {
                if (stop.stop_requested()) {
                    break;
                }
                runtimeStage(cfg, "engine.render.exception", {{"message", e.what()}});
                std::string_view key = e.what();
                if (!cfg.frayxel && !cfg.fsr3() && (cfg.fallback || cfg.automaticRenderer) && cfg.renderer != "dx11" &&
                    key == "engine.dx12") {
                    cfg.renderer = "dx11";
                    cfg.transfer = 1;
                    cfg.recovered = true;
                    continue;
                }
                if (cfg.fallback && (key == "engine.transfer" || key == "engine.adapter" || key == "engine.gpuInit" ||
                                     key == "engine.lost" || key == "engine.surface" || key == "engine.gpuError" ||
                                     key == "engine.captureInit" || key == "engine.streamInit")) {
                    if (cfg.transfer == 2 && !cfg.recovered) {
                        cfg.transfer = 1;
                        if (cfg.captureGpu == 0) {
                            cfg.captureGpu = 1;
                        }
                        cfg.recovered = true;
                        continue;
                    }
                    if (!cfg.gpu.empty()) {
                        cfg.gpu.clear();
                        cfg.captureGpu = cfg.limit = 0;
                        cfg.transfer = 1;
                        cfg.recovered = true;
                        continue;
                    }
                }
                if (key != "engine.resize" && key != "engine.restore" &&
                    (++retries > 2 || (key != "engine.capture" && key != "engine.surface" && key != "engine.lost" &&
                                       key != "engine.timeout" && key != "engine.noFrames"))) {
                    throw;
                }
            }
            {
                std::lock_guard lock(host.mutex);
                host.surface.reset();
            }
            publish(host, {{"state", "resuming"}});
            // Wait for four stable intervals before recreating textures.
            RECT last{};
            for (int stable = 0; stable < 4 && !stop.stop_requested() && alive(hwnd, pid);) {
                Sleep(50);
                RECT r{};
                bool visible = GetClientRect(hwnd, &r) && !IsIconic(hwnd) && r.right && r.bottom;
                if (visible && EqualRect(&last, &r)) {
                    ++stable;
                } else {
                    stable = 0;
                }
                last = r;
            }
        }
        publish(host, {{"state", "idle"}});
    } catch (const winrt::hresult_error& e) {
        runtimeStage(cfg, "engine.worker.exception", {{"hresult", e.code().value}});
        publish(host, {{"state", "error"}, {"message", "engine.capture"}, {"code", e.code().value}});
    } catch (const std::exception& e) {
        runtimeStage(cfg, "engine.worker.exception", {{"message", e.what()}});
        publish(host, {{"state", "error"}, {"message", e.what()}});
    } catch (...) {
        runtimeStage(cfg, "engine.worker.exception.unknown");
        publish(host, {{"state", "error"}, {"message", "engine.gpuError"}});
    }
    runtimeStage(cfg, "engine.worker.exit");
}

static int startStandard(const Json& request) {
    if (request.contains("implementation_standard")) {
        return readImplementationStandard(request.at("implementation_standard"), -1);
    }
    return defaultImplementationStandard();
}

static uintptr_t galaxyWindowFlags(HWND hwnd, DWORD pid) {
    // 整合包只在游戏窗口发布已生效的功能位。标题、Java 路径和游戏配置都不能单独触发协作。
    auto flags = reinterpret_cast<uintptr_t>(GetPropW(hwnd, L"ChihayaScaling.GalaxyPack2027.MC1710.v1"));
    if (!flags) {
        return 0;
    }
    auto exe = program(pid).filename();
    if (_wcsicmp(exe.c_str(), L"javaw.exe") && _wcsicmp(exe.c_str(), L"java.exe")) {
        return 0;
    }
    if (!alive(hwnd, pid)) {
        throw std::runtime_error("engine.closed");
    }
    return flags;
}

static Config galaxyConfig(const Json& request, uintptr_t flags) {
    if (!flags || executionImplementationStandard(startStandard(request)) != 2147483647) {
        return Config(request);
    }
    constexpr uintptr_t sr = 1, fg = 2, lowLatency = 4;
    if (flags & ~(sr | fg | lowLatency)) {
        throw std::runtime_error("engine.galaxyFlags");
    }

    bool generate = request.value("fg", false);
    bool captureOnly = request.value("capture_only", false) && !generate &&
                       !request.value("full", false) && !request.value("dxgi", false);
    bool suppressScale = (flags & sr) && !captureOnly;
    bool suppressGeneration = (flags & fg) && generate;
    Json session;
    const Json* effective = &request;
    if (suppressScale || suppressGeneration) {
        session = request;
        effective = &session;
    }
    if (suppressScale) {
        // LS 缩放由外部 DLL 管理，去掉滤镜会一并失去其输出尺寸设置。
        if (lsFilter(request.value("filter", 0))) {
            throw std::runtime_error("engine.galaxyScale");
        }
        session["fsr3_upscale"] = false;
        session["filter"] = 1;
        session["sharp"] = false;
        session["nearest"] = false;
        session["strength"] = 0;
        // 游戏已经超分时，只归一化本次有效管线，保留玩家原配置和候选选择。
        auto model = request.value("model", "");
        if (model == "Chihaya-sq") {
            session["chihaya_scale"] = 1;
        } else if (model == "Chihaya-lemoe") {
            session["chihaya_scale"] = 1;
        } else if (model == "Chihaya-yaoxi") {
            session["chihaya_scale"] = 1;
        } else if (model == "Chihaya-tsuki") {
            session["chihaya_scale"] = 1;
        }
    }
    if (suppressGeneration) {
        session["fg"] = false;
        session["capture_only"] = false;
        session["fsr3_generate"] = false;
        session["pacer"] = false;
        session["adaptive"] = false;
        session["autotune"] = false;
        session["warmup"] = false;
    }
    // 仅解析生效请求，避免为已由游戏接管的管线做后端选择和兼容性检查。
    Config next(*effective);
    if ((suppressScale || suppressGeneration) && !next.fg && !next.fsrUpscale && !next.scaling &&
        (next.filter == 1 || (next.filter == 0 && !next.sharp))) {
        throw std::runtime_error("engine.galaxyIdle");
    }
    if ((flags & lowLatency) && !next.dxgi && !next.lossless()) {
        next.queue = std::min(next.queue, 2);
        next.latency = 1;
    }
    return next;
}

#ifdef CHI_PREVIEW_BUILD
int chihayaGalaxyReviewProbe() {
    int cases = 0;
    for (const char *model : {"Chihaya-sq", "Chihaya-lemoe", "Chihaya-yaoxi", "Chihaya-tsuki"}) {
        for (bool plus : {false, true}) {
            for (const char *weights : {"base", "extra8", "stills-only-addition"}) {
                if (std::string_view(weights) == "stills-only-addition" && std::string_view(model) != "Chihaya-tsuki") {
                    continue;
                }
                Json request{{"implementation_standard", 2147483647}, {"model", model}, {"fg", true},
                    {"renderer", "dx11"}, {"factor", 2}, {"filter", 1}, {"plus_optimizations", plus},
                    {"chihaya_scale", 2}, {"chihaya_sr_weights", weights}};
                auto original = request;
                auto c = galaxyConfig(request, 1);
                if (c.rtUpscale != 1 || !c.fg || c.model != model || c.plusOptimizations != plus || request != original) {
                    throw std::runtime_error("Chihaya Galaxy SR suppression");
                }
                ++cases;
            }
        }
    }
    std::cout << Json{{"ok", true}, {"scope", "PR24 game-owned Chihaya SR suppression only"},
        {"cases", cases}, {"cuda_model_execution", false}, {"saved_request_preserved", true}}.dump() << std::endl;
    return 0;
}
#endif

Json command(Host& host, const Json& r) {
    if (!r.contains("command") || !r.at("command").is_string()) {
        throw std::runtime_error("missing command");
    }
    auto cmd = r.at("command").get<std::string>();
    auto state = status(host).at("state");
    bool active = state != "idle" && state != "error";
    if (cmd == "hello") {
        return {{"protocol", 1}, {"engine", "fluxscale-engine"}};
    }
    if (cmd == "list_windows") {
        return {{"windows", windows()}};
    }
    if (cmd == "adapters") {
        return {{"adapters", adapters()}};
    }
    if (cmd == "start" || cmd == "snapshot") {
        if (active) {
            throw std::runtime_error("engine.active");
        }
        // Match FluxScale's usize parser and error strings on the wire.
        if (!r.contains("hwnd") || !r.at("hwnd").is_string()) {
            throw std::runtime_error("hwnd");
        }
        std::string_view text = r.at("hwnd").get_ref<const std::string&>();
        if (text.empty()) {
            throw std::runtime_error("cannot parse integer from empty string");
        }
        if (text.front() == '+') {
            text.remove_prefix(1);
        }
        uintptr_t value = 0;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec == std::errc::result_out_of_range) {
            throw std::runtime_error("number too large to fit in target type");
        }
        if (parsed.ec != std::errc{} || parsed.ptr != end) {
            throw std::runtime_error("invalid digit found in string");
        }
        HWND hwnd = reinterpret_cast<HWND>(value);
        if (!r.contains("pid") || !r.at("pid").is_number_integer()) {
            throw std::runtime_error("engine.closed");
        }
        auto pid = r.at("pid").get<uint64_t>();
        if (pid > MAXDWORD || !alive(hwnd, DWORD(pid))) {
            throw std::runtime_error("engine.closed");
        }
        if (cmd == "snapshot") {
            return captureSnapshot(hwnd, r.contains("dxgi") && r.at("dxgi") == true);
        }
        uintptr_t flags = 0;
        if (executionImplementationStandard(startStandard(r)) == 2147483647) {
            flags = galaxyWindowFlags(hwnd, DWORD(pid));
        }
        Config cfg = galaxyConfig(r, flags);
        int standard = cfg.implementationStandard;
        if (standard == 100) {
            throw std::runtime_error("engine.standardUnavailable");
        } else if (standard == 101) {
            throw std::runtime_error("engine.standardUnavailable");
        } else if (standard == 102) {
            // 0.1.2 的计算、权重和渲染默认路径继续保留。
        } else if (standard == 103) {
            // 0.1.3 使用已经集成的正式修复，未通过的候选不随版本号启用。
        } else if (standard == 2147483647) {
            // 窗口协作已在构造本次会话前生效。
        }

        if (cfg.hdr && cfg.dxgi) {
            throw std::runtime_error("engine.hdrWgc");
        }
        if (cfg.fg && cfg.model == "lsfg1") {
            throw std::runtime_error("lsRetired");
        }
        if (cfg.lossless() && host.lsfgLibrary.empty()) {
            throw std::runtime_error("engine.lsfgMissing");
        }
        host.runtimeDiagnostics = rtScale(cfg.implementationStandard, cfg.model) > 0;
        runtimeStage(cfg, "engine.start", {{"source_hwnd", value}, {"source_pid", pid}});
        host.pause = host.hide = false;
        {
            std::lock_guard lock(host.mutex);
            host.usingLossless = cfg.lossless();
            host.implementationStandard = startStandard(r);
            host.requestedPlus = cfg.plusOptimizations;
            host.switchError.clear();
            ++host.plusRevision;
        }
        publish(host, {{"state", "starting"}, {"warming", cfg.fg && cfg.warmup && !cfg.lossless()}});
        if (cfg.lossless() || cfg.full || cfg.dxgi) {
            SetForegroundWindow(hwnd);
        }
        try {
            host.worker = std::jthread(worker, std::ref(host), hwnd, DWORD(pid), cfg);
        } catch (...) {
            publish(host, {{"state", "idle"}});
            throw;
        }
    } else if (cmd == "set_plus_optimizations") {
        if (!active || host.worker.get_stop_token().stop_requested()) {
            throw std::runtime_error("engine.inactive");
        }
        if (!r.contains("plus_optimizations") || !r.at("plus_optimizations").is_boolean()) {
            throw std::runtime_error("plus_optimizations");
        }
        std::lock_guard lock(host.mutex);
        if (host.state["state"] == "idle" || host.state["state"] == "error") {
            throw std::runtime_error("engine.inactive");
        }
        // LS 子进程独占整个管线，不能假装已替换本地着色器。
        if (host.usingLossless) {
            throw std::runtime_error("engine.lsMix");
        }
        host.requestedPlus = r.at("plus_optimizations").get<bool>();
        host.switchError.clear();
        host.state.erase("switch_error");
        ++host.plusRevision;
        // 命令回执只表示已接收。实际使用的核由 running 或 paused 状态报告。
        return {{"requested_plus",host.requestedPlus.load()}};
    } else if (cmd == "toggle_pause") {
        if (!active) {
            throw std::runtime_error("engine.inactive");
        }
        host.pause = !host.pause;
    } else if (cmd == "toggle_osd") {
        host.hide = !host.hide;
    } else if (cmd == "stop" || cmd == "shutdown") {
        if (host.runtimeDiagnostics) {
            runtimeStage("engine.stop.before", {{"command", cmd}});
        }
        host.worker = {};
        if (host.runtimeDiagnostics) {
            runtimeStage("engine.stop.after", {{"command", cmd}});
        }
        host.runtimeDiagnostics = false;
        publish(host, {{"state", "idle"}});
    } else if (cmd != "status") {
        throw std::runtime_error("unknown command: " + cmd);
    }
    return status(host);
}

static void readCommands(Host& host) {
    std::cout << R"({"event":"ready","protocol":1})" << std::endl;
    for (std::string line; std::getline(std::cin, line);) {
        auto r = Json::parse(line, nullptr, false);
        if (!r.is_object()) {
            r = Json::object();
        }
        Json id = nullptr;
        if (r.contains("id")) {
            id = r.at("id");
        }
        Json reply = {{"id", id}};
        try {
            reply["result"] = command(host, r);
            reply["ok"] = true;
        } catch (const std::exception& e) {
            reply["ok"] = false;
            reply["error"] = {{"message", e.what()}};
        }
        std::cout << reply.dump(-1, ' ', false, Json::error_handler_t::replace) << std::endl;
        if (r["command"] == "shutdown") {
            break;
        }
    }
    command(host, {{"command", "shutdown"}});
}
int engineMain() {
    ui::Application app;
    // The protocol can run through many separate preview sessions.
    // This hidden window keeps the NinaUI event loop active between commands.
    ui::Window anchor(PRODUCT_NAME, {1, 1});
    Preview preview;
    Host host;
    try {
        auto dir = profilesDir();
        if (!dir.empty()) {
            auto prefs = readDocument(dir.parent_path() / L"settings.yml", 262144);
            if (prefs.is_object() && prefs.value("LosslessEnabled", Json(false)) == true) {
                host.lsfgLibrary = wide(prefs.value("LosslessLibrary", ""));
            }
        }
    } catch (const std::exception&) {
        // A missing or damaged local preference never grants LSFG access.
    }
    std::atomic<bool> done = false;
    std::jthread reader([&] {
        readCommands(host);
        done = true;
    });
    auto timer = ui::start_timer(16, [&] {
        syncPreview(preview, host);
        if (done) {
            app.quit();
        }
    });
    int code = app.run();
    ui::stop_timer(timer);
    return code;
}
} // namespace chihaya
