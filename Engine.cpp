// FluxScale protocol 1. The NinaUI front end uses the same dispatcher in-process.
#include "pch.h"
#include "Ui.h"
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
    if (state == "idle" || state == "error") host.surface.reset();
    host.state = std::move(s);
}

static void worker(std::stop_token stop, Host& host, HWND hwnd, DWORD pid, Config cfg) {
    try {
        if (cfg.lossless()) {
            runLsfg(stop, host, hwnd, pid, cfg);
            publish(host, {{"state", "idle"}});
            return;
        }
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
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
                render(stop, host, hwnd, pid, cfg);
                break;
            } catch (const std::runtime_error& e) {
                std::string_view key = e.what();
                if ((cfg.fallback || cfg.automaticRenderer) && cfg.renderer != "dx11" && key == "engine.dx12") {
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
                        if (cfg.captureGpu == 0) cfg.captureGpu = 1;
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
                if (key != "engine.resize" && (++retries > 2 || (key != "engine.capture" && key != "engine.surface" &&
                                                                 key != "engine.lost" && key != "engine.timeout" &&
                                                                 key != "engine.noFrames")))
                    throw;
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
                stable = visible && EqualRect(&last, &r) ? stable + 1 : 0;
                last = r;
            }
        }
        publish(host, {{"state", "idle"}});
    } catch (const winrt::hresult_error& e) {
        publish(host, {{"state", "error"}, {"message", "engine.capture"}, {"code", e.code().value}});
    } catch (const std::exception& e) {
        publish(host, {{"state", "error"}, {"message", e.what()}});
    } catch (...) {
        publish(host, {{"state", "error"}, {"message", "engine.gpuError"}});
    }
}

Json command(Host& host, const Json& r) {
    if (!r.contains("command") || !r.at("command").is_string()) throw std::runtime_error("missing command");
    auto cmd = r.at("command").get<std::string>();
    auto state = status(host).at("state");
    bool active = state != "idle" && state != "error";
    if (cmd == "hello") return {{"protocol", 1}, {"engine", "fluxscale-engine"}};
    if (cmd == "list_windows") return {{"windows", windows()}};
    if (cmd == "adapters") return {{"adapters", adapters()}};
    if (cmd == "start" || cmd == "snapshot") {
        if (active) throw std::runtime_error("engine.active");
        // Match FluxScale's usize parser and error strings on the wire.
        if (!r.contains("hwnd") || !r.at("hwnd").is_string()) throw std::runtime_error("hwnd");
        std::string_view text = r.at("hwnd").get_ref<const std::string&>();
        if (text.empty()) throw std::runtime_error("cannot parse integer from empty string");
        if (text.front() == '+') text.remove_prefix(1);
        uintptr_t value = 0;
        auto end = text.data() + text.size();
        auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec == std::errc::result_out_of_range)
            throw std::runtime_error("number too large to fit in target type");
        if (parsed.ec != std::errc{} || parsed.ptr != end) throw std::runtime_error("invalid digit found in string");
        HWND hwnd = reinterpret_cast<HWND>(value);
        if (!r.contains("pid") || !r.at("pid").is_number_integer()) throw std::runtime_error("engine.closed");
        auto pid = r.at("pid").get<uint64_t>();
        if (pid > MAXDWORD || !alive(hwnd, DWORD(pid))) throw std::runtime_error("engine.closed");
        if (cmd == "snapshot") return captureSnapshot(hwnd, r.contains("dxgi") && r.at("dxgi") == true);
        Config cfg(r);

        if (cfg.hdr && cfg.dxgi) throw std::runtime_error("engine.hdrWgc");
        if (cfg.fg && cfg.model == "lsfg1") throw std::runtime_error("lsRetired");
        if (cfg.scaling && cfg.fg && !isLsfg(cfg.model)) throw std::runtime_error("engine.lsMix");
        if (cfg.lossless() && host.lsfgLibrary.empty()) throw std::runtime_error("engine.lsfgMissing");
        if (!cfg.lossless() && cfg.independent && cfg.dxgi) throw std::runtime_error("engine.pending");
        host.pause = host.hide = false;
        publish(host, {{"state", "starting"}});
        if (cfg.lossless() || cfg.full || cfg.dxgi) SetForegroundWindow(hwnd);
        try {
            host.worker = std::jthread(worker, std::ref(host), hwnd, DWORD(pid), cfg);
        } catch (...) {
            publish(host, {{"state", "idle"}});
            throw;
        }
    } else if (cmd == "toggle_pause") {
        if (!active) throw std::runtime_error("engine.inactive");
        host.pause = !host.pause;
    } else if (cmd == "toggle_osd") {
        host.hide = !host.hide;
    } else if (cmd == "stop" || cmd == "shutdown") {
        host.worker = {};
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
        if (!r.is_object()) r = Json::object();
        Json reply = {{"id", r.contains("id") ? r.at("id") : Json(nullptr)}};
        try {
            reply["result"] = command(host, r);
            reply["ok"] = true;
        } catch (const std::exception& e) {
            reply["ok"] = false;
            reply["error"] = {{"message", e.what()}};
        }
        std::cout << reply.dump(-1, ' ', false, Json::error_handler_t::replace) << std::endl;
        if (r["command"] == "shutdown") break;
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
            if (prefs.is_object() && prefs.value("LosslessEnabled", Json(false)) == true)
                host.lsfgLibrary = wide(prefs.value("LosslessLibrary", ""));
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
        if (done) app.quit();
    });
    int code = app.run();
    ui::stop_timer(timer);
    return code;
}
} // namespace chihaya
