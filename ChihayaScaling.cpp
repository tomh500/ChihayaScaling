// NinaUI port of FluxScale MainWindow, Appearance and Profiles.
#include "pch.h"
#include "Ui.h"
#include "Strings.h"
#include "Monitor.h"
#include <set>
#include <NinaModern>
#include <objbase.h>
#include <format>
#include <optional>
#include <charconv>
#include <iostream>

namespace chihaya {

static ui::WidgetOptions choices(std::initializer_list<const char*> keys) {
    ui::WidgetOptions options;
    for (auto key : keys) options.items.push_back(tr(key));
    return options;
}

static int mainWindow(bool smoke, DWORD probePid = 0) {
    ui::Application app;
    Preview preview;
    Host host;
    auto previewTimer = ui::start_timer(16, [&] { syncPreview(preview, host); });
    History history;
    Json cfg = settings(), targets;
    fs::path dir = probePid ? fs::current_path() / L"Profiles" : profilesDir();
    const auto preferences = dir.parent_path() / L"settings.yml";
    constexpr const char* locales[] = {"system", "en-US", "zh-CN"};
    int locale = 0;
    Json appSettings = Json::object();
    if (!dir.empty() && !smoke) {
        try {
            if (fs::exists(preferences)) {
                auto data = readDocument(preferences, 262144);
                if (data.is_object()) appSettings = std::move(data);
                for (int i = 1; i < 3; ++i)
                    if (appSettings.value("Language", "") == locales[i]) locale = i;
            }
        } catch (const std::exception&) {
            // Use the system language until another choice is saved.
        }
    }
    if (locale) chinese = locale == 2;
    std::vector<fs::path> files;
    std::string info;
    bool running = false, picking = false;
    int section = 0;
    Hotkeys hotkeys;
    ULONGLONG deadline = 0;

    RegionEdit editHud;
    std::shared_ptr<CropEditor> editor;
    ui::Window win({PRODUCT_NAME, {1000, 680}, false});
    ui::Window options(ui::WindowOptions{"Options", {730, 460}, false, ui::GraphicsBackend::Auto, {}, true});
    embedOptions(win, options, {{248, 148}, {730, 460}});
    try {
        if (ui::supports(ui::GraphicsBackend::GDIPlus)) win.backend(ui::GraphicsBackend::GDIPlus);
        if (ui::supports(ui::GraphicsBackend::GDIPlus)) options.backend(ui::GraphicsBackend::GDIPlus);
    } catch (const ui::UIError&) { /* Outline only on GDI. */
    }
    setIcon(win);
    showAppIcon(win, true, 22, 10, 28);
    // A native file dialog may re-enter the UI loop. Do not start capture or
    // access destroyed widgets while a picker owns the interaction.
    auto pickFile = [&] {
        picking = true;
        std::string path;
        try {
            path = ui::open_file(win);
        } catch (const ui::UIError&) {
            info = tr("badProfile");
        }
        picking = false;
        return win.valid() ? path : std::string{};
    };
    win.on_mouse_down([&](ui::Point p) {
        beginRegion(editHud, p);
        if (editHud.dragging) win.redraw();
    });
    constexpr ui::Color background{243, 243, 243}, muted{87, 87, 87}, accent{0, 103, 177};
    auto style = [](ui::Button& b, bool primary = false, ui::Color surface = ui::colors::white) {
        ui::modern::Theme theme;
        theme.surface = surface;
        theme.accent = {0, 103, 177};
        ui::modern::apply(b, primary ? ui::modern::Style::Accent : ui::modern::Style::Standard, theme);
    };
    std::optional<ui::ComboBox> target;
    std::optional<ui::ListBox> profiles;
    ui::Button refresh(win, tr("refresh")), add(win, tr("add")), save(win, tr("save"));
    ui::Button manage(win, tr("manage"));
    ui::Button reset(win, tr("reset")), importFile(win, tr("import"));
    ui::Button pause(win, tr("pause")), start(win, tr("start"));
    ui::ComboBox language(win, choices({"system","English","简体中文"})),
        appLanguage(win, choices({"system","English","简体中文"}));
    refresh.position(731, 58).size(86, 32);
    language.position(833, 58).size(145, 32).value(locale);
    appLanguage.position(596, 238).size(306, 32).value(locale);
    add.position(34, 158).size(186, 32);
    importFile.position(604, 388).size(316, 34);
    manage.position(34, 484).size(186, 32);
    style(manage);
    save.position(34, 524).size(186, 32);
    reset.position(34, 564).size(186, 32);
    pause.position(716, 624).size(106, 38);
    start.position(838, 624).size(140, 38);
    for (auto b : {&add, &save, &reset, &importFile}) style(*b);
    style(refresh, false, background);
    style(pause, false, background);
    style(start, true, background);

    ui::Button buttons[] = {{options, tr("Competitive")}, {options, tr("Balanced")}, {options, tr("Casual")}, {options, tr("Video")}};
    constexpr const char* details[] = {"competitiveDetail", "balancedDetail", "casualDetail", "videoDetail"};
    int selectedPreset = -1;
    for (int i = 0; i < 4; ++i) {
        buttons[i].position(178*i, 39).size(169, 82);
        buttons[i].on_paint([&, i](ui::Canvas& c, const ui::ButtonPaint& b) {
            c.fill_rect(b.bounds, background);
            c.fill_rounded_rect({{1,1},{167,80}},8,b.pressed || b.hovered ? ui::Color{231,240,248} : ui::colors::white);
            c.draw_rounded_rect({{1,1},{167,80}},8,i == selectedPreset || b.focused ? accent : ui::Color{216,216,216});
            c.font({"Microsoft YaHei UI",16,true}).draw_text({{12,12},{146,25}},b.text,b.enabled ? ui::Color{24,24,24} : muted);
            c.font({"Microsoft YaHei UI",11}).draw_text({{12,42},{146,35}},tr(details[i]),muted);
        });
    }
    ui::CheckBox fg(options, "FlyHigh"), sr(options, tr("srOn")), fast(options, tr("fast"));
    ui::ComboBox model(options, choices({"classicModel", "fullModel", "lightModel"}));
    ui::ComboBox mode(options, choices({"fixed2", "adaptive", "fixed3", "fixed4", "pacer"}));
    ui::ComboBox motion(
        options, choices({"followFast", "motionAuto", "height360", "height480", "height600", "height800", "motionNative"}));
    fg.position(18, 215).size(308, 26);
    model.position(18, 272).size(308, 32);
    mode.position(18, 336).size(308, 32);
    motion.position(18, 698).size(308, 32);
    fast.position(18, 510).size(308, 26);

    ui::ComboBox quality(options, choices({"srCustom", "srQuality", "srBalanced", "srFast"}));
    ui::ComboBox filter(options, choices({"sharp", "linear", "nearest", "lanczos", "fsr", "nis", "bicubic"}));
    ui::Slider strength(options);
    sr.position(376, 215).size(308, 26);
    quality.position(376, 272).size(308, 32);
    filter.position(376, 336).size(308, 32);
    strength.position(376, 400).size(308, 34);

    ui::ComboBox api(options, choices({"wgc", "desktop"})), full(options, choices({"preview", "fullscreen"}));
    ui::ComboBox ratio(options, choices({"fit", "one", "half", "two", "integer"})),
        sync(options, choices({"vsync", "nosync", "vrr"}));
    ui::ComboBox cursor(options, choices({"off", "cursor", "independent"}));
    ui::CheckBox fps(options, tr("showFps"));
    ui::Button game(win, tr("allSettings")), appPage(win, tr("appPage")), stats(options, tr("monitor"));
    ui::Button advanced(options, tr("advancedFrames"));
    ui::Button cropStart(options, tr("cropStart")), cropClear(options, tr("cropClear"));
    style(cropStart, true);
    style(cropClear);
    advanced.position(18, 618).size(308, 36);
    ui::Button hud(options, tr("editHud")), reference(win, tr("reference")), undo(win, tr("undo")),
        clear(win, tr("clearRegions")), revert(win, tr("revertRegions"));
    game.position(248, 104).size(132, 34);
    appPage.position(388, 104).size(132, 34);
    hud.position(18, 1192).size(308, 34);
    ui::CheckBox staticHud(options, tr("staticHud")), pin(options, tr("hudPin"));
    ui::ComboBox blend(options, choices({"fhBlend", "softBlend", "decisiveBlend"}));
    reference.position(739, 216).size(180, 34);
    undo.position(739, 254).size(180, 34);
    clear.position(739, 292).size(180, 34);
    revert.position(739, 330).size(180, 34);
    blend.position(18, 762).size(308, 32);
    pin.position(18, 801).size(308, 28);
    staticHud.position(18, 835).size(308, 28);
    ui::Button* regionTools[] = {&reference, &undo, &clear, &revert};
    for (auto b : regionTools) style(*b);
    reference.on_click([&] {
        auto path = pickFile();
        if (!path.empty()) {
            auto ext = fs::path(wide(path)).extension().wstring();
            for (auto& c : ext) c = wchar_t(towlower(c));
            if (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp")
                editHud.reference = path;
            else
                info = tr("imageError");
            win.redraw();
        }
    });
    undo.on_click([&] {
        if (!editHud.areas.empty()) editHud.areas.erase(editHud.areas.size() - 1);
        win.redraw();
    });
    clear.on_click([&] {
        editHud.areas.clear();
        win.redraw();
    });
    revert.on_click([&] {
        editHud.areas = editHud.initial;
        win.redraw();
    });
    ui::CheckBox follow(options, tr("followRefresh")), clip(options, tr("clip")), hdr(options, tr("hdr"));
    ui::ComboBox latency(options, choices({"1", "2", "3"})), depth(options, choices({"1", "2", "3"}));
    ui::ComboBox pacing(options, choices({"uniform", "responsive"}));
    ui::ComboBox osd(options, choices({"off", "compact", "detail"})), corner(options, choices({"tl", "tr", "bl", "br"}));
    ui::ComboBox color(options, choices({"white", "mint", "amber"}));
    ui::TextBox targetFps(options), countdown(options);
    ui::CheckBox keys[] = {{options, tr("toggle")}, {options, tr("pause")}, {options, tr("osdKey")}};
    ui::TextBox shortcuts[] = {ui::TextBox(options), ui::TextBox(options), ui::TextBox(options)};
    const std::string prefixes[] = {"Toggle", "Pause", "Osd"};
    auto displays = screens();
    auto names = choices({"gameDisplay"});
    for (auto& display : displays) names.items.push_back(display["title"]);
    ui::ComboBox screen(options, names);
    targetFps.position(18,400).size(308,32);
    pacing.position(18,464).size(308,32);
    follow.position(18,578).size(308,28);
    auto devices = adapters();
    auto deviceNames = choices({"auto", "high", "low"});
    for (auto& adapter : devices) deviceNames.items.push_back(adapter["name"]);
    ui::ComboBox gpu(options, deviceNames), captureGpu(options, choices({"auto", "sourceCard", "renderCard"}));
    ui::ComboBox transfer(options, choices({"auto", "compatTransfer", "directTransfer"}));
    ui::ComboBox limit(options, choices({"nativeTransfer", "limit1440", "limit1080"}));
    ui::ComboBox passes(options, choices({"auto", "0", "1", "2", "3"}));
    ui::ComboBox renderer(win, choices({"dx12", "dx11-enhanced", "dx11"}));
    constexpr const char* engines[] = {"dx12", "dx11-enhanced", "dx11"};
    ui::CheckBox fallback(options, tr("gpuFallback"));
    ui::TextBox pointerScale(options), fontSize(options);
    renderer.position(270, 238).size(310, 32);
    ui::CheckBox smart(options, tr("smart")), scene(options, tr("sceneGuard")), autoStart(win, tr("autoStart"));
    smart.position(18,544).size(308,28);
    autoStart.position(34,198).size(186,30);
    ui::ComboBox trajectory(options,choices({"auto","on","off"})), pathMode(options,choices({"auto","on","off"})),
        linearTime(options,choices({"auto","on","off"})), repair(options,choices({"auto","0","1","2"}));
    trajectory.position(18,892).size(308,32);
    pathMode.position(18,956).size(308,32);
    linearTime.position(18,1020).size(308,32);
    passes.position(18,1084).size(308,32);
    repair.position(18,1148).size(308,32);
    scene.position(18,1234).size(308,28);
    ui::CheckBox warp(options,tr("warp")), middles(options,tr("middles"));
    ui::Slider warpStrength(options);
    ui::TextBox fov(options);
    // Preserve imported values, but do not offer camera compensation before the renderer implements it.
    warp.enabled(false);
    middles.enabled(false);
    warpStrength.enabled(false);
    fov.enabled(false);
    repair.enabled(false);
    ui::ComboBox series(win, choices({"rowFps", "timeChart", "loadChart"}));
    ui::Button freeze(win, tr("pause")), exportFile(win, tr("export"));
    auto rowOptions =
        choices({"osdFps", "osdCapture", "osdLow", "osdPresent", "osdLoad", "osdMemory", "osdLatency", "osdGenerated"});
    ui::ComboBox rows[] = {ui::ComboBox(options, rowOptions), ui::ComboBox(options, rowOptions), ui::ComboBox(options, rowOptions),
                           ui::ComboBox(options, rowOptions)};
    ui::CheckBox csv(options, tr("log"));
    ui::Slider alpha(options);
    series.position(240, 180).size(310, 32).value(0);
    freeze.position(690, 176).size(110, 34);
    exportFile.position(808, 176).size(112, 34);
    style(freeze);
    style(exportFile);
    ui::Widget* monitoring[] = {&series, &freeze, &exportFile};
    ui::Label extent(options, "");
    extent.visible(false);
    bool expanded = false;
    int outputTop = 0;
    auto layout = [&] {
        ui::Widget* advancedItems[] = {&motion,&blend,&pin,&staticHud,&trajectory,&pathMode,&linearTime,&passes,&repair,&scene,&hud};
        for (auto item : advancedItems) item->visible(expanded);
        style(advanced,expanded);
        outputTop = expanded ? 1294 : 686;
        int y = outputTop;
        full.position(18,y+78).size(308,32);
        screen.position(18,y+142).size(308,32);
        ratio.position(18,y+206).size(308,32);
        fps.position(18,y+250).size(308,28);
        countdown.position(18,y+312).size(308,32);
        clip.position(376,y+54).size(308,28);
        cursor.position(376,y+112).size(308,32);
        pointerScale.position(376,y+176).size(308,32);
        cropStart.position(452,y+423).size(124,32);
        cropClear.position(586,y+423).size(98,32);
        y += 116;
        api.position(18,y+454).size(308,32);
        hdr.position(18,y+504).size(308,30);
        sync.position(18,y+570).size(308,32);
        latency.position(18,y+634).size(308,32);
        depth.position(18,y+698).size(308,32);
        gpu.position(376,y+454).size(308,32);
        captureGpu.position(376,y+518).size(308,32);
        transfer.position(376,y+582).size(308,32);
        limit.position(376,y+646).size(308,32);
        fallback.position(376,y+700).size(308,28);
        warp.position(18,y+822).size(316,28);
        middles.position(376,y+822).size(308,28);
        warpStrength.position(18,y+884).size(308,32);
        fov.position(376,y+884).size(308,32);
        for (int i=0;i<3;++i) {
            keys[i].position(18,y+1008+i*42).size(150,30);
            shortcuts[i].position(180,y+1008+i*42).size(146,30);
        }
        osd.position(376,y+1028).size(149,32);
        corner.position(535,y+1028).size(149,32);
        color.position(376,y+1092).size(149,32);
        fontSize.position(535,y+1092).size(149,32);
        alpha.position(376,y+1158).size(308,30);
        csv.position(376,y+1196).size(308,30);
        for (int i=0;i<4;++i) rows[i].position(376+i%2*159,y+1260+i/2*42).size(149,32);
        stats.position(376,y+1348).size(308,32);
        ui::column(options,{ui::fixed(extent,y+1408)},{0,0});
        options.redraw();
    };
    advanced.on_click([&]{expanded=!expanded;layout();});
    layout();
    auto logPath = [&](std::string_view prefix) {
        if (dir.empty()) throw std::runtime_error("saveFailed");
        auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
        return dir.parent_path() / "Logs" / std::format("{}-{:%Y%m%d-%H%M%S}.csv", prefix, now);
    };
    freeze.on_click([&] {
        history.paused = !history.paused;
        if (history.paused) history.frozen = history.samples;
        freeze.text(tr(history.paused ? "resume" : "pause"));
        win.redraw();
    });
    auto redrawChart = [&] { win.redraw({{234, 218}, {694, 184}}); };
    series.on_change(redrawChart);
    alpha.on_change([&] { options.redraw({{376,outputTop+1248-options.scroll_offset()},{308,26}}); });
    exportFile.on_click([&] {
        try {
            auto path = logPath("history");
            exportHistory(history, path);
            info = utf8(path.wstring());
        } catch (...) {
            info = tr("saveFailed");
        }
        win.redraw();
    });
    ui::TextBox profileName(win);
    ui::Button copy(win, tr("copyProfile")), rename(win, tr("renameProfile")), remove(win, tr("removeProfile"));
    ui::Button share(win, tr("share")), backup(win, tr("backupAll")), restore(win, tr("restoreAll"));
    ui::Button useTarget(win, tr("useTarget")), bindExe(win, tr("bindExe")), unbind(win, tr("unbind"));
    profileName.position(240, 224).size(316, 32);
    copy.position(240, 275).size(152, 36);
    rename.position(404, 275).size(152, 36);
    remove.position(240, 339).size(316, 36);
    share.position(604, 224).size(316, 36);
    backup.position(604, 280).size(316, 36);
    restore.position(604, 339).size(316, 36);
    useTarget.position(240, 478).size(215, 36);
    bindExe.position(472, 478).size(215, 36);
    unbind.position(704, 478).size(215, 36);
    for (auto b : {&copy, &rename, &remove, &share, &backup, &restore, &useTarget, &bindExe, &unbind}) style(*b);
    ui::Widget* management[] = {&profileName, &copy,    &rename,    &remove,  &share,
                                &backup,      &restore, &useTarget, &bindExe, &unbind};
    fs::path confirmDelete;
    auto resetDelete = [&] {
        confirmDelete.clear();
        remove.text(tr("removeProfile"));
    };
    style(hud);
    style(stats);
    auto page = [&](int show) {
        section = show;
        options.visible(show == 0);
        renderer.visible(show == 1);
        appLanguage.visible(show == 1);
        importFile.visible(show == 5);
        editHud.dragging = false;
        editHud.active = show == 4 && !running;
        for (auto b : regionTools) b->visible(show == 4);
        resetDelete();
        for (auto item : management) item->visible(show == 5);
        style(manage, show == 5);
        for (auto item : monitoring) item->visible(show == 3);
        style(game, show == 0, background);
        style(appPage, show == 1, background);
        win.redraw();
    };
    hud.on_click([&] { page(4); });
    game.on_click([&] { page(0); });
    appPage.on_click([&] { page(1); });
    stats.on_click([&] { page(3); });
    manage.on_click([&] { page(section == 5 ? 0 : 5); });
    page(0);
    auto updateQuality = [&] {
        int f = filter.value(), v = strength.value();
        int index = f == 4 && v == 60 ? 1 : f == 0 && v == 85 ? 2 : f == 1 ? 3 : 0;
        if (quality.value() != index) quality.value(index);
    };
    auto update = [&] {
        bool edit = !running;
        editHud.active = section == 4 && edit;
        for (auto b : regionTools) b->enabled(edit);
        staticHud.enabled(edit && fg.checked());
        pin.enabled(edit && fg.checked());
        blend.enabled(edit && fg.checked());
        for (auto control : {&trajectory, &pathMode, &linearTime}) control->enabled(edit && fg.checked());
        // Assign each dependent control once. Toggling it on and back off
        // during one notification can repaint it and discard keyboard focus.
        for (auto item : {&latency, &depth, &pacing, &osd, &corner, &color}) item->enabled(edit);
        countdown.enabled(edit);
        for (auto& key : keys) key.enabled(edit);
        for (auto& shortcut : shortcuts) shortcut.enabled(edit);
        gpu.enabled(edit);
        bool canTransfer = edit && (api.value() == 1 || captureGpu.value() != 2);
        renderer.enabled(edit);
        transfer.enabled(canTransfer && renderer.value() != 2);
        limit.enabled(canTransfer);
        fallback.enabled(edit);
        fontSize.enabled(edit);
        for (auto& row : rows) row.enabled(edit);
        csv.enabled(edit);
        alpha.enabled(edit);
        autoStart.enabled(edit && profiles && profiles->value() > 0 && cfg["ProcessName"].is_string() &&
                          cfg["ProcessName"] != "");
        scene.enabled(edit && fg.checked());
        passes.enabled(edit && fg.checked());
        captureGpu.enabled(edit && api.value() == 0);
        pointerScale.enabled(edit && cursor.value() == 2 && api.value() == 0);
        bool variable = fg.checked() && (mode.value() == 1 || mode.value() == 4);
        follow.enabled(edit && variable);
        targetFps.enabled(edit && variable && !follow.checked());
        hdr.enabled(edit && api.value() == 0);
        clip.enabled(edit && full.value() == 1);
        screen.enabled(edit && full.value() == 1);
        if (api.value() == 1 && cursor.value() == 2) cursor.value(0);
        int f = filter.value();
        updateQuality();
        quality.enabled(edit && sr.checked());
        filter.enabled(edit && sr.checked());
        strength.enabled(edit && sr.checked() && (f == 0 || f == 4 || f == 5));
        for (auto b : {&model, &mode}) b->enabled(edit && fg.checked());
        smart.enabled(edit && fg.checked());
        motion.enabled(edit && fg.checked() && !smart.checked());
        fast.enabled(edit && fg.checked() && !smart.checked());
        for (auto b : {&api, &full, &ratio, &sync}) b->enabled(edit);
        cursor.enabled(edit && api.value() == 0);
        fps.enabled(edit && full.value() == 0);
        sr.enabled(edit);
        fg.enabled(edit);
        for (auto b : {&refresh, &reset, &save, &importFile}) b->enabled(edit);
        for (auto& b : buttons) b.enabled(edit);
        if (profiles) profiles->enabled(edit);
        if (target) target->enabled(edit && !targets.empty());
        bool chosen = target && target->value() > 0;
        cropStart.enabled(edit && chosen);
        cropClear.enabled(edit && !cfg["Crop"].is_null());
        add.enabled(edit && chosen);
        bool custom = profiles && profiles->value() > 0;
        profileName.enabled(edit);
        for (auto item : {&copy, &share, &backup, &restore, &bindExe, &unbind}) item->enabled(edit);
        rename.enabled(edit && custom);
        remove.enabled(edit && custom);
        useTarget.enabled(edit && chosen);
        start.enabled(running || chosen);
        pause.enabled(running && !deadline);
    };
    auto bind = [&] {
        for (int i = 0; i < 3; ++i) {
            cfg[prefixes[i] + "Enabled"] = keys[i].checked();
            cfg[prefixes[i] + "Key"] = shortcuts[i].text();
        }
        auto warning = bindKeys(win, hotkeys, cfg);
        if (!warning.empty() && info != warning) {
            info = warning;
            win.redraw({{22, 616}, {680, 28}});
        }
    };
    auto snapshot = [&](bool normalize) {
        auto number = [normalize](ui::TextBox& box, int lo, int hi, int fallback) {
            auto text = box.text();
            int v = fallback;
            auto end = text.data() + text.size();
            auto result = std::from_chars(text.data(), end, v);
            if (result.ec != std::errc{} || result.ptr != end) v = fallback;
            v = std::clamp(v, lo, hi);
            if (normalize) box.text(std::to_string(v));
            return v;
        };
        Json next = cfg;
        int device = gpu.value();
        next.update({{"Smart", smart.checked()},
                    {"Trajectory", trajectory.value()},
                    {"RenderPath", pathMode.value()},
                    {"LinearTime", linearTime.value()},
                    {"SceneGuard", scene.checked()},
                    {"Csv", csv.checked()},
                    {"Alpha", alpha.value()},
                    {"AutoStart", autoStart.enabled() && autoStart.checked()}});
        next.update({{"Gpu", device > 2 ? 0 : device},
                    {"GpuId", device >= 3 ? devices.at(device - 3).at("id") : Json(nullptr)},
                    {"CaptureCard", captureGpu.value()},
                    {"Renderer", engines[renderer.value()]},
                    {"Transfer", transfer.value()},
                    {"TransferLimit", limit.value()},
                    {"FallbackEnabled", fallback.checked()},
                    {"MotionPasses", passes.value()},
                    {"PointerScale", number(pointerScale, 50, 300, 100)},
                    {"Font", number(fontSize, 12, 36, 18)}});
        next.update({{"Generate", fg.checked()},
                    {"FrameModel", model.value()},
                    {"MotionSize", motion.value()},
                    {"Mode", mode.value()},
                    {"Fast", fast.checked()},
                    {"SuperResolutionEnabled", sr.checked()},
                    {"Filter", filter.value()},
                    {"Strength", strength.value()},
                    {"Dxgi", api.value() == 1},
                    {"Full", full.value() == 1},
                    {"Ratio", ratio.value()},
                    {"Sync", sync.value()},
                    {"Cursor", cursor.value() == 1},
                    {"Independent", cursor.value() == 2},
                    {"Show", fps.checked()},
                    {"Screen", screen.value() > 0 ? displays.at(screen.value() - 1).at("key") : Json(nullptr)},
                    {"Target", number(targetFps, 24, 360, 120)},
                    {"Countdown", number(countdown, 0, 15, 0)},
                    {"FollowRefresh", follow.checked()},
                    {"Latency", latency.value() + 1},
                    {"Depth", depth.value() + 1},
                    {"Responsive", pacing.value() == 1},
                    {"Clip", clip.checked()},
                    {"Hdr", hdr.checked()},
                    {"Osd", osd.value()},
                    {"Corner", corner.value()},
                    {"Color", color.value()}});
        Json order = Json::array();
        for (auto& row : rows) {
            int value = row.value();
            if (value >= 0 && std::find(order.begin(), order.end(), value) == order.end()) order.push_back(value);
        }
        if (!next["Rows"].is_null() || order != Json::array({0, 1, 2, 3})) next["Rows"] = order;
        next["StaticHud"] = staticHud.checked();
        next["HudPin"] = pin.checked();
        next["BlendMode"] = blend.value();
        next["Regions"] = editHud.areas;
        return settings(next);
    };
    auto read = [&] { cfg = snapshot(true); };
    auto apply = [&](Json s, int index = -1) {
        cfg = settings(s);
        editHud.initial = editHud.areas = cfg["Regions"].is_array() ? cfg["Regions"] : Json::array();
        fg.checked(cfg["Generate"]);
        model.value(cfg["FrameModel"]);
        motion.value(cfg["MotionSize"]);
        trajectory.value(cfg["Trajectory"]);
        pathMode.value(cfg["RenderPath"]);
        linearTime.value(cfg["LinearTime"]);
        repair.value(cfg["RepairMode"]);
        warp.checked(cfg["Warp"]);
        middles.checked(cfg["MiddleWarp"]);
        warpStrength.value(cfg["WarpStrength"]);
        fov.text(cfg["Fov"].dump());
        mode.value(cfg["Mode"]);
        staticHud.checked(cfg["StaticHud"]);
        pin.checked(cfg["HudPin"]);
        blend.value(cfg["BlendMode"]);
        fast.checked(cfg["Fast"]);
        smart.checked(cfg["Smart"]);
        sr.checked(cfg["SuperResolutionEnabled"]);
        filter.value(cfg["Filter"]);
        strength.value(cfg["Strength"]);
        api.value(cfg["Dxgi"] == true);
        full.value(cfg["Full"] == true);
        ratio.value(cfg["Ratio"]);
        sync.value(cfg["Sync"]);
        cursor.value(cfg["Independent"] == true ? 2 : cfg["Cursor"] == true ? 1 : 0);
        fps.checked(cfg["Show"]);
        screen.value(0);
        for (int i = 0; i < int(displays.size()); ++i)
            if (displays[i]["key"] == cfg["Screen"]) screen.value(i + 1);
        targetFps.text(cfg["Target"].dump());
        countdown.text(cfg["Countdown"].dump());
        follow.checked(cfg["FollowRefresh"]);
        latency.value(cfg["Latency"].get<int>() - 1);
        depth.value(cfg["Depth"].get<int>() - 1);
        pacing.value(cfg["Responsive"] == true);
        clip.checked(cfg["Clip"]);
        hdr.checked(cfg["Hdr"]);
        osd.value(cfg["Osd"]);
        corner.value(cfg["Corner"]);
        color.value(cfg["Color"]);
        gpu.value(cfg["Gpu"]);
        for (int i = 0; i < int(devices.size()); ++i)
            if (devices[i]["id"] == cfg["GpuId"]) gpu.value(i + 3);
        captureGpu.value(cfg["CaptureCard"]);
        for (int i = 0; i < 3; ++i)
            if (cfg["Renderer"] == engines[i]) renderer.value(i);
        transfer.value(renderer.value() == 2 ? 1 : cfg["Transfer"].get<int>());
        limit.value(cfg["TransferLimit"]);
        fallback.checked(cfg["FallbackEnabled"]);
        passes.value(cfg["MotionPasses"]);
        pointerScale.text(cfg["PointerScale"].dump());
        fontSize.text(cfg["Font"].dump());
        for (int i = 0; i < 4; ++i) {
            auto& values = cfg["Rows"];
            rows[i].value(values.is_null() ? i : i < int(values.size()) ? values[i].get<int>() : -1);
        }
        csv.checked(cfg["Csv"]);
        alpha.value(cfg["Alpha"]);
        scene.checked(cfg["SceneGuard"]);
        autoStart.checked(cfg["AutoStart"]);
        for (int i = 0; i < 3; ++i) {
            keys[i].checked(cfg[prefixes[i] + "Enabled"]);
            auto& key = cfg[prefixes[i] + "Key"];
            shortcuts[i].text(key.is_string() ? key.get<std::string>() : "F" + std::to_string(i + 8));
        }
        bind();

        selectedPreset = index;
        for (auto& button : buttons) button.redraw();
        options.redraw();
        update();
        win.redraw();
    };
    auto showInfo = [&](std::string message) {
        if (message == info) return;
        info = std::move(message);
        win.redraw({{22, 616}, {680, 28}});
    };
    auto changeLanguage = [&](int index) {
        if (index < 0 || index >= 3 || index == locale) return;
        try {
            if (dir.empty() || smoke) throw std::runtime_error("saveFailed");
            appSettings["Language"] = locales[index];
            saveDocument(preferences, appSettings);
            locale = index;
            showInfo(tr("restart"));
        } catch (const std::exception&) {
            showInfo(tr("saveFailed"));
        }
        language.value(locale);
        appLanguage.value(locale);
    };
    language.on_change([&] { changeLanguage(language.value()); });
    appLanguage.on_change([&] { changeLanguage(appLanguage.value()); });
    auto listTargets = [&] {
        auto list = windows();
        if (probePid)
            list.erase(std::remove_if(list.begin(), list.end(), [&](const Json& item) {
                return item.at("pid") != probePid || item.at("title") != "ChihayaScaling UI test";
            }), list.end());
        return list;
    };
    auto reload = [&] {
        int old = target ? target->value() - 1 : -1;
        Json previous = old >= 0 ? targets.at(old) : Json(nullptr);
        targets = listTargets();
        auto items = choices({"window"});
        int current = 0;
        for (auto& t : targets) {
            items.items.push_back(t.at("title").get<std::string>());
            if (!previous.is_null() && t["hwnd"] == previous["hwnd"] && t["pid"] == previous["pid"])
                current = int(items.items.size()) - 1;
        }
        // NinaUI 1.0 creates list items in WidgetOptions.
        target.emplace(win, items);
        target->position(248, 58).size(467, 32).value(current).on_change(update);
        auto message = tr("ready");
        message.replace(message.find("{0}"), 3, std::to_string(targets.size()));
        showInfo(message);
        update();
    };
    bool editingDefault = false;
    Json savedDefault, pendingDefault;
    ULONGLONG changedAt = 0;
    auto saveDefault = [&](bool flush) {
        if (!editingDefault) return true;
        try {
            auto next = snapshot(false);
            if (next != pendingDefault) {
                pendingDefault = next;
                changedAt = GetTickCount64();
            }
            if (next != savedDefault && (flush || GetTickCount64() - changedAt >= 500)) {
                saveProfile(files.front(), next);
                savedDefault = std::move(next);
            }
            return true;
        } catch (...) {
            showInfo(tr("saveFailed"));
            return false;
        }
    };
    win.on_close([&] {
        saveDefault(true);
        host.worker.request_stop();
    });
    auto load = [&] {
        int i = profiles->value();
        if (i < 0) return;
        if (!saveDefault(true)) {
            profiles->value(0);
            return;
        }
        editingDefault = false;
        resetDelete();
        profileName.text(i ? utf8(files[i].stem().wstring().substr(5)) : "");
        try {
            bool exists = fs::exists(files[i]) || fs::exists(files[i].wstring() + L".bak");
            if (!i && !exists && fs::exists(dir / "default.json")) throw std::runtime_error("badProfile");
            apply(i ? gameProfile(files[i]) : exists ? loadProfile(files[i]) : settings());
            if (!i && !dir.empty() && !smoke) {
                savedDefault = pendingDefault = exists ? snapshot(false) : Json(nullptr);
                editingDefault = true;
            }
            if (cfg["Executable"].is_string() || cfg["ProcessName"].is_string()) {
                int match = 0;
                for (int j = 0; j < int(targets.size()); ++j) {
                    auto path = program(targets[j]["pid"]);
                    if (!matchesProgram(cfg, path)) continue;
                    if (!match) match = j + 1;
                    if (cfg["WindowKey"] == titleKey(targets[j]["title"])) {
                        match = j + 1;
                        break;
                    }
                }
                target->value(match);
            }
            update();
        } catch (...) {
            showInfo(tr("badProfile"));
        }
    };
    auto listProfiles = [&](const fs::path& current) {
        editingDefault = false;
        files = {dir / "default.yml"};
        std::error_code ec;
        if (!dir.empty() && fs::exists(dir, ec)) {
            for (auto& entry : fs::directory_iterator(dir, ec)) {
                auto p = entry.path();
                if (p.extension() == L".yml" && p.stem().wstring().starts_with(L"game-")) files.push_back(p);
            }
        }
        std::sort(files.begin() + 1, files.end());
        auto items = choices({"default"});
        int index = 0;
        for (int i = 1; i < int(files.size()); ++i) {
            items.items.push_back(utf8(files[i].stem().wstring().substr(5)));
            if (current == files[i]) index = i;
        }
        resetDelete();
        profileName.text(index ? items.items[index] : "");
        profiles.emplace(win, items);
        profiles->position(34, 236).size(186, 210).value(index).on_change(load);
    };
    refresh.on_click(reload);
    auto bindTarget = [&] {
        auto& item = targets.at(target->value() - 1);
        auto path = program(item.at("pid"));
        if (path.empty() ||
            !alive(reinterpret_cast<HWND>(std::stoull(item.at("hwnd").get<std::string>())), item.at("pid")))
            throw std::runtime_error("engine.closed");
        cfg["Executable"] = utf8(path.wstring());
        cfg["ProcessName"] = utf8(path.stem().wstring());
        cfg["WindowKey"] = titleKey(item.at("title"));
        return path;
    };
    save.on_click([&] {
        try {
            read();
            if (dir.empty()) throw std::runtime_error("saveFailed");
            if (profiles->value() > 0 && target->value() > 0 && section != 5 && !cfg["Executable"].is_string())
                bindTarget();
            saveProfile(files.at(profiles->value()), cfg);
            if (!profiles->value()) {
                editingDefault = true;
                savedDefault = pendingDefault = cfg;
            }
            editHud.initial = editHud.areas;
            update();
            showInfo(tr("saved"));
        } catch (...) {
            showInfo(tr("saveFailed"));
        }
    });
    add.on_click([&] {
        if (!saveDefault(true)) return;
        auto previous = cfg;
        try {
            read();
            auto exe = bindTarget();
            if (dir.empty() || exe.empty()) throw std::runtime_error("saveFailed");
            auto path = gamePath(dir, exe.stem().wstring(), true);
            cfg["AutoStart"] = false;
            saveProfile(path, cfg);
            listProfiles(path);
            autoStart.checked(false);
            update();
            showInfo(tr("saved"));
        } catch (...) {
            cfg = std::move(previous);
            showInfo(tr("saveFailed"));
        }
    });
    importFile.on_click([&] {
        auto path = pickFile();
        if (path.empty() || !saveDefault(true)) return;
        try {
            auto s = sharedProfile(readProfile(wide(path)));
            auto dest = gamePath(dir, fs::path(wide(path)).stem().wstring(), true);
            saveProfile(dest, s);
            listProfiles(dest);
            apply(s);
            showInfo(tr("saved"));
        } catch (...) {
            showInfo(tr("badProfile"));
        }
    });
    auto manageProfile = [&](std::string_view op) {
        try {
            if (running || dir.empty() || !saveDefault(true)) return;
            read();
            int i = profiles->value();
            auto current = files.at(i);
            if (op == "remove") {
                if (!i) return;
                if (confirmDelete != current) {
                    confirmDelete = current;
                    remove.text(tr("confirmDelete"));
                    return;
                }
                fs::remove(current.wstring() + L".bak");
                fs::remove(current);
                listProfiles({});
                load();
                showInfo(tr("removed"));
                return;
            }
            resetDelete();
            if (op == "backup" || op == "share") {
                auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
                auto path = dir.parent_path() / "Exports" / std::format("{}-{:%Y%m%d-%H%M%S}.yml", op, now);
                if (op == "share")
                    exportYaml(path, sharedProfile(cfg));
                else
                    exportProfiles(path, files);
                showInfo(utf8(path.wstring()));
                return;
            }
            if (op == "restore") {
                auto path = pickFile();
                if (path.empty()) return;
                listProfiles(restoreProfiles(dir, wide(path)));
                load();
            } else if (op == "copy" || op == "rename") {
                auto dest = gamePath(dir, wide(profileName.text()), false);
                if (op == "rename") {
                    if (!i) return;
                    fs::rename(current, dest);
                    try {
                        if (fs::exists(current.wstring() + L".bak"))
                            fs::rename(current.wstring() + L".bak", dest.wstring() + L".bak");
                    } catch (...) {
                        fs::rename(dest, current);
                        throw;
                    }
                } else {
                    cfg["AutoStart"] = false;
                    saveProfile(dest, cfg);
                }
                listProfiles(dest);
                apply(cfg);
            } else {
                if (op == "bind")
                    bindTarget();
                else {
                    std::string path;
                    if (op == "exe") {
                        path = pickFile();
                        if (path.empty()) return;
                        if (_wcsicmp(fs::path(wide(path)).extension().c_str(), L".exe"))
                            throw std::runtime_error("badExe");
                    }
                    cfg["Executable"] = path.empty() ? Json(nullptr) : Json(path);
                    cfg["ProcessName"] =
                        path.empty() ? Json(nullptr) : Json(utf8(fs::path(wide(path)).stem().wstring()));
                    cfg["WindowKey"] = nullptr;
                    target->value(0);
                }
                cfg["AutoStart"] = false;
                saveProfile(current, cfg);
                editingDefault = false;
                load();
            }
            showInfo(tr("saved"));
        } catch (const std::exception& e) {
            auto message = tr(e.what());
            showInfo(message != e.what() ? message : tr(op == "restore" ? "badProfile" : "saveFailed"));
        }
    };
    copy.on_click([&] { manageProfile("copy"); });
    rename.on_click([&] { manageProfile("rename"); });
    remove.on_click([&] { manageProfile("remove"); });
    share.on_click([&] { manageProfile("share"); });
    backup.on_click([&] { manageProfile("backup"); });
    restore.on_click([&] { manageProfile("restore"); });
    useTarget.on_click([&] { manageProfile("bind"); });
    bindExe.on_click([&] { manageProfile("exe"); });
    unbind.on_click([&] { manageProfile("unbind"); });
    reset.on_click([&] {
        Json s = settings();
        for (auto key : {"Executable", "ProcessName", "WindowKey"}) s[key] = cfg[key];
        apply(s);
    });
    for (int i = 0; i < 4; ++i)
        buttons[i].on_click([&, i] {
            read();
            apply(preset(cfg, i), i);
        });
    quality.on_change([&] {
        switch (quality.value()) {
        case 1:
            filter.value(4);
            strength.value(60);
            break;
        case 2:
            filter.value(0);
            strength.value(85);
            break;
        case 3:
            filter.value(1);
            strength.value(0);
            break;
        default:
            return;
        }
        update();
        options.redraw({{376,375-options.scroll_offset()},{308,25}});
    });
    for (auto box : {&full, &filter, &mode, &cursor, &captureGpu}) box->on_change(update);
    renderer.on_change([&] {
        if (renderer.value() == 2) transfer.value(1);
        update();
    });
    api.on_change([&] {
        update();
        win.redraw({{22,646},{680,26}});
    });
    auto motionChanged = [&] { update(); };
    motion.on_change(motionChanged);
    for (auto& key : keys) key.on_click(bind);
    for (auto& key : shortcuts) key.on_change(bind);
    follow.on_click(update);
    strength.on_change([&] {
        updateQuality();
        options.redraw({{376,375-options.scroll_offset()},{308,25}});
    });
    fg.on_click(motionChanged);
    smart.on_click(motionChanged);
    sr.on_click([&] {
        update();
        options.redraw({{376,444-options.scroll_offset()},{308,40}});
    });
    auto cropChanged = [&] {
        update();
        options.redraw();
    };
    cropClear.on_click([&] {
        cfg["Crop"] = nullptr;
        cropChanged();
    });
    cropStart.on_click([&] {
        if (running || editor || !target || target->value() <= 0) return;
        try {
            editor = openCrop(host, targets.at(target->value() - 1), api.value() == 1, cfg["Crop"]);
            win.enabled(false);
            showInfo(tr("cropWait"));
        } catch (...) {
            showInfo(tr("cropError"));
        }
    });
    auto launch = [&] {
        auto r = request(cfg);
        auto& item = targets.at(target->value() - 1);
        r["hwnd"] = item["hwnd"];
        r["pid"] = item["pid"];
        history.frame = -1;
        history.file = csv.checked() ? logPath("session") : fs::path{};
        command(host, r);
        if (probePid) std::cout << Json{{"request", r}, {"registered", hotkeys.registered}}.dump() << std::endl;
    };
    auto tick = [&] {
        if (!running) return;
        if (deadline) {
            auto now = GetTickCount64();
            if (now < deadline) {
                auto message = tr("startingIn");
                message.replace(message.find("{0}"), 3, std::to_string((deadline - now + 999) / 1000));
                showInfo(message);
                return;
            }
            deadline = 0;
            try {
                launch();
            } catch (const std::exception& e) {
                publish(host, {{"state", "error"}, {"message", e.what()}});
            }
            update();
        }
        auto s = status(host);
        std::string state = s["state"];
        if (state == "error" || state == "idle") {
            running = false;
            win.redraw({{22,616},{680,28}});
            start.text(tr("start"));
            pause.text(tr("pause"));
            update();
            showInfo(tr(s.value("message", "idle")));
        } else if (state == "running") {
            try {
                track(history, s);
                if (section == 3 && !history.paused) redrawChart();
            } catch (...) {
                history.file.clear();
                showInfo(tr("saveFailed"));
                return;
            }
            auto message = std::format("{} × {}  →  {} × {}     ·     {} → {} FPS", s["width"].get<int>(),
                                       s["height"].get<int>(), s["output_width"].get<int>(),
                                       s["output_height"].get<int>(), s["fps"].get<int>(), s["output_fps"].get<int>());
            message += "    ·    " + s.value("renderer", "");
            if (s.value("recovered", false))
                message += "    ·    " + tr("gpuRetried");
            else if (s.value("cross_gpu", false))
                message += s["transfer"] == "cpu" ? "    ·    CPU" : "    ·    D3D12";
            showInfo(message);
        } else
            showInfo(tr(host.pause ? "manualPause" : state));
    };
    auto toggle = [&] {
        try {
            if (running) {
                deadline = 0;
                // Keep pumping NinaUI events while DXGI releases its swap chain.
                host.worker.request_stop();
            } else {
                if (target->value() <= 0) {
                    showInfo(tr("window"));
                    return;
                }
                read();
                int seconds = cfg["Countdown"];
                if (seconds)
                    deadline = GetTickCount64() + seconds * 1000;
                else
                    launch();
                running = true;
                win.redraw({{22,616},{680,28}});
                start.text(tr("stop"));
                update();
            }
            tick();
        } catch (const std::exception& e) {
            showInfo(tr(e.what()));
        }
    };
    auto pauseResume = [&] {
        if (!running || deadline) return;
        try {
            command(host, {{"command", "toggle_pause"}});
            pause.text(tr(host.pause ? "resume" : "pause"));
        } catch (...) {
            tick();
        }
    };
    start.on_click(toggle);
    pause.on_click(pauseResume);

    options.on_paint([&](ui::Canvas& c) {
        const int scroll = options.scroll_offset();
        c.fill_rect({{0,0},{730,460}},background);
        auto label = [&](int x, int y, std::string title, int width=308, int size=14, bool bold=false) {
            if (y+26<=scroll || y>=scroll+460) return;
            c.font({"Microsoft YaHei UI",float(size),bold}).draw_text({{x,y-scroll},{width,26}},title,{32,32,32});
        };
        auto card = [&](int x,int y,int w,int h,const char* title) {
            if (y+h<=scroll || y>=scroll+460) return;
            c.fill_rounded_rect({{x,y-scroll},{w,h}},10,{251,251,251});
            c.draw_rounded_rect({{x,y-scroll},{w,h}},10,{226,226,226});
            label(x+18,y+15,tr(title),w-36,20,true);
        };
        label(0,5,tr("quick"),703,20,true);
        label(0,128,tr("presetHint"),703,12);
        int y=outputTop;
        card(1,162,343,y-176,"generation");
        card(358,162,344,y-176,"scaling");
        label(18,247,tr("frameModel"));
        label(18,311,tr("mode"));
        label(18,375,tr("target"));
        label(18,439,tr("pacing"));
        label(376,247,tr("qualityMode"));
        label(376,311,tr("filter"));
        label(376,375,tr("strength")+"  "+std::to_string(strength.value()));
        label(376,444,tr(sr.checked()?"srHelp":"srOff"),308,12);
        if (expanded) {
            label(18,673,tr("motionSize"));
            label(18,737,tr("fhBlend"));
            label(18,867,tr("trajectory"));
            label(18,931,tr("renderPath"));
            label(18,995,tr("linearTime"));
            label(18,1059,tr("motionPasses"));
            label(18,1123,tr("repairMode"));
        }
        card(1,y,343,362,"outputSettings");
        card(358,y,344,362,"pointer");
        label(18,y+53,tr("outputMode"));
        label(18,y+117,tr("screen"));
        label(18,y+181,tr("ratio"));
        label(18,y+287,tr("countdown"));
        label(376,y+87,tr("pointer"));
        label(376,y+151,tr("cursorScale"));
        card(1,y+376,701,102,"crop");
        label(18,y+426,cropSummary(cfg["Crop"]),424);
        y+=116;
        card(1,y+376,343,375,"render");
        card(358,y+376,344,375,"gpuCursor");
        label(18,y+429,tr("api"));
        label(18,y+545,tr("sync"));
        label(18,y+609,tr("latency"));
        label(18,y+673,tr("depth"));
        label(376,y+429,tr("gpu"));
        label(376,y+493,tr("captureCard"));
        label(376,y+557,tr("transferMode"));
        label(376,y+621,tr("transferSize"));
        card(1,y+765,701,171,"camera");
        label(18,y+859,tr("warpStrength"));
        label(376,y+859,tr("fov"));
        card(1,y+950,343,194,"keys");
        card(358,y+950,344,450,"monitor");
        label(376,y+1003,tr("osd"),149);
        label(535,y+1003,tr("corner"),149);
        label(376,y+1067,tr("color"),149);
        label(535,y+1067,tr("font"),149);
        label(376,y+1132,tr("opacity")+"  "+std::to_string(alpha.value()));
        label(376,y+1235,tr("osdRows"));
    });
    win.on_paint([&](ui::Canvas& c) {
        auto text = [&](int x, int y, int width, std::string label, float size = 14, bool bold = false,
                        ui::Color color = {26, 35, 47}) {
            c.font({"Microsoft YaHei UI", size, bold}).draw_text({{x, y}, {width, 26}}, label, color);
        };
        auto panel = [&](int x, int y, int w, int h) {
            c.fill_rounded_rect({{x, y}, {w, h}}, 9, ui::colors::white);
            c.draw_rounded_rect({{x, y}, {w, h}}, 9, {222, 227, 234});
        };
        c.fill_rect({{0, 0}, {1000, 680}}, background);
        text(60,12,206,PRODUCT_NAME,17,true);
        text(272,16,200,"0.2.4",12,false,muted);
        text(22, 62, 210, tr("sourceWindow"), 16, true);
        panel(22, 104, 210, 504);
        text(40, 120, 180, tr("profiles"), 20, true);
        auto binding = cfg["ProcessName"].is_string() ? cfg["ProcessName"].get<std::string>() : tr("notBound");
        text(38,454,180,binding,12,false,muted);
        if (section == 4)
            panel(235, 162, 704, 382);
        else if (section == 3)
            panel(235, 162, 704, 246);
        else if (section == 5) {
            panel(235, 162, 341, 266);
            panel(586, 162, 354, 266);
            panel(235, 432, 704, 112);
        }
        if (section == 4) {
            text(240, 177, 600, tr("regionTitle") + "    " + std::to_string(editHud.areas.size()) + " / 16", 16, true);
            drawRegions(c, win, editHud);
            text(240, 502, 680, tr("regionHint"), 14, false, muted);
        } else if (section == 5) {
            text(240, 180, 310, tr("nameLabel"), 16, true);
            text(240, 436, 675, cfg["Executable"].is_string() ? cfg["Executable"].get<std::string>() : tr("notBound"),
                 14, true);
        } else if (section == 3) {
            auto& samples = history.paused ? history.frozen : history.samples;
            int first = 2 * std::max(0, series.value());
            double maximum = first == 4 ? 100 : 1;
            for (auto& s : samples)
                for (int i = 0; i < 2; ++i) maximum = std::max(maximum, std::ceil(s.values[first + i]));
            for (int y = 230; y <= 362; y += 33) c.draw_line({240, y}, {920, y}, {222, 227, 234});
            if (samples.empty())
                text(250, 277, 620, tr("chartHint"), 16, false, muted);
            else {
                for (int i = 0; i < 2; ++i) {
                    std::optional<ui::Point> previous;
                    for (auto& s : samples) {
                        double v = s.values[first + i];
                        if (!std::isfinite(v)) {
                            previous.reset();
                            continue;
                        }
                        double seconds = std::chrono::duration<double>(samples.back().time - s.time).count();
                        ui::Point p{920 - int(680 * seconds / 60), 362 - int(132 * v / maximum)};
                        if (previous) c.draw_line(*previous, p, i ? ui::Color{224, 115, 22} : accent);
                        previous = p;
                    }
                }
                auto label = tr("chartRange");
                label.replace(label.find("{0}"), 3, std::to_string(int(maximum)));
                label.replace(label.find("{1}"), 3, std::to_string(samples.size()));
                text(240, 373, 670, label, 14, false, muted);
            }
        } else if (section == 1) {
            panel(248,148,716,182);
            text(270,166,650,tr("personalization"),20,true);
            text(270,211,310,tr("renderer"));
            text(596,211,310,tr("language"));
            text(270,285,640,tr("restart"),13,false,muted);
            panel(248,344,716,138);
            text(270,362,650,tr("about"),20,true);
            text(270,400,650,PRODUCT_NAME "  /  NinaUI  /  C++20");
            text(270,433,650,"FluxScale 0.2.4  /  FlyHigh 175d15f",14,false,muted);
        }
        text(22, 616, 680, info, 15, true);
        text(22, 646, 680, tr(api.value() == 1 ? "desktopHelp" : "hint"), 13, false, muted);
    });
    apply(settings());
    reload();
    try {
        if (!smoke && !migrateProfiles(dir)) showInfo(tr("badProfile"));
    } catch (...) {
        showInfo(tr("badProfile"));
    }
    listProfiles({});
    if (!smoke) load();
    std::set<DWORD> observed;
    uint64_t auxiliaryTimer = 0;
    if (!smoke)
        auxiliaryTimer = ui::start_timer(3000, [&] {
            if (!win.valid() || picking || editor || running || files.size() < 2) return;
            std::set<DWORD> active;
            Json list;
            int selected = profiles->value();
            for (int index = 0; index < int(files.size()); ++index) {
                // Try the selected binding first, then the remaining names in order.
                int i = index == 0 ? selected : index;
                if (i <= 0 || (index && index == selected)) continue;
                Json profile;
                try {
                    profile = gameProfile(files[i]);
                } catch (...) {
                    continue;
                }
                if (profile["AutoStart"] != true || profile["ProcessName"] == "") continue;
                if (list.is_null()) list = listTargets();
                for (auto& item : list) {
                    DWORD pid = item.at("pid");
                    if (!matchesProgram(profile, program(pid))) continue;
                    active.insert(pid);
                    if (!observed.insert(pid).second) continue;
                    reload();
                    int match = 0;
                    for (int j = 0; j < int(targets.size()); ++j) {
                        if (targets[j]["pid"] != pid) continue;
                        if (!match) match = j + 1;
                        if (profile["WindowKey"] == titleKey(targets[j]["title"])) {
                            match = j + 1;
                            break;
                        }
                    }
                    if (!match) {
                        observed.erase(pid);
                        continue;
                    }
                    if (!saveDefault(true)) return;
                    editingDefault = false;
                    profiles->value(i);
                    target->value(match);
                    profileName.text(utf8(files[i].stem().wstring().substr(5)));
                    apply(profile);
                    toggle();
                    return;
                }
            }
            observed = std::move(active);
        });
    auto timer = ui::start_timer(100, [&, sample = 0]() mutable {
        if (!win.valid() || picking) return;
        if (editor) {
            hotkeys.pending = 0;
            std::string error;
            if (pollCrop(editor, cfg["Crop"], error)) {
                win.enabled(true);
                cropChanged();
                auto message = tr("ready");
                message.replace(message.find("{0}"), 3, std::to_string(targets.size()));
                showInfo(error.empty() ? message : error);
            }
            return;
        }
        if (++sample == 3) {
            sample = 0;
            saveDefault(false);
        }
        unsigned actions = std::exchange(hotkeys.pending, 0u);
        if (actions & 1) toggle();
        if (actions & 2) pauseResume();
        if ((actions & 4) && running && !deadline) command(host, {{"command", "toggle_osd"}});
        tick();
        if (probePid) {
            auto state = status(host);
            state["hidden"] = host.hide.load();
            state["active"] = running;
            if (!running && profiles->value() >= 0) {
                auto& path = files.at(profiles->value());
                try {
                    if (fs::exists(path)) state["saved"] = readProfile(path);
                } catch (...) {
                    state["profileError"] = true;
                }
            }
            std::cout << state.dump() << std::endl;
        }
    });
    win.show();
    if (smoke) {
        auxiliaryTimer = ui::start_timer(500, [&, step = 0]() mutable {
            if (step == 0)
                win.show();
            else if (step < 4) {
                page(step == 2 ? 0 : step);
                apply(preset(cfg, step), step);
            } else if (step == 4) {
                wchar_t path[MAX_PATH]{};
                auto n = GetEnvironmentVariableW(L"CHIHAYA_TEST_IMAGE", path, MAX_PATH);
                if (n && n < MAX_PATH) editHud.reference = utf8(path);
                page(4);
                beginRegion(editHud, {465, 350});
                moveRegion(editHud, {245, 218}, false);
                if (editHud.areas.size() != 1)
                    throw std::runtime_error(std::format("HUD {} {} {} {} {} {}", editHud.active, editHud.x, editHud.y,
                                                         editHud.tx, editHud.ty, editHud.areas.size()));
            } else if (step == 5)
                page(5);
            else if (step == 6) {
                page(0);
                reload();
                apply(preset(cfg, 0), 0);
            } else
                app.quit();
            ++step;
        });
    }
    int result = app.run();
    if (auxiliaryTimer) ui::stop_timer(auxiliaryTimer);
    ui::stop_timer(timer);
    ui::stop_timer(previewTimer);
    return result;
}
} // namespace chihaya

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
    // WGC's free-threaded frame pool may hand off releases to the process MTA.
    // Hold the MTA until the preview and all workers have been destroyed.
    struct CaptureRuntime {
        CO_MTA_USAGE_COOKIE cookie{};
        ~CaptureRuntime() {
            if (cookie) CoDecrementMTAUsage(cookie);
        }
    } runtime;
    if (FAILED(CoIncrementMTAUsage(&runtime.cookie))) return 1;
    using namespace chihaya;
    std::wstring_view mode(args);
    try {
        if (mode == L"--engine") return engineMain();
        if (mode == L"--ui-probe") {
            // Only the isolated runner may persist and reopen test profiles.
            auto root = fs::current_path();
            if (!root.filename().native().starts_with(L"ChihayaUi-") ||
                !fs::equivalent(root.parent_path(), fs::temp_directory_path()) ||
                GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE ||
                GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_PIPE)
                return 62;
            DWORD pid = 0;
            if (!(std::cin >> pid) || !pid) return 62;
            return mainWindow(false, pid);
        }
        if (mode == L"--settings-probe") return settingsProbe();
        if (mode == L"--sample-preview") return samplePreview();
        if (mode == L"--self-test") return testCore();
        if (mode == L"--model-test") return testModels();
        return mainWindow(mode == L"--smoke");
    } catch (const std::exception& e) {
        OutputDebugStringA(e.what());
        if (mode == L"--smoke") fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
