#include "pch.h"
#include "ChihayaScaling.h"
#include <fstream>
#include <iostream>
#include "Monitor.h"
#include "Frayxel.h"

namespace chihaya {
#ifdef CHI_PREVIEW_BUILD
int chihayaInactiveFilterProbe() {
    int cases = 0;
    for (int model : {5, 6, 7, 8}) {
        for (const char *renderer : {"dx11", "dx11-enhanced", "dx12", "vulkan"}) {
            int backend = 0;
            if (std::string_view(renderer) == "vulkan") {
                backend = 1;
            }
            Json profile{{"FrameEngine", model}, {"Generate", true}, {"SuperResolutionEnabled", true},
                {"Filter", firstLsFilter}, {"Renderer", renderer}, {"Backend", backend}};
            auto original = profile;
            auto q = request(profile, 2147483647);
            std::string expectedBackend = "dx12";
            if (backend == 1) {
                expectedBackend = "vulkan";
            }
            if (q.at("renderer") != renderer || q.at("backend") != expectedBackend || q.at("filter") != 1 ||
                q.at("chihaya_scale") != 2 || profile != original) {
                throw std::runtime_error("Chihaya inactive LS filter changed the renderer");
            }
            ++cases;
        }
    }
    std::cout << Json{{"ok", true}, {"scope", "Chihaya inactive LS filter renderer contract"}, {"cases", cases},
        {"cuda_model_execution", false}, {"saved_profile_preserved", true}}.dump() << std::endl;
    return 0;
}
int chihayaEffectiveRequestProbe() {
    int cases = 0;
    for (int model : {5, 6, 7, 8}) {
        for (int filter : {3, 4}) {
            Json profile{{"FrameEngine", model}, {"Generate", false}, {"SuperResolutionEnabled", true},
                {"Filter", filter}, {"Hdr", true}, {"Renderer", "dx11"}, {"ChihayaSrWeights", "extra8"}};
            auto original = profile;
            auto q = request(profile, 2147483647);
            if (q.at("fg") != false || q.at("filter") != filter || q.at("hdr") != true ||
                q.at("chihaya_scale") != 1 || profile != original) {
                throw std::runtime_error("Chihaya scaling-only filter request");
            }
            ++cases;
        }
        Json profile{{"FrameEngine", model}, {"FrameModel", 1}, {"Generate", true}};
        auto original = profile;
        for (int standard : {100, 101, 102, 103}) {
            auto q = request(profile, standard);
            if (q.at("model") != "flyhighfg2" || q.contains("chihaya_scale") || profile != original) {
                throw std::runtime_error("Chihaya release effective request");
            }
            ++cases;
        }
        profile["Generate"] = false;
        profile["Fsr3Upscale"] = true;
        original = profile;
        auto q = request(profile, 2147483647);
        if (q.at("fsr3_upscale") != true || q.at("chihaya_scale") != 1 || profile != original) {
            throw std::runtime_error("Chihaya scaling-only FSR request");
        }
        ++cases;
    }
    std::cout << Json{{"ok", true}, {"scope", "Chihaya effective-request contract"}, {"cases", cases},
        {"cuda_model_execution", false}, {"release_model_execution", false}, {"saved_profile_preserved", true}}.dump() << std::endl;
    return 0;
}
#endif
// Read-only test adapter. Exercise exactly the same schema translation as the UI.
int settingsProbe() {
    for (std::string line; std::getline(std::cin, line);) {
        auto test = Json::parse(line);
        try {
            int standard = defaultImplementationStandard();
            if (test.contains("implementation_standard")) {
                standard = readImplementationStandard(test.at("implementation_standard"), -1);
                if (standard < 0) {
                    throw std::runtime_error("badProfile");
                }
            }
            auto profile = standardSettings(test.at("profile"), standard);
            if (test.contains("preset")) {
                profile = preset(std::move(profile), test.at("preset"), standard);
            }
            std::cout << request(profile, standard).dump() << '\n';
        } catch (const std::runtime_error &e) {
            if (std::string_view(e.what()) != "badProfile") {
                throw;
            }
            std::cout << "null\n";
        }
    }
    std::cout.flush();
    return 0;
}
int testCore() {
    // 正式与草案标准保持稳定编号；未知或未来字段不能静默切换已保存的选择。
    for (int standard : {100, 101, 102, 103, 2147483647}) {
        Json prefs = {{"ImplementationStandard", standard}, {"PlusOptimizations", false}};
        prefs["PlusOptimizations"] = true;
        auto restored = Json::parse(prefs.dump());
        if (readImplementationStandard(restored.at("ImplementationStandard"), -1) != standard) {
            return 188;
        }
        Config cfg({{"implementation_standard", standard}});
        if (cfg.implementationStandard != standard) {
            return 189;
        }
    }
    for (Json value : {Json(nullptr), Json(true), Json("103"), Json(104), Json(-1), Json(103.5)}) {
        if (readImplementationStandard(value, 102) != 102 ||
            readImplementationStandard(value, 2147483647) != 2147483647) {
            return 190;
        }
    }
    Config implicitStandard(Json::object());
    if (implicitStandard.implementationStandard != defaultImplementationStandard()) {
        return 191;
    }
    Json modern = settings({{"FrameEngine", 3}, {"FluxModel", 2}, {"FrameModel", 6}, {"MotionSize", 9},
                            {"Filter", 7}, {"FxMode", 5}, {"Crosswind", true}, {"NativeHdr", true},
                            {"UnknownFutureOption", 17}});
    Json old100 = standardSettings(modern, 100);
    if (old100["FrameEngine"] != 0 || old100["FrameModel"] != 1 || old100["MotionSize"] != 0 ||
        old100["Filter"] != 1 || old100["Crosswind"] != false || old100["NativeHdr"] != false ||
        modern["FluxModel"] != 2 || modern["FxMode"] != 5) {
        return 212;
    }
    Json old101 = standardSettings(modern, 101);
    if (old101["FluxModel"] != 0 || old101["FxMode"] != 0 || old101["FrameEngine"] != 3) {
        return 213;
    }
    Json edited = old100;
    edited["Strength"] = 61;
    Json restoredProfile = restoreStandardSettings(modern, old100, edited);
    if (restoredProfile["Strength"] != 61 || restoredProfile["FluxModel"] != 2 ||
        restoredProfile["FxMode"] != 5 || restoredProfile["UnknownFutureOption"] != 17 ||
        standardSettings(modern, 102) != modern || standardSettings(modern, 103) != modern ||
        standardSettings(modern, 2147483647) != modern) {
        return 214;
    }
    if (!testSwitch()) {
        return 106;
    }
    Json fx = {{"FrameEngine", 2}, {"FxMode", 2},      {"FxBackend", 0},  {"Mode", 4},      {"Hdr", true},
               {"Warp", true},     {"Autotune", true}, {"FxPixel", true}, {"FxWide", true}, {"FrameModel", 2}};
    Config flow(request(fx));
    if (!flow.frayxel || !flow.fxPerformance || flow.renderer != "dx12" || flow.factor != 4 || flow.hdr ||
        flow.cursorWarp || flow.pacer || flow.autotune || flow.fxPixel || !flow.fxWide) {
        return 109;
    }
    // 旧配置仍可指向 Vulkan。无 SDK 的构建要明确拒绝该请求。
    auto pixel = fx;
    pixel.update({{"FxBackend", 1}, {"FxMode", 5}, {"Hdr", false}});
    Config adaptivePixel(request(pixel));
    pixel["FxMode"] = 0;
    Config fixedPixel(request(pixel));
    if (!adaptivePixel.adaptive || adaptivePixel.fxPixel || !fixedPixel.fxPixel) {
        return 186;
    }
    pixel.update({{"Hdr", true}, {"NativeHdr", true}, {"Backend", 0}});
    Config hdrPixel(request(pixel));
    if (!hdrPixel.hdr || hdrPixel.fxPixel) {
        return 187;
    }
    fx["FxBackend"] = 2;
    auto vkRequest = request(fx);
#ifdef CHI_VULKAN
    Config vk(vkRequest);
    if (!vk.frayxel || !vk.fxPerformance || vk.renderer != "vulkan" || vk.factor != 4 || vk.hdr || vk.cursorWarp ||
        vk.pacer || vk.autotune || vk.fxPixel || !vk.fxWide) {
        return 113;
    }
#else
    try {
        Config unsupported(vkRequest);
        return 114;
    } catch (const std::runtime_error &e) {
        if (std::string_view(e.what()) != "badProfile") {
            return 115;
        }
    }
#endif
    fx.update({{"FrameEngine", 1}, {"FxVersion", 2}});
    Config ai(request(fx));
    if (!ai.fx11 || !ai.fxAi || ai.fxPerformance || ai.factor != 2 || ai.fxPixel || ai.fxWide ||
        ai.renderer != "dx12" || request(preset(fx, 0))["fg_engine"] != "frayxel") {
        return 110;
    }
    for (int i = 7; i <= 9; ++i) {
        Config r3(request(settings({{"Generate", true}, {"FrameEngine", 3}, {"MotionSize", i}})));
        if (r3.model != "fsfg-base" || r3.internal != 288 - (i - 7) * 48 || r3.passes != 1 || r3.crosswind ||
            r3.vernier || r3.contrail) {
            return 121;
        }
    }
    Config lite(request({{"FrameEngine", 3}, {"FluxModel", 1}, {"Fast", true}, {"Crosswind", true}}));
    if (lite.model != "fsfg-lite" || lite.internal != 240 || lite.passes != 1 || lite.crosswind) {
        return 181;
    }
    auto video = preset(settings(), 3);
    if (video["FrameEngine"] != 4 || video["RifeModel"] != 0 || video["Mode"] != 1 ||
        video["MotionSize"] != 0 || video["Target"] != 60 || video["Fast"] != true) {
        return 182;
    }
    video.update({{"Mode", 4}, {"Hdr", true}, {"Warp", true}, {"Autotune", true}, {"Smart", true}});
    const char *rifeNames[] = {"rife-v4.22-lite", "rife-v4.26"};
    for (int i = 0; i < 2; ++i) {
        video["RifeModel"] = i;
        auto session = request(video);
        Config rife(session);
        if (session["fg_engine"] != "rife" || rife.model != rifeNames[i] || rife.hdr || rife.cursorWarp ||
            rife.autotune || rife.smart || rife.pacer || !rife.adaptive) {
            return 183;
        }
    }
    video["FrameEngine"] = 0;
    Config flyAgain(request(video));
    if (!flyAgain.hdr || !flyAgain.cursorWarp || !flyAgain.autotune || !flyAgain.smart || !flyAgain.pacer) {
        return 184;
    }
    Config pro(request({{"FrameEngine", 3}, {"FluxModel", 2}, {"Fast", true}}));
    if (pro.model != "fsfg-pro" || pro.internal != 240 || pro.passes != 1 || !isFsfg(pro.model)) {
        return 187;
    }
    for (auto key : {"FluxModel", "RifeModel"}) {
        try {
            int invalid = 2;
            if (std::string_view(key) == "FluxModel") {
                invalid = 3;
            }
            settings({{key, invalid}});
            return 185;
        } catch (const std::runtime_error &e) {
            if (std::string_view(e.what()) != "badProfile") {
                return 186;
            }
        }
    }
    for (int factor : {5, 6}) {
        auto session = request({{"FrameEngine", 1}, {"FxMode", factor - 2}});
        Config expanded(session);
        if (expanded.factor != factor || !expanded.frayxel || expanded.fxAi) {
            return 188;
        }
    }
    Config scrgb(request({{"FrameEngine", 1}, {"Hdr", true}, {"NativeHdr", true}, {"FxMode", 4}}));
    if (!scrgb.hdr || !scrgb.nativeHdr || scrgb.factor != 6) {
        return 189;
    }
    Config phaseMode(request({{"FrameEngine", 1}, {"FxMode", 5}, {"Target", 144}}));
    if (!phaseMode.adaptive || phaseMode.factor != 6 || phaseMode.target != 144) {
        return 190;
    }
#ifdef _WIN32
    // 25 ms 的旧间隔会留下半个输出周期；恢复后必须从新历史重新计时。
    Frayxel restoredClock;
    restoredClock.adaptive = true;
    restoredClock.schedule(100, true, 60);
    restoredClock.schedule(125, false, 60);
    restoredClock.schedule(150, true, 60);
    if (!restoredClock.plan.times.empty() || restoredClock.scheduler.next != 0) {
        return 196;
    }
    restoredClock.schedule(175, false, 60);
    if (restoredClock.plan.times.size() != 1 ||
        std::abs(restoredClock.plan.times[0] - 2.f / 3) > 1e-5f || restoredClock.plan.presentReal) {
        return 197;
    }
#endif
    PhaseScheduler scheduler;
    auto half = scheduler.plan(1000. / 30, 60);
    if (half.times.size() != 1 || std::abs(half.times[0] - .5f) > 1e-5f || !half.presentReal) {
        return 191;
    }
    scheduler = {};
    auto arbitrary = scheduler.plan(25, 60);
    if (arbitrary.times.size() != 1 || std::abs(arbitrary.times[0] - 2.f / 3) > 1e-5f ||
        arbitrary.presentReal) {
        return 192;
    }
    auto next = scheduler.plan(25, 60);
    if (next.times.size() != 1 || std::abs(next.times[0] - 1.f / 3) > 1e-5f || !next.presentReal) {
        return 193;
    }
    auto capped = scheduler.plan(150, 360);
    if (capped.times.size() != 5 || !capped.presentReal) {
        return 194;
    }
    for (int i = 0; i < 64; ++i) {
        auto pass = scheduler.plan(1000. / 64, 60);
        if (!pass.times.empty() || !pass.presentReal ||
            autoFactor(1000. / 64, 1000. / 120, 60, 1, 1) != 1) {
            return 195;
        }
    }
    for (auto key : {"hdr", "adaptive", "pacer", "fx_pixel", "fx_wide", "fx_performance"}) {
        auto r = request(fx);
        r[key] = true;
        try {
            Config invalid(r);
            return 111;
        } catch (const std::runtime_error &e) {
            if (std::string_view(e.what()) != "engine.frayxelMode") {
                return 112;
            }
        }
    }
    if (resolveCrop({0, 300, 10000, 10000}, 1920, 1080) != CropRect{0, 32, 1920, 1048} ||
        resolveCrop({9990, 9990, 10000, 10000}, 1920, 1080) != CropRect{1856, 1016, 64, 64} ||
        resolveCrop({1000, 1000, 5000, 5000}, 32, 32) != CropRect{0, 0, 32, 32} ||
        !Config(Json{{"crop", {1, 0, 10001, 200}}}).crop.is_null() ||
        !request({{"Crop", {0, 0, 10000, 10000}}}).at("crop").is_null() ||
        Config(request({{"Crop", {100, 300, 9900, 9700}}})).crop != Json{100, 300, 9900, 9700}) {
        return 95;
    }
    Cadence timing;
    for (int i = 0; i < 32; ++i) {
        double dt = 16.333333;
        if (i % 2) {
            dt = 17;
        }
        timing.push(dt, 16.67);
    }
    if (std::abs(1000 / timing.decoded - 60) > 0.001) {
        return 69;
    }
    timing.push(5, 5);
    if (timing.budgetMs() < 16) {
        return 70;
    }
    timing.push(6, 6);
    if (timing.budgetMs() != 6) {
        return 71;
    }
    bool changed = false;
    for (int i = 0; i < 32; ++i) {
        changed |= timing.push(1000. / 30, 33);
    }
    if (!changed || std::abs(1000 / timing.decoded - 30) > 0.001) {
        return 72;
    }
    if (autoFactor(1000. / 60, 1000. / 120, 120, 0, 0) != 2 || autoFactor(1000. / 60, 1000. / 110, 120, 0, 0) != 1 ||
        autoFactor(1000. / 60, 0, 240, 0, 0) != 1 || autoFactor(25, 5, 200, 5, 2) != 4 ||
        autoFactor(25, 5, 200, 5, 5) != 3 || autoFactor(25, 5, 200, 21, 7) != 1) {
        return 61;
    }
    // Regression cases from FluxScale config, model and adaptive.
    Config c(Json{{"factor", 12}, {"latency", 0}, {"queue", 9}});
    if (c.plusOptimizations || !Config(Json{{"plus_optimizations", true}}).plusOptimizations) {
        return 96;
    }
    for (int filter = 0; filter <= 6; ++filter) {
        Config normal(Json{{"filter", filter}}), plus(Json{{"filter", filter}, {"plus_optimizations", true}});
        if ((std::string_view(normal.scaleShader()) != plus.scaleShader()) != (filter == 3 || filter == 4)) {
            return 98;
        }
        if (filter == 4 &&
            (std::string_view(normal.scaleShader()) != "easu" || std::string_view(plus.scaleShader()) != "easuPlus")) {
            return 98;
        }
    }
    if (Config(Json{{"renderer", "dx11"}}).transfer != 1 ||
        Config(Json{{"renderer", "dx11"}, {"transfer", 2}}).transfer != 2) {
        return 97;
    }
    if (c.factor != 4 || c.latency != 1 || c.queue != 3 || c.target != 120 || !c.show) {
        return 2;
    }
    Config lsProfile(Json{{"fg", true}, {"model", "lsfg4"}, {"factor", 20}, {"ls_flow_scale", 95}});
    if (lsProfile.factor != 20 || lsProfile.lsFlowScale != 95 || c.lsFlowScale != 100 ||
        Config(Json{{"full", true}, {"filter", 9}}).lsFill || !Config(Json{{"ls_fill", true}, {"filter", 9}}).lsFill) {
        return 104;
    }
    Config quick(Json{{"fast", true}}), soft(Json{{"fast", true}, {"blend", "soft"}}),
        decisive(Json{{"fast", true}, {"blend", "decisive"}});
    if (c.decisive || c.coherent || !quick.coherent || !quick.decisive || soft.decisive || soft.coherent ||
        !decisive.decisive || decisive.coherent) {
        return 81;
    }
    if (motionSize(1920, 1080, true, 0) != std::pair{640, 360} || motionSize(1920, 1080, false, 0) != std::pair{0, 0} ||
        motionSize(1920, 1080, true, 480) != std::pair{856, 480} ||
        motionSize(320, 240, true, 480) != std::pair{320, 240}) {
        return 3;
    }
    auto mask = protectionMask({{0, 0, 5000, 5000}, {9900, 9900, 10000, 10000}, {1, 2, 3, 40000}}, 3, 3);
    if (mask != std::vector<unsigned char>{255, 255, 0, 255, 255, 0, 0, 0, 255}) {
        return 4;
    }
    Governor gov;
    for (int i = 0; i < 2; ++i) {
        if (gov.step(1080, 480, 1)) {
            return 28;
        }
    }
    if (gov.step(1080, 480, 1) != 360) {
        return 29;
    }
    for (int i = 0; i < 16; ++i) {
        if (gov.step(1080, 360, 0.2)) {
            return 30;
        }
    }
    if (gov.step(1080, 360, 0.2) != 480) {
        return 31;
    }
    gov = {};
    for (int i = 0; i < 3; ++i) {
        gov.step(360, 360, 1);
    }
    if (!gov.shed) {
        return 32;
    }
    for (int i = 0; i < 12; ++i) {
        gov.step(360, 360, 0.3);
    }
    if (gov.shed) {
        return 33;
    }
    Budget b;
    if (b.choose(25, 120) != 3) {
        return 5;
    }
    b.account(40, 25, 2);
    if (b.choose(25, 120) != 2) {
        return 6;
    }
    b.account(50, 25, 0);
    if (b.choose(25, 120) != 2 || fitPhases(4, 27, 36.8, 15.9) != 2 || fitPhases(4, 25, 10, 6) != 3 ||
        fitPhases(4, 25, 5, 2) != 4 || fitPhases(1, 25, 5, 2) != 1 || fitPhases(4, 25, 0, 0) != 4) {
        return 7;
    }
    if (fitScale(1920, 1080, 800, 600, -1) != 1 || fitScale(800, 600, 1600, 1200, -1) != 0.5f ||
        fitScale(1920, 1080, 320, 240, 1.5f) != 1.5f) {
        return 8;
    }
    auto s = settings();
    if (s["FrameModel"] != 1 || !s["Clip"].get<bool>() || !s["Independent"].get<bool>() ||
        request({{"Dxgi", true}, {"Full", false}})["independent"] != false ||
        request({{"Dxgi", true}, {"Full", true}})["independent"] != true ||
        request({{"Cursor", true}})["independent"] != false ||
        request({{"Backend", 1}, {"Hdr", true}})["hdr"] != false) {
        return 101;
    }
    for (const auto &[name, limit] : {std::pair{"flyhighfg", 3}, {"flyhighfg2", 2}, {"flyhighfg2s", 1}}) {
        for (int k = 0; k <= 3; ++k) {
            if (Config(Json{{"model", name}, {"passes", k}}).passes != std::min(k, limit)) {
                return 102;
            }
        }
    }
    Json features = {{"Fast", true},      {"Crosswind", true}, {"Vernier", true}, {"AnchorMode", 1},
                     {"StaticHud", true}, {"Ladder", true},    {"Hdr", true},     {"NativeHdr", true}};
    auto fsrProfile =
        settings({{"Fsr3Generate", true}, {"Fsr3Upscale", true}, {"Mode", 3}, {"Filter", 4}, {"FrameModel", 2}});
    Config amd(request(fsrProfile));
    if (!amd.fsrGenerate || !amd.fsrUpscale || amd.renderer != "dx12" || amd.factor != 2 || amd.filter != 1 ||
        amd.model != "fsr3" || amd.smart || amd.autotune || amd.pacer || amd.adaptive) {
        return 171;
    }
    fsrProfile.update({{"Generate", false}, {"SuperResolutionEnabled", false}});
    if (Config(request(fsrProfile)).fsr3() || Config(request(preset(fsrProfile, 1))).fsr3() ||
        fsrProfile["Filter"] != 4 || fsrProfile["FrameModel"] != 2) {
        return 172;
    }
    Config advanced(request(features));
    if (!advanced.crosswind || !advanced.vernier || !advanced.nativeHdr || advanced.anchor != "hold" ||
        !advanced.ladder || !advanced.warmup || advanced.passes != 0) {
        return 103;
    }
    features.update({{"LinearTime", 2}, {"Warp", true}, {"FrameModel", 2}});
    Config gated(request(features));
    if (gated.crosswind || gated.vernier || gated.nativeHdr || gated.ladder || gated.warmup) {
        return 104;
    }
    Json hud{{"fast", true}, {"static_hud", true}};
    if (Config(hud).anchor != "contours" || Config(hud).passes != 1) {
        return 107;
    }
    hud["passes"] = 0;
    if (Config(hud).anchor != "hold" || Config(hud).passes != 0) {
        return 108;
    }
    for (int i = 0; i < 4; ++i) {
        auto quickPreset = request(preset(settings(features), i));
        const char *expected = "flyhighfg2";
        if (i == 3) {
            expected = "rife-v4.22-lite";
        }
        if (quickPreset["model"] != expected || quickPreset["crosswind"] != false ||
            quickPreset["independent"] != true || quickPreset["anchor"] != "auto") {
            return 105;
        }
    }
    const char *modelNames[] = {"flyhighfg", "flyhighfg2", "flyhighfg2s", "lsfg", "lsfg2", "lsfg1", "lsfg4"};
    for (int i = 0; i <= lsfg4Id; ++i) {
        Config config(request({{"FrameModel", i}}));
        if (config.model != modelNames[i] || isLsfg(config.model) != (i >= firstLsfg && i != retiredLsfg)) {
            return 101;
        }
    }
    try {
        settings({{"FrameModel", lsfg4Id + 1}});
        return 102;
    } catch (const std::runtime_error &) {
    }
    if (request({{"FrameModel", retiredLsfg}})["model"] != "lsfg1" || isLsfg("lsfg1")) {
        return 103;
    }
    // LS 模型与 AMD、Frayxel 的开关分开保存，切回后原选择仍可恢复。
    Json legacy = {{"FrameModel", lsfg4Id},
                   {"Filter", firstLsFilter},
                   {"Fsr3Generate", true},
                   {"Fsr3Upscale", true},
                   {"Renderer", "dx12"}};
    Config amdWithLs(request(legacy));
    if (amdWithLs.lossless() || !amdWithLs.fsrGenerate || !amdWithLs.fsrUpscale) {
        return 116;
    }
    legacy.update(
        {{"FrameEngine", 1}, {"Fsr3Generate", false}, {"Fsr3Upscale", false}, {"SuperResolutionEnabled", false}});
    Config frayxel(request(legacy));
    if (frayxel.lossless() || !frayxel.frayxel) {
        return 117;
    }
    legacy.update({{"FrameEngine", 0}, {"SuperResolutionEnabled", true}});
    Config restoredLs(request(legacy));
    if (restoredLs.model != "lsfg4" || restoredLs.scaling != lsFilter(firstLsFilter)) {
        return 118;
    }
    try {
        Config mixed(request({{"Filter", firstLsFilter}, {"FrameEngine", 1}}));
        return 119;
    } catch (const std::runtime_error &e) {
        if (std::string_view(e.what()) != "engine.lsMix") {
            return 120;
        }
    }
    for (bool generate : {false, true}) {
        Json profile = settings({{"Renderer", "vulkan"},
                                 {"Hdr", true},
                                 {"Generate", generate},
                                 {"FrameModel", firstLsfg},
                                 {"SuperResolutionEnabled", !generate},
                                 {"Filter", firstLsFilter}});
        Config wgc(request(profile));
        if (!wgc.lossless() || !wgc.hdr || profile["Renderer"] != "vulkan" || profile["Backend"] != 1) {
            return 121;
        }
        profile["Dxgi"] = true;
        if (Config(request(profile)).hdr) {
            return 122;
        }
        profile.update({{"Dxgi", false}, {"Generate", false}, {"SuperResolutionEnabled", false}});
        auto local = request(profile);
        if (local["renderer"] != "vulkan" || local["hdr"] != false) {
            return 123;
        }
    }
    for (int i = firstLsFilter; i <= lastLsFilter; ++i) {
        Config only(request({{"Filter", i}, {"Generate", false}}));
        Config both(request({{"Filter", i}, {"FrameModel", firstLsfg}}));
        Config off(request({{"Filter", i}, {"Generate", false}, {"SuperResolutionEnabled", false}}));
        if (!only.lossless() || only.fg || only.scaling != lsFilter(i) || !both.fg || !both.lossless() ||
            only.scaling != both.scaling || off.lossless() || only.filter != 1) {
            return 104;
        }
    }
    try {
        settings({{"Filter", lastLsFilter + 1}});
        return 105;
    } catch (const std::runtime_error &) {
    }
    auto competitive = request(preset(settings({{"Mode", 4}}), 0));
    if (competitive["pacer"] != false || competitive["adaptive"] != false || competitive["factor"] != 2 ||
        competitive["target"] != 144 || request(preset(s, 1))["internal"] != 480 ||
        request(preset(s, 2))["filter"] != 4 || request(preset(s, 3))["contrail"] != "on") {
        return 9;
    }
    if (request({{"SuperResolutionEnabled", false}})["filter"] != 1 || settings({{"Nearest", true}})["Filter"] != 2) {
        return 10;
    }
    try {
        settings({{"Regions", {{1, 1, 0, 1}}}});
        return 11;
    } catch (const std::runtime_error &) {
    }
    auto dir = fs::temp_directory_path() /
               (L"ChihayaTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    if (!fs::create_directory(dir)) {
        return 12;
    }
    auto file = dir / "default.yml";
    auto old = settings({{"ProcessName", "true"}, {"WindowKey", "0123"}, {"Regions", {{1, 2, 30, 40}}}});
    std::ofstream(dir / "default.json") << old.dump();
    if (!migrateProfiles(dir) || readProfile(file) != old || !fs::exists(dir / "Legacy/default.json")) {
        return 75;
    }
    if (profileYaml(old).find("Regions:\n  -") == std::string::npos) {
        return 76;
    }
    saveProfile(file, s);
    saveProfile(file, preset(s, 2));
    if (loadProfile(file) != preset(s, 2)) {
        return 13;
    }
    std::ofstream(file) << "{";
    if (loadProfile(file) != s || loadProfile(file) != s) {
        return 14;
    }
    if (titleKey("abc") != "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD") {
        return 19;
    }
    auto game = gamePath(dir, L"游戏", false);
    saveProfile(game, s);
    if (!matchesProgram(gameProfile(game), L"C:\\游戏.exe")) {
        return 73;
    }
    fs::remove(game);
    auto bound = settings({{"Executable", "C:\\Game.exe"},
                           {"ProcessName", "Game"},
                           {"AutoStart", true},
                           {"Csv", true},
                           {"ToggleEnabled", true},
                           {"Extra", "private"}});
    saveProfile(game, bound);
    if (!matchesProgram(gameProfile(game), L"c:\\GAME.exe") || matchesProgram(gameProfile(game), L"D:\\Game.exe") ||
        matchesProgram(sharedProfile(bound), L"C:\\Game.exe")) {
        return 74;
    }
    auto share = sharedProfile(bound);
    if (!share["Executable"].is_null() || share["Csv"] || share["ToggleEnabled"] || share["AutoStart"] ||
        share.contains("Extra")) {
        return 23;
    }
    auto backup = dir / "export.yml";
    exportProfiles(backup, {file, game});
    auto restored = restoreProfiles(dir, backup);
    auto restoredCfg = readProfile(restored);
    if (restored.filename() != L"game-游戏 (2).yml" || restoredCfg["AutoStart"] || restoredCfg["ToggleEnabled"] ||
        restoredCfg["Executable"] != bound["Executable"] || readProfile(game) != bound) {
        return 24;
    }
    auto bad = dir / "invalid.yml";
    exportYaml(bad, {{"Schema", 1}, {"Profiles", {{"A", s}, {"x/../bad", s}}}});
    try {
        restoreProfiles(dir, bad);
        return 25;
    } catch (const std::runtime_error &) {
    }
    if (fs::exists(dir / "game-A.yml")) {
        return 26;
    }
    History history;
    history.file = dir / "session.csv";
    track(history, {{"frames", 1}, {"fps", 30}, {"output_fps", 60}});
    track(history, {{"frames", 1}, {"fps", 30}, {"output_fps", 60}});
    if (history.samples.size() != 1 || !fs::file_size(history.file)) {
        return 20;
    }
    history.file.clear();
    for (int i = 2; i <= 63; ++i) {
        track(history, {{"frames", i}, {"fps", 30}, {"output_fps", 60}});
    }
    if (history.samples.size() != 60) {
        return 21;
    }
    exportHistory(history, dir / "history.csv");
    if (!fs::file_size(dir / "history.csv")) {
        return 22;
    }
    fs::remove(dir / "Legacy/default.json");
    for (auto &entry : fs::directory_iterator(dir)) {
        fs::remove(entry.path());
    }
    fs::remove(dir);
    Guard g;
    g.sample(20, 0);
    g.account(25, 0, 0, 20);
    if (g.skip(0)) {
        return 122;
    }
    g.resetTiming();
    if (g.sample(75, 2) != 25 || !g.skip(31)) {
        return 15;
    }
    for (int misses : {1, 2, 3, 4, 4}) {
        g.account(50, 12, 30, 0);
        for (int i = 0; i < misses; ++i) {
            if (!g.skip(1)) {
                return 16;
            }
        }
        if (g.skip(1)) {
            return 17;
        }
    }
    g.account(80, 70, 30, 0);
    int bypassed = g.bypassed;
    g.resetTiming();
    if (g.bypassed != bypassed || g.skip(1) || g.sample(16, 0) != 16) {
        return 73;
    }
    if (parseKey("ctrl+ Alt + F8") != std::pair<UINT, UINT>{MOD_CONTROL | MOD_ALT, VK_F8} || parseKey("F12").second ||
        parseKey("F").second || parseKey("Ctrl+Ctrl+F1").second || parseKey("A").second ||
        parseKey("Shift+a").second != 'A') {
        return 18;
    }
    return testRenderer();
}
} // namespace chihaya
