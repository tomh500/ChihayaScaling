// C++ port of FluxScale UI/engine options and adaptive scheduling. See NOTICE.txt.
#include "pch.h"
#include "Settings.h"
#include <fstream>
#include <numeric>
#include <regex>
#pragma warning(push)
#pragma warning(disable : 4251 4275)
#include <yaml-cpp/yaml.h>
#pragma warning(pop)

namespace chihaya {
namespace {
bool between(const Json &n, int min, int max) {
    return n.is_number_integer() && n >= min && n <= max;
}
bool validRect(const Json &r) {
    if (!r.is_array() || r.size() != 4) {
        return false;
    }
    for (auto &v : r) {
        if (!between(v, 0, 10000)) {
            return false;
        }
    }
    return r[0] < r[2] && r[1] < r[3];
}
void require(bool ok) {
    if (!ok) {
        throw std::runtime_error("badProfile");
    }
}
} // namespace

CropRect resolveCrop(const Json &crop, int w, int h) {
    if (!validRect(crop) || w <= 0 || h <= 0) {
        return {0, 0, w, h};
    }
    auto axis = [](int a, int b, int size) {
        int first = MulDiv(a, size, 10000), end = MulDiv(b, size, 10000);
        int minimum = std::min(64, size);
        // Preserve the centre when a profile is reused at a lower resolution.
        if (end - first < minimum) {
            first = std::clamp((first + end) / 2 - minimum / 2, 0, size - minimum);
            end = first + minimum;
        }
        return std::pair{first, end - first};
    };
    auto [x, width] = axis(crop[0], crop[2], w);
    auto [y, height] = axis(crop[1], crop[3], h);
    return {x, y, width, height};
}

Json settings(const Json &profile) {
    require(profile.is_object());
    auto s = defaultSettings;
    s.update(profile);
    for (auto &[key, def] : defaultSettings.items()) {
        auto &v = s.at(key);
        if (def.is_boolean()) {
            require(v.is_boolean());
        }
        if (def.is_number_integer()) {
            require(between(v, INT_MIN, INT_MAX));
        }
        if ((def.is_null() || def.is_string()) && key != "Rows" && key != "Regions" && key != "Crop") {
            require(v.is_string() || v.is_null());
        }
    }
    for (auto [key, lo, hi] : settingRanges) {
        require(between(s[key], lo, hi));
    }
    if (s["FrameEngine"] == 2) {
        s["FrameEngine"] = 1;
        s["FxVersion"] = 1;
    }
    require(s["Renderer"] == "auto" || s["Renderer"] == "dx12" || s["Renderer"] == "dx11-enhanced" ||
            s["Renderer"] == "dx11" || s["Renderer"] == "vulkan");
    if (s["Cursor"] == true) {
        s["Independent"] = false;
    }
    if (s["Renderer"] == "auto" && s["Backend"] == 1) {
        s["Renderer"] = "vulkan";
    }
    s["Backend"] = int(s["Renderer"] == "vulkan");
    if (!s["GpuId"].is_null()) {
        static const std::regex gpu("([a-f0-9]{4,8}:[a-f0-9]{4,8}(#[1-9][0-9]*)?|luid:[a-f0-9]{16})");
        require(std::regex_match(s["GpuId"].get<std::string>(), gpu));
    }
    auto &rows = s["Rows"];
    require(rows.is_null() || (rows.is_array() && rows.size() <= 4));
    for (auto &row : rows) {
        require(between(row, 0, 7));
    }
    auto &regions = s["Regions"];
    require(regions.is_null() || (regions.is_array() && regions.size() <= 16));
    for (auto &r : regions) {
        require(validRect(r));
    }
    require(s["Crop"].is_null() || validRect(s["Crop"]));
    if (s["Crop"] == Json{0, 0, 10000, 10000}) {
        s["Crop"] = nullptr;
    }
    if (s["Filter"] == -1) {
        s["Filter"] = 1;
        if (s["Nearest"] == true) {
            s["Filter"] = 2;
        } else if (s["Sharp"] == true) {
            s["Filter"] = 0;
        }
    }
    s["Nearest"] = s["Filter"] == 2;
    s["Sharp"] = s["Filter"] == 0;
    return s;
}

Json preset(Json s, int index, int standard) {
    standard = executionImplementationStandard(standard);
    s["CustomPreset"] = false;
    // Only overwrite fields reset by Appearance.LoadPreset.
    for (auto key : {"Full",         "SuperResolutionEnabled",
                     "Generate",     "FrameEngine",
                     "RenderPath",   "LinearTime",
                     "MotionPasses", "RepairMode",
                     "Smart",        "FollowRefresh",
                     "SceneGuard",   "Warp",
                     "MiddleWarp",   "Ratio",
                     "BlendMode",    "HudPin",
                     "Trajectory",   "Cursor",
                     "Independent",  "AnchorMode",
                     "Crosswind",    "Vernier",
                     "NativeHdr",    "Ladder",
                     "Warmup",       "SlicePair",
                     "EvenSource",   "HalfFast",
                     "AutoSpread",   "Arrival"}) {
        s[key] = defaultSettings.at(key);
    }
    require(index >= 0 && index < 4);
    auto p = settingPresets[index];
    if (index == 0) {
        s.update({{"FrameEngine", 1}, {"FxMode", 0}, {"FxVersion", 0}});
        if (standard == 2147483647) {
            s["FxVersion"] = 3;
        }
    } else if (index == 3) {
        s.update({{"FrameEngine", 4}, {"RifeModel", 0}});
    }
    s.update({{"FrameModel", p.model},
              {"Fsr3Upscale", false},
              {"Fsr3Generate", false},
              {"MotionSize", p.size},
              {"Mode", p.mode},
              {"Target", p.target},
              {"Fast", index != 2},
              {"Responsive", index == 0},
              {"Latency", p.latency},
              {"Depth", p.depth},
              {"Sync", p.sync},
              {"Filter", p.filter},
              {"Strength", p.strength},
              {"HudPin", index != 3},
              {"Trajectory", int(index == 3)}});
    return settings(s);
}

Json request(const Json &profile, int standard) {
    standard = executionImplementationStandard(standard);
    auto s = settings(profile);
    auto releaseRt = [&] {
        if (s["FrameEngine"] == 5) {
            s["FrameEngine"] = 0;
        } else if (s["FrameEngine"] == 6) {
            s["FrameEngine"] = 0;
        } else if (s["FrameEngine"] == 7) {
            s["FrameEngine"] = 0;
        } else if (s["FrameEngine"] == 8) {
            s["FrameEngine"] = 0;
        }
    };
    if (standard == 100) {
        releaseRt();
    } else if (standard == 101) {
        releaseRt();
    } else if (standard == 102) {
        releaseRt();
    } else if (standard == 103) {
        releaseRt();
    }
    if (standard != 2147483647 && s["FxVersion"] == 3) {
        s["FxVersion"] = 0;
    }
    // Frayxel 单独选择插帧引擎，FrameModel 留给已有模型。限制只在本次请求的副本上生效。
    bool fx = s["Generate"] == true && s["FrameEngine"] == 1 && s["Fsr3Generate"] != true;
    bool flux = s["FrameEngine"] == 3 && s["Fsr3Generate"] != true;
    bool rife = s["Generate"] == true && s["FrameEngine"] == 4 && s["Fsr3Generate"] != true;
    bool ai = fx && s["FxVersion"] == 2;
    bool dx11 = fx && (ai || s["FxBackend"] == 1);
    // 切到独立的引擎时保留用户存档的 LS 选择，仅在发给本次会话的副本里清除。
    if ((fx || s["Fsr3Generate"] == true) && s["FrameModel"] >= firstLsfg) {
        s["FrameModel"] = 1;
    }
    if (s["Fsr3Upscale"] == true) {
        s["Filter"] = 1;
    }
    const char *engine = "flyhigh";
    if (fx) {
        engine = "frayxel";
        bool vk = !ai && s["FxBackend"] == 2;
        if (vk) {
            s["Renderer"] = "vulkan";
        } else {
            s["Renderer"] = "dx12";
        }
        s["Backend"] = int(vk);
        s["Mode"] = 0;
        if (!ai && s["FxMode"] == 5) {
            s["Mode"] = 1;
        }
        for (auto key : {"Warp", "Autotune", "Smart"}) {
            s[key] = false;
        }
        if (ai || s["FxMode"] != 5) {
            s["FollowRefresh"] = false;
        }
        if (ai) {
            s["Hdr"] = false;
        }
        // 新 SDK 原生 HDR 显式选择后才生效，缺省仍沿用旧会话的 SDR 行为。
        if (s["NativeHdr"] != true) {
            s["Hdr"] = false;
        }
    }
    if (rife) {
        for (auto key : {"Hdr", "Warp", "Autotune", "Smart"}) {
            s[key] = false;
        }
        if (s["Mode"] == 4) {
            s["Mode"] = 1;
        }
    }
    int mode = s["Mode"], sync = s["Sync"];
    int filter = 1;
    double sharpness = 0;
    if (s["SuperResolutionEnabled"] == true) {
        filter = s["Filter"];
        sharpness = s["Strength"].get<int>() / 100.;
    }
    int factor = 2;
    if (mode == 2 || mode == 3) {
        factor = mode + 1;
    }
    if (fx && !ai) {
        factor = s["FxMode"].get<int>() + 2;
        if (mode == 1) {
            factor = 6;
        }
    }
    bool dxgi = s["Dxgi"];
    auto pick = [&](const char *key, Json choices) {
        return choices.at(s[key].get<size_t>());
    };
    auto flag = [&](const char *key) {
        return pick(key, {nullptr, true, false});
    };
    Json gpu = s["GpuId"];
    if (gpu.is_null()) {
        gpu = pick("Gpu", {nullptr, "high-performance", "low-power"});
    }
    // DLL 自行捕获和呈现。仅在请求副本中解除本地 Vulkan 限制，保留切回时的偏好。
    auto model = pick("FrameModel", {"flyhighfg", "flyhighfg2", "flyhighfg2s", "lsfg", "lsfg2", "lsfg1", "lsfg4"});
    if (flux) {
        engine = "fluxscale";
        model = pick("FluxModel", {"fsfg-base", "fsfg-lite", "fsfg-pro"});
    } else if (rife) {
        engine = "rife";
        model = pick("RifeModel", {"rife-v4.22-lite", "rife-v4.26"});
    }
    bool rt = false;
    if (standard == 2147483647) {
        if (s["FrameEngine"] == 5) {
            engine = "chihaya";
            model = "Chihaya-sq";
            rt = true;
        } else if (s["FrameEngine"] == 6) {
            engine = "chihaya";
            model = "Chihaya-lemoe";
            rt = true;
        } else if (s["FrameEngine"] == 7) {
            engine = "chihaya";
            model = "Chihaya-yaoxi";
            rt = true;
        } else if (s["FrameEngine"] == 8) {
            engine = "chihaya";
            model = "Chihaya-tsuki";
            rt = true;
        }
    }
    bool lsScale = lsFilter(filter);
    if (standard == 2147483647) {
        if (rt && s["Generate"] == true && s["SuperResolutionEnabled"] == true) {
            lsScale = false;
        }
    }
    if (!fx && (lsScale || (s["Generate"] == true && isLsfg(model.get<std::string>())))) {
        s["Renderer"] = "auto";
        s["Backend"] = 0;
    }
    bool hdr = !dxgi && s["Backend"] == 0 && s["Hdr"] == true;
    Json captureGpu = s["CaptureCard"];
    if (dxgi) {
        captureGpu = 1;
    }
    Json result = {{"command", "start"},
                   {"renderer", s["Renderer"]},
                   {"backend", pick("Backend", {"dx12", "vulkan"})},
                   {"autotune", s["Autotune"]},
                   {"dxgi", dxgi},
                   {"crop", s["Crop"]},
                   {"hdr", hdr},
                   {"screen", s["Screen"]},
                   {"osd", s["Osd"]},
                   {"osd_rows", s["Rows"]},
                   {"static_hud", s["StaticHud"]},
                   {"corner", s["Corner"]},
                   {"color", s["Color"]},
                   {"font", s["Font"]},
                   {"opacity", s["Alpha"]},
                   {"filter", filter},
                   {"strength", sharpness},
                   {"warp_strength", s["WarpStrength"].get<int>() / 100.},
                   {"responsive", s["Responsive"]},
                   {"nearest", filter == 2},
                   {"sharp", filter == 0},
                   {"factor", factor},
                   {"warp", s["Warp"]},
                   {"fov", s["Fov"]},
                   {"pacer", mode == 4},
                   {"fg", s["Generate"]},
                   {"fg_engine", engine},
                   {"fx_ai", ai},
                   {"fx_dx11", dx11},
                   {"fx_performance", fx && s["FxVersion"] == 1},
                   {"fx_wide", fx && !ai && s["FxWide"] == true},
                   {"fx_pixel", dx11 && !ai && mode != 1 && !hdr && s["FxPixel"] == true},
                   {"full", s["Full"]},
                   {"adaptive", mode == 1},
                   {"model", model},
                   {"internal", pick("MotionSize", {0, 2, 360, 480, 600, 800, 1, 288, 240, 192})},
                   {"blend", pick("BlendMode", {"fh_v1", "soft", "decisive"})},
                   {"fast_render", flag("RenderPath")},
                   {"linear", flag("LinearTime")},
                   {"anchor", pick("AnchorMode", {"auto", "hold", "contours", "off"})},
                   {"crosswind", s["Crosswind"]},
                   {"vernier", s["Vernier"]},
                   {"native_hdr", s["NativeHdr"]},
                   {"ladder", s["Ladder"]},
                   {"warmup", s["Warmup"]},
                   {"slice_pair", s["SlicePair"]},
                   {"even_source", s["EvenSource"]},
                   {"half_fast", s["HalfFast"]},
                   {"auto_spread", s["AutoSpread"]},
                   {"arrival", s["Arrival"]},
                   {"passes", s["MotionPasses"].get<int>() - 1},
                   {"repair", s["RepairMode"].get<int>() - 1},
                   {"scene", s["SceneGuard"]},
                   {"smart", s["Smart"]},
                   {"follow_refresh", s["FollowRefresh"]},
                   {"regions", s["Regions"]},
                   {"pin", s["HudPin"]},
                   {"middles", s["MiddleWarp"]},
                   {"contrail", pick("Trajectory", {"mouse", "on", "off"})},
                   {"target", s["Target"]},
                   {"fast", s["Fast"]},
                   {"ratio", pick("Ratio", {0, 1, 1.5, 2, -1})},
                   {"vrr", sync == 2},
                   {"nosync", sync == 1},
                   {"latency", s["Latency"]},
                   {"queue", s["Depth"]},
                   {"gpu", gpu},
                   {"capture_gpu", captureGpu},
                   {"transfer", s["Transfer"]},
                   {"transfer_size", s["TransferLimit"]},
                   {"gpu_fallback", s["FallbackEnabled"]},
                   {"independent", (!dxgi || s["Full"] == true) && s["Independent"] == true},
                   {"cursor_scale", s["PointerScale"].get<int>() / 100.},
                   {"clip", s["Clip"]},
                   {"cursor", s["Cursor"]},
                   {"show", s["Show"]}};
    // 独立字段保留已有滤镜与模型编号，旧配置的协议结果不增加新键。
    if (s["SuperResolutionEnabled"] == true && s["Fsr3Upscale"] == true) {
        result["fsr3_upscale"] = true;
    }
    if (s["Generate"] == true && s["Fsr3Generate"] == true) {
        result["fsr3_generate"] = true;
    }
    if (standard == 2147483647 && fx && s["FxVersion"] == 3) {
        result["fx_balanced"] = true;
        result["fx_pixel"] = false;
    }
    if (standard == 2147483647 && rt) {
        result["chihaya_graph"] = s.value("ChihayaGraph", "");
        result["chihaya_sr_weights"] = s.value("ChihayaSrWeights", "base");
        if (s.contains("ChihayaConvolution")) {
            result["chihaya_convolution"] = s.at("ChihayaConvolution");
        }
        if (s.contains("ChihayaPipeline")) {
            result["chihaya_pipeline"] = s.at("ChihayaPipeline");
        }
        result["chihaya_scale"] = 1;
        if (s["Generate"] == true && s["SuperResolutionEnabled"] == true) {
            result["chihaya_scale"] = 2;
        }
        if (s["Generate"] == true) {
            // 只清理实际 CUDA 会话的选项，纯缩放仍使用玩家所选滤镜和 HDR。
            result["hdr"] = false;
            result["native_hdr"] = false;
            result["adaptive"] = false;
            result["pacer"] = false;
            result["autotune"] = false;
            result["warmup"] = false;
            result["smart"] = false;
            result["internal"] = 0;
            result["warp"] = false;
            result["fsr3_upscale"] = false;
            result["fsr3_generate"] = false;
            if (result["factor"] != 2 && result["factor"] != 4) {
                result["factor"] = 2;
            }
            if (result["chihaya_scale"] == 2) {
                result["filter"] = 1;
                result["sharp"] = false;
                result["nearest"] = false;
            }
        }
    }
    return result;
}

namespace {
void emitYaml(YAML::Emitter &out, const Json &value) {
    if (value.is_object()) {
        out << YAML::Block << YAML::BeginMap;
        for (auto &[key, child] : value.items()) {
            out << YAML::Key;
            if (key.empty() || key.front() < 'A' || key.front() > 'Z' ||
                key.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz") != key.npos) {
                out << YAML::DoubleQuoted;
            }
            out << key << YAML::Value;
            emitYaml(out, child);
        }
        out << YAML::EndMap;
    } else if (value.is_array()) {
        out << YAML::Block << YAML::BeginSeq;
        for (auto &child : value) {
            emitYaml(out, child);
        }
        out << YAML::EndSeq;
    } else if (value.is_string()) {
        out << YAML::DoubleQuoted << value.get_ref<const std::string &>();
    } else if (value.is_null()) {
        out << YAML::Null;
    } else {
        out << value.dump();
    }
}

// Aliases may refer to a large subtree, or even back to an ancestor.
Json decodeYaml(const YAML::Node &n, size_t &budget, unsigned depth = 0) {
    require(depth <= 24 && budget >= 1 + n.Scalar().size());
    budget -= 1 + n.Scalar().size();
    if (n.IsNull()) {
        return nullptr;
    }
    if (n.IsScalar()) {
        const auto &text = n.Scalar();
        if (n.Tag() == "!" || n.Tag() == "tag:yaml.org,2002:str") {
            return text;
        }
        if (text == "true" || text == "True" || text == "TRUE") {
            return true;
        }
        if (text == "false" || text == "False" || text == "FALSE") {
            return false;
        }
        if (!text.empty() && std::string_view("-0123456789").find(text.front()) != std::string_view::npos) {
            auto v = Json::parse(text, nullptr, false);
            if (v.is_number()) {
                return v;
            }
        }
        return text;
    }
    Json result = Json::array();
    if (n.IsMap()) {
        result = Json::object();
    }
    for (auto it = n.begin(); it != n.end(); ++it) {
        if (n.IsMap()) {
            auto &key = it->first.Scalar();
            require(it->first.IsScalar() && budget >= key.size() && !result.contains(key));
            budget -= key.size();
            result[key] = decodeYaml(it->second, budget, depth + 1);
        } else {
            result.push_back(decodeYaml(*it, budget, depth + 1));
        }
    }
    return result;
}
} // namespace

std::string profileYaml(const Json &profile) {
    YAML::Emitter out;
    emitYaml(out, profile);
    require(out.good());
    return std::string(out.c_str(), out.size()) + "\n";
}

Json readDocument(const fs::path &path, size_t limit) {
    require(fs::file_size(path) <= limit);
    std::ifstream input(path, std::ios::binary);
    if (path.extension() == L".json" || path.stem().extension() == L".json") {
        return Json::parse(input);
    }
    auto docs = YAML::LoadAll(input);
    require(docs.size() == 1);
    return decodeYaml(docs.front(), limit);
}

Json readProfile(const fs::path &path) {
    auto s = readDocument(path, 262144);
    require(s.contains("Generate"));
    return settings(s);
}
static void replaceDocument(const fs::path &path, const Json &document, const fs::path &backup) {
    auto tmp = path.wstring() + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    try {
        std::ofstream out;
        out.exceptions(std::ios::badbit | std::ios::failbit);
        out.open(tmp, std::ios::binary);
        auto bytes = profileYaml(document);
        require(bytes.size() <= 262144);
        out << bytes;
        out.close();
        if (fs::exists(path)) {
            require(ReplaceFileW(path.c_str(), tmp.c_str(), backup.c_str(), 0, nullptr, nullptr));
        } else {
            fs::rename(tmp, path);
            fs::copy_file(path, backup, fs::copy_options::overwrite_existing);
        }
    } catch (...) {
        std::error_code ignored;
        fs::remove(tmp, ignored);
        throw;
    }
}
Json loadProfile(const fs::path &path) {
    try {
        return readProfile(path);
    } catch (const std::exception &) {
        auto s = readProfile(path.wstring() + L".bak");
        replaceDocument(path, s, path.wstring() + L".corrupt-" + std::to_wstring(GetTickCount64()));
        return s;
    }
}
void saveDocument(const fs::path &path, const Json &document) {
    if (path.has_parent_path()) {
        fs::create_directories(path.parent_path());
    }
    replaceDocument(path, document, path.wstring() + L".bak");
}
void saveProfile(const fs::path &path, const Json &profile) {
    saveDocument(path, settings(profile));
}

Json standardSettings(const Json& profile, int standard) {
    standard = executionImplementationStandard(standard);
    Json s = settings(profile);
    auto legacyRt = [&] {
        if (s["FrameEngine"] == 5) {
            s["FrameEngine"] = 0;
        } else if (s["FrameEngine"] == 6) {
            s["FrameEngine"] = 0;
        } else if (s["FrameEngine"] == 7) {
            s["FrameEngine"] = 0;
        } else if (s["FrameEngine"] == 8) {
            s["FrameEngine"] = 0;
        }
    };
    // 这里只限制界面能力；完整历史执行链恢复前，引擎仍明确拒绝旧标准。
    if (standard == 100) {
        s["FrameEngine"] = 0;
        if (s["FrameModel"] > 2) {
            s["FrameModel"] = 1;
        }
        if (s["Filter"] > 6) {
            s["Filter"] = 1;
        }
        if (s["MotionSize"] > 6) {
            s["MotionSize"] = 0;
        }
        for (auto key : {"Fsr3Upscale", "Fsr3Generate", "FxWide", "FxPixel", "Autotune",
                         "Crosswind", "Vernier", "NativeHdr", "Ladder", "Warmup", "SlicePair",
                         "EvenSource", "HalfFast", "AutoSpread", "Arrival"}) {
            s[key] = false;
        }
        for (auto key : {"FluxModel", "RifeModel", "FxMode", "FxVersion", "FxBackend", "AnchorMode"}) {
            s[key] = 0;
        }
    } else if (standard == 101) {
        legacyRt();
        if (s["FxVersion"] == 3) {
            s["FxVersion"] = 0;
        }
        if (s["FluxModel"] > 1) {
            s["FluxModel"] = 0;
        }
        if (s["FxMode"] > 2) {
            s["FxMode"] = 0;
        }
        if (s["FrameEngine"] == 1) {
            s["Hdr"] = false;
            s["NativeHdr"] = false;
        }
    } else if (standard == 102) {
        legacyRt();
        if (s["FxVersion"] == 3) {
            s["FxVersion"] = 0;
        }
    } else if (standard == 103) {
        legacyRt();
        if (s["FxVersion"] == 3) {
            s["FxVersion"] = 0;
        }
    } else if (standard == 2147483647) {
        // 草案默认值仅投影到编辑副本，旧配置和未知字段保留原样。
        if (!s.contains("AutoGrabEnabled")) {
            s["AutoGrabEnabled"] = false;
        }
        if (!s.contains("AutoGrabKey")) {
            s["AutoGrabKey"] = "F11";
        }
        if (!s.contains("GpuPriorityLevel")) {
            s["GpuPriorityLevel"] = 1;
        }
        require(s["AutoGrabEnabled"].is_boolean() && s["AutoGrabKey"].is_string());
        require(between(s["GpuPriorityLevel"], 0, 1));
    }
    return s;
}

Json restoreStandardSettings(const Json& original, const Json& shown, const Json& edited) {
    Json s = original;
    // 只合并用户在受限界面实际改过的字段，保留被屏蔽的新参数和未知字段。
    for (auto& [key, value] : edited.items()) {
        if (!shown.contains(key) || shown.at(key) != value) {
            s[key] = value;
        }
    }
    return s;
}

int defaultImplementationStandard() {
    return defaultStandard;
}

int executionImplementationStandard(int standard) {
    if (standard == 104) {
        return 2147483647;
    }
    return standard;
}

int readImplementationStandard(const Json& value, int fallback) {
    if (value.is_number_integer()) {
        if (value == 100) {
            return 100;
        } else if (value == 101) {
            return 101;
        } else if (value == 102) {
            return 102;
        } else if (value == 103) {
            return 103;
        } else if (value == 104) {
            return 104;
        } else if (value == 2147483647) {
            return 2147483647;
        }
    }
    return fallback;
}

// 仅记录用户请求但本次会话不能执行的功能，保留游戏配置供切换模型使用。
static Json fsfgDropped(const Json &j, const Config &c) {
    Json dropped = Json::array();
    auto add = [&](const char *option, const char *need) {
        dropped.push_back({{"option", option}, {"needs", Json::array({need})}});
    };
    if (j.contains("blend") && (j.at("blend") == "fh_v1" || j.at("blend") == "decisive")) {
        add("blend", "a model supporting non-soft blending");
    }
    if (j.contains("passes") && j.at("passes").is_number_integer() && j.at("passes") > 1) {
        add("passes", "a model supporting multiple passes");
    }
    if (j.value("ladder", Json(false)) == true) {
        add("ladder", "flyhighfg2");
    }
    if (j.value("contrail", Json(nullptr)) == "on") {
        add("contrail", "a model that bends the motion path");
    }
    for (auto name : {"crosswind", "vernier"}) {
        if (j.value(name, Json(false)) == true) {
            Json needs = Json::array({"a model supporting motion correction"});
            if (!c.linear) {
                needs.push_back("linear_t");
            }
            dropped.push_back({{"option", name}, {"needs", std::move(needs)}});
        }
    }
    auto requested = j.value("anchor", Json(nullptr));
    if (!c.staticHud && (requested == "hold" || requested == "contours")) {
        add("static_protection.anchor", "static_protection");
    }
    if (j.value("native_hdr", Json(false)) == true && !c.nativeHdr) {
        Json needs = Json::array();
        if (!c.hdr) {
            needs.push_back("hdr");
        }
        if (c.cursorWarp) {
            needs.push_back("warp off");
        }
        dropped.push_back({{"option", "native_hdr"}, {"needs", std::move(needs)}});
    }
    return dropped;
}

static bool chihayaPipelineGraph(std::string_view graph, int factor, std::string_view pairGraph) {
    if (factor == 2) {
        if (graph.empty()) {
            return true;
        }
        return graph == pairGraph;
    } else if (factor == 4) {
        if (graph.empty()) {
            return true;
        }
        return graph == "swift";
    }
    return false;
}
static bool chihayaPipelineModel(std::string_view model, std::string_view graph, int factor) {
    if (model == "Chihaya-sq") {
        return chihayaPipelineGraph(graph, factor, "midpoint-x4");
    } else if (model == "Chihaya-lemoe") {
        return chihayaPipelineGraph(graph, factor, "temporal-x2");
    } else if (model == "Chihaya-yaoxi") {
        return chihayaPipelineGraph(graph, factor, "temporal-x2");
    } else if (model == "Chihaya-tsuki") {
        return chihayaPipelineGraph(graph, factor, "temporal-x2");
    }
    return false;
}
bool chihayaDx12PipelineResources(int standard, bool plus, std::string_view model,
    std::string_view graph, int factor, int scale, std::string_view srWeights,
    int convolution, int srFusion) {
    standard = executionImplementationStandard(standard);
    if (standard != 2147483647) {
        return false;
    }
    if (!plus) {
        if (!chihayaPipelineModel(model, graph, factor)) {
            return false;
        }
    } else if (plus) {
        if (!chihayaPipelineModel(model, graph, factor)) {
            return false;
        }
    }
    if (srWeights != "base") {
        return false;
    }
    if (scale != 1) {
        if (scale != 2) {
            return false;
        }
    }
    if (convolution == -1) {
        convolution = 0;
        if (cudnnBuildVersion == 90701) {
            convolution = 1;
        }
    }
    if (convolution != 1) {
        return false;
    }
    if (cudnnBuildVersion != 90701) {
        return false;
    }
    if (srFusion != 0) {
        return false;
    }
    return true;
}

Config::Config(const Json &j) {
    autoCrop = j.value("auto_crop", false);
    plusOptimizations = j.value("plus_optimizations", false);
    implementationStandard = defaultImplementationStandard();
    if (j.contains("implementation_standard")) {
        implementationStandard = readImplementationStandard(j.at("implementation_standard"), -1);
        require(implementationStandard >= 0);
    }
    implementationStandard = executionImplementationStandard(implementationStandard);
    if (j.contains("crop") && validRect(j.at("crop")) && j.at("crop") != Json{0, 0, 10000, 10000}) {
        crop = j.at("crop");
    }
    requestedRenderer = j.value("renderer", j.value("backend", "auto"));
    autotune = j.value("autotune", false);
    tuneCache = j.value("tune_cache", "");
    automaticRenderer = requestedRenderer == "auto";
    renderer = requestedRenderer;
    if (automaticRenderer) {
        renderer = "dx11-enhanced";
    }
    require(automaticRenderer || renderer == "dx12" || renderer == "dx11-enhanced" || renderer == "dx11"
#ifdef CHI_VULKAN
            || renderer == "vulkan"
#endif
    );
    if (j.contains("regions") && j.at("regions").is_array()) {
        regions = j.at("regions");
    }
    model = "flyhighfg";
    if (j.contains("model") && j.at("model").is_string()) {
        model = j.at("model");
    } else if (j.value("fg_engine", "") == "fluxscale") {
        model = "fsfg-base";
    } else if (j.value("fg_engine", "") == "rife") {
        model = "rife-v4.22-lite";
    }
    responsive = j.value("responsive", false);
    followRefresh = j.value("follow_refresh", false);
    clip = j.value("clip", false);
    independent = j.value("independent", false);
    cursorScale = std::clamp(j.value("cursor_scale", 1.f), 0.5f, 3.f);
    osd = std::clamp(j.value("osd", 0), 0, 2);
    font = std::clamp(j.value("font", 18), 12, 36);
    corner = std::clamp(j.value("corner", 0), 0, 3);
    opacity = std::clamp(j.value("opacity", 75), 0, 100) * 255 / 100;
    color = std::clamp(j.value("color", 0), 0, 2);
    captureGpu = std::clamp(j.value("capture_gpu", 0), 0, 2);
    transfer = std::clamp(j.value("transfer", 0), 0, 2);
    // Renderer selection does not override an explicitly requested copy queue.
    // The compatibility UI always selects CPU transfer for plain DX11.
    if (renderer == "dx11" && transfer == 0) {
        transfer = 1;
    }
    int limitIndex = j.value("transfer_size", 0);
    limit = 0;
    if (limitIndex == 1) {
        limit = 1440;
    } else if (limitIndex == 2) {
        limit = 1080;
    }
    fallback = j.value("gpu_fallback", true);
    if (j.contains("gpu") && j.at("gpu").is_string()) {
        gpu = j.at("gpu");
    }
    if (j.contains("screen") && j.at("screen").is_string()) {
        screen = j.at("screen");
    }
    if (j.contains("osd_rows") && j.at("osd_rows").is_array()) {
        for (auto &row : j.at("osd_rows")) {
            if (between(row, 0, 7) && rows.size() < 4) {
                rows.push_back(row);
            }
        }
    }
    if (rows.empty()) {
        rows = {0, 1, 2, 3};
    }
    fast = j.value("fast", false);
    pin = j.value("pin", true);
    staticHud = j.value("static_hud", false);
    contrail = j.value("contrail", "mouse") != "off";
    auto blend = j.value("blend", "fh_v1");
    auto overrideFlag = [&](const char *key) {
        if (j.contains(key) && j.at(key).is_boolean()) {
            return j.at(key).get<bool>();
        }
        return fast;
    };
    bool quick = isFsfg(model) || (!isRife(model) && overrideFlag("fast_render"));
    linear = quick && overrideFlag("linear");
    coherent = quick && blend != "decisive" && blend != "soft";
    decisive = blend == "decisive" || coherent;
    internal = j.value("internal", 0);
    ladder = j.value("ladder", false) && model == "flyhighfg2";
    warmup = ladder || j.value("warmup", false);
    int k = j.value("passes", -1);
    // 快速预设缺省 K=1，显式的 0 才是要求自动选择。FG2 的档位搜索另行接管 K。
    if (k < 0 || k > 3) {
        k = int(fast);
    }
    int maxPasses = 3;
    if (ladder) {
        maxPasses = 0;
    } else if (model == "flyhighfg2s") {
        maxPasses = 1;
    } else if (model == "flyhighfg2") {
        maxPasses = 2;
    }
    passes = std::min(k, maxPasses);
    crosswind = linear && j.value("crosswind", false);
    vernier = linear && j.value("vernier", false);
    // FSFG 使用一次解码和软融合。只覆盖会话副本，保留切回 FlyHigh 时的设置。
    if (isFsfg(model)) {
        passes = 1;
        coherent = false;
        decisive = false;
        crosswind = false;
        vernier = false;
        contrail = false;
        if (internal == 0 || internal == 2) {
            internal = 480;
            if (fast) {
                internal = 240;
            }
        }
    }
    anchor = j.value("anchor", "auto");
    if (!quick || !staticHud) {
        anchor = "off";
    } else if (anchor != "off" && anchor != "contours" && anchor != "hold") {
        // FlyHigh 只在搜索档位时为 Auto 试算 Hold，固定档位沿用 Contours。
        if (passes) {
            anchor = "contours";
        } else {
            anchor = "hold";
        }
    }
    smart = j.value("smart", false);
    adaptive = j.value("adaptive", false);
    pacer = j.value("pacer", false);
    slicePair = pacer && j.value("slice_pair", false);
    evenSource = pacer && j.value("even_source", false);
    halfFast = pacer && j.value("half_fast", false);
    autoSpread = pacer && j.value("auto_spread", false);
    arrival = pacer && j.value("arrival", false);
    full = j.value("full", false);
    fg = j.value("fg", false);
    frayxel = fg && j.value("fg_engine", "") == "frayxel";
    cursorWarp = fg && j.value("warp", false);
    sharp = j.value("sharp", false);
    nearest = j.value("nearest", false);
    dxgi = j.value("dxgi", false);
    hdr = j.value("hdr", false);
    if (fg && isRife(model)) {
        // Vulkan 图目前只注册了 FlyHigh 和 FSFG 的内核。
        require(renderer != "vulkan");
        // 协议调用也遵守 RIFE 的限制，保留自适应模式和显式分辨率。
        hdr = cursorWarp = autotune = smart = pacer = warmup = contrail = pin = false;
        slicePair = evenSource = halfFast = autoSpread = arrival = false;
    }
    nativeHdr = hdr && fg && !cursorWarp && (quick || frayxel) && j.value("native_hdr", false);
    if (!frayxel && hdr && renderer == "vulkan") {
        throw std::runtime_error("engine.hdrDx12");
    }
    if (dxgi && !full) {
        independent = false;
    }
    scene = j.value("scene", true);
    captureOnly = j.value("capture_only", false) && !fg && !full && !dxgi;
    cursor = j.value("cursor", false);
    show = j.value("show", true);
    nosync = j.value("nosync", false);
    vrr = j.value("vrr", false);
    int selected = j.value("filter", 0);
    scaling = lsFilter(selected);
    filter = std::clamp(selected, 0, firstLsFilter - 1);
    if (scaling) {
        filter = 1;
    }
    int maxFactor = 4;
    if (frayxel) {
        maxFactor = 6;
    }
    if (fg && (model == "lsfg" || model == "lsfg4")) {
        maxFactor = 20;
    }
    factor = std::clamp(j.value("factor", 2), 2, maxFactor);
    lsFlowScale = std::clamp(j.value("ls_flow_scale", 100), 25, 100);
    if (frayxel) {
        fx11 = j.value("fx_dx11", false);
        fxAi = j.value("fx_ai", false);
        fxPerformance = j.value("fx_performance", false);
        if (implementationStandard == 2147483647) {
            fxBalanced = j.value("fx_balanced", false);
        } else if (j.value("fx_balanced", false)) {
            throw std::runtime_error("engine.frayxelMode");
        }
        fxWide = j.value("fx_wide", false);
        fxPixel = j.value("fx_pixel", false);
        if (adaptive) {
            factor = 6;
        }
        if ((fxBalanced && (fxPerformance || fxAi || fxPixel)) ||
            pacer || (renderer == "vulkan" && fx11) || (!fx11 && (fxAi || fxPixel)) ||
            (hdr && (fxAi || fxPixel || !nativeHdr)) ||
            (adaptive && (fxAi || fxPixel)) || (fxAi && (factor != 2 || fxPerformance || fxWide || fxPixel))) {
            throw std::runtime_error("engine.frayxelMode");
        }
        // SDK 的 DX11 采用 D3D11On12，不允许回退到独立的 D3D11 呈现队列。
        if (renderer != "vulkan") {
            renderer = "dx12";
        }
        automaticRenderer = cursorWarp = autotune = smart = false;
        if (!adaptive) {
            followRefresh = false;
        }
        regions = Json::array();
    }
    // full 控制项目的预览和全屏输出。旧配置未指定 DLL 适配方式时继续保持宽高比。
    lsFill = j.value("ls_fill", false);
    queue = std::clamp(j.value("queue", 3), 1, 3);
    latency = std::clamp(j.value("latency", 2), 1, 3);
    target = std::clamp(j.value("target", 120.), 24., 360.);
    strength = std::clamp(j.value("strength", 0.85f), 0.f, 1.5f);
    ratio = j.value("ratio", 0.f);
    fsrUpscale = j.value("fsr3_upscale", false);
    fsrGenerate = fg && j.value("fsr3_generate", false);
    if (lossless() && (frayxel || fsr3() || (fg && !isLsfg(model)))) {
        throw std::runtime_error("engine.lsMix");
    }
    if (fsr3()) {
        if (automaticRenderer) {
            renderer = "dx12";
        }
        if (renderer != "dx12" || hdr || captureOnly || (fsrGenerate && frayxel)) {
            throw std::runtime_error("engine.fsrMode");
        }
    }
    if (fsrUpscale) {
        filter = 1;
        sharp = nearest = false;
    }
    if (fsrGenerate) {
        // AMD 3.x 每对真实帧只生成一个中间帧，不运行 FlyHigh 档位搜索或调优。
        factor = 2;
        model = "fsr3";
        ladder = warmup = autotune = smart = pacer = adaptive = false;
        staticHud = cursorWarp = contrail = false;
    }
    if (implementationStandard == 2147483647 && fg && !frayxel && !fsrGenerate) {
        if (model == "fsfg-lite") {
            droppedOptions = fsfgDropped(j, *this);
        } else if (model == "fsfg-base") {
            droppedOptions = fsfgDropped(j, *this);
        } else if (model == "fsfg-pro") {
            droppedOptions = fsfgDropped(j, *this);
        }
    }
    auto configureRt = [&] {
        if (implementationStandard != 2147483647) {
            throw std::runtime_error("engine.rtMode");
        }
        rtGraph = j.value("chihaya_graph", "");
        rtSrWeights = j.value("chihaya_sr_weights", "base");
        rtUpscale = j.value("chihaya_scale", 1);
        rtConvolution = j.value("chihaya_convolution", -1);
        if (rtConvolution != -1 && rtConvolution != 0 && rtConvolution != 1) {
            throw std::runtime_error("engine.rtMode");
        }
        if (rtUpscale != 1 && rtUpscale != 2) {
            throw std::runtime_error("engine.rtMode");
        }
        if (rtSrWeights != "base" && rtSrWeights != "extra8" && rtSrWeights != "stills-only-addition") {
            throw std::runtime_error("engine.rtMode");
        }
        if (rtSrWeights == "stills-only-addition") {
            if (rtUpscale == 2) {
                if (model != "Chihaya-tsuki") {
                    throw std::runtime_error("engine.rtMode");
                }
            }
        }
        if (fg) {
            if (j.value("factor", 2) != 2 && j.value("factor", 2) != 4) {
                throw std::runtime_error("engine.rtMode");
            }
            if ((factor != 2 && factor != 4) || hdr || adaptive || pacer || frayxel || fsr3() || captureOnly ||
                smart || autotune || warmup || cursorWarp || internal != 0) {
                throw std::runtime_error("engine.rtMode");
            }
            droppedOptions = Json::array();
            if (renderer == "vulkan") {
                if (independent) {
                    droppedOptions.push_back({{"option", "independent_cursor"}, {"needs", "Chihaya Vulkan cursor overlay"}});
                    independent = false;
                }
                if (osd) {
                    droppedOptions.push_back({{"option", "osd"}, {"needs", "Chihaya Vulkan OSD overlay"}});
                    osd = 0;
                }
            }
            automaticRenderer = false;
        }
    };
    if (model == "Chihaya-sq") {
        configureRt();
    } else if (model == "Chihaya-lemoe") {
        configureRt();
    } else if (model == "Chihaya-yaoxi") {
        configureRt();
    } else if (model == "Chihaya-tsuki") {
        configureRt();
    }
    auto fusion = j.value("chihaya_sr_fusion", Json(0));
    if (!fusion.is_number_integer()) {
        throw std::runtime_error("Chihaya SR fusion selection must be an integer");
    }
    if (fusion != 0 && fusion != 1) {
        throw std::runtime_error("Chihaya SR fusion selection is unsupported");
    }
    rtSrFusion = fusion.get<int>();
    rtPipelineRequested = -1;
    rtPipeline = false;
    if (j.contains("chihaya_pipeline")) {
        if (!j.at("chihaya_pipeline").is_boolean()) {
            throw std::runtime_error("Chihaya pipeline selection must be a boolean");
        }
        rtPipelineRequested = 0;
        if (j.at("chihaya_pipeline").get<bool>()) {
            rtPipelineRequested = 1;
            rtPipeline = true;
        }
    }
    if (rtSrFusion == 1) {
        if (implementationStandard != 2147483647) {
            throw std::runtime_error("Chihaya SR fusion requires Latest");
        }
        if (!rtPipeline) {
            throw std::runtime_error("Chihaya SR fusion requires explicit pipeline mode");
        }
    }
    if (rtPipeline) {
        if (implementationStandard != 2147483647) {
            throw std::runtime_error("Chihaya pipeline requires Latest");
        }
        if (renderer == "dx12") {
            if (!fg || captureOnly) {
                throw std::runtime_error("Chihaya DX12 pipeline requires frame generation");
            }
            if (!chihayaDx12PipelineResources(implementationStandard, plusOptimizations, model,
                rtGraph, factor, rtUpscale, rtSrWeights, rtConvolution, rtSrFusion)) {
                throw std::runtime_error("Chihaya DX12 pipeline requires an exact base FG2/FG4 graph, SR1/SR2, cuDNN1 and fusion0");
            }
            return;
        }
        if (model != "Chihaya-tsuki") {
            throw std::runtime_error("Chihaya pipeline requires Tsuki");
        }
        if (plusOptimizations) {
            throw std::runtime_error("Chihaya pipeline requires ordinary mode");
        }
        if (renderer != "dx11-enhanced") {
            throw std::runtime_error("Chihaya pipeline requires DX11 Enhanced");
        }
        if (!fg || captureOnly || factor != 4 || rtUpscale != 2) {
            throw std::runtime_error("Chihaya pipeline requires FG4 SR2");
        }
        if (rtSrWeights != "base") {
            throw std::runtime_error("Chihaya pipeline requires base SR weights");
        }
        if (!rtGraph.empty() && rtGraph != "swift") {
            throw std::runtime_error("Chihaya pipeline requires Swift");
        }
    }
}

Json Config::frayxelStats(int w, int h, uint64_t bytes, bool balancedActive) const {
    const char *version = "Frayxel Standard";
    if (fxAi) {
        version = "Frayxel AI";
    } else if (fxPerformance) {
        version = "Frayxel Performance";
    } else if (implementationStandard == 2147483647 && fxBalanced && balancedActive) {
        version = "Frayxel Balanced";
    }
    auto api = renderer;
    Json imageBytes = bytes;
    if (fx11) {
        api = "dx11";
        imageBytes = nullptr;
    }
    Json info = {{"engine", "frayxel"}, {"api", api},       {"model", version},
            {"width", w},          {"height", h},      {"wide", fxWide},
            {"pixel", fxPixel},    {"factor", factor}, {"image_bytes", imageBytes},
            {"native_hdr", nativeHdr}, {"adaptive", adaptive},
            {"plus_nodes", 0}};
    if (implementationStandard == 2147483647 && fxBalanced && !balancedActive) {
        info["dropped"] = Json::array({{{"option", "fx_balanced"},
                                        {"needs", Json::array({"Balanced support on the selected GPU backend"})}}});
    }
    return info;
}

const char *Config::scaleShader() const {
    const char *filters[] = {"copyFrame", "copyFrame", "copyFrame", "lanczos", "easu", "nis", "bicubic"};
    if (sharp) {
        filters[0] = "enhance";
    }
    if (plusOptimizations) {
        filters[3] = "lanczosPlus";
        // Vulkan 只有原版 EASU，状态报告也必须对应实际使用的着色器。
        if (renderer != "vulkan") {
            filters[4] = "easuPlus";
        }
    }
    return filters[filter];
}

float fitScale(float w, float h, float a, float b, float ratio) {
    float fit = std::min(w / a, h / b);
    if (ratio == -1 && fit >= 1) {
        return std::floor(fit);
    }
    if (ratio > 0) {
        return std::min(fit, ratio);
    }
    return fit;
}

int Budget::choose(double dt, double target) {
    if (!(dt >= 1 && dt <= 150)) {
        credit = 0;
        return 1;
    }
    credit += std::clamp(target * dt / 1000 - 1, 0., 3.);
    int extra = int(credit);
    credit -= extra;
    return std::min(1 + extra, factor);
}
PhasePlan PhaseScheduler::plan(double dt, double target, unsigned maximum) {
    PhasePlan result;
    unsigned cap = std::min(maximum, 5u);
    if (!cap || !std::isfinite(dt) || dt < 1 || dt > 150 || !std::isfinite(target) || target <= 0) {
        next = 0;
        return result;
    }
    double period = 1000. / target;
    if (dt <= period * 1.02) {
        next = period;
        return result;
    }
    if (next <= 0 || next > period * 1.5) {
        next = period;
    }
    double edge = std::min(dt * .02, period * .15);
    while (next <= edge) {
        next += period;
    }
    result.presentReal = false;
    float previous = 0;
    while (next < dt - edge) {
        if (result.times.size() == cap) {
            result.times.clear();
            for (unsigned i = 0; i < cap; ++i) {
                result.times.push_back(float(i + 1) / (cap + 1));
            }
            next = period;
            result.presentReal = true;
            return result;
        }
        float t = float(next / dt);
        if (t > previous + 1e-4f && t < 1.f - 1e-4f) {
            result.times.push_back(t);
            previous = t;
        }
        next += period;
    }
    if (next <= dt + edge) {
        result.presentReal = true;
        next += period;
    }
    next = std::max(0., next - dt);
    if (result.times.empty()) {
        result.presentReal = true;
    }
    return result;
}
void Budget::account(double cost, double dt, int produced) {
    if (!produced) {
        return;
    }
    if (cost > std::clamp(dt, 8., 50.)) {
        factor = std::max(produced, 2);
        stable = 0;
    } else if (++stable >= 15) {
        factor = std::min(factor + 1, 4);
        stable = 0;
    }
}
int fitPhases(int n, double period, double pair, double mid) {
    if (n <= 2 || pair <= 0 || mid <= 0) {
        return n;
    }
    return std::min(n, 1 + int(std::clamp(std::floor((period * 0.9 - pair) / mid), 1., 3.)));
}
// FlyHigh pacer/source.rs, adapted for live capture at playback rate 1.
// A single short or long timestamp step should not change the inferred cadence.
static double trimmed(const std::deque<double> &times, size_t minimum, size_t divisor) {
    std::vector<double> v(times.begin(), times.end());
    std::sort(v.begin(), v.end());
    size_t k = 0;
    if (v.size() >= minimum) {
        k = std::max<size_t>(1, v.size() / divisor);
    }
    return std::accumulate(v.begin() + k, v.end() - k, 0.) / (v.size() - 2 * k);
}
bool Cadence::push(double dt, double arrival) {
    if (arrival > 0.5 && arrival < 500) {
        wall = wall * 0.9 + arrival * 0.1;
    }
    if (!(dt > 0.5 && dt < 2000)) {
        transition = 0;
        return false;
    }
    recent.push_back(dt);
    double span = std::accumulate(recent.begin(), recent.end(), 0.);
    auto keep = [&](double ms) {
        while (span - recent.front() >= ms) {
            span -= recent.front();
            recent.pop_front();
        }
    };
    keep(250);
    double avg = trimmed(recent, 5, 6);
    if (samples.size() >= 8 && std::abs(avg / decoded - 1) > 0.12) {
        if (avg > decoded) {
            transition = std::max(0, transition) + 1;
        } else {
            transition = std::min(0, transition) - 1;
        }
    } else {
        transition = 0;
    }
    bool changed = std::abs(transition) >= 4;
    if (changed) {
        keep(125);
        dt = decoded = trimmed(recent, 5, 6);
        samples.clear();
        transition = 0;
    }
    samples.push_back(dt);
    if (samples.size() > 32) {
        samples.pop_front();
    }
    double raw = 1000 / trimmed(samples, 8, 10), nearest = inputRates[0];
    for (double rate : inputRates) {
        if (std::abs(raw / rate - 1) < std::abs(raw / nearest - 1)) {
            nearest = rate;
        }
        if (samples.size() >= 8 && std::abs(1000 / decoded / rate - 1) < 1e-9 && std::abs(raw / rate - 1) <= 0.03) {
            return false;
        }
    }
    if (std::abs(raw / nearest - 1) <= 0.015) {
        raw = nearest;
    }
    decoded = 1000 / raw;
    if (changed) {
        wall = decoded;
    }
    return changed;
}
double Cadence::budgetMs() const {
    double ms = decoded;
    if (samples.size() < 2) {
        ms = std::min(wall, decoded);
    }
    // Once established, require two fast steps among the latest four.
    double fastest = 2000, second = 2000;
    for (size_t i = 0; i < std::min<size_t>(4, samples.size()); ++i) {
        double t = samples[samples.size() - 1 - i];
        second = std::min(second, std::max(t, fastest));
        fastest = std::min(fastest, t);
    }
    if (samples.size() < 8) {
        return std::min(ms, fastest);
    }
    return std::min(ms, second);
}

// FlyHigh pacer/display.rs and rate.rs for our low-latency 4x profile.
// The synchronous renderer has one unique input per interval and no queued mids.
int autoFactor(double period, double displayMs, double limitHz, double pair, double mid) {
    if (period < 1 || period > 150) {
        return 1;
    }
    double capacity = std::min(60., limitHz);
    if (displayMs > 0.9 && displayMs < 90) {
        double raw = 1000 / displayMs, nearest = displayRates[0];
        for (double hz : displayRates) {
            if (std::abs(raw / hz - 1) < std::abs(raw / nearest - 1)) {
                nearest = hz;
            }
        }
        double nominal = nearest;
        if (std::abs(raw / nearest - 1) > 0.03) {
            nominal = std::round(raw * 100) / 100;
        }
        capacity = std::round(std::min({raw, nominal, limitHz}) * 100) / 100;
    }
    double source = 1000 / period, reserved = capacity * 0.97;
    if (2 * source > reserved * 1.005 && 2 * source <= capacity * 1.005) {
        reserved = capacity;
    }
    // FluxScale configures FlyHigh with a 3 ms initial mid cost and a 0.7 compute budget.
    if (mid <= 0) {
        mid = 3;
    }
    int factor = 4;
    while (factor > 2 && pair + (factor - 1) * mid > period * 0.85 * 0.7 / 0.9) {
        --factor;
    }
    while (factor > 1 && factor * source > reserved * 1.005) {
        --factor;
    }
    if (pair + (factor - 1) * mid > period * 1.1) {
        return 1;
    }
    return factor;
}
// 同步宿主以一次 Present 的阻塞时间近似显示服务时间，排除主动等待及源帧间隔。
void EvenPacer::control(double now, double service, bool missed) {
    if (lastControl < 0) {
        lastPenalty = now;
    } else {
        double k = std::exp((lastControl - now) / 300.);
        pressure *= k;
        strain *= k;
    }
    lastControl = now;
    if (tick > 0 && service > 1.5 * tick) {
        stallLoad = stallLoad * std::exp((lastStall - now) / 2000.) + 1.;
        lastStall = now;
    }
    // 同一次呈现前过期的多个已排定相位只记一次。漏采、未排入网格的相位均不计。
    bool stalled = now - lastStall < 20 && (stallLoad < 4 || now < hostUntil);
    if (missed && now >= exemptUntil && !stalled) {
        pressure += 1.;
    }
    if (tick > 0 && service > 1.7 * tick) {
        strain += 2. * service / 300.;
        lastStrain = now;
    }
    if (strain > 1.2) {
        strainPenalty = 1;
    }
    if (strainPenalty && now - lastStrain >= 500) {
        strainPenalty = 0;
        strain = 0;
    }
    if (penalty && now - lastPenalty > 2000 && stallLoad >= std::max(0.7 * stallAtPenalty, 2.)) {
        penalty = 0;
        pressure = 0;
        lastPenalty = now;
        hostUntil = now + 30000;
    }
    if (pressure > 1.2 && penalty < 3 && now - lastPenalty > 500) {
        int step = 1;
        if (pressure > 3) {
            step = 2;
        }
        penalty = std::min(3, penalty + step);
        lastPenalty = now;
        penaltyTick = tick;
        pressure = 0;
        stallAtPenalty = stallLoad;
    } else if (penalty && pressure < 0.15 && now - lastPenalty > 6000) {
        --penalty;
        lastPenalty = now;
    }
}

void EvenPacer::refresh(double now, double pairMs) {
    if (!grid || !(tick > 0)) {
        return;
    }
    // 同步网格每次按当前 tick 排期。降频前的旧网格还可能留下一个将来的时隙。
    bool tooFast = previousTick > 0 && tick > 1.05 * previousTick;
    if (tooFast) {
        next = 0;
        exemptUntil = std::max(exemptUntil, now + delay + 2 * pairMs);
    }
    if (tooFast || (penalty && std::abs(penaltyTick / tick - 1.) > 0.1)) {
        penalty = 0;
        pressure = 0;
    }
}

bool EvenPacer::probeDue(double now, int factor, double period, double limitHz) {
    if (factor > 1 || !probeAt) {
        probeGap = 2500;
        probeAt = now + probeGap;
        return false;
    }
    if (grid || penalty || strainPenalty || now < probeAt) {
        return false;
    }
    // 只探测计算耗时造成的拒绝，保持显示容量和帧率上限。
    return autoFactor(period, tick, limitHz, 0, 0) >= 2;
}

void EvenPacer::probeSubmitted(double now) {
    probeGap = std::min(20000., 2 * probeGap);
    probeAt = now + probeGap;
}

void EvenPacer::observeDisplay(double ms) {
    previousTick = tick;
    if (!(ms > 0.9 && ms < 90)) {
        return;
    }
    if (tick > 0 && ms > tick * 1.1) {
        // 孤立长回调不改变刷新率，连续三个相近慢样本才换档。
        if (std::abs(ms - pendingTick) > 0.1 * ms) {
            slowTicks = 0;
        }
        pendingTick = ms;
        if (++slowTicks < 3) {
            return;
        }
    }
    slowTicks = 0;
    if (tick == 0 || std::abs(tick / ms - 1.) > 0.1) {
        tick = ms;
        next = 0;
    } else {
        tick += (ms - tick) * 0.2;
    }
}

bool EvenPacer::vote(const Cadence& source, int factor, double limit, double hz) {
    int moving = 0, off = 0;
    for (double dt : source.samples) {
        if (dt > 0.5 && dt < 100) {
            ++moving;
            if (std::abs(dt - source.decoded) > tick + 0.05 * source.decoded) {
                ++off;
            }
        }
    }
    bool eligible = tick > 0 && limit + 0.5 >= hz;
    bool generating = grid || (factor >= 2 && source.decoded >= 2 * tick);
    bool want = eligible && generating && moving >= 8 && off * 4 >= moving;
    int needed = 4;
    if (grid && eligible && generating) {
        needed = 960;
    }
    if (want == grid) {
        votes = 0;
    } else if (++votes >= needed) {
        votes = 0;
        grid = want;
        stamp = late = delay = next = 0;
        delayTarget = 0;
        waits.clear();
        return true;
    }
    return false;
}

bool EvenPacer::advance(double now, double dt, bool pair, double work) {
    if (!pair) {
        next = 0;
    }
    // 时钟领先时一起平移等待样本。长停顿重新锚定时扣除平均迟到量，避免重复加延迟。
    double t = stamp + dt;
    bool stepped = stamp > 0 && dt > 0.5 && now - t >= -50 && now - t < 250;
    double back = 0;
    if (stepped) {
        back = std::max(0., t - now);
        t -= back;
        if (back > 0) {
            for (double& wait : waits) {
                wait += back;
            }
        }
        if (pair && dt < 500) {
            waits.push_back(now - stamp + back);
            if (waits.size() > 128) {
                waits.pop_front();
            }
        }
    } else {
        t = std::max(now - late, stamp);
        next = 0;
    }
    late = 0.95 * (late + back) + 0.05 * (now - t);
    stamp = t;
    // FluxScale 5805815 的低延迟配置上限为 35 ms，先限制时钟修正，再跟踪 P95。
    delay = std::min(35., delay + back);
    if (waits.size() >= 8 && pair) {
        double sorted[128];
        std::copy(waits.begin(), waits.end(), sorted);
        size_t k = size_t(std::round((waits.size() - 1) * 0.95));
        std::nth_element(sorted, sorted + k, sorted + waits.size());
        delayTarget = std::min(35., sorted[k] + work);
        double rise = 0.25;
        if (delayTarget - delay > 6) {
            rise = 1.;
        }
        delay += std::clamp(delayTarget - delay, -0.25, rise);
    }
    return stepped && pair;
}

double EvenPacer::slot(double start, double step) {
    if (next == 0) {
        next = start;
    }
    double behind = start - next;
    if (behind > step * 0.001) {
        next += std::ceil(behind / step - 0.001) * step;
    }
    double due = std::max(next, start);
    next += step;
    return due;
}

std::pair<int, int> motionSize(int w, int h, bool fast, int internal) {
    double scale;
    if (!internal && fast && std::max(w, h) > 960) {
        scale = 640. / std::max(w, h);
    } else if (internal == 128 || internal == 192 || internal == 240 || internal == 288 || internal == 360 ||
               internal == 480 || internal == 600 || internal == 800) {
        scale = double(internal) / h;
    } else if (internal == 1) {
        return {w, h};
    } else {
        return {0, 0}; // Auto
    }
    auto dim = [&](int n) {
        return std::min(n, std::max(64, int(std::round(n * scale / 8)) * 8));
    };
    return {dim(w), dim(h)};
}
std::vector<unsigned char> protectionMask(const Json &regions, int w, int h) {
    std::vector<unsigned char> mask(size_t(w) * h);
    int count = 0;
    for (auto &r : regions) {
        if (++count > 16) {
            break;
        }
        if (!validRect(r)) {
            continue;
        }
        auto [l, t, right, b] = r.get<std::array<int, 4>>();
        for (int y = t * h / 10000; y < (b * h + 9999) / 10000; ++y) {
            auto row = mask.begin() + size_t(y) * w;
            std::fill(row + l * w / 10000, row + (right * w + 9999) / 10000, 255);
        }
    }
    return mask;
}
} // namespace chihaya
