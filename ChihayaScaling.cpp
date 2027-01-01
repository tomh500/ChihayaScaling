// NinaUI port of FluxScale MainWindow, Appearance and Profiles.
#include "pch.h"
#include "Ui.h"
#include "Strings.h"
#include "Monitor.h"
#include <NinaModern>
#include <array>
#ifdef CHI_PREVIEW_BUILD
#include "ChihayaCudaInterop.h"
#endif
// 按实际公开接口检查能力；新版 NinaUI 已不再提供旧草案的特性宏。
static_assert(requires(NinaUI::ComboBox& box) {
    box.item_enabled(0, false);
    box.item_enabled(0);
});
#include <set>
#include <map>
#include <objbase.h>
#include <format>
#include <future>
#include <optional>
#include <charconv>
#include <iostream>
#pragma comment(                                                                                                       \
    linker,                                                                                                            \
    "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace chihaya {
#ifdef CHI_PREVIEW_BUILD
int chihayaInteropProbe(const Json &request);
int chihayaReviewProbe();
int chihayaConvolutionBuildProbe();
int chihayaGalaxyReviewProbe();
int chihayaStatusContractProbe();
int chihayaPipelineSelectionProbe();
int chihayaEffectiveRequestProbe();
int chihayaInactiveFilterProbe();
#ifdef CHI_VULKAN
int chihayaVulkanLayoutProbe();
#endif
static int chihayaIntegrationProbe() {
    ui::Application application;
    Json result;
    {
        ui::Window window("NinaUI ABI integration", {320, 200});
        ui::WidgetOptions items;
        items.items = {"SQ", "Lemoe", "Yaoxi", "Tsuki"};
        ui::ComboBox box(window, items);
        box.value(2);
        ui::set_item_enabled(box, 2, false);
        bool cleared = box.value() == -1;
        bool rejected = false;
        try {
            box.value(2);
        } catch (const ui::UIError &) {
            rejected = true;
        }
        ui::set_item_enabled(box, 2, true);
        box.value(2);
        ui::Button button(window, "ABI");
        ui::modern::apply(button);
        result["nina_abi_1_2_0_1"] = cleared && rejected && box.value() == 2;
    }
    result["models"] = Json::array();
    for (int i = 5; i <= 8; ++i) {
        auto profile = settings(Json{{"FrameEngine", i}, {"SuperResolutionEnabled", true}});
        auto q = request(profile, 2147483647);
        Config c(q);
        bool retained = true;
        for (int standard : {100, 101, 102, 103}) {
            auto shown = standardSettings(profile, standard);
            auto restored = restoreStandardSettings(profile, shown, shown);
            retained = retained && shown.at("FrameEngine") == 0 && restored.at("FrameEngine") == i;
        }
        bool ok = c.rtUpscale == 2 && retained && rtScale(2147483647, c.model) != 0;
        result["models"].push_back({{"model", c.model}, {"ok", ok}, {"legacy_selection_retained", retained}});
        if (!ok) {
            throw std::runtime_error("Chihaya configuration integration failed");
        }
    }
    if (result.at("nina_abi_1_2_0_1") != true) {
        throw std::runtime_error("NinaUI ABI integration failed");
    }
    result["ok"] = true;
    std::cout << result.dump() << std::endl;
    return 0;
}
#endif

static ui::WidgetOptions choices(std::initializer_list<const char *> keys) {
    ui::WidgetOptions options;
    for (auto key : keys) {
        options.items.push_back(tr(key));
    }
    return options;
}

static std::vector<std::string> utf8Glyphs(std::string_view text) {
    std::vector<std::string> glyphs;
    for (size_t i = 0; i < text.size();) {
        auto lead = static_cast<unsigned char>(text[i]);
        size_t length = 0;
        if (lead < 0x80) {
            length = 1;
        } else if ((lead & 0xE0) == 0xC0) {
            length = 2;
        } else if ((lead & 0xF0) == 0xE0) {
            length = 3;
        } else if ((lead & 0xF8) == 0xF0) {
            length = 4;
        }
        if (!length || i + length > text.size()) {
            return {};
        }
        for (size_t j = 1; j < length; ++j) {
            if ((static_cast<unsigned char>(text[i + j]) & 0xC0) != 0x80) {
                return {};
            }
        }
        glyphs.emplace_back(text.substr(i, length));
        i += length;
    }
    return glyphs;
}

// A compact reading above the matching full-width run leaves the base text intact.
static void readings(ui::Canvas &canvas, const std::string &face, const std::string &text, int x, int y, int width,
                     float font, ui::Color color) {
    auto line = wide(text);
    float position = 0;
    for (size_t i = 0; i < line.size();) {
        if (!katakana(line[i])) {
            if (line[i++] < 128) {
                position += font * .55f;
            } else {
                position += font;
            }
            continue;
        }
        auto start = i;
        while (i < line.size() && katakana(line[i])) {
            ++i;
        }
        int span = int((i - start) * font);
        auto gloss = katakanaEnglish(utf8(std::wstring_view(line).substr(start, i - start)));
        if (!gloss.empty() && position + span <= width) {
            canvas.font({face, 9, false, ui::TextAlign::Center})
                .draw_text({{x + int(position), y - 11}, {span, 12}}, std::string(gloss), color);
        }
        position += span;
    }
}

static int mainWindow(bool smoke, DWORD probePid = 0, bool startup = false) {
    ui::Application app;
    Preview preview;
    Host host;
    auto previewTimer = ui::start_timer(16, [&] {
        syncPreview(preview, host);
    });
    History history;
    Json cfg = settings(), targets;
    fs::path dir;
    if (probePid) {
        dir = fs::current_path() / L"Profiles";
    } else {
        dir = profilesDir();
    }
    const auto preferences = dir.parent_path() / L"settings.yml";
    constexpr const char *locales[] = {"system", "en-US", "zh-CN", "zh-TW", "ja-JP"};
    int locale = 0;
    Json appSettings = Json::object();
    bool preferencesValid = true;
    if (!dir.empty() && !smoke) {
        try {
            if (fs::exists(preferences)) {
                auto data = readDocument(preferences, 262144);
                if (data.is_object()) {
                    appSettings = std::move(data);
                } else {
                    preferencesValid = false;
                }
                for (int i = 1; i < std::size(locales); ++i) {
                    if (appSettings.value("Language", Json(nullptr)) == locales[i]) {
                        locale = i;
                    }
                }
            }
        } catch (const std::exception &) {
            // Keep the system language if the settings file cannot be decoded.
            preferencesValid = false;
        }
    }
    bool alternateTerms = appSettings.value("AlternateTerms", Json(false)) == true;
    // 旧配置首次迁移保留明确选择。跨版本只清除标准覆盖，不改游戏配置。
    bool stampChanged = appSettings.value("LastOpenedVersion", Json(nullptr)) != std::string(programVersion);
    if (stampChanged && appSettings.contains("LastOpenedVersion")) {
        appSettings.erase("ImplementationStandard");
    }
    int implementationStandard = defaultImplementationStandard();
    if (appSettings.contains("ImplementationStandard")) {
        int saved = readImplementationStandard(appSettings.at("ImplementationStandard"), -1);
        if (saved >= 0) {
            implementationStandard = saved;
        } else {
            appSettings.erase("ImplementationStandard");
            stampChanged = true;
        }
    }
    appSettings["LastOpenedVersion"] = std::string(programVersion);
    auto systemLanguage = GetUserDefaultUILanguage();
    if (probePid && GetEnvironmentVariableW(L"CHIHAYA_PROBE_JAPANESE", nullptr, 0)) {
        systemLanguage = MAKELANGID(LANG_JAPANESE, SUBLANG_DEFAULT);
    }
    activeLocale = resolveLocale(locale, alternateTerms, systemLanguage);
    bool chinese = isChinese(activeLocale);
    if (!appSettings.contains("AutoCrop") || !appSettings["AutoCrop"].is_boolean()) {
        appSettings["AutoCrop"] = true;
    }
    // 默认采用五秒倒计时并捕获倒计时结束时的前台窗口。
    if (!appSettings.contains("FocusStart") || !appSettings["FocusStart"].is_boolean()) {
        appSettings["FocusStart"] = true;
    }
    if (!appSettings.contains("PlusOptimizations") || !appSettings["PlusOptimizations"].is_boolean()) {
        appSettings["PlusOptimizations"] = false;
    }
    std::vector<fs::path> files;
    std::string info;
    bool running = false, picking = false, pendingFocus = false;
    int section = 0;
    Hotkeys hotkeys;
    ULONGLONG deadline = 0;

    RegionEdit editHud;
    std::shared_ptr<CropEditor> editor;
    int themeIndex = 0;
    auto savedTheme = appSettings.value("Theme", Json(0));
    if (savedTheme == 2) {
        themeIndex = 2;
    } else if (savedTheme == 1) {
        themeIndex = 1;
    }
    bool dark = false;
    ui::Color background, sidebar, ink, muted, accent, surface, border, selected;
    auto palette = [&] {
        dark = themeIndex == 2 || (!themeIndex && ui::dark_theme());
        if (dark) {
            background = ui::Color{32, 32, 32};
            sidebar = ui::Color{38, 38, 40};
            ink = ui::Color{246, 246, 246};
            muted = ui::Color{197, 202, 210};
            accent = ui::Color{99, 189, 255};
            surface = ui::Color{45, 45, 48};
            border = ui::Color{66, 66, 69};
            selected = ui::Color{53, 66, 78};
        } else {
            background = ui::Color{248, 249, 251};
            sidebar = ui::Color{240, 243, 247};
            ink = ui::Color{26, 35, 47};
            muted = ui::Color{79, 93, 110};
            accent = ui::Color{0, 103, 177};
            surface = ui::colors::white;
            border = ui::Color{225, 229, 235};
            selected = ui::Color{220, 234, 249};
        }
    };
    palette();
    auto face = systemFont();
    annotateJapanese = activeLocale == Locale::ja && appSettings.value("JapaneseReadings", Json(false)) == true;
    auto size = mainSize();
    ui::Window win({PRODUCT_NAME, size, true});
    if (executionImplementationStandard(implementationStandard) == 2147483647 && !smoke && !probePid) {
        if (!firstInstance(win)) {
            ui::stop_timer(previewTimer);
            return 0;
        }
    }
    ui::Window form(ui::WindowOptions{"Options", {888, size.height - 40}, false, ui::GraphicsBackend::Auto, {}, true});
    embedForm(win, form, dark, editHud);
    auto configureUiBackend = [&] {
        setDraftUi(form, implementationStandard);
        try {
            if (executionImplementationStandard(implementationStandard) == 2147483647 && ui::supports(ui::GraphicsBackend::GDIPlus)) {
                win.backend(ui::GraphicsBackend::GDIPlus);
            } else if (ui::supports(ui::GraphicsBackend::Direct2D)) {
                win.backend(ui::GraphicsBackend::Direct2D);
            } else {
                win.backend(ui::GraphicsBackend::Auto);
            }
            form.backend(win.backend());
        } catch (const ui::UIError &) { /* Outline only on GDI. */
        }
    };
    configureUiBackend();
    setIcon(win);
    titleTheme(win, dark);
    // A native file dialog may re-enter the UI loop. Do not start capture or
    // access destroyed widgets while a picker owns the interaction.
    auto pickFile = [&] {
        picking = true;
        std::string path;
        try {
            path = ui::open_file(win);
        } catch (const ui::UIError &) {
            info = tr("badProfile");
        }
        picking = false;
        if (!win.valid()) {
            return std::string{};
        }
        return path;
    };
    form.on_mouse_down([&](ui::Point p) {
        p.y += form.scroll_offset();
        beginRegion(editHud, p);
        if (editHud.dragging) {
            form.redraw();
        }
    });
    auto mix = [](ui::Color a, ui::Color b, float amount) {
        auto channel = [amount](int x, int y) {
            return uint8_t(std::lround(x + (y - x) * amount));
        };
        return ui::Color{channel(a.red, b.red), channel(a.green, b.green), channel(a.blue, b.blue)};
    };
    auto style = [&](ui::Button &b, bool primary = false) {
        int buttonStandard = executionImplementationStandard(implementationStandard);
        if ((buttonStandard == 103 || buttonStandard == 2147483647) && !annotateJapanese) {
            ui::modern::Theme theme;
            theme.surface = surface;
            if (b.position().y == 72) {
                theme.surface = background;
            }
            theme.accent = accent;
            theme.foreground = ink;
            theme.on_accent = ui::colors::white;
            if (dark) {
                theme.on_accent = background;
            }
            theme.font = {face, 14, false, ui::TextAlign::Center};
            theme.radius = 6;
            theme.border = border;
            theme.shadow = ui::colors::transparent;
            theme.shadow_offset = 0;
            theme.frame_clock = ui::FrameClock::Display;
            auto role = ui::modern::Style::Standard;
            if (primary) {
                role = ui::modern::Style::Accent;
            }
            ui::modern::apply(b, role, theme, win.backend());
            return;
        }
        b.on_paint(
            [&, primary, fade = Transition{}, press = Transition{}](ui::Canvas &c, const ui::ButtonPaint &s) mutable {
                float over = float(s.enabled && s.hovered), down = float(s.enabled && s.pressed);
                float hover = fade.sample(over), depth = press.sample(down, 90);
                if (hover != over || down != depth) {
                    if (executionImplementationStandard(implementationStandard) == 2147483647) {
                        c.request_frame(ui::FrameClock::Display);
                    } else {
                        animate(b);
                    }
                }
                bool filled = primary && s.enabled;
                ui::Color fill;
                if (filled) {
                    fill = mix(accent, ui::colors::white, hover * .12f);
                } else {
                    fill = mix(surface, accent, hover * .09f);
                }
                auto color = ink;
                if (!s.enabled) {
                    color = muted;
                } else if (filled && !dark) {
                    color = ui::colors::white;
                }
                if (filled && dark) {
                    color = background;
                }
                auto panel = surface;
                if (b.position().y == 72) {
                    panel = background;
                }
                c.fill_rect(s.bounds, panel);
                ui::Rect rect{{1, 1}, {s.bounds.size.width - 2, s.bounds.size.height - 2}};
                c.fill_rounded_rect(rect, 6, mix(fill, ink, depth * .12f));
                auto outline = fill;
                if (s.focused) {
                    outline = accent;
                } else if (!filled) {
                    outline = mix(surface, ink, .22f);
                }
                c.draw_rounded_rect(rect, 6, outline);
                c.translate(0, depth);
                c.font({face, 14, false, ui::TextAlign::Center}).draw_text(s.bounds, s.text, color);
                if (annotateJapanese) {
                    readings(c, face, s.text, std::max(0, (s.bounds.size.width - int(wide(s.text).size()) * 14) / 2),
                             11, s.bounds.size.width, 14, color);
                }
            },
            win.backend());
    };
    std::optional<ui::ComboBox> target;
    std::optional<ui::ComboBox> profiles;
    auto focusSeconds = [&] {
        if (executionImplementationStandard(implementationStandard) == draftStandard) {
            return draftFocusSeconds;
        }
        return releaseFocusSeconds;
    };
    auto focusLabel = [&](const char *key) {
        auto text = tr(key);
        text.replace(text.find("{0}"), 3, std::to_string(focusSeconds()));
        return text;
    };
    ui::ComboBox foreground(form, ui::WidgetOptions{.items = {focusLabel("focusTarget")}});
    foreground.value(0).enabled(false);
    ui::Button refresh(form, tr("refresh")), add(form, tr("add")), save(form, tr("save"));
    ui::Button create(form, tr("newProfile")), license(form, tr("license"));
    ui::Button consistency(form, tr("consistencyReport")), performance(form, tr("performanceReport"));
    consistency.hide();
    performance.hide();
    ui::Button reset(form, tr("reset")), importFile(form, tr("import"));
    ui::Button pause(form, tr("pause")), start(form, tr("start"));
    ui::ComboBox theme(form, choices({"system", "light", "dark"}));
    theme.value(themeIndex);
    auto closeSetting = appSettings.value("CloseAction", Json(0));
    int closeMode = 0;
    if (closeSetting == 1 || closeSetting == 2) {
        closeMode = closeSetting;
    }
    ui::ComboBox closeAction(form, choices({"askClose", "toTray", "exitApp"}));
    closeAction.value(closeMode).hide();
    ui::CheckBox startupTray(form, tr("startupTray"));
    startupTray.checked(startupToTray()).hide();
    ui::ComboBox language(form, choices({"system", "English", "简体中文", "中文（繁體）", "日本語"}));
    language.value(locale);
    ui::CheckBox terminology(form, tr("terminology"));
    if (chinese) {
        terminology.checked(alternateTerms);
    } else {
        terminology.checked(annotateJapanese);
    }
    terminology.hide();
    ui::CheckBox autoCrop(form, tr("cropAuto")), focusStart(form, focusLabel("focusStart"));
    auto refreshFocusLabels = [&] {
        focusStart.text(focusLabel("focusStart"));
        ui::set_item_text(foreground, 0, focusLabel("focusTarget"));
    };
    ui::CheckBox plus(form, tr("plusAcceleration"));
    auto standardLabels = [] {
        return choices({"standard010", "standard011", "standard012", "standard013", "standard014", "standardPreview"});
    };
    ui::ComboBox standard(form, standardLabels());
    ui::set_item_enabled(standard, 4, true);
    int standardIndex = 5;
    if (implementationStandard == 100) {
        standardIndex = 0;
    } else if (implementationStandard == 101) {
        standardIndex = 1;
    } else if (implementationStandard == 102) {
        standardIndex = 2;
    } else if (implementationStandard == 103) {
        standardIndex = 3;
    } else if (implementationStandard == 104) {
        standardIndex = 4;
    }
    standard.value(standardIndex);
    ui::set_tooltip(standard, tr("standardNextStart"));
    plus.checked(appSettings["PlusOptimizations"]);
    autoCrop.checked(appSettings["AutoCrop"]);
    focusStart.checked(appSettings["FocusStart"]);

    // 预设收进一个下拉框，避免四个大按钮把主页面首屏切碎。
    ui::ComboBox presetChoice(form, choices({"Competitive", "Balanced", "Casual", "Video", "srCustom"}));
    ui::CheckBox fg(form, tr("generation")), sr(form, tr("scaling")), fast(form, tr("fast"));
    ui::ComboBox fxVersion(form, choices({"fxStandard", "fxPerformance", "AI", "fxBalanced"}));
    ui::ComboBox fxMode(form, choices({"fixed2", "fixed3", "fixed4", "fixed5", "fixed6", "adaptive"}));
    ui::CheckBox fxWide(form, tr("fxWide")), fxPixel(form, tr("fxPixel"));

    bool hasLsfg = false, checkingLsfg = false;
    // UI 中追加到可选的 AMD 之后；存档编号 2 已由早期 Frayxel 占用。
    int fluxIndex = 2;
#ifdef CHI_FSR3
    ++fluxIndex;
#endif
    const int rifeIndex = fluxIndex + 1;
    int chihayaIndex = rifeIndex + 1;
    auto frameChoices = [&] {
        auto items = choices({"FlyHigh", "Frayxel"});
#ifdef CHI_FSR3
        items.items.push_back("AMD FSR");
#endif
        items.items.push_back(tr("fluxEngine"));
        items.items.push_back(tr("rifeEngine"));
        items.items.push_back(tr("chihayaEngine"));
        if (hasLsfg) {
            items.items.push_back("LSFG");
        }
        return items;
    };
    auto filterChoices = [&] {
        auto list = choices({"sharp", "linear", "nearest", "lanczos", "fsr", "nis", "bicubic"});
        if (hasLsfg) {
            for (auto &item : lsFilters) {
                list.items.emplace_back(item.name);
            }
        }
#ifdef CHI_FSR3
        list.items.push_back(tr("fsr3Sr"));
#endif
        return list;
    };
    // 选项位置随其他插件改变，不持久化到 FrameModel 或 Filter。
#ifdef CHI_FSR3
    const int fsrModelIndex = fluxIndex - 1;
    int fsrFilterIndex = int(filterChoices().items.size()) - 1;
#else
#endif
    const int lsEngineIndex = int(frameChoices().items.size());
    ui::ComboBox frameEngine(form, frameChoices());
    auto usingRt = [&] {
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            return frameEngine.value() == chihayaIndex;
        }
        return false;
    };
    ui::ComboBox chihayaModel(form, choices({"chihayaSq", "chihayaLemoe", "chihayaYaoxi", "chihayaTsuki"}));
    chihayaModel.hide();
    bool hasLsfg4 = false;
    ui::CheckBox lsEnabled(form, tr("lsSetting"));
    const char *lsStatus = "lsDisabled";
    std::future<std::tuple<int, fs::path, bool>> lsCheck;
    std::stop_source cancelCheck;
    bool silentCheck = false;
    ui::ComboBox model(form, choices({"classicModel", "fullModel", "lightModel"}));
    ui::ComboBox fluxModel(form, choices({"FSFG Base R3", "FSFG Lite R3", "FSFG Pro R3"}));
    fluxModel.hide();
    ui::ComboBox rifeModel(form, choices({"RIFE v4.22 Lite", "RIFE v4.26"}));
    rifeModel.hide();
    ui::ComboBox lsModel(form, choices({"LSFG 3.1", "LSFG 2"}));
    lsModel.hide();
    // 系列只影响界面。旧档仍用 FrameEngine=0 和模型编号区分 LSFG 与 FlyHigh。
    // 保留独立引擎背后的模型，避免探测尚未结束时覆盖存档，编号 5 永不复用。
    int savedModel = 1;
    auto modelId = [&] {
        if (frameEngine.value() == 0) {
            return model.value();
        }
        if (frameEngine.value() == lsEngineIndex && lsModel.value() >= 0) {
            if (lsModel.value() == 2) {
                return lsfg4Id;
            }
            return firstLsfg + lsModel.value();
        }
        return savedModel;
    };
    auto selectLsModel = [&](int id) {
        int index = 0;
        if (id == lsfg2Index) {
            index = 1;
        } else if (id == lsfg4Id && hasLsfg4) {
            index = 2;
        } else if (id >= retiredLsfg) {
            index = -1;
        }
        lsModel.value(index);
    };
    auto selectLsEngine = [&] {
        if (hasLsfg) {
            frameEngine.value(lsEngineIndex);
        } else {
            frameEngine.value(-1);
        }
    };
    auto useLsfg = [&] {
        return fg.checked() && frameEngine.value() == lsEngineIndex;
    };
    auto missingLsModel = [&] {
        return fg.checked() && (frameEngine.value() < 0 || (useLsfg() && lsModel.value() < 0) ||
                                (usingRt() && chihayaModel.value() < 0));
    };
    bool allowPacer = true;
    auto modeChoices = [&] {
        auto items = choices({"fixed2", "adaptive", "fixed3", "fixed4"});
        if (allowPacer) {
            items.items.push_back(tr("pacer"));
        }
        return items;
    };
    ui::ComboBox mode(form, modeChoices());
    auto setMode = [&](int index) {
        bool pacerAvailable = !fg.checked() || frameEngine.value() != rifeIndex;
        if (allowPacer != pacerAvailable) {
            allowPacer = pacerAvailable;
            mode.items(modeChoices().items);
        }
        if (!allowPacer && index == 4) {
            index = 1;
        }
        bool rt = usingRt();
        ui::set_item_enabled(mode, 1, true);
        ui::set_item_enabled(mode, 2, true);
        if (allowPacer) {
            ui::set_item_enabled(mode, 4, true);
        }
        if (rt && index != 0 && index != 3) {
            index = 0;
        }
        if (mode.value() != index) {
            mode.value(index);
        }
        ui::set_item_enabled(mode, 1, !rt);
        ui::set_item_enabled(mode, 2, !rt);
        if (allowPacer) {
            ui::set_item_enabled(mode, 4, !rt);
        }
        if (rt && mode.value() < 0) {
            mode.value(0);
        }
    };
    ui::ComboBox lsMode(form, choices({"fixed2", "lsAdaptive", "fixed3", "fixed4"}));
    ui::ComboBox lsFixed(form, choices({"fixed2", "fixed3", "fixed4"}));
    lsMode.hide();
    lsFixed.hide();
    ui::ComboBox motion(form, choices({"followFast", "motionAuto", "height360", "height480", "height600", "height800",
                                       "motionNative", "height288", "height240", "height192"}));

    ui::ComboBox quality(form, choices({"srCustom", "srQuality", "srBalanced", "srFast"}));
    ui::ComboBox filter(form, filterChoices());
    auto amdFg = [&] {
        return fg.checked() && frameEngine.value() == fsrModelIndex;
    };
    auto amdActive = [&] {
        if (usingRt() && fg.checked() && sr.checked()) {
            return false;
        }
        return amdFg() || (sr.checked() && filter.value() == fsrFilterIndex);
    };
    auto useLsScale = [&] {
        if (usingRt() && fg.checked() && sr.checked()) {
            return false;
        }
        return hasLsfg && sr.checked() && lsFilter(filter.value());
    };
    auto mixed = [&] {
        return (useLsScale() && fg.checked() && !useLsfg()) || (useLsfg() && amdActive());
    };
    ui::Slider strength(form);

    ui::ComboBox api(form, choices({"wgc", "desktop"})), full(form, choices({"preview", "fullscreen"}));
    ui::ComboBox gdi(form, choices({"GDI"}));
    gdi.value(0).enabled(false).hide();
    ui::ComboBox ratio(form, choices({"fit", "one", "half", "two", "integer"})),
        sync(form, choices({"vsync", "nosync", "vrr"}));
    ui::CheckBox cursor(form, tr("captureCursor")), independent(form, tr("independentCursor"));
    ui::CheckBox fps(form, tr("showFps"));

    ui::Button reference(form, tr("reference")), undo(form, tr("undo")), redo(form, tr("redo")),
        clear(form, tr("clearRegions")), revert(form, tr("revertRegions"));
    ui::Button cropStart(form, tr("cropStart")), cropClear(form, tr("cropClear"));
    ui::CheckBox staticHud(form, tr("staticHud")), pin(form, tr("hudPin"));
    ui::ComboBox blend(form, choices({"fhBlend", "softBlend", "decisiveBlend"}));
    ui::Button *regionTools[] = {&reference, &undo, &redo, &clear, &revert};
    reference.on_click([&] {
        auto path = pickFile();
        if (!path.empty()) {
            auto ext = fs::path(wide(path)).extension().wstring();
            for (auto &c : ext) {
                c = wchar_t(towlower(c));
            }
            if (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp") {
                editHud.reference = path;
            } else {
                info = tr("imageError");
            }
            form.redraw();
        }
    });
    undo.on_click([&] {
        editHud.step(false);
        form.redraw();
    });
    redo.on_click([&] {
        editHud.step(true);
        form.redraw();
    });
    clear.on_click([&] {
        editHud.replace(Json::array());
        form.redraw();
    });
    revert.on_click([&] {
        editHud.replace(editHud.initial);
        form.redraw();
    });
    ui::CheckBox follow(form, tr("followRefresh")), clip(form, tr("clip")), hdr(form, tr("hdr"));
    ui::ComboBox latency(form, choices({"1", "2", "3"})), depth(form, choices({"1", "2", "3"}));
    ui::ComboBox pacing(form, choices({"uniform", "responsive"}));
    ui::ComboBox osd(form, choices({"off", "compact", "detail"})), corner(form, choices({"tl", "tr", "bl", "br"}));
    ui::ComboBox color(form, choices({"white", "mint", "amber"}));
    ui::TextBox targetFps(form), countdown(form);
    ui::CheckBox keys[] = {{form, tr("toggle")}, {form, tr("pause")}, {form, tr("osdKey")}, {form, tr("autoGrabKey")}};
    ui::TextBox shortcuts[] = {ui::TextBox(form), ui::TextBox(form), ui::TextBox(form), ui::TextBox(form)};
    const std::string prefixes[] = {"Toggle", "Pause", "Osd", "AutoGrab"};
    auto displays = screens();
    auto names = choices({"gameDisplay"});
    for (auto &display : displays) {
        names.items.push_back(display["title"]);
    }
    ui::ComboBox screen(form, names);
    auto devices = adapters();
    auto deviceNames = choices({"auto", "high", "low"});
    std::map<std::string, int> deviceTotals, deviceOrdinals;
    for (auto &adapter : devices) {
        ++deviceTotals[adapter.at("name").get<std::string>()];
    }
    for (auto &adapter : devices) {
        auto name = adapter.at("name").get<std::string>();
        auto label = name;
        if (deviceTotals[name] > 1) {
            label += std::format(" (#{})", ++deviceOrdinals[name]);
        }
        deviceNames.items.push_back(label);
    }
    ui::ComboBox gpu(form, deviceNames), captureGpu(form, choices({"auto", "sourceCard", "renderCard"}));
    ui::ComboBox transfer(form, choices({"auto", "compatTransfer", "directTransfer"}));
    ui::ComboBox limit(form, choices({"nativeTransfer", "limit1440", "limit1080"}));
    ui::ComboBox passes(form, choices({"auto", "0", "1", "2", "3"}));
    ui::ComboBox anchor(form, choices({"auto", "anchorHold", "anchorContours", "off"}));
    ui::CheckBox tune(form, tr("Autotune")), crosswind(form, tr("Crosswind")), vernier(form, tr("Vernier"));
    ui::CheckBox nativeHdr(form, tr("NativeHdr")), ladder(form, tr("Ladder")), warmup(form, tr("Warmup"));
    ui::CheckBox slicePair(form, tr("SlicePair")), evenSource(form, tr("EvenSource")), halfFast(form, tr("HalfFast"));
    ui::CheckBox autoSpread(form, tr("AutoSpread")), arrival(form, tr("Arrival"));
    const std::pair<ui::CheckBox *, const char *> advanced[] = {
        {&tune, "Autotune"},     {&crosswind, "Crosswind"},   {&vernier, "Vernier"},     {&nativeHdr, "NativeHdr"},
        {&ladder, "Ladder"},     {&warmup, "Warmup"},         {&slicePair, "SlicePair"}, {&evenSource, "EvenSource"},
        {&halfFast, "HalfFast"}, {&autoSpread, "AutoSpread"}, {&arrival, "Arrival"}};
    auto engineChoices = choices({"DriectX11", "DriectX11 Enhanced", "DriectX12"});
    std::vector<const char *> engines = {"dx11", "dx11-enhanced", "dx12"};
#ifdef CHI_VULKAN
    if (auto loader = LoadLibraryExW(L"vulkan-1.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        FreeLibrary(loader);
        engines.push_back("vulkan");
        engineChoices.items.push_back("Vulkan");
    }
#endif
    ui::ComboBox renderer(form, engineChoices);
    auto fxChoices = choices({"DirectX 12", "DirectX 11"});
    if (engines.size() == 4) {
        fxChoices.items.push_back("Vulkan");
    }
    ui::ComboBox fxBackend(form, fxChoices);
    for (ui::Widget *box : std::initializer_list<ui::Widget *>{&fxVersion, &fxBackend, &fxMode, &fxWide, &fxPixel}) {
        box->hide();
    }
    auto usingFx = [&] {
        return fg.checked() && frameEngine.value() == 1;
    };
    auto showFxPixel = [&] {
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            return fxBackend.value() == 1 && fxVersion.value() != 2 && fxVersion.value() != 3 &&
                   fxMode.value() != 5 && !(api.value() == 0 && hdr.checked());
        }
        return true;
    };
    auto usingVulkan = [&] {
        if (useLsfg() || useLsScale()) {
            return false;
        }
        if (usingFx()) {
            return fxVersion.value() != 2 && fxBackend.value() == 2;
        }
        return renderer.value() == 3;
    };
    auto expandGeneration = [&] {
        if (frameEngine.value() == fsrModelIndex || frameEngine.value() < 0) {
            return false;
        }
        if (frameEngine.value() == 1) {
            return fxVersion.value() != 2;
        }
        return mode.value() == 1 || mode.value() == 4;
    };
    int initialRenderer = 1;
    ui::CheckBox fallback(form, tr("gpuFallback"));
    ui::CheckBox priority(form, tr("gpuPriority"));
    ui::ComboBox priorityLevel(form, choices({"gpuHigh", "gpuRealtime"}));
    priorityLevel.value(0).hide();
    std::optional<int> originalPriority;
    int previousPriority = -1;
    bool restoringPriority = false;
    std::future<DWORD> changingPriority;
    std::string priorityNotice;
    ui::TextBox pointerScale(form), fontSize(form);
    ui::CheckBox smart(form, tr("smart")), scene(form, tr("sceneGuard")), autoStart(form, tr("autoStart"));
    ui::ComboBox series(form, choices({"rowFps", "timeChart", "loadChart"}));
    ui::Button freeze(form, tr("pause")), exportFile(form, tr("export"));
    auto rowOptions =
        choices({"osdFps", "osdCapture", "osdLow", "osdPresent", "osdLoad", "osdMemory", "osdLatency", "osdGenerated"});
    ui::ComboBox rows[] = {ui::ComboBox(form, rowOptions), ui::ComboBox(form, rowOptions),
                           ui::ComboBox(form, rowOptions), ui::ComboBox(form, rowOptions)};
    ui::CheckBox csv(form, tr("log"));
    ui::Slider alpha(form);
    series.value(0);
    auto logPath = [&](std::string_view prefix) {
        if (dir.empty()) {
            throw std::runtime_error("saveFailed");
        }
        auto now = std::chrono::floor<std::chrono::milliseconds>(std::chrono::system_clock::now());
        return dir.parent_path() / "Logs" / std::format("{}-{:%Y%m%d-%H%M%S}.csv", prefix, now);
    };
    freeze.on_click([&] {
        history.paused = !history.paused;
        if (history.paused) {
            history.frozen = history.samples;
            freeze.text(tr("resume"));
        } else {
            freeze.text(tr("pause"));
        }
        form.redraw();
    });
    auto redrawChart = [&] {
        if (executionImplementationStandard(implementationStandard) == 2147483647 && section == 3) {
            int top = 124 - form.scroll_offset();
            int bottom = std::min(form.size().height, top + 276);
            top = std::max(0, top);
            if (bottom > top) {
                form.redraw({{24, top}, {824, bottom - top}});
            }
        } else {
            form.redraw();
        }
    };
    series.on_change(redrawChart);
    alpha.on_change([&] {
        form.redraw();
    });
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
    ui::TextBox profileName(form);
    ui::Button copy(form, tr("copyProfile")), rename(form, tr("renameProfile")), remove(form, tr("removeProfile"));
    ui::Button share(form, tr("share")), backup(form, tr("backupAll")), restore(form, tr("restoreAll"));
    ui::Button useTarget(form, tr("useTarget")), bindExe(form, tr("bindExe")), unbind(form, tr("unbind"));
    auto styleButtons = [&] {
        for (auto b : {&copy,   &rename,     &remove,    &share,     &backup,     &restore, &useTarget, &bindExe,
                       &unbind, &refresh,    &pause,     &add,       &importFile, &reset,   &create,    &license,
                       &freeze, &exportFile, &cropClear, &reference, &undo,       &redo,    &clear,     &revert,
                       &consistency, &performance}) {
            style(*b);
        }
        for (auto b : {&start, &save, &cropStart}) {
            style(*b, true);
        }
    };
    styleButtons();
    std::optional<ui::Window> shade, licenses;
    std::optional<ui::Button> dismiss, fullLicense;
    auto closeLicenses = [&] {
        win.enabled(true);
        if (licenses && licenses->valid()) {
            licenses->hide();
        }
        if (shade && shade->valid()) {
            shade->hide();
        }
        picking = false;
    };
    auto showLicenses = [&](bool flux = false) {
        if (picking) {
            return;
        }
        dismiss.reset();
        fullLicense.reset();
        licenses.reset();
        shade.emplace(ui::WindowOptions{"", size, false});
        int chartW = 0;
        if (flux) {
            chartW = std::clamp((size.height - 250) * 22 / 10, 0, 880);
        }
        int chartH = chartW * 10 / 22;
        ui::Size bounds{604, 514};
        std::string title;
        const char *dismissKey = "closeLicenses";
        if (flux) {
            bounds = {928, 236 + chartH};
            title = "FluxScale";
            dismissKey = "ack";
        } else {
            title = tr("license");
        }
        licenses.emplace(ui::WindowOptions{title, bounds, false, win.backend()});
        shade->on_paint([&](ui::Canvas &c) {
            c.fill_rect({{0, 0}, size}, ui::colors::black);
        });
        shade->opacity(.32).enabled(false);
        centerDialog(win, *shade, *licenses);
        dismiss.emplace(*licenses, tr(dismissKey));
        dismiss->position(bounds.width - 224, bounds.height - 54).size(200, 36).on_click(closeLicenses);
        if (!flux) {
            fullLicense.emplace(*licenses, tr("fullLicense"));
            fullLicense->position(24, 460).size(260, 36).on_click([&] {
                if (!openLicense(*licenses)) {
                    fullLicense->text(tr("licenseError"));
                }
            });
            style(*fullLicense);
        }
        style(*dismiss);
        licenses->on_close(closeLicenses).on_key_down([&](unsigned key) {
            if (key == VK_ESCAPE || key == VK_RETURN) {
                closeLicenses();
            }
        });
        if (flux) {
            licenses->on_mouse_down([&](ui::Point p) {
                if (p.x >= 24 && p.x <= 310 && p.y >= 48 && p.y <= 72) {
                    openFluxLink(*licenses);
                }
            });
            bool chart = chartH && showComparison(*licenses, (bounds.width - chartW) / 2, 154, chartW, chartH);
            licenses->on_paint([&, bounds, chart](ui::Canvas &c) {
                c.fill_rect({{0, 0}, bounds}, surface);
                c.font({face, 19, true})
                    .draw_text({{24, 12}, {880, 34}},
                               "FluxScale    ·    kldhsh123    ·    GPL3（" + tr("fluxTerms") + "）", ink);
                c.font({face, 14}).draw_text({{24, 48}, {880, 24}}, fluxLink, accent);
                for (int i = 0; i < 2; ++i) {
                    int y = 76 + i * 22;
                    c.draw_text({{24, y}, {880, 22}}, fluxNotice[i], muted);
                    constexpr int lineEnds[] = {612, 743};
                    c.draw_line({24, y + 11}, {lineEnds[i], y + 11}, muted);
                }
                c.font({face, 15, true}).draw_text({{24, 123}, {880, 26}}, tr("fluxTerms"), ink);
                if (!chart) {
                    c.draw_text({{24, 154}, {880, 30}}, tr("reportError"), muted);
                }
                c.draw_line({0, bounds.height - 72}, {bounds.width, bounds.height - 72}, border);
            });
        } else {
            licenses->on_paint([&](ui::Canvas &c) {
                c.fill_rect({{0, 0}, {604, 514}}, surface);
                c.font({face, 20, true}).draw_text({{24, 16}, {556, 34}}, PRODUCT_NAME " · Nina 1.0", ink);
                c.font({face, 14}).draw_text({{24, 54}, {556, 124}}, tr("licenseSummary"), ink);
                c.font({face, 17, true}).draw_text({{24, 182}, {556, 30}}, tr("thirdParty"), ink);
                int y = 218;
                auto row = [&](std::string name, const std::string &terms) {
                    c.font({face, 14}).draw_text({{24, y}, {302, 23}}, name, ink);
                    c.draw_text({{342, y}, {238, 23}}, terms, muted);
                    y += 23;
                };
                row("NinaUI", "MIT");
                row("nlohmann/json", "MIT");
                row("yaml-cpp", "MIT");
                row("AMD FidelityFX FSR", "MIT");
                row("NVIDIA Image Scaling", "MIT");
                row("FlyHigh Engine", "Apache-2.0");
                row(tr("weightsLicense"), "CC BY-NC 4.0");
                row("Frayxel", "MPL-2.0");
                c.font({face, 13}).draw_text({{24, 406}, {556, 34}}, tr("notices"), muted);
                c.draw_line({0, 442}, {604, 442}, border);
            });
        }
        picking = true;
        win.enabled(false);
        shade->show();
        licenses->show();
    };
    license.on_click([&] {
        showLicenses();
    });
    auto showReport = [&](int chart) {
        if (picking) {
            return;
        }
        dismiss.reset();
        fullLicense.reset();
        licenses.reset();
        shade.emplace(ui::WindowOptions{"", size, false});
        int w = std::clamp((size.height - 210) * 22 / 10, 440, 880);
        int h = w * 10 / 22;
        ui::Size bounds{w + 48, h + 132};
        std::string title = tr("performanceReport");
        if (chart == 1) {
            title = tr("consistencyReport");
        }
        licenses.emplace(ui::WindowOptions{title, bounds, false, win.backend()});
        shade->on_paint([&](ui::Canvas &c) {
            c.fill_rect({{0, 0}, size}, ui::colors::black);
        });
        shade->opacity(.32).enabled(false);
        centerDialog(win, *shade, *licenses);
        int imageChart = chart;
        // 新模型展示图仅随工作草案切换，正式标准保留原图。
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            if (chart == 0) {
                imageChart = 2;
            }
        }
        bool loaded = showComparison(*licenses, 24, 62, w, h, imageChart);
        licenses->on_paint([&, bounds, loaded, title](ui::Canvas &c) {
            c.fill_rect({{0, 0}, bounds}, surface);
            c.font({face, 20, true}).draw_text({{24, 16}, {bounds.width - 48, 34}}, title, ink);
            if (!loaded) {
                c.font({face, 14}).draw_text({{24, 62}, {bounds.width - 48, 40}}, tr("reportError"), muted);
            }
        });
        dismiss.emplace(*licenses, tr("closeLicenses"));
        dismiss->position(bounds.width - 156, bounds.height - 50).size(132, 32).on_click(closeLicenses);
        style(*dismiss);
        licenses->on_close(closeLicenses).on_key_down([&](unsigned key) {
            if (key == VK_ESCAPE || key == VK_RETURN) {
                closeLicenses();
            }
        });
        picking = true;
        win.enabled(false);
        shade->show();
        licenses->show();
    };
    consistency.on_click([&] {
        showReport(1);
    });
    performance.on_click([&] {
        showReport(0);
    });
    std::function<void()> onBadge = [&] {
        showReport(0);
    };
    fs::path confirmDelete;
    auto resetDelete = [&] {
        confirmDelete.clear();
        remove.text(tr("removeProfile"));
    };
    constexpr const char *headings[] = {"allSettings", "inputPage", "gpuPage",  "monitor",
                                        "cropHud",     "manage",    "settings", "displayPage"};
    constexpr int order[] = {0, 7, 1, 3, 2, 4, 5, 6};
    constexpr const char *icons[] = {"\uE7FC", "\uE7F4", "\uE765", "\uE9D9", "\uE950", "\uE7A7", "\uE8B7", "\uE713"};
    std::vector<ui::Button> nav;
    ui::Label endOfPage(form, "");
    endOfPage.hide();
    targetFps.hide();
    follow.hide();
    struct Caption {
        int x, y, width;
        std::string text;
        float font;
    };
    std::vector<Caption> captions;
    std::vector<ui::Rect> panels;
    std::vector<ui::Widget *> visible;
    std::vector<ui::Widget *> inputs;
    bool expanded = false;
    int lsLayout = 0, engineLayout = -1;
    int iconY = -1;
    bool badge = false;
    auto compactSettings = [&] {
        int layout = 0;
        // 保留紧凑布局实现，正式版和预览恢复用户原有的信息卡片与徽标。
        int compactLayout = 0;
        if (compactLayout && implementationStandard == 103) {
            layout = 1;
        } else if (compactLayout && executionImplementationStandard(implementationStandard) == 2147483647) {
            layout = 1;
        }
        return layout;
    };
    auto aboutX = [&] {
        if (compactSettings()) {
            return 108;
        }
        if (!badge) {
            return 146;
        }
        if (aboutLayout) {
            return 322;
        }
        return 146;
    };
    auto appIconX = [&] {
        if (compactSettings()) {
            return 24;
        }
        if (badge && aboutLayout) {
            return 74;
        }
        return 40;
    };
    auto iconSize = [&] {
        if (compactSettings()) {
            return 64;
        }
        if (!badge) {
            return 88;
        }
        if (aboutLayout) {
            return 104;
        }
        return 88;
    };
    auto iconTop = [&] {
        if (compactSettings()) {
            return 76;
        }
        if (!badge) {
            return 122;
        }
        if (aboutLayout) {
            return 114;
        }
        return 116;
    };
    auto toolbar = [&] {
        bool show = section != 6;
        bool live = running && !deadline;
        bool focus = focusStart.checked() && (!running || pendingFocus);
        int width = 560;
        if (live) {
            width = 456;
        }
        auto resizeTarget = [&](ui::ComboBox &box, bool visible) {
            if (box.size().width != width || box.position().y != 72) {
                box.position(24, 72).size(width, 36);
                styleInput(box, dark);
            }
            box.visible(visible);
        };
        if (target) {
            resizeTarget(*target, show && !focus);
        }
        resizeTarget(foreground, show && focus);
        auto positionButton = [&](ui::Button &button, int x, int w, bool shown) {
            if (executionImplementationStandard(implementationStandard) == 2147483647) {
                auto p = button.position();
                auto s = button.size();
                if (p.x != x || p.y != 72) {
                    button.position(x, 72);
                }
                if (s.width != w || s.height != 36) {
                    button.size(w, 36);
                }
                if (button.visible() != shown) {
                    button.visible(shown);
                }
            } else {
                button.position(x, 72).size(w, 36).visible(shown);
            }
        };
        positionButton(refresh, 36 + width, 92, show);
        positionButton(pause, 596, 92, show && live);
        positionButton(start, 700, 148, show);
        if (profiles) {
            int x = 628;
            if (section == 0) {
                x = 342;
            }
            if (profiles->position().x != x) {
                profiles->position(x, 20).size(220, 34);
                styleInput(*profiles, dark);
            }
            profiles->visible(show);
        }
        if (presetChoice.position().y != 20) {
            presetChoice.position(688, 20).size(160, 34);
        }
        presetChoice.visible(section == 0);
    };
    bool layoutDark = dark;
    int layoutHeight = -1;
    int layoutStandard = implementationStandard;
    int captureTop = 368;
    auto layout = [&] {
        std::vector<ui::Widget *> previous;
        std::vector<ui::Widget *> previousInputs;
        bool reuse = executionImplementationStandard(implementationStandard) == 2147483647 && layoutStandard == implementationStandard;
        if (reuse) {
            previous.swap(visible);
            previousInputs.swap(inputs);
        } else {
            for (auto item : visible) {
                item->hide();
            }
        }
        visible.clear();
        inputs.clear();
        captions.clear();
        panels.clear();
        auto place = [&](ui::Widget &item, int x, int y, int w, int h = 32) {
            bool framed = false;
            if (reuse) {
                bool existing = std::find(previous.begin(), previous.end(), &item) != previous.end();
                auto p = item.position();
                auto s = item.size();
                bool moved = p.x != x || p.y != y;
                bool resized = s.width != w || s.height != h;
                if (moved) {
                    item.position(x, y);
                }
                if (resized) {
                    item.size(w, h);
                }
                if (!existing || moved || resized || layoutDark != dark) {
                    framed = styleInput(item, dark);
                } else {
                    framed = std::find(previousInputs.begin(), previousInputs.end(), &item) != previousInputs.end();
                }
                if (!item.visible()) {
                    item.show();
                }
            } else {
                item.position(x, y).size(w, h).show();
                framed = styleInput(item, dark);
            }
            if (framed) {
                inputs.push_back(&item);
            }
            visible.push_back(&item);
        };
        auto label = [&](int x, int y, int width, std::string text, float font = 14) {
            captions.push_back({x, y, width, std::move(text), font});
        };
        int left = 24, right = 444, column = columnWidth, both = 824;
        int bottom = 0;
        auto panel = [&](int x, int y, int h, const char *title, int w = columnWidth) {
            panels.push_back({{x, y}, {w, h}});
            bottom = std::max(bottom, y + h);
            if (title) {
                int titleWidth = w - 80;
                float titleSize = 18;
                if (section == 0 && std::string_view(title) == "generation") {
                    titleWidth = 140;
                    titleSize = 15;
                }
                label(x + 16, y + 14, titleWidth, tr(title), titleSize);
            }
        };
        auto field = [&](int x, int y, const char *key, ui::Widget &item, int width = 216) {
            label(x + 16, y + 5, column - 42 - width, tr(key));
            place(item, x + column - 16 - width, y, width);
        };
        auto toggleRow = [&](int x, int y, ui::CheckBox &box) {
            label(x + 16, y + 5, column - 90, box.text());
            place(box, x + 340, y, 48);
        };
        expanded = expandGeneration();
        lsLayout = 0;
        engineLayout = frameEngine.value();
        if (engineLayout == lsEngineIndex) {
            lsLayout = modelId();
        }
        toolbar();
        if (section == 0) {
            label(578, 25, 108, tr("quick"));
            int lower = 368;
            if (expanded) {
                lower = 452;
            }
            if (engineLayout == 1 && fxVersion.value() != 2 && fxMode.value() == 5) {
                lower = 536;
            }
            if (engineLayout == 1 && expanded && !showFxPixel()) {
                lower -= 42;
            }
            captureTop = lower;
            panel(left, 124, lower - 140, "generation");
            panel(right, 124, lower - 140, "scaling");
            place(fg, 364, 134, 48);
            int fieldLeft = left + column - 16 - 216;
            place(frameEngine, fieldLeft, 134, 352 - fieldLeft);
            place(sr, 784, 134, 48);
            if (engineLayout == fsrModelIndex) {
                // 固定参数直接展示，保留其他系列的隐藏选择，切回后仍可继续调整。
                label(40, 181, 146, tr("modelLabel"));
                label(fieldLeft, 181, 216, "FSR 3.1.6");
                label(40, 223, 146, tr("modeLabel"));
                label(fieldLeft, 223, 216, tr("fixed2"));
            } else if (engineLayout < 0) {
                label(40, 181, 372, tr("engine.lsfgMissing"), 13);
            } else if (engineLayout == 1) {
                field(left, 176, "modelLabel", fxVersion);
                if (fxVersion.value() == 2) {
                    label(40, 225, 370, tr("fxAiHint"), 14);
                } else {
                    field(left, 218, "fxBackend", fxBackend);
                    field(left, 260, "modeLabel", fxMode);
                    if (expanded) {
                        toggleRow(left, 302, fxWide);
                        int y = 344;
                        if (showFxPixel()) {
                            toggleRow(left, y, fxPixel);
                            y += 42;
                        }
                        if (fxMode.value() == 5) {
                            field(left, y, "target", targetFps);
                            toggleRow(left, y + 42, follow);
                        }
                    }
                }
                label(40, lower - 59, 372, tr("fxHint"), 13);
            } else {
                if (engineLayout == lsEngineIndex) {
                    field(left, 176, "modelLabel", lsModel);
                    if (lsLayout == lsfg2Index) {
                        field(left, 218, "modeLabel", lsFixed);
                    } else {
                        field(left, 218, "modeLabel", lsMode);
                    }
                } else {
                    if (engineLayout == fluxIndex) {
                        field(left, 176, "modelLabel", fluxModel);
                    } else if (engineLayout == rifeIndex) {
                        field(left, 176, "modelLabel", rifeModel);
                    } else if (engineLayout == chihayaIndex) {
                        field(left, 176, "modelLabel", chihayaModel);
                    } else {
                        field(left, 176, "modelLabel", model);
                    }
                    field(left, 218, "modeLabel", mode);
                    if (!usingRt()) {
                        field(left, 260, "motionLabel", motion);
                    }
                }
                if (expanded) {
                    field(left, 302, "target", targetFps);
                    toggleRow(left, 344, follow);
                }
                toggleRow(left, lower - 66, fast);
            }
            field(right, 176, "qualityLabel", quality, 244);
            field(right, 218, "filterLabel", filter, 244);
            place(strength, 628, 260, 204);
            panel(left, lower, 234, "captureLabel");
            panel(right, lower, 234, "renderLabel");
            if (usingVulkan()) {
                field(left, lower + 52, "api", gdi);
            } else {
                field(left, lower + 52, "api", api);
            }
            field(left, lower + 94, "depth", depth);
            toggleRow(left, lower + 136, cursor);
            if (usingFx()) {
                label(460, lower + 57, 150, tr("renderer"));
                const char *backend = "DirectX 12";
                if (usingVulkan()) {
                    backend = "Vulkan";
                }
                label(616, lower + 57, 212, backend);
            } else {
                field(right, lower + 52, "renderer", renderer);
            }
            field(right, lower + 94, "sync", sync);
            field(right, lower + 136, "ratio", ratio);
        } else if (section == 7) {
            panel(left, 124, 192, "outputSettings", both);
            field(left, 176, "outputMode", full);
            field(left, 218, "latency", latency);
            field(left, 260, "present", pacing);
            field(right, 176, "screen", screen);
            toggleRow(right, 218, hdr);
            toggleRow(right, 260, fps);
            panel(left, 332, 190, "pacer", both);
            toggleRow(left, 384, slicePair);
            toggleRow(left, 426, evenSource);
            toggleRow(left, 468, halfFast);
            toggleRow(right, 384, autoSpread);
            toggleRow(right, 426, arrival);
        } else if (section == 1) {
            panel(left, 124, 234, "keys");
            panel(right, 124, 192, "pointer");
            for (int i = 0; i < 4; ++i) {
                int y = 176 + 42 * i;
                label(40, y + 5, 166, keys[i].text());
                place(keys[i], 210, y, 48);
                place(shortcuts[i], 270, y, 142);
            }
            bottom = std::max(bottom, 358);
            toggleRow(right, 176, clip);
            toggleRow(right, 218, independent);
            field(right, 260, "cursorScale", pointerScale);
        } else if (section == 2) {
            panel(left, 124, 192, "gpuPage", both);
            field(left, 176, "renderGpu", gpu, 250);
            field(left, 218, "captureCard", captureGpu, 250);
            toggleRow(left, 260, fallback);
            field(right, 176, "transfer", transfer);
            field(right, 218, "transferLimit", limit);
            toggleRow(right, 260, tune);
            panel(left, 332, 276, "generation", both);
            toggleRow(left, 384, smart);
            toggleRow(left, 426, scene);
            field(right, 384, "motionPasses", passes);
            field(right, 426, "anchorMode", anchor);
            toggleRow(left, 468, crosswind);
            toggleRow(left, 510, vernier);
            toggleRow(right, 468, ladder);
            toggleRow(right, 510, warmup);
            toggleRow(left, 552, nativeHdr);
            panel(left, 624, 96, nullptr, both);
            toggleRow(left, 636, priority);
            place(priorityLevel, 460, 636, 216);
            int level = gpuPriority();
            constexpr const char *levels[]{"gpuIdle", "gpuBelow", "gpuNormal", "gpuAbove", "gpuHigh", "gpuRealtime"};
            if (level >= 0 && level < 6) {
                label(692, 641, 140, "GPU: " + tr(levels[level]));
            }
            if (priorityNotice.empty()) {
                label(40, 680, 792, tr("gpuPriorityHelp"), 13);
            } else {
                label(40, 680, 792, priorityNotice, 13);
            }
        } else if (section == 3) {
            panel(left, 124, 272, "curve", both);
            place(series, 214, 137, 284);
            place(freeze, 612, 137, 100);
            place(exportFile, 724, 137, 108);
            panel(left, 412, 264, "osdRows");
            panel(right, 412, 264, "osd");
            for (int i = 0; i < 4; ++i) {
                label(40, 463 + i * 40, 116, tr("row") + std::to_string(i + 1) + tr("rowEnd"));
                place(rows[i], 172, 458 + i * 40, 240);
            }
            toggleRow(left, 618, csv);
            field(right, 458, "osd", osd);
            field(right, 498, "corner", corner);
            field(right, 538, "color", color);
            field(right, 578, "font", fontSize);
            place(alpha, 628, 618, 204);
        } else if (section == 4) {
            panel(left, 124, 64, "crop", both);
            place(cropStart, 576, 140, 132);
            place(cropClear, 720, 140, 112);
            panel(left, 202, 382, "regionTitle", both);
            place(reference, 540, 256, 292);
            place(undo, 540, 298, 140);
            place(redo, 692, 298, 140);
            place(clear, 540, 340, 292);
            place(revert, 540, 382, 292);
            label(540, 433, 224, staticHud.text());
            place(staticHud, 784, 428, 48);
            label(540, 475, 224, pin.text());
            place(pin, 784, 470, 48);
            label(540, 517, 90, tr("blend"));
            place(blend, 632, 512, 200);
            label(40, 536, 478, tr("regionHint"), 13);
        } else if (section == 5) {
            panel(left, 124, 274, "profiles");
            field(left, 176, "nameLabel", profileName, 234);
            place(create, 40, 218, 180);
            place(copy, 232, 218, 180);
            place(rename, 40, 260, 180);
            place(remove, 232, 260, 180);
            place(reset, 40, 302, 372);
            place(save, 40, 344, 372);
            panel(right, 124, 274, "profileFiles");
            place(importFile, 460, 176, 372);
            place(share, 460, 218, 372);
            place(backup, 460, 260, 372);
            place(restore, 460, 302, 372);
            place(add, 460, 344, 372);
            panel(left, 414, 166, "bindExe", both);
            place(useTarget, 40, 466, 256);
            place(bindExe, 308, 466, 256);
            place(unbind, 576, 466, 256);
            toggleRow(left, 516, autoStart);
        } else if (compactSettings()) {
            auto settingField = [&](int x, int y, const char *key, ui::Widget &item, int width = 216) {
                label(x, y + 5, column - 16 - width, tr(key));
                place(item, x + column - width, y, width);
            };
            auto settingToggle = [&](int x, int y, ui::CheckBox &box) {
                label(x, y + 5, column - 90, box.text());
                place(box, x + column - 48, y, 48);
            };
            label(108, 78, 280, PRODUCT_NAME, 20);
            label(108, 112, 280, displayVersion, 14);
            place(license, 710, 96, 138);
            label(left, 162, 360, tr("appearance"), 17);
            label(right, 162, 360, tr("startBehavior"), 17);
            settingField(left, 202, "language", language);
            settingField(left, 242, "theme", theme);
            if (chinese || activeLocale == Locale::ja) {
                settingToggle(left, 282, terminology);
            }
            settingToggle(right, 202, focusStart);
            settingToggle(right, 242, autoCrop);
            settingField(right, 282, "countdown", countdown, 108);
            settingField(right, 322, "closeAction", closeAction, 204);
            startupTray.enabled(executionImplementationStandard(implementationStandard) == 2147483647);
            settingToggle(left, 322, startupTray);
            label(left, 395, 164, tr("implementationStandardShort"), 16);
            place(standard, 196, 390, 652);
            label(196, 430, 652, tr("standardNextStart"), 13);
            label(left, 482, 720, plus.text(), 16);
            place(plus, 800, 476, 48);
            label(left, 516, 824, tr("algorithmHint"), 13);
            label(left, 574, 720, tr("lsSetting"), 16);
            place(lsEnabled, 800, 568, 48);
            label(left, 608, 824, tr(lsStatus), 13);
            bottom = 656;
        } else {
            panel(left, 72, 152, nullptr, both);
            int mid = iconTop() + iconSize() / 2;
            label(aboutX(), mid - 32, 280, PRODUCT_NAME, 22);
            label(aboutX(), mid + 9, 280, displayVersion, 17);
            int licenseY = 188;
            place(license, 654, licenseY, 178);
            panel(left, 240, 192, "appearance");
            panel(right, 240, 192, "startBehavior");
            field(left, 282, "language", language);
            field(left, 320, "theme", theme);
            if (chinese || activeLocale == Locale::ja) {
                toggleRow(left, 358, terminology);
            }
            toggleRow(right, 282, focusStart);
            toggleRow(right, 320, autoCrop);
            field(right, 358, "countdown", countdown, 108);
            field(right, 396, "closeAction", closeAction, 204);
            startupTray.enabled(executionImplementationStandard(implementationStandard) == 2147483647);
            toggleRow(left, 396, startupTray);
            panel(left, 448, 92, nullptr, both);
            label(40, 460, 148, tr("implementationStandardShort"), 16);
            place(standard, 196, 458, 636);
            const char *standardStatus = "standardNextStart";
            if (implementationStandard == 100) {
                standardStatus = "engine.standardUnavailable";
            } else if (implementationStandard == 101) {
                standardStatus = "engine.standardUnavailable";
            }
            label(196, 502, 636, tr(standardStatus), 13);
            panel(left, 556, 70, nullptr, both);
            label(40, 568, 720, plus.text(), 16);
            place(plus, 784, 562, 48);
            label(40, 602, 792, tr("algorithmHint"), 13);
            panel(left, 642, 70, nullptr, both);
            label(40, 654, 710, tr("lsSetting"), 16);
            place(lsEnabled, 784, 648, 48);
            label(40, 688, 792, tr(lsStatus), 13);
        }
        // Include canvas-only descriptions in NinaUI's scroll range.
        if (reuse) {
            for (auto item : previous) {
                if (std::find(visible.begin(), visible.end(), item) == visible.end()) {
                    item->hide();
                }
            }
        }
        if (!reuse || layoutHeight != bottom + 16) {
            ui::column(form, {ui::fixed(endOfPage, bottom + 16)}, {0, 0});
            layoutHeight = bottom + 16;
        }
        layoutStandard = implementationStandard;
        layoutDark = dark;
        form.redraw();
    };
    auto page = [&](int show) {
        int previous = section;
        section = show;
        editHud.dragging = false;
        editHud.active = show == 4 && !running && !useLsfg() && !useLsScale();
        resetDelete();
        form.scroll_to(0);
        badge = showBadge(form, show == 6 && !compactSettings(), aboutLayout, 0, dark, onBadge);
        iconY = iconTop();
        showAppIcon(form, show == 6, appIconX(), iconY, iconSize(), dark);
        layout();
        for (int i = 0; i < int(nav.size()); ++i) {
            if (executionImplementationStandard(implementationStandard) == 2147483647 && previous != section &&
                order[i] != previous && order[i] != section) {
                continue;
            }
            nav[i].redraw();
        }
    };
    auto styleNavigation = [&](int i) {
        int id = order[i];
        auto &b = nav[i];
        b.on_paint(
            [&, id, i, slide = Transition{}, fade = Transition{}](ui::Canvas &c, const ui::ButtonPaint &state) mutable {
                bool active = section == id;
                float highlight = 0.f;
                if (state.pressed) {
                    highlight = 1.f;
                } else if (state.hovered) {
                    highlight = .72f;
                } else if (state.focused) {
                    highlight = .5f;
                }
                float hover = fade.sample(highlight), phase = slide.sample(float(active), 220);
                if (hover != highlight || phase != float(active)) {
                    if (executionImplementationStandard(implementationStandard) == 2147483647) {
                        c.request_frame(ui::FrameClock::Display);
                    } else {
                        animate(nav[i]);
                    }
                }
                c.fill_rect(state.bounds, sidebar);
                c.fill_rounded_rect(state.bounds, 6, mix(mix(sidebar, border, hover), selected, phase));
                int h = int(22 * phase + .5f);
                if (h >= 4) {
                    c.fill_rounded_rect({{0, 21 - h / 2}, {4, h}}, 2, accent);
                }
                c.translate(2 * phase, 0);
                c.font({"Segoe MDL2 Assets", 18, false, ui::TextAlign::Center})
                    .draw_text({{10, 0}, {28, 42}}, icons[i], mix(ink, accent, phase));
                c.font({face, 14, active}).draw_text({{46, 10}, {128, 26}}, state.text, ink);
                if (annotateJapanese) {
                    readings(c, face, state.text, 46, 13, 128, 14, muted);
                }
            },
            win.backend());
    };
    nav.reserve(8);
    for (int i = 0; i < 8; ++i) {
        int id = order[i];
        auto &b = nav.emplace_back(win, tr(headings[id]));
        int buttonY = 66 + i * 44;
        if (i == 7) {
            buttonY = size.height - 54;
        }
        b.position(8, buttonY).size(176, 42);
        b.on_click([&, id] {
            if (executionImplementationStandard(implementationStandard) == 2147483647) {
                if (id == section && !form.scroll_offset()) {
                    return;
                }
                updatePage(form, [&] {
                    page(id);
                });
            } else {
                page(id);
            }
        });
        styleNavigation(i);
    }
    auto updateQuality = [&] {
        int f = filter.value(), v = strength.value();
        int index = 0;
        if (f == 4 && v == 60) {
            index = 1;
        } else if (f == 0 && v == 85) {
            index = 2;
        } else if (f == 1) {
            index = 3;
        }
        if (quality.value() != index) {
            quality.value(index);
        }
    };
    auto update = [&] {
        bool edit = !running;
        bool fx = usingFx();
        bool ls = useLsfg() || useLsScale();
        bool local = edit && !ls;
        bool flux = frameEngine.value() == fluxIndex;
        bool rife = fg.checked() && frameEngine.value() == rifeIndex;
        bool rt = fg.checked() && usingRt();
        bool fly = local && fg.checked() && (frameEngine.value() == 0 || flux);
        fluxModel.enabled(fly && flux);
        rifeModel.enabled(local && rife);
        chihayaModel.enabled(local && rt);
        setMode(mode.value());
        int selectedModel = 0;
        if (frameEngine.value() == lsEngineIndex) {
            selectedModel = modelId();
        }
        if (useLsfg() && lsModel.value() >= 0) {
            if (selectedModel == lsfg2Index && (mode.value() == 1 || mode.value() == 4)) {
                mode.value(0);
            } else if (mode.value() == 4) {
                mode.value(1);
            }
            lsMode.value(mode.value());
            lsFixed.value(std::max(0, mode.value() - 1));
        }
        lsModel.enabled(edit && useLsfg());
        lsMode.enabled(edit && useLsfg());
        lsFixed.enabled(edit && useLsfg() && selectedModel == lsfg2Index);
        lsEnabled.enabled(edit && !checkingLsfg);
        standard.enabled(edit);
        plus.enabled(!ls || edit);
        bool fsr = amdActive();
        if (fsr && !fx) {
            if (renderer.value() != 2) {
                renderer.value(2);
            }
            if (hdr.checked()) {
                hdr.checked(false);
            }
        }
        editHud.active = section == 4 && local;
        for (auto b : regionTools) {
            b->enabled(local);
        }
        frameEngine.enabled(edit && fg.checked());
        for (auto box : {&fxVersion, &fxMode, &fxBackend}) {
            box->enabled(edit && fx);
        }
        fxWide.enabled(edit && fx && fxVersion.value() != 2);
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            fxPixel.enabled(edit && fx && showFxPixel());
        } else {
            fxPixel.enabled(edit && fx && fxVersion.value() != 2 && fxBackend.value() == 1 &&
                            fxMode.value() != 5 && !hdr.checked());
        }
        staticHud.enabled(fly);
        pin.enabled(fly);
        blend.enabled(fly && !flux);
        // Assign each dependent control once. Toggling it on and back off
        // during one notification can repaint it and discard keyboard focus.
        for (auto item : {&latency, &depth, &pacing, &osd, &corner, &color}) {
            item->enabled(edit);
        }
        autoCrop.enabled(edit);
        focusStart.enabled(edit);
        countdown.enabled(edit && !focusStart.checked());
        for (int i = 0; i < 3; ++i) {
            keys[i].enabled(edit);
            shortcuts[i].enabled(edit);
        }
        bool autoGrabAvailable = edit && executionImplementationStandard(implementationStandard) == 2147483647;
        keys[3].enabled(autoGrabAvailable);
        shortcuts[3].enabled(autoGrabAvailable);
        bool vulkan = usingVulkan();
        gpu.enabled(edit);
        bool canTransfer = edit && (api.value() == 1 || captureGpu.value() != 2);
        renderer.enabled(local && !fx && !fsr);
        transfer.enabled(!vulkan && canTransfer && (fx || renderer.value() != 0));
        limit.enabled(!vulkan && canTransfer);
        fallback.enabled(edit && !vulkan);
        fontSize.enabled(edit);
        for (auto &row : rows) {
            row.enabled(edit);
        }
        csv.enabled(edit);
        alpha.enabled(edit);
        autoStart.enabled(edit && profiles && profiles->value() > 0 && cfg["ProcessName"].is_string() &&
                          cfg["ProcessName"] != "");
        bool advancedFg = fly && !vulkan;
        scene.enabled(advancedFg || (local && rife));
        bool quick = flux || cfg["RenderPath"] == 1 || (cfg["RenderPath"] == 0 && fast.checked());
        bool linear = cfg["LinearTime"] == 1 || (cfg["LinearTime"] == 0 && fast.checked());
        bool usingLadder = !flux && model.value() == 1 && ladder.checked() && !vulkan;
        tune.enabled(local && !vulkan && !fx && !rife && !rt && !amdFg());
        ladder.enabled(advancedFg && !flux && model.value() == 1);
        passes.enabled(fly && !flux && !usingLadder);
        warmup.enabled(advancedFg && !usingLadder);
        anchor.enabled(advancedFg && quick && staticHud.checked());
        crosswind.enabled(advancedFg && !flux && quick && linear);
        vernier.enabled(advancedFg && !flux && quick && linear);
        bool fxHdr = fx && fxVersion.value() != 2 && (fxBackend.value() != 1 || !fxPixel.checked());
        if (executionImplementationStandard(implementationStandard) == 2147483647 && fx && fxVersion.value() != 2) {
            fxHdr = !showFxPixel() || !fxPixel.checked();
        }
        nativeHdr.enabled(((advancedFg && quick) || fxHdr) && api.value() == 0 && (fxHdr || cfg["Warp"] != true));
        for (auto box : {&slicePair, &evenSource, &halfFast, &autoSpread, &arrival}) {
            box->enabled(advancedFg && mode.value() == 4);
        }
        captureGpu.enabled(edit && !vulkan && api.value() == 0);
        bool canMap = local && !vulkan && (api.value() == 0 || full.value() == 1);
        pointerScale.enabled(canMap && independent.checked());
        bool variable = ((fly || rife || useLsfg()) && (mode.value() == 1 || mode.value() == 4)) ||
                        (fx && fxVersion.value() != 2 && fxMode.value() == 5);
        follow.enabled(edit && variable);
        targetFps.enabled(edit && variable && !follow.checked());
        hdr.enabled(edit && api.value() == 0 && (!vulkan || fxHdr) && (!fx || fxHdr) && !rife && !fsr && !rt);
        clip.enabled(edit && (ls || full.value() == 1));
        screen.enabled(edit && full.value() == 1);
        independent.enabled(canMap);
        int f = filter.value();
        updateQuality();
        quality.enabled(edit && !useLsfg() && sr.checked() && !rt);
        filter.enabled(edit && sr.checked() && !rt);
        bool canAdjust = f == 0 || f == 4 || f == 5 || f == fsrFilterIndex;
        if (useLsScale()) {
            canAdjust = lsFilter(f)->sharpness > 0;
        }
        strength.enabled(edit && sr.checked() && canAdjust && !rt);
        model.enabled(edit && fg.checked() && frameEngine.value() == 0);
        mode.enabled(fly || (local && rife) || (local && rt));
        smart.enabled(advancedFg);
        motion.enabled((local && rife) || (fly && !smart.checked()));
        // LSFG 直接把 Fast 交给 DLL，不受 FlyHigh 智能调节的限制。
        fast.enabled((local && rife) || (edit && useLsfg()) || (fly && !smart.checked()));
        for (auto b : {&api, &full, &ratio, &sync}) {
            b->enabled(edit);
        }
        cursor.enabled(edit && !vulkan && api.value() == 0);
        if (vulkan) {
            depth.enabled(false);
            osd.enabled(false);
            motion.enabled(edit && fg.checked());
            fast.enabled(edit && fg.checked());
        }
        fps.enabled(edit && full.value() == 0);
        sr.enabled(edit);
        fg.enabled(edit);
        for (auto b : {&create, &reset, &save, &importFile}) {
            b->enabled(edit);
        }
        refresh.enabled(edit && !focusStart.checked());
        presetChoice.enabled(edit);
        if (profiles) {
            profiles->enabled(edit);
        }
        if (target) {
            target->enabled(edit && !targets.empty() && !focusStart.checked());
        }
        bool chosen = target && target->value() > 0 && !focusStart.checked();
        cropStart.enabled(local && chosen);
        cropClear.enabled(local && !cfg["Crop"].is_null());
        add.enabled(edit && chosen);
        bool custom = profiles && profiles->value() > 0;
        profileName.enabled(edit);
        for (auto item : {&copy, &share, &backup, &restore, &bindExe, &unbind}) {
            item->enabled(edit);
        }
        rename.enabled(edit && custom);
        remove.enabled(edit && custom);
        useTarget.enabled(edit && chosen);
        start.enabled(running || chosen || focusStart.checked());
        if (executionImplementationStandard(implementationStandard) == 2147483647 && fg.checked() &&
            (frameEngine.value() < 0 || (usingRt() && chihayaModel.value() < 0))) {
            start.enabled(running);
        }
        priority.enabled(!changingPriority.valid());
        priorityLevel.enabled(!changingPriority.valid());
        int standard100 = int(implementationStandard == 100);
        int standard101 = int(implementationStandard == 101);
        if (standard100) {
            frameEngine.enabled(false);
            fluxModel.enabled(false);
            rifeModel.enabled(false);
            chihayaModel.enabled(false);
            lsEnabled.enabled(false);
            for (auto box : {&fxVersion, &fxMode, &fxBackend, &anchor}) {
                box->enabled(false);
            }
            for (auto box : {&fxWide, &fxPixel, &tune, &crosswind, &vernier, &nativeHdr, &ladder,
                             &warmup, &slicePair, &evenSource, &halfFast, &autoSpread, &arrival}) {
                box->enabled(false);
            }
            priority.enabled(false);
            priorityLevel.enabled(false);
            start.enabled(false);
        } else if (standard101) {
            if (fx) {
                hdr.enabled(false);
                nativeHdr.enabled(false);
            }
            priority.enabled(false);
            priorityLevel.enabled(false);
            start.enabled(false);
        }
        if (standard100 || standard101) {
            ui::set_tooltip(standard, tr("engine.standardUnavailable"));
            ui::set_tooltip(start, tr("engine.standardUnavailable"));
        } else {
            ui::set_tooltip(standard, tr("standardNextStart"));
            ui::set_tooltip(start, "");
        }
        pause.enabled(running && !deadline);
        auto shown = [&](ui::Widget *box) {
            return std::find(visible.begin(), visible.end(), box) != visible.end();
        };
        if (section == 0 &&
            (engineLayout != frameEngine.value() || lsLayout != selectedModel || expanded != expandGeneration() ||
             shown(&gdi) != vulkan || shown(&fxBackend) != (frameEngine.value() == 1 && fxVersion.value() != 2) ||
             (executionImplementationStandard(implementationStandard) == 2147483647 && frameEngine.value() == 1 && shown(&fxPixel) != showFxPixel()) ||
             (fx && shown(&targetFps) != (fxVersion.value() != 2 && fxMode.value() == 5)) ||
             shown(&renderer) == fx)) {
            layout();
        } else {
            toolbar();
        }
    };
    auto bind = [&] {
        for (int i = 0; i < 3; ++i) {
            cfg[prefixes[i] + "Enabled"] = keys[i].checked();
            cfg[prefixes[i] + "Key"] = shortcuts[i].text();
        }
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            cfg["AutoGrabEnabled"] = keys[3].checked();
            cfg["AutoGrabKey"] = shortcuts[3].text();
        }
        auto warning = bindKeys(win, hotkeys, cfg, implementationStandard);
        if (!warning.empty() && info != warning) {
            info = warning;
            win.redraw();
        }
    };
    auto snapshot = [&](bool normalize) {
        auto number = [normalize](ui::TextBox &box, int lo, int hi, int fallback) {
            auto text = box.text();
            int v = fallback;
            auto end = text.data() + text.size();
            auto result = std::from_chars(text.data(), end, v);
            if (result.ec != std::errc{} || result.ptr != end) {
                v = fallback;
            }
            v = std::clamp(v, lo, hi);
            if (normalize) {
                box.text(std::to_string(v));
            }
            return v;
        };
        Json next = cfg;
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            next["GpuPriorityLevel"] = priorityLevel.value();
            next["AutoGrabEnabled"] = keys[3].checked();
            next["AutoGrabKey"] = shortcuts[3].text();
        }
#ifdef CHI_FSR3
        next["Fsr3Generate"] = frameEngine.value() == fsrModelIndex;
        next["Fsr3Upscale"] = filter.value() == fsrFilterIndex;
#endif
        if (frameEngine.value() == lsEngineIndex) {
            next["FrameEngine"] = 0;
        } else if (frameEngine.value() == fluxIndex) {
            next["FrameEngine"] = 3;
        } else if (frameEngine.value() == rifeIndex) {
            next["FrameEngine"] = 4;
        } else if (executionImplementationStandard(implementationStandard) == 2147483647 && frameEngine.value() == chihayaIndex) {
            if (chihayaModel.value() == 0) {
                next["FrameEngine"] = 5;
            } else if (chihayaModel.value() == 1) {
                next["FrameEngine"] = 6;
            } else if (chihayaModel.value() == 2) {
                next["FrameEngine"] = 7;
            } else if (chihayaModel.value() == 3) {
                next["FrameEngine"] = 8;
            }
        } else if (frameEngine.value() >= 0 && frameEngine.value() != fsrModelIndex) {
            next["FrameEngine"] = frameEngine.value();
        }
        if (filter.value() >= 0 && filter.value() != fsrFilterIndex) {
            next["Filter"] = filter.value();
        }
        int device = gpu.value();
        next.update({{"Smart", smart.checked()},
                     {"SceneGuard", scene.checked()},
                     {"Csv", csv.checked()},
                     {"Alpha", alpha.value()},
                     {"AutoStart", autoStart.enabled() && autoStart.checked()}});
        int gpuIndex = device;
        Json gpuId = nullptr;
        if (device >= 3) {
            gpuIndex = 0;
            auto &adapter = devices.at(device - 3);
            gpuId = adapter.at("id");
            if (adapter.at("luid") != "0000000000000000") {
                gpuId = "luid:" + adapter.at("luid").get<std::string>();
            }
        }
        next.update({{"Gpu", gpuIndex},
                     {"GpuId", gpuId},
                     {"CaptureCard", captureGpu.value()},
                     {"Renderer", engines[renderer.value()]},
                     {"Backend", int(renderer.value() == 3)},
                     {"Transfer", transfer.value()},
                     {"TransferLimit", limit.value()},
                     {"FallbackEnabled", fallback.checked()},
                     {"MotionPasses", passes.value()},
                     {"PointerScale", number(pointerScale, 50, 300, 100)},
                     {"Font", number(fontSize, 12, 36, 18)}});
        Json selectedScreen = nullptr;
        if (screen.value() > 0) {
            selectedScreen = displays.at(screen.value() - 1).at("key");
        }
        next.update({{"Generate", fg.checked()},
                     {"FxVersion", fxVersion.value()},
                     {"FxMode", fxMode.value()},
                     {"FxBackend", fxBackend.value()},
                     {"FxWide", fxWide.checked()},
                     {"FxPixel", fxPixel.checked()},
                     {"FrameModel", modelId()},
                     {"FluxModel", fluxModel.value()},
                     {"RifeModel", rifeModel.value()},
                     {"MotionSize", motion.value()},
                     {"Mode", mode.value()},
                     {"Fast", fast.checked()},
                     {"SuperResolutionEnabled", sr.checked()},
                     {"Strength", strength.value()},
                     {"Dxgi", api.value() == 1},
                     {"Full", full.value() == 1},
                     {"Ratio", ratio.value()},
                     {"Sync", sync.value()},
                     {"Cursor", cursor.checked()},
                     {"Independent", independent.checked()},
                     {"Show", fps.checked()},
                     {"Screen", selectedScreen},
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
        for (auto &row : rows) {
            int value = row.value();
            if (value >= 0 && std::find(order.begin(), order.end(), value) == order.end()) {
                order.push_back(value);
            }
        }
        if (!next["Rows"].is_null() || order != Json::array({0, 1, 2, 3})) {
            next["Rows"] = order;
        }
        next["StaticHud"] = staticHud.checked();
        next["AnchorMode"] = anchor.value();
        for (auto [box, key] : advanced) {
            next[key] = box->checked();
        }
        next["HudPin"] = pin.checked();
        next["BlendMode"] = blend.value();
        next["Regions"] = editHud.areas;
        return settings(next);
    };
    Json standardOriginal = Json::object();
    Json standardShown = Json::object();
    auto snapshotProfile = [&](bool normalize) {
        Json s = snapshot(normalize);
        if (implementationStandard == 100) {
            s = restoreStandardSettings(standardOriginal, standardShown, s);
        } else if (implementationStandard == 101) {
            s = restoreStandardSettings(standardOriginal, standardShown, s);
        } else if (implementationStandard == 102) {
            s = restoreStandardSettings(standardOriginal, standardShown, s);
        } else if (implementationStandard == 103) {
            s = restoreStandardSettings(standardOriginal, standardShown, s);
        }
        return s;
    };
    auto read = [&] {
        cfg = snapshotProfile(true);
    };
    // Compare only the fields a preset actually changes. Device bindings,
    // hotkeys and other per-game preferences do not invalidate a preset.
    auto syncPreset = [&] {
        auto current = snapshot(false);
        int index = 0;
        if (current["CustomPreset"] == true) {
            index = 4;
        }
        while (index < 4 && preset(current, index, implementationStandard) != current) {
            ++index;
        }
        if (presetChoice.value() != index) {
            presetChoice.value(index);
        }
    };
    std::array<bool, 4> rtAvailable{};
    auto standardChoices = [&] {
        auto frameItems = frameChoices().items;
        auto filterItems = filterChoices().items;
        auto fluxItems = choices({"FSFG Base R3", "FSFG Lite R3", "FSFG Pro R3"}).items;
        auto fxItems = choices({"fixed2", "fixed3", "fixed4", "fixed5", "fixed6", "adaptive"}).items;
        auto motionItems = choices({"followFast", "motionAuto", "height360", "height480", "height600", "height800",
                                    "motionNative", "height288", "height240", "height192"}).items;
        frameEngine.items(std::move(frameItems));
        filter.items(std::move(filterItems));
        fluxModel.items(std::move(fluxItems));
        fxMode.items(std::move(fxItems));
        motion.items(std::move(motionItems));
        ui::set_item_enabled(fxVersion, 3, executionImplementationStandard(implementationStandard) == 2147483647);
        // 草案接口保持原始索引，禁用项可见，鼠标和键盘共用库内提交屏障。
        for (auto box : {&frameEngine, &filter, &fluxModel, &fxMode, &motion}) {
            int n = int(box->items().size());
            for (int i = 0; i < n; ++i) {
                ui::set_item_enabled(*box, i, true);
            }
        }
        int selectedChihaya = chihayaModel.value();
        for (int i = 0; i < 4; ++i) {
            rtAvailable[i] = false;
        }
#ifdef CHI_PREVIEW_BUILD
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            rtAvailable[0] = chihayaCudaAvailable("Chihaya-sq");
            rtAvailable[1] = chihayaCudaAvailable("Chihaya-lemoe");
            rtAvailable[2] = chihayaCudaAvailable("Chihaya-yaoxi");
            rtAvailable[3] = chihayaCudaAvailable("Chihaya-tsuki");
        }
#endif
        bool available = false;
        for (int i = 0; i < 4; ++i) {
            ui::set_item_enabled(chihayaModel, i, rtAvailable[i]);
            if (rtAvailable[i]) {
                available = true;
            }
        }
        ui::set_item_enabled(frameEngine, chihayaIndex, available);
        if (selectedChihaya >= 0 && rtAvailable[selectedChihaya]) {
            chihayaModel.value(selectedChihaya);
        } else {
            chihayaModel.value(-1);
        }
        if (implementationStandard == 100) {
            int n = int(frameEngine.items().size());
            for (int i = 1; i < n; ++i) {
                ui::set_item_enabled(frameEngine, i, false);
            }
            n = int(filter.items().size());
            for (int i = 7; i < n; ++i) {
                ui::set_item_enabled(filter, i, false);
            }
            n = int(motion.items().size());
            for (int i = 7; i < n; ++i) {
                ui::set_item_enabled(motion, i, false);
            }
        } else if (implementationStandard == 101) {
            ui::set_item_enabled(fluxModel, 2, false);
            int n = int(fxMode.items().size());
            for (int i = 3; i < n; ++i) {
                ui::set_item_enabled(fxMode, i, false);
            }
        }
    };
    auto apply = [&](Json s) {
        standardOriginal = settings(s);
        standardChoices();
        cfg = standardSettings(s, implementationStandard);
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            if (!originalPriority) {
                priorityLevel.value(std::clamp(cfg.value("GpuPriorityLevel", 1), 0, 1));
            }
        }
        editHud.areas = Json::array();
        if (cfg["Regions"].is_array()) {
            editHud.areas = cfg["Regions"];
        }
        editHud.initial = editHud.areas;
        editHud.past.clear();
        editHud.future.clear();
        fg.checked(cfg["Generate"]);
        savedModel = cfg["FrameModel"].get<int>();
        selectLsModel(savedModel);
        if (savedModel < 0 || savedModel >= firstLsfg) {
            model.value(1);
        } else {
            model.value(savedModel);
        }
        fluxModel.value(cfg["FluxModel"]);
        rifeModel.value(cfg["RifeModel"]);
        if (fsrModelIndex >= 0 && cfg["Fsr3Generate"] == true) {
            frameEngine.value(fsrModelIndex);
        } else if (cfg["FrameEngine"] == 3) {
            frameEngine.value(fluxIndex);
        } else if (cfg["FrameEngine"] == 4) {
            frameEngine.value(rifeIndex);
        } else if (executionImplementationStandard(implementationStandard) == 2147483647 && cfg["FrameEngine"] == 5) {
            frameEngine.value(-1);
            chihayaModel.value(-1);
            if (frameEngine.item_enabled(chihayaIndex)) {
                frameEngine.value(chihayaIndex);
                if (rtAvailable[0]) {
                    chihayaModel.value(0);
                }
            }
        } else if (executionImplementationStandard(implementationStandard) == 2147483647 && cfg["FrameEngine"] == 6) {
            frameEngine.value(-1);
            chihayaModel.value(-1);
            if (frameEngine.item_enabled(chihayaIndex)) {
                frameEngine.value(chihayaIndex);
                if (rtAvailable[1]) {
                    chihayaModel.value(1);
                }
            }
        } else if (executionImplementationStandard(implementationStandard) == 2147483647 && cfg["FrameEngine"] == 7) {
            frameEngine.value(-1);
            chihayaModel.value(-1);
            if (frameEngine.item_enabled(chihayaIndex)) {
                frameEngine.value(chihayaIndex);
                if (rtAvailable[2]) {
                    chihayaModel.value(2);
                }
            }
        } else if (executionImplementationStandard(implementationStandard) == 2147483647 && cfg["FrameEngine"] == 8) {
            frameEngine.value(-1);
            chihayaModel.value(-1);
            if (frameEngine.item_enabled(chihayaIndex)) {
                frameEngine.value(chihayaIndex);
                if (rtAvailable[3]) {
                    chihayaModel.value(3);
                }
            }
        } else if (cfg["FrameEngine"] == 0 && savedModel >= firstLsfg) {
            selectLsEngine();
        } else {
            frameEngine.value(cfg["FrameEngine"]);
        }
        fxMode.value(cfg["FxMode"]);
        fxVersion.value(cfg["FxVersion"]);
        int fxApi = cfg["FxBackend"];
        if (engines.size() != 4 && fxApi == 2) {
            fxApi = 0;
        }
        fxBackend.value(fxApi);
        fxWide.checked(cfg["FxWide"]);
        fxPixel.checked(cfg["FxPixel"]);
        motion.value(cfg["MotionSize"]);
        setMode(cfg["Mode"]);
        staticHud.checked(cfg["StaticHud"]);
        anchor.value(cfg["AnchorMode"]);
        for (auto [box, key] : advanced) {
            box->checked(cfg[key]);
        }
        pin.checked(cfg["HudPin"]);
        blend.value(cfg["BlendMode"]);
        fast.checked(cfg["Fast"]);
        smart.checked(cfg["Smart"]);
        sr.checked(cfg["SuperResolutionEnabled"]);
        if (fsrFilterIndex >= 0 && cfg["Fsr3Upscale"] == true) {
            filter.value(fsrFilterIndex);
        } else if (!hasLsfg && cfg["Filter"] >= firstLsFilter) {
            filter.value(-1);
        } else {
            filter.value(cfg["Filter"]);
        }
        strength.value(cfg["Strength"]);
        api.value(cfg["Dxgi"] == true);
        full.value(cfg["Full"] == true);
        ratio.value(cfg["Ratio"]);
        sync.value(cfg["Sync"]);
        independent.checked(cfg["Independent"]);
        cursor.checked(!independent.checked() && cfg["Cursor"] == true);
        fps.checked(cfg["Show"]);
        screen.value(0);
        for (int i = 0; i < int(displays.size()); ++i) {
            if (displays[i]["key"] == cfg["Screen"]) {
                screen.value(i + 1);
            }
        }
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
        for (int i = 0; i < int(devices.size()); ++i) {
            if (devices[i]["id"] == cfg["GpuId"] || devices[i].value("pci", Json()) == cfg["GpuId"] ||
                Json("luid:" + devices[i].at("luid").get<std::string>()) == cfg["GpuId"]) {
                gpu.value(i + 3);
                break;
            }
        }
        captureGpu.value(cfg["CaptureCard"]);
        renderer.value(initialRenderer);
        for (int i = 0; i < int(engines.size()); ++i) {
            if (cfg["Renderer"] == engines[i]) {
                renderer.value(i);
            }
        }
        // LS 探测在载入配置后才完成，不能凭本地渲染器偏好清空 DLL 的 HDR 选择。
        if (renderer.value() == 0) {
            transfer.value(1);
        } else {
            transfer.value(cfg["Transfer"].get<int>());
        }
        limit.value(cfg["TransferLimit"]);
        fallback.checked(cfg["FallbackEnabled"]);
        passes.value(cfg["MotionPasses"]);
        pointerScale.text(cfg["PointerScale"].dump());
        fontSize.text(cfg["Font"].dump());
        for (int i = 0; i < 4; ++i) {
            auto &values = cfg["Rows"];
            int row = -1;
            if (values.is_null()) {
                row = i;
            } else if (i < int(values.size())) {
                row = values[i].get<int>();
            }
            rows[i].value(row);
        }
        csv.checked(cfg["Csv"]);
        alpha.value(cfg["Alpha"]);
        scene.checked(cfg["SceneGuard"]);
        autoStart.checked(cfg["AutoStart"]);
        for (int i = 0; i < 3; ++i) {
            keys[i].checked(cfg[prefixes[i] + "Enabled"]);
            auto &key = cfg[prefixes[i] + "Key"];
            if (key.is_string()) {
                shortcuts[i].text(key.get<std::string>());
            } else {
                shortcuts[i].text("F" + std::to_string(i + 8));
            }
        }
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            keys[3].checked(cfg.at("AutoGrabEnabled").get<bool>());
            shortcuts[3].text(cfg.at("AutoGrabKey").get<std::string>());
        } else {
            keys[3].checked(false);
            shortcuts[3].text("F11");
        }
        bind();

        update();
        syncPreset();
        standardShown = snapshot(false);
        form.redraw();
        win.redraw();
    };
    auto showInfo = [&](std::string message) {
        if (message == info) {
            return;
        }
        info = std::move(message);
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            auto s = win.size();
            win.redraw({{192, s.height - 39}, {s.width - 192, 39}});
        } else {
            win.redraw();
        }
    };
    std::function<void(const char *, Json)> persistDraftField;
    auto changePriority = [&](bool restore) {
        priority.checked(originalPriority.has_value());
        if (changingPriority.valid()) {
            return;
        }
        previousPriority = gpuPriority();
        if (previousPriority < 0) {
            priorityNotice = tr("gpuPriorityUnavailable");
        } else {
            try {
                restoringPriority = restore;
                int target = priorityLevel.value() + 4;
                if (restore) {
                    target = originalPriority.value_or(previousPriority);
                }
                changingPriority = std::async(std::launch::async, setGpuPriority, target);
                priority.enabled(false);
                priorityLevel.enabled(false);
                priorityNotice.clear();
            } catch (...) {
                priorityNotice = tr("gpuPriorityFailed");
            }
        }
        layout();
        form.redraw();
    };
    priority.on_click([&] {
        changePriority(originalPriority.has_value());
    });
    priorityLevel.on_change([&] {
        if (originalPriority) {
            changePriority(false);
        } else if (executionImplementationStandard(implementationStandard) == 2147483647 && persistDraftField) {
            persistDraftField("GpuPriorityLevel", priorityLevel.value());
        }
    });
    auto savePreference = [&](const char *key, Json value, std::optional<bool> reading = std::nullopt) {
        try {
            if (dir.empty() || smoke) {
                throw std::runtime_error("saveFailed");
            }
            auto next = appSettings;
            next[key] = std::move(value);
            if (reading) {
                next["JapaneseReadings"] = *reading;
            }
            saveDocument(preferences, next);
            appSettings = std::move(next);
            return true;
        } catch (const std::exception &) {
            showInfo(tr("saveFailed"));
            return false;
        }
    };
    // Probe the default adapter once. Saved game settings override this choice.
    auto initial = appSettings.value("InitialRenderer", Json(nullptr));
    if (initial == "dx11" || initial == "dx11-enhanced") {
        initialRenderer = int(initial != "dx11");
        if (stampChanged && !smoke && preferencesValid && !dir.empty()) {
            savePreference("LastOpenedVersion", std::string(programVersion));
        }
    } else if (!smoke) {
        initialRenderer = int(supportsEnhancedRenderer());
        if (preferencesValid) {
            savePreference("InitialRenderer", engines[initialRenderer]);
        }
    }
    autoCrop.on_click([&] {
        if (!savePreference("AutoCrop", autoCrop.checked())) {
            autoCrop.checked(appSettings["AutoCrop"]);
        }
    });
    plus.on_click([&] {
        if (!savePreference("PlusOptimizations", plus.checked())) {
            plus.checked(appSettings["PlusOptimizations"]);
            return;
        }
        // 倒计时内由 launch 读取最终偏好，已启动时只替换目标状态，避免在 UI 线程等待 GPU。
        if (!running || deadline) {
            return;
        }
        try {
            command(host, {{"command", "set_plus_optimizations"}, {"plus_optimizations", plus.checked()}});
        } catch (const std::exception &e) {
            showInfo(tr(e.what()));
        }
    });
    trackInputSelection(standard);
    auto changeStandard = [&](int index) {
        int next = 0;
        if (index == 0) {
            next = 100;
        } else if (index == 1) {
            next = 101;
        } else if (index == 2) {
            next = 102;
        } else if (index == 3) {
            next = 103;
        } else if (index == 4) {
            next = 104;
        } else if (index == 5) {
            next = 2147483647;
        } else {
            standard.value(standardIndex);
            return;
        }
        Json nextProfile = snapshotProfile(false);
        if ((next == 100 || next == 101) && (originalPriority || changingPriority.valid())) {
            standard.value(standardIndex);
            showInfo(tr("standardPriorityActive"));
            return;
        }
        if (executionImplementationStandard(next) == 2147483647 && !smoke && !probePid) {
            if (!firstInstance(win)) {
                standard.value(standardIndex);
                return;
            }
        }
        if (!savePreference("ImplementationStandard", next)) {
            standard.value(standardIndex);
            return;
        }
        implementationStandard = next;
        refreshFocusLabels();
        standardIndex = index;
        configureUiBackend();
        for (int i = 0; i < int(nav.size()); ++i) {
            styleNavigation(i);
        }
        if (executionImplementationStandard(implementationStandard) == 2147483647 && profiles && profiles->value() == 0) {
            nextProfile["ProcessName"] = "";
            nextProfile["Executable"] = nullptr;
            nextProfile["WindowKey"] = nullptr;
            nextProfile["AutoStart"] = false;
        }
        if (executionImplementationStandard(next) != 2147483647 && !originalPriority) {
            priorityLevel.value(0);
        }
        if (section == 6) {
            badge = showBadge(form, !compactSettings(), aboutLayout, form.scroll_offset(), dark, onBadge);
        }
        apply(nextProfile);
        if (implementationStandard == 100) {
            ui::set_tooltip(standard, tr("engine.standardUnavailable"));
            ui::set_tooltip(start, tr("engine.standardUnavailable"));
        } else if (implementationStandard == 101) {
            ui::set_tooltip(standard, tr("engine.standardUnavailable"));
            ui::set_tooltip(start, tr("engine.standardUnavailable"));
        } else {
            ui::set_tooltip(standard, tr("standardNextStart"));
            ui::set_tooltip(start, "");
        }
        styleButtons();
        layout();
        standard.value(standardIndex);
        form.redraw();
    };
    auto flushStandard = [&] {
        auto selected = takeInputSelection(standard);
        if (!selected) {
            return;
        }
        int index = *selected;
        if (index >= 0 && index != standardIndex) {
            changeStandard(index);
        }
    };
    focusStart.on_click([&] {
        if (!savePreference("FocusStart", focusStart.checked())) {
            focusStart.checked(appSettings["FocusStart"]);
        }
        update();
    });
    auto applyTheme = [&](int index) {
        themeIndex = index;
        theme.value(index);
        palette();
        styleButtons();
        titleTheme(win, dark);
        if (editor) {
            themeCrop(*editor, dark);
        }
        styleInput(*target, dark);
        styleInput(*profiles, dark);
        styleInput(presetChoice, dark);
        styleInput(foreground, dark);
        refresh.redraw();
        pause.redraw();
        start.redraw();
        for (auto &b : nav) {
            b.redraw();
        }
        page(section);
        win.redraw();
    };
    closeAction.on_change([&] {
        if (closeAction.value() == closeMode) {
            return;
        }
        if (savePreference("CloseAction", closeAction.value())) {
            closeMode = closeAction.value();
        } else {
            closeAction.value(closeMode);
        }
    });
    startupTray.on_click([&] {
        if (executionImplementationStandard(implementationStandard) != 2147483647) {
            startupTray.checked(startupToTray());
            return;
        }
        if (!setStartupToTray(startupTray.checked())) {
            startupTray.checked(startupToTray());
            showInfo(tr("startupFailed"));
        }
    });
    theme.on_change([&] {
        if (savePreference("Theme", theme.value())) {
            applyTheme(theme.value());
        } else {
            theme.value(themeIndex);
        }
    });
    auto translate = [&](Locale next) {
        bool reading = next == Locale::ja && appSettings.value("JapaneseReadings", Json(false)) == true;
        if (activeLocale == next && reading == annotateJapanese) {
            return;
        }
        annotateJapanese = reading;
        activeLocale = next;
        chinese = isChinese(next);
        terminology.text(tr("terminology"));
        if (chinese) {
            terminology.checked(alternateTerms);
        } else {
            terminology.checked(annotateJapanese);
        }
        for (int i = 0; i < 8; ++i) {
            nav[i].text(tr(headings[order[i]]));
        }
        const char *pauseKey = "pause";
        const char *startKey = "start";
        const char *freezeKey = "pause";
        if (host.pause) {
            pauseKey = "resume";
        }
        if (running) {
            startKey = "stop";
        }
        if (history.paused) {
            freezeKey = "resume";
        }
        // Only application-defined labels change. Keep live values and callbacks intact.
        for (auto [widget, key] :
             std::initializer_list<std::pair<ui::Widget *, const char *>>{{&refresh, "refresh"},
                                                                          {&add, "add"},
                                                                          {&save, "save"},
                                                                          {&create, "newProfile"},
                                                                          {&license, "license"},
                                                                          {&reset, "reset"},
                                                                          {&importFile, "import"},
                                                                          {&pause, pauseKey},
                                                                          {&start, startKey},
                                                                          {&autoCrop, "cropAuto"},
                                                                          {&plus, "plusAcceleration"},
                                                                          {&fg, "generation"},
                                                                          {&sr, "scaling"},
                                                                          {&fast, "fast"},
                                                                          {&fxWide, "fxWide"},
                                                                          {&fxPixel, "fxPixel"},
                                                                          {&cursor, "captureCursor"},
                                                                          {&independent, "independentCursor"},
                                                                          {&fps, "showFps"},
                                                                          {&reference, "reference"},
                                                                          {&undo, "undo"},
                                                                          {&redo, "redo"},
                                                                          {&clear, "clearRegions"},
                                                                          {&revert, "revertRegions"},
                                                                          {&cropStart, "cropStart"},
                                                                          {&cropClear, "cropClear"},
                                                                          {&staticHud, "staticHud"},
                                                                          {&pin, "hudPin"},
                                                                          {&follow, "followRefresh"},
                                                                          {&clip, "clip"},
                                                                          {&hdr, "hdr"},
                                                                          {&keys[0], "toggle"},
                                                                          {&keys[1], "pause"},
                                                                          {&priority, "gpuPriority"},
                                                                          {&keys[2], "osdKey"},
                                                                          {&keys[3], "autoGrabKey"},
                                                                          {&fallback, "gpuFallback"},
                                                                          {&smart, "smart"},
                                                                          {&scene, "sceneGuard"},
                                                                          {&autoStart, "autoStart"},
                                                                          {&freeze, freezeKey},
                                                                          {&exportFile, "export"},
                                                                          {&csv, "log"},
                                                                          {&copy, "copyProfile"},
                                                                          {&rename, "renameProfile"},
                                                                          {&share, "share"},
                                                                          {&backup, "backupAll"},
                                                                          {&restore, "restoreAll"},
                                                                          {&useTarget, "useTarget"},
                                                                          {&bindExe, "bindExe"},
                                                                          {&unbind, "unbind"}}) {
            widget->text(tr(key));
        }
        replaceLabels(*profiles, choices({"default"}));
        replaceLabels(*target, choices({"window"}));
        refreshFocusLabels();
        replaceLabels(language, choices({"system"}));
        replaceLabels(theme, choices({"system", "light", "dark"}));
        replaceLabels(standard, standardLabels());
        ui::set_item_enabled(standard, 4, true);
        consistency.text(tr("consistencyReport"));
        performance.text(tr("performanceReport"));
        ui::set_tooltip(standard, tr("standardNextStart"));
        styleButtons();
        replaceLabels(closeAction, choices({"askClose", "toTray", "exitApp"}));
        startupTray.text(tr("startupTray"));
        replaceLabels(presetChoice, choices({"Competitive", "Balanced", "Casual", "Video", "srCustom"}));
        replaceLabels(model, choices({"classicModel", "fullModel", "lightModel"}));
        replaceLabels(frameEngine, frameChoices());
        replaceLabels(chihayaModel, choices({"chihayaSq", "chihayaLemoe", "chihayaYaoxi", "chihayaTsuki"}));
        replaceLabels(lsMode, choices({"fixed2", "lsAdaptive", "fixed3", "fixed4"}));
        replaceLabels(lsFixed, choices({"fixed2", "fixed3", "fixed4"}));
        replaceLabels(fxVersion, choices({"fxStandard", "fxPerformance", "AI", "fxBalanced"}));
        replaceLabels(fxMode, choices({"fixed2", "fixed3", "fixed4", "fixed5", "fixed6", "adaptive"}));
        replaceLabels(priorityLevel, choices({"gpuHigh", "gpuRealtime"}));
        replaceLabels(anchor, choices({"auto", "anchorHold", "anchorContours", "off"}));
        for (auto [box, key] : advanced) {
            box->text(tr(key));
        }
        replaceLabels(mode, modeChoices());
        replaceLabels(motion, choices({"followFast", "motionAuto", "height360", "height480", "height600", "height800",
                                       "motionNative", "height288", "height240", "height192"}));
        replaceLabels(quality, choices({"srCustom", "srQuality", "srBalanced", "srFast"}));
        replaceLabels(filter, filterChoices());
        standardChoices();
        replaceLabels(api, choices({"wgc", "desktop"}));
        replaceLabels(full, choices({"preview", "fullscreen"}));
        replaceLabels(ratio, choices({"fit", "one", "half", "two", "integer"}));
        replaceLabels(sync, choices({"vsync", "nosync", "vrr"}));
        replaceLabels(blend, choices({"fhBlend", "softBlend", "decisiveBlend"}));
        replaceLabels(pacing, choices({"uniform", "responsive"}));
        replaceLabels(osd, choices({"off", "compact", "detail"}));
        replaceLabels(corner, choices({"tl", "tr", "bl", "br"}));
        replaceLabels(color, choices({"white", "mint", "amber"}));
        replaceLabels(screen, choices({"gameDisplay"}));
        replaceLabels(gpu, choices({"auto", "high", "low"}));
        replaceLabels(captureGpu, choices({"auto", "sourceCard", "renderCard"}));
        replaceLabels(transfer, choices({"auto", "compatTransfer", "directTransfer"}));
        replaceLabels(limit, choices({"nativeTransfer", "limit1440", "limit1080"}));
        replaceLabels(passes, choices({"auto"}));
        replaceLabels(series, choices({"rowFps", "timeChart", "loadChart"}));
        for (auto &row : rows) {
            replaceLabels(row, choices({"osdFps", "osdCapture", "osdLow", "osdPresent", "osdLoad", "osdMemory",
                                        "osdLatency", "osdGenerated"}));
        }
        page(section);
        if (!running) {
            auto message = tr("ready");
            message.replace(message.find("{0}"), 3, std::to_string(targets.size()));
            showInfo(message);
        }
    };
    terminology.on_change([&] {
        if (activeLocale == Locale::ja) {
            if (savePreference("JapaneseReadings", terminology.checked())) {
                translate(Locale::ja);
            } else {
                terminology.checked(annotateJapanese);
            }
            return;
        }
        if (!savePreference("AlternateTerms", terminology.checked())) {
            terminology.checked(alternateTerms);
            return;
        }
        alternateTerms = terminology.checked();
        translate(resolveLocale(locale, alternateTerms, systemLanguage));
    });
    auto selectLanguage = [&](int index, std::optional<bool> reading = std::nullopt) {
        if (index < 0 || index >= std::size(locales) || index == locale) {
            return false;
        }
        if (savePreference("Language", locales[index], reading)) {
            locale = index;
            language.value(locale);
            translate(resolveLocale(locale, alternateTerms, systemLanguage));
            return true;
        } else {
            language.value(locale);
            return false;
        }
    };
    std::optional<ui::Window> prompt;
    std::optional<ui::Button> switchEnglish, keepJapanese, withReadings, cancelLanguage;
    auto closePrompt = [&] {
        language.value(locale);
        win.enabled(true);
        if (prompt && prompt->valid()) {
            prompt->hide();
        }
        if (shade && shade->valid()) {
            shade->hide();
        }
        picking = false;
    };
    language.on_change([&] {
        int index = language.value();
        if (index == locale || picking) {
            return;
        }
        if (index != 4 || japaneseEnvironment(systemLanguage)) {
            selectLanguage(index);
            return;
        }
        switchEnglish.reset();
        keepJapanese.reset();
        withReadings.reset();
        cancelLanguage.reset();
        prompt.reset();
        shade.emplace(ui::WindowOptions{"", size, false});
        prompt.emplace(ui::WindowOptions{japanesePrompt, {604, 148}, false, win.backend()});
        shade->on_paint([&](ui::Canvas &c) {
            c.fill_rect({{0, 0}, size}, ui::colors::black);
        });
        shade->opacity(.32).enabled(false);
        centerDialog(win, *shade, *prompt);
        switchEnglish.emplace(*prompt, japanesePromptEnglish);
        keepJapanese.emplace(*prompt, japanesePromptPlain);
        withReadings.emplace(*prompt, japanesePromptAnnotated);
        cancelLanguage.emplace(*prompt, japanesePromptCancel);
        keepJapanese->position(20, 90).size(104, 36).on_click([&] {
            closePrompt();
            selectLanguage(4, false);
        });
        withReadings->position(134, 90).size(134, 36).on_click([&] {
            closePrompt();
            selectLanguage(4, true);
        });
        switchEnglish->position(278, 90).size(182, 36).on_click([&] {
            closePrompt();
            selectLanguage(1);
        });
        cancelLanguage->position(470, 90).size(114, 36).on_click(closePrompt);
        style(*switchEnglish);
        style(*keepJapanese, true);
        style(*withReadings);
        style(*cancelLanguage);
        prompt->on_close(closePrompt).on_key_down([&](unsigned key) {
            if (key == VK_ESCAPE) {
                closePrompt();
            }
        });
        prompt->on_paint([&](ui::Canvas &c) {
            c.fill_rect({{0, 0}, {604, 148}}, surface);
            c.font({face, 17, true}).draw_text({{20, 20}, {564, 42}}, japanesePrompt, ink);
            c.draw_line({0, 70}, {604, 70}, border);
        });
        picking = true;
        win.enabled(false);
        shade->show();
        prompt->show();
    });
    auto listTargets = [&] {
        auto list = windows();
        if (probePid) {
            list.erase(std::remove_if(list.begin(), list.end(),
                                      [&](const Json &item) {
                                          return item.at("pid") != probePid ||
                                                 item.at("title") != "ChihayaScaling UI test";
                                      }),
                       list.end());
        }
        return list;
    };
    auto reload = [&] {
        int old = -1;
        if (target) {
            old = target->value() - 1;
        }
        Json previous = nullptr;
        if (old >= 0) {
            previous = targets.at(old);
        }
        targets = listTargets();
        auto items = choices({"window"});
        int current = 0;
        for (auto &t : targets) {
            items.items.push_back(t.at("title").get<std::string>());
            if (!previous.is_null() && t["hwnd"] == previous["hwnd"] && t["pid"] == previous["pid"]) {
                current = int(items.items.size()) - 1;
            }
        }
        // NinaUI 1.0 creates list items in WidgetOptions.
        target.emplace(form, items);
        hudShortcuts(win, form, undo, redo);
        target->value(current).on_change(update);
        target->size(560, 36);
        styleInput(*target, dark);
        auto message = tr("ready");
        message.replace(message.find("{0}"), 3, std::to_string(targets.size()));
        showInfo(message);
        update();
    };
    bool editingDefault = false;
    Json savedDefault, pendingDefault;
    ULONGLONG changedAt = 0;
    auto clearDefaultBinding = [](Json &s) {
        s["ProcessName"] = "";
        s["Executable"] = nullptr;
        s["WindowKey"] = nullptr;
        s["AutoStart"] = false;
    };
    persistDraftField = [&](const char *key, Json value) {
        if (executionImplementationStandard(implementationStandard) != 2147483647 || !profiles || profiles->value() < 0 || dir.empty() || smoke) {
            return;
        }
        try {
            int i = profiles->value();
            auto path = files.at(i);
            Json s;
            if (fs::exists(path) || fs::exists(path.wstring() + L".bak")) {
                s = loadProfile(path);
            } else {
                s = snapshotProfile(false);
            }
            if (i == 0) {
                clearDefaultBinding(s);
            }
            s[key] = value;
            saveProfile(path, s);
            cfg[key] = value;
            if (i == 0 && savedDefault.is_object()) {
                savedDefault[key] = value;
            }
            showInfo(tr("saved"));
        } catch (...) {
            showInfo(tr("saveFailed"));
        }
    };
    auto saveDefault = [&](bool flush) {
        if (!editingDefault) {
            return true;
        }
        try {
            auto next = snapshotProfile(false);
            if (executionImplementationStandard(implementationStandard) == 2147483647) {
                clearDefaultBinding(next);
            }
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
    std::optional<ui::Window> closeBox;
    std::optional<ui::CheckBox> remember;
    std::optional<ui::Button> minimize, exitButton;
    Tray tray;
    tray.quit = [&] {
        flushStandard();
        saveDefault(true);
        host.worker.request_stop();
        app.quit();
    };
    auto cancelClose = [&] {
        win.enabled(true);
        if (closeBox && closeBox->valid()) {
            closeBox->hide();
        }
        if (shade && shade->valid()) {
            shade->hide();
        }
        picking = false;
    };
    auto chooseClose = [&](int action) {
        bool persist = remember->checked();
        cancelClose();
        if (action == 1 && !tray.hide()) {
            showInfo(tr("trayFailed"));
            return;
        }
        if (persist && savePreference("CloseAction", action)) {
            closeMode = action;
            closeAction.value(action);
        }
        if (action == 2) {
            tray.quit();
        }
    };
    tray.close = [&] {
        if (picking) {
            return;
        }
        flushStandard();
        if (closeMode == 2) {
            tray.quit();
            return;
        }
        if (closeMode == 1 && tray.hide()) {
            return;
        }
        remember.reset();
        minimize.reset();
        exitButton.reset();
        closeBox.reset();
        shade.emplace(ui::WindowOptions{"", size, false});
        closeBox.emplace(ui::WindowOptions{tr("closeTitle"), {460, 184}, false, win.backend()});
        shade->on_paint([&](ui::Canvas &c) {
            c.fill_rect({{0, 0}, size}, ui::colors::black);
        });
        shade->opacity(.32).enabled(false);
        centerDialog(win, *shade, *closeBox);
        styleToggleParent(*closeBox, dark);
        remember.emplace(*closeBox, tr("rememberClose"));
        remember->position(388, 60).size(48, 32);
        styleInput(*remember, dark);
        minimize.emplace(*closeBox, tr("toTray"));
        exitButton.emplace(*closeBox, tr("exitApp"));
        minimize->position(22, 128).size(202, 36).on_click([&] {
            chooseClose(1);
        });
        exitButton->position(236, 128).size(202, 36).on_click([&] {
            chooseClose(2);
        });
        style(*minimize, true);
        style(*exitButton);
        closeBox->on_close(cancelClose)
            .on_key_down([&](unsigned key) {
                if (key == VK_ESCAPE) {
                    cancelClose();
                }
            })
            .on_paint([&](ui::Canvas &c) {
                c.fill_rect({{0, 0}, {460, 184}}, surface);
                c.font({face, 18, true}).draw_text({{22, 16}, {416, 34}}, tr("closeTitle"), ink);
                c.font({face, 14}).draw_text({{22, 64}, {354, 26}}, tr("rememberClose"), ink);
                c.draw_line({0, 110}, {460, 110}, border);
            });
        picking = true;
        win.enabled(false);
        shade->show();
        closeBox->show();
    };
    if (!smoke && !probePid) {
        tray.attach(win);
    } else {
        win.on_close(tray.quit);
    }
    auto load = [&] {
        int i = profiles->value();
        if (i < 0) {
            return;
        }
        if (!saveDefault(true)) {
            profiles->value(0);
            return;
        }
        editingDefault = false;
        resetDelete();
        if (i) {
            profileName.text(utf8(files[i].stem().wstring().substr(5)));
        } else {
            profileName.text("");
        }
        try {
            bool exists = fs::exists(files[i]) || fs::exists(files[i].wstring() + L".bak");
            if (!i && !exists && fs::exists(dir / "default.json")) {
                throw std::runtime_error("badProfile");
            }
            if (i) {
                apply(gameProfile(files[i]));
            } else if (exists) {
                auto s = loadProfile(files[i]);
                if (executionImplementationStandard(implementationStandard) == 2147483647) {
                    clearDefaultBinding(s);
                }
                apply(s);
            } else {
                apply(settings());
            }
            if (!checkingLsfg && (missingLsModel() || (sr.checked() && filter.value() < 0))) {
                showInfo(tr("engine.lsfgMissing"));
            }
            if (!i && !dir.empty() && !smoke) {
                if (exists) {
                    savedDefault = pendingDefault = snapshotProfile(false);
                    if (executionImplementationStandard(implementationStandard) == 2147483647) {
                        savedDefault = loadProfile(files[i]);
                    }
                } else {
                    savedDefault = pendingDefault = nullptr;
                }
                editingDefault = true;
            }
            if (cfg["Executable"].is_string() || cfg["ProcessName"].is_string()) {
                int match = 0;
                for (int j = 0; j < int(targets.size()); ++j) {
                    auto path = program(targets[j]["pid"]);
                    if (!matchesProgram(cfg, path)) {
                        continue;
                    }
                    if (!match) {
                        match = j + 1;
                    }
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
    // 草案轮询只缓存启动绑定。真正启动前仍读取完整配置，避免应用过期参数。
    struct Binding {
        fs::file_time_type modified;
        uintmax_t size;
        Json match;
    };
    std::map<fs::path, Binding> bindings;
    auto listProfiles = [&](const fs::path &current) {
        bindings.clear();
        editingDefault = false;
        files = {dir / "default.yml"};
        std::error_code ec;
        if (!dir.empty() && fs::exists(dir, ec)) {
            for (auto &entry : fs::directory_iterator(dir, ec)) {
                auto p = entry.path();
                if (p.extension() == L".yml" && p.stem().wstring().starts_with(L"game-")) {
                    files.push_back(p);
                }
            }
        }
        std::sort(files.begin() + 1, files.end());
        auto items = choices({"default"});
        int index = 0;
        for (int i = 1; i < int(files.size()); ++i) {
            items.items.push_back(utf8(files[i].stem().wstring().substr(5)));
            if (current == files[i]) {
                index = i;
            }
        }
        resetDelete();
        if (index) {
            profileName.text(items.items[index]);
        } else {
            profileName.text("");
        }
        profiles.emplace(form, items);
        hudShortcuts(win, form, undo, redo);
        profiles->value(index).on_change(load);
        toolbar();
        styleInput(*profiles, dark);
        form.redraw();
    };
    refresh.on_click(reload);
    auto bindTarget = [&] {
        auto &item = targets.at(target->value() - 1);
        auto path = program(item.at("pid"));
        if (path.empty() ||
            !alive(reinterpret_cast<HWND>(std::stoull(item.at("hwnd").get<std::string>())), item.at("pid"))) {
            throw std::runtime_error("engine.closed");
        }
        cfg["Executable"] = utf8(path.wstring());
        cfg["ProcessName"] = utf8(path.stem().wstring());
        cfg["WindowKey"] = titleKey(item.at("title"));
        return path;
    };
    save.on_click([&] {
        try {
            read();
            if (dir.empty()) {
                throw std::runtime_error("saveFailed");
            }
            if (executionImplementationStandard(implementationStandard) == 2147483647 && profiles->value() == 0) {
                clearDefaultBinding(cfg);
            }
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
        if (!saveDefault(true)) {
            return;
        }
        auto previous = cfg;
        try {
            read();
            auto exe = bindTarget();
            if (dir.empty() || exe.empty()) {
                throw std::runtime_error("saveFailed");
            }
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
        if (path.empty() || !saveDefault(true)) {
            return;
        }
        try {
            auto imported = readProfile(wide(path));
            auto s = sharedProfile(imported);
            if (executionImplementationStandard(implementationStandard) == 2147483647) {
                s["AutoGrabEnabled"] = false;
                s["AutoGrabKey"] = imported.value("AutoGrabKey", std::string("F11"));
                s["GpuPriorityLevel"] = 1;
                s["FxVersion"] = imported.value("FxVersion", 0);
            }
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
            if (running || dir.empty() || !saveDefault(true)) {
                return;
            }
            read();
            int i = profiles->value();
            auto current = files.at(i);
            if (op == "remove") {
                if (!i) {
                    return;
                }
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
                if (op == "share") {
                    auto s = sharedProfile(cfg);
                    if (executionImplementationStandard(implementationStandard) == 2147483647) {
                        s["AutoGrabEnabled"] = false;
                        s["AutoGrabKey"] = cfg.value("AutoGrabKey", std::string("F11"));
                        s["GpuPriorityLevel"] = 1;
                    }
                    exportYaml(path, s);
                } else {
                    exportProfiles(path, files);
                }
                showInfo(utf8(path.wstring()));
                return;
            }
            if (op == "restore") {
                auto path = pickFile();
                if (path.empty()) {
                    return;
                }
                listProfiles(restoreProfiles(dir, wide(path), executionImplementationStandard(implementationStandard)));
                load();
            } else if (op == "copy" || op == "rename" || op == "create") {
                auto dest = gamePath(dir, wide(profileName.text()), false);
                if (op == "rename") {
                    if (!i) {
                        return;
                    }
                    fs::rename(current, dest);
                    try {
                        if (fs::exists(current.wstring() + L".bak")) {
                            fs::rename(current.wstring() + L".bak", dest.wstring() + L".bak");
                        }
                    } catch (...) {
                        fs::rename(dest, current);
                        throw;
                    }
                } else {
                    if (op == "create") {
                        cfg = settings();
                    }
                    cfg["AutoStart"] = false;
                    saveProfile(dest, cfg);
                }
                listProfiles(dest);
                apply(cfg);
            } else {
                if (op == "bind") {
                    bindTarget();
                } else {
                    std::string path;
                    if (op == "exe") {
                        path = pickFile();
                        if (path.empty()) {
                            return;
                        }
                        if (_wcsicmp(fs::path(wide(path)).extension().c_str(), L".exe")) {
                            throw std::runtime_error("badExe");
                        }
                    }
                    if (path.empty()) {
                        cfg["Executable"] = nullptr;
                        cfg["ProcessName"] = nullptr;
                    } else {
                        cfg["Executable"] = path;
                        cfg["ProcessName"] = utf8(fs::path(wide(path)).stem().wstring());
                    }
                    cfg["WindowKey"] = nullptr;
                    target->value(0);
                }
                cfg["AutoStart"] = false;
                if (executionImplementationStandard(implementationStandard) == 2147483647 && i == 0) {
                    clearDefaultBinding(cfg);
                }
                saveProfile(current, cfg);
                editingDefault = false;
                load();
            }
            showInfo(tr("saved"));
        } catch (const std::exception &e) {
            auto message = tr(e.what());
            if (message != e.what()) {
                showInfo(message);
            } else if (op == "restore") {
                showInfo(tr("badProfile"));
            } else {
                showInfo(tr("saveFailed"));
            }
        }
    };
    create.on_click([&] {
        manageProfile("create");
    });
    copy.on_click([&] {
        manageProfile("copy");
    });
    rename.on_click([&] {
        manageProfile("rename");
    });
    remove.on_click([&] {
        manageProfile("remove");
    });
    share.on_click([&] {
        manageProfile("share");
    });
    backup.on_click([&] {
        manageProfile("backup");
    });
    restore.on_click([&] {
        manageProfile("restore");
    });
    useTarget.on_click([&] {
        manageProfile("bind");
    });
    bindExe.on_click([&] {
        manageProfile("exe");
    });
    unbind.on_click([&] {
        manageProfile("unbind");
    });
    reset.on_click([&] {
        Json s = settings();
        for (auto key : {"Executable", "ProcessName", "WindowKey"}) {
            s[key] = cfg[key];
        }
        apply(s);
    });
    presetChoice.on_change([&] {
        int i = presetChoice.value();
        if (i == 4) {
            cfg["CustomPreset"] = true;
            return;
        }
        if (i < 0 || i >= 4) {
            return syncPreset();
        }
        read();
        apply(preset(cfg, i, implementationStandard));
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
        syncPreset();
        form.redraw();
    });
    auto changed = [&] {
        update();
        syncPreset();
        form.redraw();
    };
    lsMode.on_change([&] {
        mode.value(lsMode.value());
        changed();
    });
    lsFixed.on_change([&] {
        int index = lsFixed.value();
        if (index) {
            ++index;
        }
        mode.value(index);
        changed();
    });
    auto setLsfg = [&](fs::path library, bool supports4 = false) {
        int engine = frameEngine.value();
        savedModel = modelId();
        int selectedFilter = filter.value();
        bool selectedAmd = selectedFilter == fsrFilterIndex;
        if (selectedFilter < 0) {
            selectedFilter = cfg["Filter"].get<int>();
        }
        hasLsfg = !library.empty();
        hasLsfg4 = hasLsfg && supports4;
        host.lsfgLibrary = std::move(library);
        standardChoices();
        auto lsModels = choices({"LSFG 3.1", "LSFG 2"});
        if (hasLsfg4) {
            lsModels.items.push_back("LSFG 4.0");
        }
        lsModel.items(lsModels.items);
        selectLsModel(savedModel);
        if (engine == lsEngineIndex || engine < 0) {
            selectLsEngine();
        } else {
            frameEngine.value(engine);
        }
        auto options = filterChoices();
#ifdef CHI_FSR3
        // LS 开关改变下拉框长度。AMD 始终排末尾，不能把它在界面的位置存为 LS1。
        fsrFilterIndex = int(options.items.size()) - 1;
#endif
        filter = ui::ComboBox(form, options);
        filter.hide();
        int visibleFilter = selectedFilter;
        if (selectedAmd) {
            visibleFilter = fsrFilterIndex;
        } else if (!hasLsfg && selectedFilter >= firstLsFilter) {
            visibleFilter = -1;
        }
        filter.value(visibleFilter).on_change(changed);
        if (filter.value() < 0) {
            cfg["Filter"] = selectedFilter;
        }
        standardChoices();
        changed();
        layout();
    };
    auto saveLsfg = [&](bool enabled, const fs::path &library) {
        auto old = appSettings;
        if (enabled) {
            appSettings["LosslessLibrary"] = utf8(library.native());
        } else {
            appSettings.erase("LosslessLibrary");
        }
        if (savePreference("LosslessEnabled", enabled)) {
            return true;
        }
        appSettings = std::move(old);
        return false;
    };
    auto checkLsfg = [&](bool silent) {
        if (checkingLsfg || running) {
            return;
        }
        silentCheck = silent;
        lsStatus = "lsChecking";
        checkingLsfg = true;
        lsEnabled.checked(true).enabled(false);
        auto cached = appSettings.value("LosslessLibrary", Json(nullptr));
        fs::path path;
        if (cached.is_string()) {
            path = wide(cached);
        }
        try {
            lsCheck = std::async(std::launch::async, [path, stop = cancelCheck.get_token()]() mutable {
                bool supports4{};
                int result = verifyLossless(path, supports4, stop);
                return std::tuple(result, std::move(path), supports4);
            });
        } catch (const std::system_error &) {
            checkingLsfg = false;
            lsEnabled.checked(silent).enabled(true);
            lsStatus = "lsWorkerFailed";
        }
        if (!silent || !checkingLsfg) {
            showInfo(tr(lsStatus));
        }
        update();
        if (section == 6) {
            layout();
        }
    };
    auto finishLsfg = [&] {
        if (!checkingLsfg || running || lsCheck.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            return;
        }
        auto [code, path, supports4] = lsCheck.get();
        checkingLsfg = false;
        lsStatus = lsfgMessage(code);
        bool enabled = !code || silentCheck;
        if (!code && (!silentCheck || appSettings.value("LosslessLibrary", Json(nullptr)) != utf8(path.native()))) {
            if (!saveLsfg(true, path)) {
                lsStatus = "saveFailed";
            }
        } else if (code && !silentCheck && !saveLsfg(false, {})) {
            lsStatus = "saveFailed";
        }
        lsEnabled.checked(enabled).enabled(true);
        if (!code) {
            setLsfg(path, supports4);
        } else if (section == 6) {
            layout();
        }
        update();
        if (code || !silentCheck) {
            std::string message = tr(lsStatus);
            if (code) {
                message += " (" + std::to_string(code) + ")";
            }
            showInfo(message);
        }
    };
    lsEnabled.on_click([&] {
        if (lsEnabled.checked()) {
            checkLsfg(false);
        } else if (saveLsfg(false, {})) {
            lsStatus = "lsDisabled";
            setLsfg({});
            showInfo(tr(lsStatus));
        } else {
            lsEnabled.checked(true);
        }
    });
    std::optional<ui::Window> lsPrompt;
    std::optional<ui::Button> lsNo, lsYes;
    auto answerLsfg = [&](bool yes) {
        win.enabled(true);
        if (lsPrompt && lsPrompt->valid()) {
            lsPrompt->hide();
        }
        if (shade && shade->valid()) {
            shade->hide();
        }
        picking = false;
        hotkeys.pending = 0;
        if (yes) {
            checkLsfg(false);
        } else {
            saveLsfg(false, {});
        }
    };
    auto askLsfg = [&] {
        shade.emplace(ui::WindowOptions{"", size, false});
        lsPrompt.emplace(ui::WindowOptions{"Lossless Scaling", {548, 240}, false, win.backend()});
        shade->on_paint([&](ui::Canvas &c) {
            c.fill_rect({{0, 0}, size}, ui::colors::black);
        });
        shade->opacity(.32).enabled(false);
        centerDialog(win, *shade, *lsPrompt);
        lsNo.emplace(*lsPrompt, tr("lsNo"));
        lsYes.emplace(*lsPrompt, tr("lsYes"));
        lsNo->position(266, 181).size(122, 36).on_click([&] {
            answerLsfg(false);
        });
        lsYes->position(400, 181).size(122, 36).on_click([&] {
            answerLsfg(true);
        });
        style(*lsNo);
        style(*lsYes, true);
        lsPrompt
            ->on_close([&] {
                answerLsfg(false);
            })
            .on_key_down([&](unsigned key) {
                if (key == VK_ESCAPE) {
                    answerLsfg(false);
                }
            });
        lsPrompt->on_paint([&](ui::Canvas &c) {
            c.fill_rect({{0, 0}, {548, 240}}, surface);
            c.font({face, 21, true}).draw_text({{26, 20}, {496, 34}}, tr("lsTitle"), ink);
            c.font({face, 16, true}).draw_text({{26, 64}, {496, 27}}, tr("lsGenuine"), accent);
            c.font({face, 15}).draw_text({{26, 93}, {496, 28}}, tr("lsOffer"), ink);
            c.font({face, 13}).draw_text({{26, 126}, {496, 26}}, tr("lsLater"), muted);
            c.draw_line({0, 164}, {548, 164}, border);
        });
        picking = true;
        win.enabled(false);
        shade->show();
        lsPrompt->show();
    };
    fxVersion.on_change([&] {
        if (executionImplementationStandard(implementationStandard) != 2147483647 && fxVersion.value() == 3) {
            fxVersion.value(std::clamp(cfg.value("FxVersion", 0), 0, 2));
        }
        changed();
    });
    for (auto box : {&fxBackend, &fxMode}) {
        box->on_change(changed);
    }
    for (auto box : {&fxWide, &fxPixel}) {
        box->on_click(changed);
    }
    for (auto box : {&frameEngine, &model, &lsModel, &fluxModel, &rifeModel, &chihayaModel}) {
        box->on_change([&] {
            if (usingRt() && chihayaModel.value() < 0) {
                for (int i = 0; i < 4; ++i) {
                    if (rtAvailable[i]) {
                        chihayaModel.value(i);
                        break;
                    }
                }
            }
            savedModel = modelId();
            changed();
        });
    }
    for (auto box : {&full, &filter, &mode, &motion, &ratio, &sync, &passes, &latency, &depth, &pacing, &blend}) {
        box->on_change(changed);
    }
    for (auto box : {&follow, &fg, &smart, &sr, &fast, &scene, &pin, &hdr, &staticHud}) {
        box->on_click(changed);
    }
    for (auto [box, key] : advanced) {
        box->on_click(changed);
    }
    anchor.on_change(changed);
    targetFps.on_change(syncPreset);
    captureGpu.on_change(update);
    cursor.on_click([&] {
        if (cursor.checked()) {
            independent.checked(false);
        }
        update();
    });
    independent.on_click([&] {
        if (independent.checked()) {
            cursor.checked(false);
        }
        update();
    });
    renderer.on_change([&] {
        if (renderer.value() == 0) {
            transfer.value(1);
        }
        update();
        form.redraw();
    });
    api.on_change(changed);
    for (auto &key : keys) {
        key.on_click(bind);
    }
    for (auto &key : shortcuts) {
        key.on_change(bind);
    }
    strength.on_change([&] {
        updateQuality();
        syncPreset();
        form.redraw();
    });
    auto cropChanged = [&] {
        update();
        form.redraw();
    };
    cropClear.on_click([&] {
        cfg["Crop"] = nullptr;
        cropChanged();
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            persistDraftField("Crop", cfg["Crop"]);
        }
    });
    cropStart.on_click([&] {
        if (running || editor || !target || target->value() <= 0) {
            return;
        }
        try {
            editor = openCrop(host, targets.at(target->value() - 1), api.value() == 1, cfg["Crop"], dark);
            win.enabled(false);
            showInfo(tr("cropWait"));
        } catch (...) {
            showInfo(tr("cropError"));
        }
    });
    auto launch = [&](const Json *hotkeyTarget = nullptr) {
        if (pendingFocus || hotkeyTarget) {
            pendingFocus = false;
            Json focus;
            if (hotkeyTarget) {
                focus = *hotkeyTarget;
            } else {
                focus = foregroundTarget();
            }
            if (focus.empty()) {
                throw std::runtime_error("focusMissing");
            }
            reload();
            auto found = std::find_if(targets.begin(), targets.end(), [&](const Json &item) {
                return item.at("hwnd") == focus.at("hwnd") && item.at("pid") == focus.at("pid");
            });
            if (found == targets.end()) {
                throw std::runtime_error("focusMissing");
            }
            target->value(int(found - targets.begin()) + 1);
        }
        auto r = request(cfg, implementationStandard);
        r["auto_crop"] = autoCrop.checked() && !r["dxgi"].get<bool>() && r["crop"].is_null();
        r["plus_optimizations"] = plus.checked();
        r["implementation_standard"] = implementationStandard;
        auto &item = targets.at(target->value() - 1);
        r["hwnd"] = item["hwnd"];
        r["pid"] = item["pid"];
        history.frame = -1;
        history.samples.clear();
        history.frozen.clear();
        if (csv.checked()) {
            history.file = logPath("session");
        } else {
            history.file.clear();
        }
        command(host, r);
        if (probePid) {
            std::cout << Json{{"request", r}, {"registered", hotkeys.registered}}.dump() << std::endl;
        }
    };
    auto tick = [&] {
        if (!running) {
            return;
        }
        if (deadline) {
            auto now = GetTickCount64();
            if (now < deadline) {
                const char *countdownKey = "startingIn";
                if (pendingFocus) {
                    countdownKey = "focusIn";
                    if (executionImplementationStandard(implementationStandard) == draftStandard) {
                        countdownKey = "focusWait";
                    }
                }
                auto message = tr(countdownKey);
                auto remaining = std::to_string((deadline - now + 999) / 1000);
                message.replace(message.find("{0}"), 3, remaining);
                auto cancel = tr("cancelIn");
                cancel.replace(cancel.find("{0}"), 3, remaining);
                if (start.text() != cancel) {
                    start.text(cancel);
                }
                showInfo(message);
                return;
            }
            if (executionImplementationStandard(implementationStandard) == draftStandard && pendingFocus) {
                focusCancelShortcut(win, form, start, false);
            }
            deadline = 0;
            start.text(tr("stop"));
            try {
                launch();
            } catch (const std::exception &e) {
                publish(host, {{"state", "error"}, {"message", e.what()}});
            }
            update();
        }
        auto s = status(host);
        std::string state = s["state"];
        if (s.contains("switch_error") && s["plus_optimizations"] != plus.checked()) {
            plus.checked(s.at("plus_optimizations").get<bool>());
            if (savePreference("PlusOptimizations", plus.checked())) {
                showInfo(tr("switchFailed"));
            }
            return;
        }
        if (state == "error" || state == "idle") {
            running = false;
            win.redraw();
            start.text(tr("start"));
            pause.text(tr("pause"));
            update();
            showInfo(tr(s.value("message", "idle")));
        } else if (state == "running") {
            if (s.value("renderer", "") == "lsfg") {
                if (s.value("output_idle", false)) {
                    showInfo(tr("lsIdle"));
                    return;
                }
                std::string name;
                if (useLsScale()) {
                    name = filter.text();
                } else {
                    name = lsModel.text();
                }
                if (useLsScale() && useLsfg()) {
                    name += " + " + lsModel.text();
                }
                showInfo(std::format("{}    ·    {} × {}  →  {} × {}", name, s["width"].get<int>(),
                                     s["height"].get<int>(), s["output_width"].get<int>(),
                                     s["output_height"].get<int>()));
                return;
            }
            try {
                int previousFrame = history.frame;
                track(history, s);
                if (section == 3 && !history.paused) {
                    if (executionImplementationStandard(implementationStandard) == 2147483647) {
                        if (previousFrame != history.frame) {
                            redrawChart();
                        }
                    } else {
                        redrawChart();
                    }
                }
            } catch (...) {
                history.file.clear();
                showInfo(tr("saveFailed"));
                return;
            }
            auto message = std::format("{} × {}  →  {} × {}     ·     {} → {} FPS", s["width"].get<int>(),
                                       s["height"].get<int>(), s["output_width"].get<int>(),
                                       s["output_height"].get<int>(), s["fps"].get<int>(), s["output_fps"].get<int>());
            message += "    ·    " + s.value("renderer", "");
            if (s.value("recovered", false)) {
                message += "    ·    " + tr("gpuRetried");
            } else if (s.value("cross_gpu", false)) {
                if (s["transfer"] == "cpu") {
                    message += "    ·    CPU";
                } else {
                    message += "    ·    D3D12";
                }
            }
            showInfo(message);
        } else if (host.pause) {
            showInfo(tr("manualPause"));
        } else if (s.value("warming", false)) {
            showInfo(tr("warming"));
        } else {
            showInfo(tr(state));
        }
    };
    auto toggle = [&](bool boundGame = false, const Json *hotkeyTarget = nullptr, bool autoGrab = false) {
        flushStandard();
        try {
            if (running) {
                if (executionImplementationStandard(implementationStandard) == draftStandard && deadline && pendingFocus) {
                    focusCancelShortcut(win, form, start, false);
                    deadline = 0;
                    pendingFocus = false;
                    running = false;
                    publish(host, {{"state", "idle"}});
                    start.text(tr("start"));
                    update();
                    showInfo(tr("focusCanceled"));
                    win.redraw();
                    return;
                }
                deadline = 0;
                pendingFocus = false;
                // Keep pumping NinaUI events while DXGI releases its swap chain.
                host.worker.request_stop();
            } else {
                bool unavailable = missingLsModel();
                if (unavailable && modelId() == retiredLsfg) {
                    throw std::runtime_error("lsRetired");
                }
                if (unavailable || (sr.checked() && filter.value() < 0)) {
                    if (checkingLsfg) {
                        throw std::runtime_error("lsChecking");
                    }
                    throw std::runtime_error("engine.lsfgMissing");
                }
                if (mixed()) {
                    throw std::runtime_error("engine.lsMix");
                }
                pendingFocus = !hotkeyTarget && !boundGame && focusStart.checked();
                if (executionImplementationStandard(implementationStandard) == 2147483647 && autoGrab && !hotkeyTarget) {
                    pendingFocus = true;
                }
                if (!hotkeyTarget && !pendingFocus && target->value() <= 0) {
                    showInfo(tr("window"));
                    return;
                }
                read();
                int seconds = focusSeconds();
                if (hotkeyTarget) {
                    seconds = 0;
                } else if (!pendingFocus) {
                    seconds = cfg["Countdown"].get<int>();
                }
                if (seconds) {
                    deadline = GetTickCount64() + seconds * 1000;
                    if (executionImplementationStandard(implementationStandard) == draftStandard && pendingFocus) {
                        focusCancelShortcut(win, form, start, true);
                    }
                } else {
                    launch(hotkeyTarget);
                }
                running = true;
                win.redraw();
                start.text(tr("stop"));
                update();
            }
            tick();
        } catch (const std::exception &e) {
            showInfo(tr(e.what()));
        }
    };
    auto pauseResume = [&] {
        if (!running || deadline) {
            return;
        }
        try {
            command(host, {{"command", "toggle_pause"}});
            if (host.pause) {
                pause.text(tr("resume"));
            } else {
                pause.text(tr("pause"));
            }
        } catch (...) {
            tick();
        }
    };
    start.on_click([&] {
        toggle();
    });
    pause.on_click(pauseResume);

    win.on_paint([&](ui::Canvas &c) {
        size = win.size();
        c.fill_rect({{0, 0}, size}, background);
        c.fill_rect({{0, 0}, {192, size.height}}, sidebar);
        c.font({face, 17, true}).draw_text({{18, 20}, {170, 24}}, PRODUCT_NAME, ink);
        c.draw_line({16, size.height - 65}, {176, size.height - 65}, border);
        c.draw_line({192, size.height - 40}, {size.width, size.height - 40}, border);
        auto statusColor = accent;
        if (running) {
            statusColor = ui::Color{12, 148, 98};
        }
        c.fill_circle({222, size.height - 20}, 5, statusColor);
        c.font({face, 14}).draw_text({{238, size.height - 31}, {size.width - 252, 28}}, info, ink);
    });
    form.on_paint([&](ui::Canvas &c) {
        int offset = form.scroll_offset();
        int height = win.size().height;
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            height = form.size().height;
        }
        c.fill_rect({{0, 0}, {888, height}}, background);
        c.translate(0, -float(offset));
        auto inView = [&](int y, int h) {
            if (executionImplementationStandard(implementationStandard) == 2147483647) {
                return y < offset + height && y + h > offset;
            }
            return true;
        };
        auto text = [&](int x, int y, int w, const std::string &value, float font = 14) {
            int height = 34;
            auto textColor = ink;
            if (font < 14) {
                height = 48;
                textColor = muted;
            }
            if (!inView(y, height)) {
                return;
            }
            c.font({face, font, font >= 17}).draw_text({{x, y}, {w, height}}, value, textColor);
            if (annotateJapanese) {
                readings(c, face, value, x, y + 2, w, font, muted);
            }
        };
        text(24, 17, 304, tr(headings[section]), 24);
        for (auto rect : panels) {
            if (!inView(rect.position.y, rect.size.height)) {
                continue;
            }
            c.fill_rounded_rect(rect, 8, surface);
            c.draw_rounded_rect(rect, 8, border);
        }
        auto frame = [&](ui::Widget &item) {
            if (!item.visible()) {
                return;
            }
            ui::Rect rect{item.position(), item.size()};
            if (!inView(rect.position.y, rect.size.height)) {
                return;
            }
            auto edge = ui::Color{196, 202, 211};
            auto fill = ui::colors::white;
            if (dark) {
                edge = ui::Color{117, 120, 125};
                fill = ui::Color{57, 57, 60};
            }
            if (inputFocused(item)) {
                edge = accent;
            }
            c.fill_rounded_rect(rect, 6, fill);
            c.draw_rounded_rect(rect, 6, edge);
        };
        for (auto item : inputs) {
            frame(*item);
        }
        for (auto &caption : captions) {
            text(caption.x, caption.y, caption.width, caption.text, caption.font);
        }
        if (section == 0) {
            int lower = 368;
            if (expanded) {
                lower = 452;
            }
            text(460, 265, 166, tr("strength") + "  " + std::to_string(strength.value()));
            const char *srHint = "srOff";
            if (mixed()) {
                srHint = "engine.lsMix";
            } else if (useLsfg() && !useLsScale()) {
                srHint = "lsScaleOff";
            } else if (amdActive()) {
                srHint = "fsr3Hint";
            } else if (sr.checked()) {
                srHint = "srHelp";
            }
            text(460, 309, 370, tr(srHint), 13);
            const char *captureHint = "hint";
            if (usingVulkan()) {
                captureHint = "gdiHint";
            } else if (api.value()) {
                captureHint = "desktopHelp";
            }
            if (executionImplementationStandard(implementationStandard) == 2147483647) {
                lower = captureTop;
            }
            text(40, lower + 174, 372, tr(captureHint), 13);
        } else if (section == 6) {
            if (compactSettings()) {
                for (int y : {148, 370, 464, 556}) {
                    c.draw_line({24, y}, {848, y}, border);
                }
            } else if (badge && aboutLayout) {
                if (chinese) {
                    c.font({face, 17, true, ui::TextAlign::Center});
                    auto title = utf8Glyphs(tr("about"));
                    for (int i = 0; i < static_cast<int>(title.size()); ++i) {
                        c.draw_text({{34, 112 + i * 24}, {28, 24}}, title[i], ink);
                    }
                } else {
                    c.font({face, 17, true, ui::TextAlign::Start}).draw_text({{34, 82}, {180, 30}}, tr("about"), ink);
                }
                {
                    auto lineColor = ui::Color{218, 222, 228};
                    if (dark) {
                        lineColor = ui::Color{78, 80, 84};
                    }
                    c.draw_line({604, 88}, {604, 208}, lineColor);
                }
            } else {
                c.font({face, 18, true}).draw_text({{40, 82}, {360, 32}}, tr("about"), ink);
            }
            if (iconY != iconTop() - offset) {
                iconY = iconTop() - offset;
                showAppIcon(form, true, appIconX(), iconY, iconSize(), dark);
                if (badge) {
                    showBadge(form, true, aboutLayout, offset, dark, onBadge);
                }
            }
        } else if (section == 5) {
            if (cfg["Executable"].is_string()) {
                text(252, 430, 580, cfg["Executable"].get<std::string>(), 13);
            } else {
                text(252, 430, 580, tr("notBound"), 13);
            }
        } else if (section == 4) {
            bool automatic = autoCrop.checked() && api.value() == 0 && cfg["Crop"].is_null();
            if (automatic) {
                text(174, 144, 388, tr("cropOnStart"), 13);
            } else {
                text(174, 144, 388, cropSummary(cfg["Crop"]), 13);
            }
            drawRegions(c, form, editHud);
            if (undo.enabled() != (editHud.active && !editHud.past.empty())) {
                undo.enabled(editHud.active && !editHud.past.empty());
            }
            if (redo.enabled() != (editHud.active && !editHud.future.empty())) {
                redo.enabled(editHud.active && !editHud.future.empty());
            }
            text(450, 220, 70, std::to_string(editHud.areas.size()) + " / 16");
        } else if (section == 3) {
            text(460, 623, 166, tr("opacity") + "  " + std::to_string(alpha.value()));
            auto *sampleSource = &history.samples;
            if (history.paused) {
                sampleSource = &history.frozen;
            }
            auto &samples = *sampleSource;
            int first = 2 * std::max(0, series.value());
            double maximum = 1;
            if (first == 4) {
                maximum = 100;
            }
            for (auto &s : samples) {
                for (int i = 0; i < 2; ++i) {
                    maximum = std::max(maximum, std::ceil(s.values[first + i]));
                }
            }
            for (int y = 204; y <= 336; y += 33) {
                c.draw_line({40, y}, {832, y}, border);
            }
            if (samples.empty()) {
                text(56, 260, 620, tr("chartHint"), 16);
            } else {
                for (int i = 0; i < 2; ++i) {
                    std::optional<ui::Point> previous;
                    for (auto &s : samples) {
                        double v = s.values[first + i];
                        if (!std::isfinite(v)) {
                            previous.reset();
                            continue;
                        }
                        double seconds = std::chrono::duration<double>(samples.back().time - s.time).count();
                        ui::Point p{832 - int(792 * seconds / 60), 336 - int(132 * v / maximum)};
                        if (previous) {
                            auto lineColor = accent;
                            if (i) {
                                lineColor = ui::Color{224, 115, 22};
                            }
                            c.draw_line(*previous, p, lineColor);
                        }
                        previous = p;
                    }
                }
                auto label = tr("chartRange");
                label.replace(label.find("{0}"), 3, std::to_string(int(maximum)));
                label.replace(label.find("{1}"), 3, std::to_string(samples.size()));
                text(40, 350, 792, label, 13);
            }
        }
    });
    // NinaUI creates widgets visible. Register each page once before showing
    // the window so the same layout owns placement and visibility.
    for (int id : order) {
        page(id);
    }
    page(0);
    styleInput(presetChoice, dark);
    styleInput(foreground, dark);
    apply(settings());
    reload();
    try {
        if (!smoke && !migrateProfiles(dir)) {
            showInfo(tr("badProfile"));
        }
    } catch (...) {
        showInfo(tr("badProfile"));
    }
    listProfiles({});
    if (!smoke && appSettings.value("LosslessEnabled", Json(false)) == true) {
        checkLsfg(true);
    }
    if (!smoke) {
        load();
    }
    std::set<DWORD> observed;
    uint64_t auxiliaryTimer = 0;
    if (!smoke) {
        auxiliaryTimer = ui::start_timer(3000, [&] {
            if (!win.valid() || picking || editor || running || checkingLsfg || files.size() < 2) {
                return;
            }
            std::set<DWORD> active;
            std::map<DWORD, fs::path> programs;
            Json list;
            bool draft = executionImplementationStandard(implementationStandard) == 2147483647;
            if (!draft) {
                bindings.clear();
            }
            int selected = profiles->value();
            for (int index = 0; index < int(files.size()); ++index) {
                // Try the selected binding first, then the remaining names in order.
                int i = index;
                if (index == 0) {
                    i = selected;
                }
                if (i <= 0 || i >= int(files.size()) || (index && index == selected)) {
                    continue;
                }
                Json profile;
                try {
                    if (draft) {
                        const auto &path = files[i];
                        std::error_code ec;
                        auto modified = fs::last_write_time(path, ec);
                        if (ec) {
                            bindings.erase(path);
                            profile = gameProfile(path);
                        } else {
                            auto size = fs::file_size(path);
                            auto it = bindings.find(path);
                            if (it != bindings.end() && it->second.modified == modified && it->second.size == size) {
                                profile = it->second.match;
                            } else {
                                profile = gameProfile(path);
                                bindings[path] = {modified, size, {{"AutoStart", profile.at("AutoStart")},
                                                                   {"ProcessName", profile.at("ProcessName")},
                                                                   {"Executable", profile.at("Executable")}}};
                            }
                        }
                    } else {
                        profile = gameProfile(files[i]);
                    }
                } catch (...) {
                    bindings.erase(files[i]);
                    continue;
                }
                if (profile["AutoStart"] != true || profile["ProcessName"] == "") {
                    continue;
                }
                if (list.is_null()) {
                    list = listTargets();
                }
                for (auto &item : list) {
                    DWORD pid = item.at("pid");
                    if (draft) {
                        auto [it, inserted] = programs.try_emplace(pid);
                        if (inserted) {
                            it->second = program(pid);
                        }
                        if (!matchesProgram(profile, it->second)) {
                            continue;
                        }
                        if (!observed.contains(pid)) {
                            try {
                                profile = gameProfile(files[i]);
                            } catch (...) {
                                bindings.erase(files[i]);
                                break;
                            }
                            if (profile["AutoStart"] != true || !matchesProgram(profile, it->second)) {
                                bindings.erase(files[i]);
                                break;
                            }
                        }
                    } else if (!matchesProgram(profile, program(pid))) {
                        continue;
                    }
                    active.insert(pid);
                    if (!observed.insert(pid).second) {
                        continue;
                    }
                    reload();
                    int match = 0;
                    for (int j = 0; j < int(targets.size()); ++j) {
                        if (targets[j]["pid"] != pid) {
                            continue;
                        }
                        if (!match) {
                            match = j + 1;
                        }
                        if (profile["WindowKey"] == titleKey(targets[j]["title"])) {
                            match = j + 1;
                            break;
                        }
                    }
                    if (!match) {
                        observed.erase(pid);
                        continue;
                    }
                    if (!saveDefault(true)) {
                        return;
                    }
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
    }
    int iconDate = 0;
    auto timer = ui::start_timer(100, [&, sample = 0, nextThemeCheck = ULONGLONG(0)]() mutable {
        if (!win.valid() || picking) {
            return;
        }
        flushStandard();
        finishLsfg();
        if (changingPriority.valid() &&
            changingPriority.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
            DWORD code = ERROR_GEN_FAILURE;
            try {
                code = changingPriority.get();
            } catch (...) {
                code = ERROR_GEN_FAILURE;
            }
            if (code == ERROR_CANCELLED) {
                priorityNotice = tr("gpuPriorityCancelled");
            } else if (code) {
                priorityNotice = tr("gpuPriorityFailed") + std::format(" (0x{:08X})", code);
            } else if (restoringPriority) {
                originalPriority.reset();
            } else if (!originalPriority) {
                originalPriority = previousPriority;
            }
            if (executionImplementationStandard(implementationStandard) == 2147483647 && !code && !restoringPriority) {
                persistDraftField("GpuPriorityLevel", priorityLevel.value());
            }
            priority.checked(originalPriority.has_value()).enabled(true);
            priorityLevel.enabled(true);
            if (section == 2) {
                layout();
                form.redraw();
            }
        }
        if (executionImplementationStandard(implementationStandard) == 2147483647) {
            auto now = GetTickCount64();
            if (now >= nextThemeCheck) {
                nextThemeCheck = now + 1000;
                if (!themeIndex && dark != ui::dark_theme()) {
                    applyTheme(0);
                }
                if (section == 6) {
                    SYSTEMTIME day{};
                    GetLocalTime(&day);
                    int date = 100 * day.wMonth + day.wDay;
                    if (date != iconDate) {
                        iconDate = date;
                        showAppIcon(form, true, appIconX(), iconY, iconSize(), dark);
                    }
                }
            }
        } else if (!themeIndex && dark != ui::dark_theme()) {
            applyTheme(0);
        }
        if (editor) {
            hotkeys.pending = 0;
            std::string error;
            Json previousCrop = cfg["Crop"];
            if (pollCrop(editor, cfg["Crop"], error)) {
                win.enabled(true);
                cropChanged();
                auto message = tr("ready");
                message.replace(message.find("{0}"), 3, std::to_string(targets.size()));
                if (error.empty()) {
                    showInfo(message);
                    if (executionImplementationStandard(implementationStandard) == 2147483647 && previousCrop != cfg["Crop"]) {
                        persistDraftField("Crop", cfg["Crop"]);
                    }
                } else {
                    showInfo(error);
                }
            }
            return;
        }
        if (++sample == 3) {
            sample = 0;
            saveDefault(false);
        }
        unsigned actions = std::exchange(hotkeys.pending, 0u);
        if (actions & 1) {
            toggle(false, &hotkeys.foreground);
        }
        if (actions & 2) {
            pauseResume();
        }
        if ((actions & 4) && running && !deadline) {
            command(host, {{"command", "toggle_osd"}});
        }
        if (executionImplementationStandard(implementationStandard) == 2147483647 && (actions & 8)) {
            if (running || !hotkeys.autoGrabExternal) {
                toggle(false, nullptr, true);
            } else {
                toggle(false, &hotkeys.autoGrabForeground, true);
            }
        }
        tick();
        if (probePid) {
            auto state = status(host);
            state["lsfgReady"] = hasLsfg;
            state["lsfg4Ready"] = hasLsfg4;
            state["lsfgChecking"] = checkingLsfg;
            state["lsfgStatus"] = lsStatus;
            state["hidden"] = host.hide.load();
            state["active"] = running;
            if (!running && profiles->value() >= 0) {
                auto &path = files.at(profiles->value());
                try {
                    if (fs::exists(path)) {
                        state["saved"] = readProfile(path);
                    }
                } catch (...) {
                    state["profileError"] = true;
                }
            }
            std::cout << state.dump() << std::endl;
        }
    });
    resizeMain(win, form, nav.back());
    auto revealStartup = [&] {
        form.show();
        bool hiddenStartup = false;
        if (executionImplementationStandard(implementationStandard) == 2147483647 && startup && !smoke && !probePid) {
            hiddenStartup = tray.hide();
            if (!hiddenStartup) {
                showInfo(tr("trayFailed"));
            }
        }
        if (!hiddenStartup) {
            win.show();
        }
        if (!hiddenStartup && !smoke && !appSettings.contains("LosslessEnabled") &&
            (!probePid || GetEnvironmentVariableW(L"CHIHAYA_PROBE_LSFG", nullptr, 0))) {
            askLsfg();
        }
    };
    std::optional<ui::Window> finalNotice;
    std::optional<ui::Label> finalBody;
    std::optional<ui::Button> finalOk;
    if (!smoke && !probePid && appSettings.value("FinalNoticeVersion", Json(nullptr)) != std::string(releaseVersion)) {
        picking = true;
        finalNotice.emplace(ui::WindowOptions{tr("finalNoticeTitle"), {680, 240}, false});
        finalBody.emplace(*finalNotice, tr("finalNoticeBody"));
        finalBody->position(24, 52).size(632, 116);
        finalOk.emplace(*finalNotice, tr("finalNoticeOk"));
        auto acknowledge = [&] {
            if (!picking) {
                return;
            }
            savePreference("FinalNoticeVersion", std::string(releaseVersion));
            picking = false;
            tray.restoreTo(nullptr);
            finalNotice->hide();
            revealStartup();
        };
        finalOk->position(532, 188).size(124, 32).on_click(acknowledge);
        finalNotice->on_close(acknowledge);
        tray.restoreTo(&*finalNotice);
        finalNotice->show();
    } else {
        revealStartup();
    }
    if (smoke) {
        auxiliaryTimer = ui::start_timer(500, [&, step = 0]() mutable {
            if (step == 0) {
                win.show();
                applyTheme(2);
            } else if (step < 4) {
                page(step);
                apply(preset(cfg, step, implementationStandard));
            } else if (step == 4) {
                wchar_t path[MAX_PATH]{};
                auto n = GetEnvironmentVariableW(L"CHIHAYA_TEST_IMAGE", path, MAX_PATH);
                if (n && n < MAX_PATH) {
                    editHud.reference = utf8(path);
                }
                page(4);
                beginRegion(editHud, {465, 350});
                moveRegion(editHud, {45, 258}, false);
                editHud.step(false);
                if (!editHud.areas.empty()) {
                    throw std::runtime_error("HUD undo");
                }
                editHud.step(true);
                if (editHud.areas.size() != 1) {
                    throw std::runtime_error(std::format("HUD {} {} {} {} {} {}", editHud.active, editHud.x, editHud.y,
                                                         editHud.tx, editHud.ty, editHud.areas.size()));
                }
            } else if (step == 5) {
                page(5);
            } else if (step == 6) {
                if (chinese) {
                    translate(Locale::en);
                } else {
                    translate(Locale::zh_CN);
                }
                page(6);
            } else if (step == 7) {
                if (GetEnvironmentVariableW(L"CHIHAYA_TEST_BADGE", nullptr, 0)) {
                    onBadge();
                } else {
                    showLicenses();
                }
                if (!licenses || !licenses->visible()) {
                    throw std::runtime_error("licenses");
                }
            } else if (step == 8) {
                closeLicenses();
                applyTheme(1);
                page(7);
            } else if (step == 9) {
                page(0);
                reload();
                apply(preset(cfg, 0, implementationStandard));
            } else {
                app.quit();
            }
            ++step;
        });
    }
    int result = app.run();
    cancelCheck.request_stop();
    if (auxiliaryTimer) {
        ui::stop_timer(auxiliaryTimer);
    }
    ui::stop_timer(timer);
    ui::stop_timer(previewTimer);
    return result;
}
} // namespace chihaya

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR args, int) {
    constexpr std::wstring_view lsPrefix = L"--lsfg-host ";
    // WGC's free-threaded frame pool may hand off releases to the process MTA.
    // Hold the MTA until the preview and all workers have been destroyed.
    struct CaptureRuntime {
        CO_MTA_USAGE_COOKIE cookie{};
        ~CaptureRuntime() {
            if (cookie) {
                CoDecrementMTAUsage(cookie);
            }
        }
    } runtime;
    if (FAILED(CoIncrementMTAUsage(&runtime.cookie))) {
        return 1;
    }
    using namespace chihaya;
    std::wstring_view mode(args);
#ifdef CHI_PREVIEW_BUILD
    if (mode == L"--chihaya-cuda") {
        return chihayaCudaHost();
    }
#endif
    constexpr std::wstring_view boostPrefix = L"--boost-renderer ";
    if (mode.starts_with(boostPrefix)) {
        return boostRenderer(mode.substr(boostPrefix.size()));
    }
    if (mode == L"--boost-renderer") {
        return 1;
    }
    if (mode.starts_with(lsPrefix)) {
        return lsfgHost(mode.substr(lsPrefix.size()));
    }
    try {
        if (mode == L"--standards") {
            std::cout << Json{{"default", defaultImplementationStandard()},
                              {"program_version", std::string(programVersion)},
                              {"latest_release", releaseStandard},
                              {"draft_frayxel", "0.8.1"},
                              {"standards", Json::array({
                                  {{"id", 100}, {"release", "0.1.0"}, {"fluxscale", "0.2.4"}, {"available", false}},
                                  {{"id", 101}, {"release", "0.1.1"}, {"fluxscale", "0.2.8"}, {"available", false}},
                                  {{"id", 102}, {"release", "0.1.2"}, {"fluxscale", "0.2.9"}, {"available", true}},
                                  {{"id", 103}, {"release", "0.1.3"}, {"fluxscale", "0.2.9"}, {"available", true}},
                                  {{"id", 104}, {"release", "0.1.4-last"}, {"execution", 2147483647}, {"fluxscale", "latest"}, {"available", true}},
                                  {{"id", draftStandard}, {"release", "preview"}, {"fluxscale", "latest"}, {"available", true}}
                              })}}.dump() << std::endl;
            return 0;
        }
        if (mode == L"--engine") {
            return engineMain();
        }
        if (mode == L"--ui-probe") {
            // Only the isolated runner may persist and reopen test profiles.
            auto root = fs::current_path();
            if (!root.filename().native().starts_with(L"ChihayaUi-") ||
                !fs::equivalent(root.parent_path(), fs::temp_directory_path()) ||
                GetFileType(GetStdHandle(STD_INPUT_HANDLE)) != FILE_TYPE_PIPE ||
                GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_PIPE) {
                return 62;
            }
            DWORD pid = 0;
            if (!(std::cin >> pid) || !pid) {
                return 62;
            }
            return mainWindow(false, pid);
        }
        if (mode == L"--settings-probe") {
            return settingsProbe();
        }
#ifdef CHI_PREVIEW_BUILD
        if (mode == L"--chihaya-convolution-build-probe") {
            return chihayaConvolutionBuildProbe();
        }
        if (mode == L"--chihaya-pipeline-selection-probe") {
            return chihayaPipelineSelectionProbe();
        }
        if (mode == L"--chihaya-integration-probe") {
            return chihayaIntegrationProbe();
        }
        if (mode == L"--chihaya-inactive-filter-probe") {
            return chihayaInactiveFilterProbe();
        }
        if (mode == L"--chihaya-review-probe") {
            return chihayaReviewProbe();
        }
        if (mode == L"--chihaya-galaxy-review-probe") {
            return chihayaGalaxyReviewProbe();
        }
        if (mode == L"--chihaya-resources-probe") {
            Json q;
            std::cin >> q;
            return chihayaResourcesProbe(q.at("root").get<std::string>());
        }
        if (mode == L"--chihaya-cuda-convolution-probe") {
            return chihayaCudaConvolutionProbe();
        }
        if (mode == L"--chihaya-inactive-sr-probe") {
            return chihayaInactiveSrProbe();
        }
        if (mode == L"--chihaya-ui-contract-probe") {
            int result = chihayaStatusContractProbe();
            if (result) {
                return result;
            }
            result = chihayaEffectiveRequestProbe();
            if (result) {
                return result;
            }
#ifdef CHI_VULKAN
            return chihayaVulkanLayoutProbe();
#else
            return 0;
#endif
        }
        if (mode == L"--chihaya-interop-probe") {
            Json q;
            std::cin >> q;
            return chihayaInteropProbe(q);
        }
#endif
        if (mode == L"--lsfg-check") {
            fs::path library;
            bool supports4{};
            int code = verifyLossless(library, supports4);
            std::cout << Json{{"status", lsfgMessage(code)}, {"lsfg4", supports4}}.dump() << std::endl;
            return code;
        }
        if (mode == L"--sample-preview") {
            return samplePreview();
        }
        constexpr std::wstring_view activity = L"--lsfg-activity ";
        if (mode.starts_with(activity)) {
            auto pid = std::stoul(std::wstring(mode.substr(activity.size())));
            std::cout << losslessActivity(pid).dump() << std::endl;
            return 0;
        }
        if (mode == L"--self-test") {
            return testCore();
        }
        if (mode == L"--quality-rife426") {
            return testRife426Quality();
        }
        if (mode == L"--quality-lite-co8") {
            return testConvolutionCandidate();
        }
        if (mode == L"--quality-lite-spatial") {
            return testConvolutionCandidate(1);
        }
        if (mode == L"--quality-base-x8") {
            return testConvolutionCandidate(2);
        }
        if (mode == L"--quality-lite-enhanced") {
            return testConvolutionCandidate(3);
        }
        if (mode == L"--quality-lite-dx12") {
            return testConvolutionCandidate(4);
        }
        if (mode == L"--quality-base-direct-lds") {
            return testConvolutionCandidate(5);
        }
        if (mode == L"--quality-base-direct-lds-2d") {
            return testConvolutionCandidate(6);
        }
        if (mode == L"--quality-base-direct-lds-rows") {
            return testConvolutionCandidate(7);
        }
        if (mode == L"--quality-pro-direct-lds-2d") {
            return testConvolutionCandidate(8);
        }
        if (mode == L"--quality-fray-standard-ring3") {
            return testFrayxelStandardRing();
        }
        if (mode == L"--quality-fray-standard-anchor") {
            return testFrayxelStandardRing(true);
        }
        if (mode == L"--quality-fray-performance-anchor") {
            return testFrayxelStandardRing(true, true);
        }
        if (mode == L"--quality-rife426-scene") {
            return testRife426Quality(1);
        }
        if (mode == L"--quality-rife426-scene-rounding") {
            return testRife426Quality(2);
        }
        if (mode == L"--model-test") {
            return testModels();
        }
        if (mode == L"--fsr3-test" || mode == L"--fsr3-test-low") {
            return testFsr3(mode.ends_with(L"-low"));
        }
        return mainWindow(mode == L"--smoke", 0, mode == L"--startup-tray");
    } catch (const std::exception &e) {
        OutputDebugStringA(e.what());
        if (mode == L"--quality-pro-direct-lds-2d" || mode == L"--quality-base-direct-lds-rows" ||
            mode == L"--quality-base-direct-lds-2d" ||
            mode == L"--quality-base-direct-lds" ||
            mode == L"--quality-lite-dx12" ||
            mode == L"--quality-lite-enhanced" || mode == L"--quality-base-x8" ||
            mode == L"--quality-lite-spatial" || mode == L"--quality-lite-co8" ||
            mode == L"--quality-fray-performance-anchor" ||
            mode == L"--quality-fray-standard-anchor" || mode == L"--quality-fray-standard-ring3" ||
            mode == L"--quality-rife426" || mode == L"--quality-rife426-scene" ||
            mode == L"--quality-rife426-scene-rounding") {
            fprintf(stderr, "%s\n", e.what());
        }
        if (mode == L"--smoke" || mode == L"--self-test" || mode == L"--model-test" ||
            mode.starts_with(L"--fsr3-test")) {
            fprintf(stderr, "%s\n", e.what());
        }
        return 1;
    }
}
