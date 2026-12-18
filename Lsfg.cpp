#include "pch.h"
#include "ChihayaScaling.h"
#include <algorithm>
#include <bit>
#include <format>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <winrt/base.h>
#include <dxgi1_2.h>
#include <winternl.h>
#include <d3dkmthk.h>
#ifdef CHI_STEAM_HELPER
#include <SteamHelper.h>
#endif

namespace chihaya {
namespace {
// Steam writes quoted KeyValues to both the library index and app manifests.
Json steamFile(const fs::path& path) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    if (!file || file.tellg() <= 0 || file.tellg() > 4 * 1024 * 1024) return {};
    std::string bytes(size_t(file.tellg()), '\0');
    if (!file.seekg(0).read(bytes.data(), bytes.size())) return {};
    std::istringstream in(std::move(bytes));
    Json root = Json::object();
    std::vector<Json*> stack{&root};
    while (in >> std::ws && !in.eof()) {
        if (in.peek() == '}' && stack.size() > 1) {
            in.get();
            stack.pop_back();
            continue;
        }
        std::string key, value;
        if (in.peek() != '"' || !(in >> std::quoted(key) >> std::ws) || stack.back()->contains(key)) return {};
        auto& item = (*stack.back())[key];
        if (in.peek() == '{' && stack.size() < 8) {
            in.get();
            item = Json::object();
            stack.push_back(&item);
        } else if (in.peek() == '"' && in >> std::quoted(value)) {
            item = std::move(value);
        } else return {};
    }
    return stack.size() == 1 ? root : Json{};
}

enum Result : int { Ok, SteamMissing, IndexMissing, NotInstalled, NoUser, WrongOwner, FilesMissing,
                    Unsupported, LoadFailed, InitFailed, WorkerFailed, TimedOut };
constexpr const char* messages[] = {
    "lsReady", "lsSteamMissing", "lsIndexMissing", "lsNotInstalled", "lsNoUser", "lsWrongOwner",
    "lsFilesMissing", "lsUnsupported", "lsLoadFailed", "engine.lsfgInit", "lsWorkerFailed", "lsTimedOut"
};
bool localRoot(const fs::path& path) {
    return path.is_absolute() && path.root_name().native().size() == 2 &&
           GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED;
}

// Shared by the probe and every subsequent session. LastOwner is local evidence, not a Steam entitlement.
int loadVerified(const fs::path& root, const std::string& owner, HMODULE& dll) {
    if (!localRoot(root)) return NotInstalled;
    auto apps = root / "steamapps";
    auto manifest = steamFile(apps / "appmanifest_993090.acf");
    if (!manifest.contains("AppState")) return NotInstalled;
    auto& app = manifest["AppState"];
    if (!app.is_object() || app["appid"] != "993090" || app["StateFlags"] != "4" ||
        app["installdir"] != "Lossless Scaling") return NotInstalled;
    if (app["LastOwner"] != owner) return WrongOwner;
    auto dir = apps / "common/Lossless Scaling";
    if (!fs::is_regular_file(dir / "LosslessScaling.exe") || !fs::is_regular_file(dir / "LosslessScaling.dll"))
        return FilesMissing;
    auto path = dir / "Lossless.dll";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return FilesMissing;
    std::unique_ptr<void, decltype(&CloseHandle)> lock(file, CloseHandle);
    // Version 3.2.2.0 (Steam build 19655272). Recheck the native ABI before accepting other binaries.
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || length.QuadPart != 7521280) return Unsupported;
    std::string image(size_t(length.QuadPart), '\0');
    DWORD bytes{};
    if (!ReadFile(file, image.data(), DWORD(image.size()), &bytes, nullptr) || bytes != image.size() ||
        sha256(image) != "626B196D799606CD4250B7B29E04228692AB70CF56A5D1BBB56D748C8219F0EB") return Unsupported;
    dll = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return dll ? Ok : LoadFailed;
}

int verifyInstallation(fs::path& library, HMODULE& dll) {
    if (sizeof(void*) != 8) return Unsupported;
#ifdef CHI_STEAM_HELPER
    fs::path steam = SteamHelper::CallRegister2Steam();
#else
    wchar_t root[1024]{};
    DWORD size = sizeof root;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                     nullptr, root, &size) != ERROR_SUCCESS) return SteamMissing;
    fs::path steam = root;
#endif
    if (!localRoot(steam) || !fs::is_regular_file(steam / "steam.exe")) return SteamMissing;
    DWORD account{}, bytes = sizeof account;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser",
                     RRF_RT_REG_DWORD, nullptr, &account, &bytes) != ERROR_SUCCESS || !account) return NoUser;
#ifdef CHI_STEAM_HELPER
    SteamHelper helper;
    if (!helper.VerSteamID(std::to_string(account))) return NoUser;
    auto owner = helper.ConvertToSteam64ID(std::to_string(account));
#else
    if (!fs::is_directory(steam / "userdata" / std::to_string(account))) return NoUser;
    auto owner = std::to_string(76561197960265728ull + account);
#endif
    // Cached paths skip the library scan, never the account, manifest or binary checks.
    int failure = NotInstalled;
    if (!library.empty()) {
        try {
            failure = loadVerified(library, owner, dll);
            if (!failure) return Ok;
        } catch (const fs::filesystem_error&) {
            failure = FilesMissing;
        }
    }
    auto index = steamFile(steam / "steamapps/libraryfolders.vdf");
    if (!index.contains("libraryfolders") || !index["libraryfolders"].is_object())
        return failure == NotInstalled ? IndexMissing : failure;
    for (auto& entry : index["libraryfolders"]) {
        if (!entry.is_object() || !entry["apps"].contains("993090") || !entry["path"].is_string()) continue;
        fs::path candidate = wide(entry["path"]);
        if (candidate == library) continue;
        int result = loadVerified(candidate, owner, dll);
        if (!result) {
            library = std::move(candidate);
            return Ok;
        }
        if (result != NotInstalled) failure = result;
    }
    return failure;
}

// LosslessScaling 3.2.2 UI.Core uses a process-wide callback without a context pointer.
// Keep it independent of Host lifetime, including during shutdown.
struct Report {
    int status = -1, width{}, height{}, outWidth{}, outHeight{}, error{};
    bool operator==(const Report&) const = default;
};
std::mutex reportMutex;
Report lastReport;
void __cdecl onStatus(int state, HWND, int w, int h, int ow, int oh, bool, float, int error) {
    std::lock_guard lock(reportMutex);
    lastReport = {state, w, h, ow, oh, error};
}

template<class F> F entry(HMODULE module, const char* name) {
    auto address = GetProcAddress(module, name);
    if (!address) throw LoadFailed;
    return std::bit_cast<F>(address);
}

// These exports control the entire output session. There is no texture-in / texture-out API.
using Apply = void(__cdecl*)(int, int, int, int, float, bool, int, bool,
                             int, int, int, float, float, int,
                             bool, bool, bool, bool,
                             int, int, bool, bool, int, int, bool,
                             int, int, int, int, int, int, bool, int);
// One anonymous mapping for one isolated child. No profile, username or token crosses the boundary.
struct Channel {
    wchar_t library[1024]{};
    HWND hwnd{};
    DWORD pid{}, parent{};
    int model{}, factor{}, osd{}, latency{}, queue{};
    int scaling{}, subtype{}, sharpness{};
    float target{}, ratio{};
    bool fast{}, adaptive{}, clip{}, nosync{}, vrr{}, hdr{}, dxgi{}, followRefresh{};
    std::atomic<bool> stop{}, pause{}, hide{};
    std::atomic<int> result{-1}, state{-1}, width{}, height{}, outWidth{}, outHeight{};
};
static_assert(std::atomic<int>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);

int hostSession(Channel& c) {
    fs::path library(c.library);
    HMODULE dll{};
    int result = verifyInstallation(library, dll);
    if (result) return result;
    std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(&FreeLibrary)> module(dll, FreeLibrary);
    auto init = entry<bool(__cdecl*)(decltype(&onStatus))>(dll, "Init");
    auto uninit = entry<void(__cdecl*)()>(dll, "UnInit");
    auto activate = entry<bool(__cdecl*)(HWND)>(dll, "Activate");
    auto apply = entry<Apply>(dll, "ApplySettings");
    auto refresh = entry<float(__cdecl*)()>(dll, "GetDwmRefreshRate");
    MSG pending{};
    PeekMessageW(&pending, nullptr, 0, 0, PM_NOREMOVE);
    if (!init(onStatus)) return InitFailed;
    struct Session {
        decltype(uninit) close;
        ~Session() { close(); }
    } session{uninit};

    if (library.native().size() >= std::size(c.library)) return FilesMissing;
    wcscpy_s(c.library, library.c_str());
    if (!c.hwnd) return Ok;
    winrt::handle parent(OpenProcess(SYNCHRONIZE, FALSE, c.parent));
    if (!parent) return WorkerFailed;
    HWND hwnd = c.hwnd;
    bool paused = true, hidden = c.hide;
    Report previous;
    ULONGLONG deadline = 0;
    while (!c.stop && alive(hwnd, c.pid) && WaitForSingleObject(parent.get(), 0) == WAIT_TIMEOUT) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return Ok;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        bool pause = c.pause;
        if (!pause && (paused || hidden != c.hide)) {
            hidden = c.hide;
            float target = c.target;
            if (c.followRefresh) {
                float hz = refresh();
                if (hz >= 24) target = std::clamp(hz - (c.vrr ? 3 : 0), 24.f, 360.f);
            }
            int mode = c.model == 1 ? int(c.adaptive) : c.model == 2 ? c.factor - 2 : 0;
            float ratio = c.ratio;
            if (ratio == -1) {
                MONITORINFO monitor{sizeof(MONITORINFO)};
                RECT area{};
                if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor) ||
                    !GetClientRect(hwnd, &area) || !area.right || !area.bottom) return InitFailed;
                auto& rect = monitor.rcMonitor;
                ratio = float(std::min((rect.right - rect.left) / area.right, (rect.bottom - rect.top) / area.bottom));
            }
            apply(ratio > 0, 0, c.scaling, c.subtype, ratio > 0 ? ratio : 1.f, false, c.sharpness, false,
                  c.model, c.fast, mode, float(c.factor), target, 100,
                  c.clip, false, false, false,
                  c.nosync || c.vrr ? 0 : 2, c.latency, c.vrr, c.hdr, c.dxgi ? 0 : 1, c.queue, c.osd && !hidden,
                  0, 0, 0, 0, 0, 0, false, 0);
        }
        if (pause != paused) {
            {
                std::lock_guard lock(reportMutex);
                lastReport = {};
            }
            if (!alive(hwnd, c.pid) || c.stop) return Ok;
            if (!activate(hwnd) && !pause) return InitFailed;
            paused = pause;
            previous = {};
            deadline = GetTickCount64() + 8000;
            c.state = paused ? 1 : 0;
        }
        Report r;
        {
            std::lock_guard lock(reportMutex);
            r = lastReport;
        }
        if (!paused) {
            if (r.error || (r.status < 0 && GetTickCount64() > deadline))
                return InitFailed;
            if (r.status == 0) return previous.status < 0 ? InitFailed : Ok;
            if (r.status >= 1 && previous != r) {
                previous = r;
                c.width = r.width;
                c.height = r.height;
                c.outWidth = r.outWidth;
                c.outHeight = r.outHeight;
                c.state = r.status;
            }
        }
        MsgWaitForMultipleObjects(0, nullptr, FALSE, 30, QS_ALLINPUT);
    }
    return Ok;
}

using View = std::unique_ptr<Channel, decltype(&UnmapViewOfFile)>;
View mapChannel(HANDLE file) {
    return View(static_cast<Channel*>(MapViewOfFile(file, FILE_MAP_WRITE, 0, 0, sizeof(Channel))), UnmapViewOfFile);
}

// Only pass this channel to the child. In particular, do not inherit engine protocol pipes.
winrt::handle launch(HANDLE channel) {
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof startup;
    SIZE_T bytes{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<BYTE> storage(bytes);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) return {};
    auto exe = program(GetCurrentProcessId());
    auto cmd = std::format(L"\"{}\" --lsfg-host {}", exe.native(), reinterpret_cast<uintptr_t>(channel));
    PROCESS_INFORMATION process{};
    bool ok = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                        &channel, sizeof channel, nullptr, nullptr) &&
              CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE,
                             EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW, nullptr, nullptr,
                             &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!ok) return {};
    CloseHandle(process.hThread);
    return winrt::handle(process.hProcess);
}

// The DLL's Enabled callback is a session status. Sample work submitted by this PID separately.
struct GpuActivity {
    struct Adapter { LUID id; ULONG nodes, sources; };
    std::vector<Adapter> adapters;
    GpuActivity() {
        winrt::com_ptr<IDXGIFactory1> factory;
        if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())))) return;
        for (UINT i = 0;; ++i) {
            winrt::com_ptr<IDXGIAdapter1> adapter;
            if (FAILED(factory->EnumAdapters1(i, adapter.put()))) break;
            DXGI_ADAPTER_DESC1 desc{};
            if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
            D3DKMT_QUERYSTATISTICS q{};
            q.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
            q.AdapterLuid = desc.AdapterLuid;
            if (D3DKMTQueryStatistics(&q) < 0) continue;
            auto& info = q.QueryResult.AdapterInformation;
            adapters.push_back({desc.AdapterLuid, info.NodeCount, info.VidPnSourceCount});
        }
    }
    std::pair<int64_t, int64_t> read(HANDLE process) const {
        int64_t gpu = -1, frames = -1;
        for (auto& a : adapters) {
            D3DKMT_QUERYSTATISTICS q{};
            q.AdapterLuid = a.id;
            q.hProcess = process;
            q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
            for (ULONG i = 0; i < a.nodes; ++i) {
                q.QueryProcessNode.NodeId = i;
                if (D3DKMTQueryStatistics(&q) >= 0)
                    gpu = std::max<int64_t>(0, gpu) + q.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
            }
            q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_VIDPNSOURCE;
            for (ULONG i = 0; i < a.sources; ++i) {
                q.QueryProcessVidPnSource.VidPnSourceId = i;
                if (D3DKMTQueryStatistics(&q) >= 0)
                    frames = std::max<int64_t>(0, frames) + q.QueryResult.ProcessVidPnSourceInformation.Frame;
            }
        }
        return {gpu, frames};
    }
};

int isolated(fs::path& library, std::stop_token stop = {}, Host* host = nullptr,
             HWND hwnd = nullptr, DWORD pid = 0, const Config* cfg = nullptr) {
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    winrt::handle file(CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0, sizeof(Channel), nullptr));
    if (!file) return WorkerFailed;
    auto view = mapChannel(file.get());
    if (!view) return WorkerFailed;
    Channel& c = *std::construct_at(view.get());
    if (library.native().size() < std::size(c.library)) wcscpy_s(c.library, library.c_str());
    c.parent = GetCurrentProcessId();
    if (cfg) {
        c.hwnd = hwnd;
        c.pid = pid;
        if (auto filter = cfg->scaling) {
            c.scaling = filter->type;
            c.subtype = filter->subtype;
            c.sharpness = int(std::round(std::min(cfg->strength, 1.f) * filter->sharpness));
            c.ratio = std::clamp(cfg->ratio, -1.f, 10.f);
        }
        c.model = !cfg->fg ? 0 : cfg->model == "lsfg" ? 1 : 2;
        c.factor = cfg->factor;
        c.fast = c.model && cfg->fast;
        c.adaptive = cfg->adaptive || cfg->pacer;
        c.target = float(cfg->target);
        c.followRefresh = cfg->fg && cfg->followRefresh;
        c.clip = cfg->clip;
        c.nosync = cfg->nosync;
        c.vrr = cfg->vrr;
        c.hdr = cfg->hdr;
        c.dxgi = cfg->dxgi;
        c.osd = cfg->osd;
        c.queue = cfg->queue - 1;
        c.latency = cfg->latency;
    }
    auto child = launch(file.get());
    if (!child) return WorkerFailed;
    // Also stop the owned worker if monitoring or publishing throws.
    struct ChildGuard {
        HANDLE process;
        Channel& channel;
        ~ChildGuard() {
            if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) return;
            channel.stop = true;
            if (WaitForSingleObject(process, 500) == WAIT_TIMEOUT) {
                TerminateProcess(process, WorkerFailed);
                WaitForSingleObject(process, 1000);
            }
        }
    } guard{child.get(), c};
    auto deadline = GetTickCount64() + 12000;
    Report previous;
    std::optional<GpuActivity> activity;
    ULONGLONG lastSample = 0, lastProgress = 0;
    int64_t lastGpu = -1, lastFrames = -1;
    while (WaitForSingleObject(child.get(), 25) == WAIT_TIMEOUT) {
        if (stop.stop_requested() && !c.stop) {
            c.stop = true;
            deadline = GetTickCount64() + (host ? 3000 : 500);
        }
        if ((c.stop || c.state <= 0) && GetTickCount64() >= deadline) {
            TerminateProcess(child.get(), TimedOut);
            WaitForSingleObject(child.get(), 1000);
            return TimedOut;
        }
        if (!host || c.stop) continue;
        c.pause = host->pause.load();
        c.hide = host->hide.load();
        Report r{c.state, c.width, c.height, c.outWidth, c.outHeight};
        auto now = GetTickCount64();
        if (r.status < 0 || (r == previous && (r.status != 2 || now - lastSample < 500))) continue;
        if (!activity) activity.emplace();
        auto [gpu, frames] = activity->read(child.get());
        if (previous.status != 2 || gpu != lastGpu || frames != lastFrames) lastProgress = now;
        lastGpu = gpu;
        lastFrames = frames;
        lastSample = now;
        previous = r;
        if (r.status > 0) deadline = now + 12000;
        publish(*host, {{"state", r.status == 2 ? "running" : r.status == 1 ? "paused" : "starting"},
                        {"gpu_ticks", gpu}, {"present_count", frames},
                        {"output_idle", r.status == 2 && gpu >= 0 && now - lastProgress >= 3000},
                        {"scaling", c.scaling}, {"scaling_subtype", c.subtype},
                        {"renderer", "lsfg"}, {"worker_pid", GetProcessId(child.get())},
                        {"width", r.width}, {"height", r.height}, {"output_width", r.outWidth},
                        {"output_height", r.outHeight}, {"generation", {{"model", cfg->fg ? cfg->model : "off"}}}});
    }
    DWORD code{};
    // An unexpected process exit can have the same exit code as a successful probe.
    if (!GetExitCodeProcess(child.get(), &code) || code >= std::size(messages) || c.result != int(code))
        return WorkerFailed;
    if (!code && !host) library = c.library;
    return int(code);
}
} // namespace

const char* lsfgMessage(int code) {
    return unsigned(code) < std::size(messages) ? messages[code] : messages[WorkerFailed];
}

int verifyLossless(fs::path& library, std::stop_token stop) try {
    return isolated(library, stop);
} catch (...) {
    return WorkerFailed;
}

int lsfgHost(std::wstring_view args) try {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    winrt::handle file(reinterpret_cast<HANDLE>(std::stoull(std::wstring(args))));
    auto view = mapChannel(file.get());
    if (!view || program(view->parent) != program(GetCurrentProcessId())) return WorkerFailed;
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int code;
    try {
        code = hostSession(*view);
    } catch (Result error) {
        code = error;
    } catch (...) {
        code = WorkerFailed;
    }
    winrt::uninit_apartment();
    view->result = code;
    return code;
} catch (...) {
    return WorkerFailed;
}

void runLsfg(std::stop_token stop, Host& host, HWND hwnd, DWORD pid, const Config& cfg) {
    auto library = host.lsfgLibrary;
    if (library.empty()) throw std::runtime_error("engine.lsfgMissing");
    int code = isolated(library, stop, &host, hwnd, pid, &cfg);
    if (code) throw std::runtime_error(lsfgMessage(code));
}
} // namespace chihaya
