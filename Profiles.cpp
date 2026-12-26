// FluxScale schema 1. Sharing one profile strips machine settings, archives keep them.
#include "pch.h"
#include "ChihayaScaling.h"
#include <fstream>

namespace chihaya {
Json gameProfile(const fs::path& path) {
    auto cfg = loadProfile(path);
    // Older FluxScale profiles infer a process name. An explicit empty name
    // means the user detached the profile, even if the file matches an EXE.
    if (cfg["ProcessName"].is_null()) {
        std::wstring name;
        if (cfg["Executable"].is_string()) {
            name = fs::path(wide(cfg["Executable"])).stem().wstring();
        } else {
            name = path.stem().wstring().substr(5);
        }
        cfg["ProcessName"] = utf8(name);
    }
    return cfg;
}

bool matchesProgram(const Json& cfg, const fs::path& path) {
    if (path.empty() || !cfg.at("ProcessName").is_string()) {
        return false;
    }
    auto name = wide(cfg.at("ProcessName"));
    if (name.empty() || _wcsicmp(name.c_str(), path.stem().c_str())) {
        return false;
    }
    const auto& exe = cfg.at("Executable");
    return exe.is_null() || !_wcsicmp(wide(exe).c_str(), path.c_str());
}

Json sharedProfile(Json s) {
    auto clean = settings();
    for (auto key :
         {"AutoStart", "Executable", "WindowKey", "ProcessName", "Screen", "Dxgi", "Backend", "Renderer", "GpuId", "CaptureCard", "Transfer",
          "TransferLimit", "FallbackEnabled", "PauseEnabled", "ToggleEnabled", "OsdEnabled", "Csv"}) {
        s[key] = clean[key];
    }
    s["ProcessName"] = "";
    // Exclude unrecognized fields from the public copy.
    for (auto& [key, v] : clean.items()) {
        v = s.at(key);
    }
    return settings(clean);
}

static void validateName(const std::wstring& name) {
    if (name.empty() || name.size() > 150 || name.back() == L'.' || iswspace(name.front()) || iswspace(name.back()) ||
        name.find_first_of(L"\\/:*?\"<>|") != name.npos ||
        std::any_of(name.begin(), name.end(), [](wchar_t c) { return c < 32; })) {
        throw std::runtime_error("profileName");
    }
}
fs::path gamePath(const fs::path& dir, std::wstring name, bool unique) {
    if (dir.empty()) {
        throw std::runtime_error("saveFailed");
    }
    validateName(name);
    auto path = dir / (L"game-" + name + L".yml");
    for (int i = 2; fs::exists(path) || fs::exists(path.wstring() + L".bak"); ++i) {
        if (!unique) {
            throw std::runtime_error("exists");
        }
        auto suffix = L" (" + std::to_wstring(i) + L")";
        auto prefix = name.substr(0, 150 - suffix.size());
        if (IS_HIGH_SURROGATE(prefix.back())) {
            prefix.pop_back();
        }
        path = dir / (L"game-" + prefix + suffix + L".yml");
    }
    return path;
}

bool migrateProfiles(const fs::path& dir) {
    if (dir.empty() || !fs::exists(dir)) {
        return true;
    }
    std::vector<fs::path> old;
    for (auto& entry : fs::directory_iterator(dir)) {
        auto p = entry.path();
        if (p.extension() == L".json" && (p.stem() == L"default" || p.stem().native().starts_with(L"game-"))) {
            old.push_back(p);
        }
    }
    bool ok = true;
    for (auto& path : old) {
        try {
            auto dest = fs::path(path).replace_extension(L".yml");
            if (!fs::exists(dest)) {
                Json profile;
                try {
                    profile = readProfile(path);
                } catch (...) {
                    profile = readProfile(path.wstring() + L".bak");
                }
                saveProfile(dest, profile);
            }
            auto archive = dir / "Legacy" / path.filename();
            fs::create_directories(archive.parent_path());
            if (fs::exists(archive)) {
                archive += L"." + std::to_wstring(GetTickCount64());
            }
            fs::rename(path, archive);
            if (fs::exists(path.wstring() + L".bak")) {
                fs::rename(path.wstring() + L".bak", archive.wstring() + L".bak");
            }
        } catch (...) {
            ok = false;
        }
    }
    return ok;
}

void exportYaml(const fs::path& path, const Json& data) {
    auto bytes = profileYaml(data);
    if (bytes.size() > 16777216) {
        throw std::runtime_error("badProfile");
    }
    fs::create_directories(path.parent_path());
    std::ofstream out;
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.open(path, std::ios::binary | std::ios::_Noreplace);
    out << bytes;
    out.close();
}
void exportProfiles(const fs::path& path, const std::vector<fs::path>& files) {
    if (files.empty() || files.size() > 1000) {
        throw std::runtime_error("badProfile");
    }
    Json profiles = Json::object();
    for (size_t i = 0; i < files.size(); ++i) {
        std::wstring name;
        if (i) {
            name = files[i].stem().wstring().substr(5);
            validateName(name);
        }
        if (!i && !fs::exists(files[i])) {
            profiles[utf8(name)] = settings();
        } else {
            profiles[utf8(name)] = loadProfile(files[i]);
        }
    }
    exportYaml(path, {{"Schema", 1}, {"Profiles", profiles}});
}

fs::path restoreProfiles(const fs::path& dir, const fs::path& path, int standard) {
    auto archive = readDocument(path, 16777216);
    auto& profiles = archive.at("Profiles");
    if (archive.at("Schema") != 1 || !profiles.is_object() || profiles.empty() || profiles.size() > 1000) {
        throw std::runtime_error("badProfile");
    }
    // Check the entire archive before creating any files. Never overwrite an existing game.
    for (auto& [name, s] : profiles.items()) {
        if (!name.empty()) {
            validateName(wide(name));
        }
        s = settings(s);
        for (auto k : {"AutoStart", "PauseEnabled", "ToggleEnabled", "OsdEnabled"}) {
            s[k] = false;
        }
        if (standard == 2147483647 && s.contains("AutoGrabEnabled")) {
            s["AutoGrabEnabled"] = false;
        }
        if (profileYaml(s).size() > 262144) {
            throw std::runtime_error("badProfile");
        }
    }
    fs::path last;
    for (auto& [name, s] : profiles.items()) {
        std::wstring title = L"Default";
        if (!name.empty()) {
            title = wide(name);
        }
        last = gamePath(dir, title, true);
        saveProfile(last, s);
    }
    return last;
}
} // namespace chihaya
