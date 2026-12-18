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
            // Keep the system language if the settings file cannot be decoded.
        }
    }
    if (locale) chinese = locale == 2;
    if (!appSettings.contains("AutoCrop") || !appSettings["AutoCrop"].is_boolean()) appSettings["AutoCrop"] = true;
    // 默认采用五秒倒计时并捕获倒计时结束时的前台窗口。
    if (!appSettings.contains("FocusStart") || !appSettings["FocusStart"].is_boolean()) appSettings["FocusStart"] = true;
    if (!appSettings.contains("PlusOptimizations") || !appSettings["PlusOptimizations"].is_boolean())
        appSettings["PlusOptimizations"] = false;
    std::vector<fs::path> files;
    std::string info;
    bool running = false, picking = false, pendingFocus = false;
    int section = 0;
    Hotkeys hotkeys;
    ULONGLONG deadline = 0;

    RegionEdit editHud;
    std::shared_ptr<CropEditor> editor;
    ui::Window win({PRODUCT_NAME, {960, 620}, false});
    try {
        if (ui::supports(ui::GraphicsBackend::GDIPlus)) win.backend(ui::GraphicsBackend::GDIPlus);
    } catch (const ui::UIError&) { /* Outline only on GDI. */
    }
    setIcon(win);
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
    constexpr ui::Color background{249, 250, 252}, sidebar{237, 243, 249}, ink{26, 35, 47}, muted{79, 93, 110},
        accent{0, 103, 177};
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
    ui::Button preferencesPage(win, tr("settings"));
    ui::ComboBox language(win, choices({"system", "English", "简体中文"}));
    language.position(522, 313).size(336, 34).value(locale);
    ui::CheckBox autoCrop(win, tr("cropAuto")), focusStart(win, tr("focusStart"));
    // TODO(Plus)：独立版固定使用加速路径后，删除此开关和本地偏好，保留游戏配置兼容性。
    ui::CheckBox plus(win, tr("plusAcceleration"));
    plus.position(244, 355).size(674, 36).checked(appSettings["PlusOptimizations"]);
    autoCrop.position(244, 470).size(310, 36).checked(appSettings["AutoCrop"]);
    focusStart.position(570, 470).size(338, 36).checked(appSettings["FocusStart"]);
    if (focusStart.checked()) start.text(tr("focusButton"));
    preferencesPage.position(16, 566).size(170, 40);
    refresh.position(628, 14).size(82, 34);
    add.position(16, 190).size(170, 30);
    importFile.position(16, 226).size(81, 30);
    manage.position(105, 226).size(81, 30);
    save.position(16, 262).size(81, 30);
    reset.position(105, 262).size(81, 30);
    pause.position(728, 14).size(94, 34);
    start.position(832, 14).size(108, 34);
    style(add, true, sidebar);
    for (auto b : {&save, &reset, &importFile}) style(*b, false, sidebar);
    style(refresh, false, sidebar);
    style(pause, false, sidebar);
    style(start, true, sidebar);

    // 预设收进一个下拉框，避免四个大按钮把主页面首屏切碎。
    ui::ComboBox presetChoice(win, choices({"Competitive", "Balanced", "Casual", "Video"}));
    presetChoice.position(720, 63).size(220, 34).value(1);
    ui::CheckBox fg(win, "FlyHigh"), sr(win, tr("srOn")), fast(win, tr("fast"));
    ui::ComboBox model(win, choices({"classicModel", "fullModel", "lightModel"}));
    ui::ComboBox mode(win, choices({"fixed2", "adaptive", "fixed3", "fixed4", "pacer"}));
    ui::ComboBox motion(
        win, choices({"followFast", "motionAuto", "height360", "height480", "height600", "height800", "motionNative"}));
    fg.position(467, 175).size(91, 26);
    model.position(330, 214).size(228, 32);
    mode.position(330, 255).size(228, 32);
    motion.position(330, 296).size(228, 32);
    fast.position(240, 376).size(318, 26);

    ui::ComboBox quality(win, choices({"srCustom", "srQuality", "srBalanced", "srFast"}));
    ui::ComboBox filter(win, choices({"sharp", "linear", "nearest", "lanczos", "fsr", "nis", "bicubic"}));
    ui::Slider strength(win);
    sr.position(838, 175).size(84, 26);
    quality.position(682, 214).size(240, 32);
    filter.position(682, 255).size(240, 32);
    strength.position(604, 336).size(318, 34);

    ui::ComboBox api(win, choices({"wgc", "desktop"})), full(win, choices({"preview", "fullscreen"}));
    ui::ComboBox ratio(win, choices({"fit", "one", "half", "two", "integer"})),
        sync(win, choices({"vsync", "nosync", "vrr"}));
    ui::ComboBox cursor(win, choices({"off", "cursor", "independent"}));
    ui::CheckBox fps(win, tr("showFps"));
    api.position(240, 458).size(148, 32);
    full.position(396, 458).size(162, 32);
    ratio.position(604, 458).size(140, 32);
    sync.position(752, 458).size(170, 32);
    cursor.position(240, 501).size(318, 30);
    fps.position(812, 501).size(108, 30);

    ui::Button game(win, tr("allSettings")), more(win, tr("inputPage")), stats(win, tr("monitor"));
    ui::Button gpuPage(win, tr("gpuCursor"));
    ui::Button hud(win, tr("hud")), reference(win, tr("reference")), undo(win, tr("undo")),
        clear(win, tr("clearRegions")), revert(win, tr("revertRegions"));
    // WinUI 风格的左侧页面导航，主内容顶部只保留窗口选择和动作按钮。
    game.position(16, 340).size(170, 30);
    more.position(16, 376).size(170, 30);
    stats.position(16, 412).size(170, 30);
    gpuPage.position(16, 448).size(170, 30);
    hud.position(16, 484).size(170, 30);
    ui::Button cropStart(win, tr("cropStart")), cropClear(win, tr("cropClear"));
    cropStart.position(708, 111).size(128, 34);
    cropClear.position(844, 111).size(96, 34);
    style(cropStart, true, background);
    style(cropClear, false, background);
    ui::CheckBox staticHud(win, tr("staticHud")), pin(win, tr("hudPin"));
    ui::ComboBox blend(win, choices({"fhBlend", "softBlend", "decisiveBlend"}));
    reference.position(739, 216).size(180, 34);
    undo.position(739, 254).size(180, 34);
    clear.position(739, 292).size(180, 34);
    revert.position(739, 330).size(180, 34);
    staticHud.position(739, 374).size(180, 30);
    pin.position(739, 410).size(180, 30);
    blend.position(739, 452).size(180, 32);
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
    ui::CheckBox follow(win, tr("followRefresh")), clip(win, tr("clip")), hdr(win, tr("hdr"));
    ui::ComboBox latency(win, choices({"1", "2", "3"})), depth(win, choices({"1", "2", "3"}));
    ui::ComboBox pacing(win, choices({"uniform", "responsive"}));
    ui::ComboBox osd(win, choices({"off", "compact", "detail"})), corner(win, choices({"tl", "tr", "bl", "br"}));
    ui::ComboBox color(win, choices({"white", "mint", "amber"}));
    ui::TextBox targetFps(win), countdown(win);
    ui::CheckBox keys[] = {{win, tr("toggle")}, {win, tr("pause")}, {win, tr("osdKey")}};
    ui::TextBox shortcuts[] = {ui::TextBox(win), ui::TextBox(win), ui::TextBox(win)};
    const std::string prefixes[] = {"Toggle", "Pause", "Osd"};
    for (int i = 0; i < 3; ++i) {
        keys[i].position(604, 220 + i * 46).size(152, 30);
        shortcuts[i].position(766, 220 + i * 46).size(152, 30);
    }
    auto displays = screens();
    auto names = choices({"gameDisplay"});
    for (auto& display : displays) names.items.push_back(display["title"]);
    ui::ComboBox screen(win, names);
    // 目标输出帧率与捕获、呈现属于同一套游戏设置。
    targetFps.position(430, 345).size(112, 30);
    follow.position(240, 250).size(316, 28);
    latency.position(452, 286).size(102, 32);
    depth.position(452, 326).size(102, 32);
    pacing.position(240, 362).size(314, 32);
    countdown.position(838, 364).size(80, 30);
    screen.position(240, 462).size(312, 32);
    clip.position(240, 500).size(312, 30);
    hdr.position(602, 500).size(318, 30);
    osd.position(602, 462).size(100, 32);
    corner.position(710, 462).size(100, 32);
    color.position(818, 462).size(100, 32);
    ui::Widget* extra[] = {&follow,  &clip,    &hdr,     &latency,      &depth,        &pacing,
                           &osd,     &corner,  &color,   &countdown,    &screen,
                           &keys[0], &keys[1], &keys[2], &shortcuts[0], &shortcuts[1], &shortcuts[2]};
    auto devices = adapters();
    auto deviceNames = choices({"auto", "high", "low"});
    for (auto& adapter : devices) deviceNames.items.push_back(adapter["name"]);
    ui::ComboBox gpu(win, deviceNames), captureGpu(win, choices({"auto", "sourceCard", "renderCard"}));
    ui::ComboBox transfer(win, choices({"auto", "compatTransfer", "directTransfer"}));
    ui::ComboBox limit(win, choices({"nativeTransfer", "limit1440", "limit1080"}));
    ui::ComboBox passes(win, choices({"auto", "0", "1", "2", "3"}));
    std::vector<const char*> engines = {"auto", "dx12", "dx11-enhanced", "dx11"};
#ifdef CHI_VULKAN
    if (auto loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        engines.push_back("vulkan");
        FreeLibrary(loader);
    }
#endif
    ui::WidgetOptions rendererOptions;
    for (auto id : engines) rendererOptions.items.push_back(tr(id));
    ui::ComboBox renderer(win, rendererOptions);
    ui::CheckBox fallback(win, tr("gpuFallback"));
    ui::TextBox pointerScale(win), fontSize(win);
    gpu.position(240, 216).size(316, 32);
    captureGpu.position(240, 300).size(316, 32);
    fallback.position(240, 352).size(316, 32);
    transfer.position(604, 216).size(316, 32);
    limit.position(604, 300).size(316, 32);
    renderer.position(604, 501).size(204, 30);
    passes.position(530, 477).size(126, 32);
    pointerScale.position(670, 477).size(126, 32);
    fontSize.position(810, 477).size(110, 32);
    ui::CheckBox smart(win, tr("smart")), scene(win, tr("sceneGuard")), autoStart(win, tr("autoStart"));
    scene.position(604, 337).size(316, 28);
    smart.position(604, 369).size(316, 28);
    autoStart.position(16, 300).size(170, 28);
    ui::Widget* graphics[] = {&gpu,      &captureGpu,   &transfer, &limit, &passes,
                              &fallback, &pointerScale, &fontSize, &scene};
    ui::Widget* basic[] = {&fg, &sr, &fast, &model, &motion, &mode, &quality, &filter, &strength,
                           &api, &full, &ratio, &sync, &cursor, &fps, &targetFps, &renderer};
    ui::ComboBox series(win, choices({"rowFps", "timeChart", "loadChart"}));
    ui::Button freeze(win, tr("pause")), exportFile(win, tr("export"));
    auto rowOptions =
        choices({"osdFps", "osdCapture", "osdLow", "osdPresent", "osdLoad", "osdMemory", "osdLatency", "osdGenerated"});
    ui::ComboBox rows[] = {ui::ComboBox(win, rowOptions), ui::ComboBox(win, rowOptions), ui::ComboBox(win, rowOptions),
                           ui::ComboBox(win, rowOptions)};
    for (int i = 0; i < 4; ++i) rows[i].position(240 + 172 * i, 458).size(164, 30);
    ui::CheckBox csv(win, tr("log"));
    ui::Slider alpha(win);
    series.position(240, 180).size(310, 32).value(0);
    freeze.position(690, 176).size(110, 34);
    exportFile.position(808, 176).size(112, 34);
    style(freeze);
    style(exportFile);
    csv.position(240, 499).size(288, 30);
    alpha.position(734, 499).size(186, 30);
    ui::Widget* monitoring[] = {&series, &freeze, &exportFile, &csv, &alpha, &rows[0], &rows[1], &rows[2], &rows[3]};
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
    alpha.on_change([&] { win.redraw({{540, 501}, {190, 26}}); });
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
    auto page = [&](int show) {
        section = show;
        language.visible(show == 6);
        plus.visible(show == 6);
        autoCrop.visible(show == 6);
        focusStart.visible(show == 6);
        showAppIcon(win, show == 6, 240, 165, 64);
        style(preferencesPage, show == 6, sidebar);
        presetChoice.visible(show == 0);
        smart.visible(show == 2);
        editHud.dragging = false;
        editHud.active = show == 4 && !running;
        style(hud, show == 4, background);
        for (auto b : regionTools) b->visible(show == 4);
        cropStart.visible(show == 4);
        cropClear.visible(show == 4);
        staticHud.visible(show == 4);
        pin.visible(show == 4);
        blend.visible(show == 4);
        resetDelete();
        for (auto item : management) item->visible(show == 5);
        style(manage, show == 5, sidebar);
        for (auto item : basic) item->visible(show == 0);
        for (auto item : extra) item->visible(show == 1);
        for (auto item : graphics) item->visible(show == 2);
        for (auto item : monitoring) item->visible(show == 3);
        style(stats, show == 3, background);
        style(game, show == 0, background);
        style(more, show == 1, background);
        style(gpuPage, show == 2, background);
        win.redraw();
    };
    hud.on_click([&] { page(4); });
    game.on_click([&] { page(0); });
    more.on_click([&] { page(1); });
    gpuPage.on_click([&] { page(2); });
    stats.on_click([&] { page(3); });
    manage.on_click([&] { page(section == 5 ? 0 : 5); });
    preferencesPage.on_click([&] { page(section == 6 ? 0 : 6); });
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
        // Assign each dependent control once. Toggling it on and back off
        // during one notification can repaint it and discard keyboard focus.
        for (auto item : {&latency, &depth, &pacing, &osd, &corner, &color}) item->enabled(edit);
        autoCrop.enabled(edit);
        plus.enabled(edit);
        focusStart.enabled(edit);
        countdown.enabled(edit && !focusStart.checked());
        for (auto& key : keys) key.enabled(edit);
        for (auto& shortcut : shortcuts) shortcut.enabled(edit);
        gpu.enabled(edit);
        bool canTransfer = edit && (api.value() == 1 || captureGpu.value() != 2);
        renderer.enabled(edit);
        transfer.enabled(canTransfer && renderer.value() != 3);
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
        presetChoice.enabled(edit);
        if (profiles) profiles->enabled(edit);
        if (target) target->enabled(edit && !targets.empty() && !focusStart.checked());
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
        start.enabled(running || chosen || focusStart.checked());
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
            win.redraw({{242, 562}, {698, 26}});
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
        renderer.value(0);
        for (int i = 0; i < int(engines.size()); ++i)
            if (cfg["Renderer"] == engines[i]) renderer.value(i);
        transfer.value(renderer.value() == 3 ? 1 : cfg["Transfer"].get<int>());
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

        if (index >= 0 && index < 4) presetChoice.value(index);
        update();
        win.redraw();
    };
    auto showInfo = [&](std::string message) {
        if (message == info) return;
        info = std::move(message);
        win.redraw({{216, 558}, {730, 30}});
    };
    auto savePreference = [&](const char* key, Json value) {
        try {
            if (dir.empty() || smoke) throw std::runtime_error("saveFailed");
            auto next = appSettings;
            next[key] = std::move(value);
            saveDocument(preferences, next);
            appSettings = std::move(next);
            return true;
        } catch (const std::exception&) {
            showInfo(tr("saveFailed"));
            return false;
        }
    };
    autoCrop.on_click([&] {
        if (!savePreference("AutoCrop", autoCrop.checked())) autoCrop.checked(appSettings["AutoCrop"]);
    });
    plus.on_click([&] {
        if (!savePreference("PlusOptimizations", plus.checked())) plus.checked(appSettings["PlusOptimizations"]);
    });
    focusStart.on_click([&] {
        if (!savePreference("FocusStart", focusStart.checked())) focusStart.checked(appSettings["FocusStart"]);
        start.text(tr(focusStart.checked() ? "focusButton" : "start"));
        update();
    });
    language.on_change([&] {
        const int index = language.value();
        if (index < 0 || index >= 3 || index == locale) return;
        if (savePreference("Language", locales[index])) {
            locale = index;
            showInfo(tr("restart"));
        } else {
            language.value(locale);
        }
    });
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
        target->position(222, 14).size(396, 34).value(current).on_change(update);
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
        profiles->position(16, 70).size(170, 108).value(index).on_change(load);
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
    presetChoice.on_change([&] {
        int i = presetChoice.value();
        if (i < 0 || i >= 4) return;
        {
            read();
            apply(preset(cfg, i), i);
        }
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
        win.redraw({{604, 300}, {305, 26}});
    });
    for (auto box : {&full, &filter, &mode, &cursor, &captureGpu}) box->on_change(update);
    renderer.on_change([&] {
        if (renderer.value() == 3) transfer.value(1);
        update();
    });
    api.on_change([&] {
        update();
        win.redraw({{242, 590}, {698, 26}});
    });
    auto motionChanged = [&] {
        update();
        if (section == 0) win.redraw({{240, 382}, {320, 26}});
    };
    motion.on_change(motionChanged);
    for (auto& key : keys) key.on_click(bind);
    for (auto& key : shortcuts) key.on_change(bind);
    follow.on_click(update);
    strength.on_change([&] {
        updateQuality();
        win.redraw({{604, 300}, {305, 26}});
    });
    fg.on_click(motionChanged);
    smart.on_click(motionChanged);
    sr.on_click([&] {
        update();
        win.redraw({{604, 382}, {320, 26}});
    });
    auto cropChanged = [&] {
        update();
        win.redraw({{222, 109}, {718, 40}});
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
        if (pendingFocus) {
            pendingFocus = false;
            auto hwnd = foregroundTarget();
            if (hwnd.empty()) throw std::runtime_error("focusMissing");
            reload();
            auto found = std::find_if(targets.begin(), targets.end(),
                                      [&](const Json& item) { return item.at("hwnd") == hwnd; });
            if (found == targets.end()) throw std::runtime_error("focusMissing");
            target->value(int(found - targets.begin()) + 1);
        }
        auto r = request(cfg);
        r["auto_crop"] = autoCrop.checked() && !r["dxgi"].get<bool>() && r["crop"].is_null();
        r["plus_optimizations"] = plus.checked();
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
                auto message = tr(pendingFocus ? "focusIn" : "startingIn");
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
            win.redraw({{218, 566}, {16, 16}});
            start.text(tr(focusStart.checked() ? "focusButton" : "start"));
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
    auto toggle = [&](bool boundGame = false) {
        try {
            if (running) {
                deadline = 0;
                pendingFocus = false;
                // Keep pumping NinaUI events while DXGI releases its swap chain.
                host.worker.request_stop();
            } else {
                pendingFocus = !boundGame && focusStart.checked();
                if (!pendingFocus && target->value() <= 0) {
                    showInfo(tr("window"));
                    return;
                }
                read();
                int seconds = pendingFocus ? 5 : cfg["Countdown"].get<int>();
                if (seconds)
                    deadline = GetTickCount64() + seconds * 1000;
                else
                    launch();
                running = true;
                win.redraw({{218, 566}, {16, 16}});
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
    start.on_click([&] { toggle(); });
    pause.on_click(pauseResume);

    win.on_paint([&](ui::Canvas& c) {
        auto text = [&](int x, int y, int width, std::string label, float size = 14, bool bold = false,
                        ui::Color color = {26, 35, 47}) {
            c.font({"Microsoft YaHei UI", size, bold}).draw_text({{x, y}, {width, 26}}, label, color);
        };
        auto panel = [&](int x, int y, int w, int h) {
            c.fill_rounded_rect({{x, y}, {w, h}}, 8, ui::colors::white);
            c.draw_rounded_rect({{x, y}, {w, h}}, 8, {226, 230, 236});
        };
        c.fill_rect({{0, 0}, {960, 620}}, background);
        c.fill_rect({{0, 0}, {202, 620}}, sidebar);
        c.fill_rect({{202, 0}, {758, 56}}, sidebar);
        c.draw_line({0, 547}, {202, 547}, {217, 226, 235});
        text(17, 17, 180, tr("profiles"), 18, true);
        auto title = profiles && profiles->value() > 0 ? profiles->text() : tr("default");
        text(222, 69, 138, title, 17, true);
        constexpr const char* headings[] = {"quick", "inputPage", "gpuCursor", "monitor", "cropHud", "manage", "settings"};
        if (section != 0) text(222, 115, 718, tr(headings[section]), 21, true);
        if (section == 6)
            panel(222, 162, 718, 382);
        else if (section == 4)
            panel(222, 162, 718, 382);
        else if (section == 3)
            panel(222, 162, 718, 246);
        else {
            panel(222, 162, 354, 246);
            panel(586, 162, 354, 246);
        }
        if (section == 0) {
            panel(222, 418, 354, 126);
            panel(586, 418, 354, 126);
        } else if (section != 4 && section != 6)
            panel(222, 418, 718, 126);
        if (section == 6) {
            text(240, 178, 680, tr("about"), 18, true);
            text(324, 188, 310, PRODUCT_NAME, 20, true);
            text(324, 220, 280, "C++20  /  x64", 14, false, muted);
            text(324, 248, 280, "NinaUI", 14, false, muted);
            text(606, 188, 310, tr("referenceVersion"), 14, false, muted);
            text(606, 214, 310, "FluxScale 0.2.4", 15, true);
            text(606, 242, 310, "FlyHigh 175d15f", 14, false, muted);
            text(240, 290, 306, tr("general"), 18, true);
            text(240, 324, 250, tr("language"));
            text(244, 397, 674, tr("plusPreview"), 13, false, muted);
            text(244, 415, 674, tr("plusPreviewMore"), 13, false, muted);
            text(244, 436, 674, tr("startBehavior"), 18, true);
            text(244, 512, 674, tr("restart"), 13, false, muted);
        } else if (section == 4) {
            bool automatic = autoCrop.checked() && api.value() == 0 && cfg["Crop"].is_null();
            text(392, 115, 308, automatic ? tr("cropOnStart") : cropSummary(cfg["Crop"]), 12, false, muted);
            text(240, 177, 600, tr("regionTitle") + "    " + std::to_string(editHud.areas.size()) + " / 16", 16, true);
            drawRegions(c, win, editHud);
            text(240, 502, 680, tr("regionHint"), 14, false, muted);
        } else if (section == 5) {
            text(240, 180, 310, tr("nameLabel"), 16, true);
            text(604, 180, 310, tr("profileFiles"), 16, true);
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
            text(240, 428, 650, tr("osdRows"), 14, true);
            text(540, 501, 190, tr("opacity") + "  " + std::to_string(alpha.value()), 13, true);
        } else if (section == 2) {
            text(240, 180, 314, tr("gpu"), 16, true);
            text(240, 266, 314, tr("captureCard"), 16, true);
            text(604, 180, 314, tr("transferMode"), 16, true);
            text(604, 266, 314, tr("transferSize"), 15, true);
            text(530, 438, 126, tr("motionPasses"), 14, true);
            text(670, 438, 126, tr("cursorScale"), 14, true);
            text(810, 438, 110, tr("font"), 14, true);
        } else if (section == 1) {
            text(240, 175, 318, tr("outputSettings"), 18, true);
            text(240, 288, 208, tr("latency"));
            text(240, 328, 208, tr("depth"));
            text(604, 175, 318, tr("keys"), 18, true);
            text(604, 368, 230, tr("countdown"), 13);
            text(240, 431, 300, tr("screen"), 14, true);
            text(602, 431, 106, tr("osd"), 14, true);
            text(710, 431, 102, tr("corner"), 14, true);
            text(818, 431, 102, tr("color"), 14, true);
        } else {
            text(240, 175, 316, tr("generation"), 18, true);
            text(604, 175, 318, tr("scaling"), 18, true);
            text(240, 218, 88, tr("modelLabel"));
            text(240, 259, 88, tr("modeLabel"));
            text(240, 300, 88, tr("motionLabel"));
            text(240, 323, 180, tr("target"));
            text(604, 218, 76, tr("qualityLabel"));
            text(604, 259, 76, tr("filterLabel"));
            text(240, 382, 320, smart.checked() ? tr("smart") : renderer.text(), 13, false,
                 fg.checked() ? accent : muted);
            text(604, 300, 305, tr("strength") + "    " + std::to_string(strength.value()), 14, false, ink);
            text(604, 382, 320, tr(sr.checked() ? "srHelp" : "srOff"), 13, false, muted);
            text(240, 427, 316, tr("captureLabel"), 17, true);
            text(604, 427, 318, tr("renderLabel"), 17, true);
            text(604, 478, 204, tr("renderer"), 13, true);
            constexpr const char* rendererInfo[] = {"rendererAutoInfo", "rendererDx12Info",
                                                     "rendererDx11eInfo", "rendererDx11Info", "rendererVkInfo"};
            text(604, 532, 330, tr(rendererInfo[std::clamp(renderer.value(), 0, 4)]), 12, false, muted);
        }
        c.fill_circle({226, 574}, 5, running ? ui::Color{12, 148, 98} : accent);
        text(242, 562, 698, info, 15, true);
        text(242, 590, 698, tr(api.value() == 1 ? "desktopHelp" : "hint"), 13, false, muted);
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
                    toggle(true);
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
                page(step);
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
