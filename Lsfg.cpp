#include "pch.h"
#include "ChihayaScaling.h"
#include "Overlay.h"
#include <algorithm>
#include <bit>
#include <cstdio>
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
    if (!file || file.tellg() <= 0 || file.tellg() > 4 * 1024 * 1024) {
        return {};
    }
    std::string bytes(size_t(file.tellg()), '\0');
    if (!file.seekg(0).read(bytes.data(), bytes.size())) {
        return {};
    }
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
        if (in.peek() != '"' || !(in >> std::quoted(key) >> std::ws) || stack.back()->contains(key)) {
            return {};
        }
        auto& item = (*stack.back())[key];
        if (in.peek() == '{' && stack.size() < 8) {
            in.get();
            item = Json::object();
            stack.push_back(&item);
        } else if (in.peek() == '"' && in >> std::quoted(value)) {
            item = std::move(value);
        } else {
            return {};
        }
    }
    if (stack.size() != 1) {
        return {};
    }
    return root;
}

enum Result : int {
    Ok,
    SteamMissing,
    IndexMissing,
    NotInstalled,
    NoUser,
    WrongOwner,
    FilesMissing,
    Unsupported,
    LoadFailed,
    InitFailed,
    WorkerFailed,
    TimedOut,
    CaptureUnavailable
};
constexpr const char* messages[] = {
    "lsReady",        "lsSteamMissing", "lsIndexMissing",      "lsNotInstalled", "lsNoUser",
    "lsWrongOwner",   "lsFilesMissing", "lsUnsupported",       "lsLoadFailed",   "engine.lsfgInit",
    "lsWorkerFailed", "lsTimedOut",     "lsCaptureUnavailable"};
bool localRoot(const fs::path& path) {
    return path.is_absolute() && path.root_name().native().size() == 2 &&
           GetDriveTypeW(path.root_path().c_str()) == DRIVE_FIXED;
}

// Shared by the probe and every subsequent session. LastOwner is local evidence, not a Steam entitlement.
int loadVerified(const fs::path& root, const std::string& owner, HMODULE& dll, bool& modern) {
    if (!localRoot(root)) {
        return NotInstalled;
    }
    auto apps = root / "steamapps";
    auto manifest = steamFile(apps / "appmanifest_993090.acf");
    if (!manifest.contains("AppState")) {
        return NotInstalled;
    }
    auto& app = manifest["AppState"];
    if (!app.is_object() || app["appid"] != "993090" || app["StateFlags"] != "4" ||
        app["installdir"] != "Lossless Scaling") {
        return NotInstalled;
    }
    if (app["LastOwner"] != owner) {
        return WrongOwner;
    }
    auto dir = apps / "common/Lossless Scaling";
    if (!fs::is_regular_file(dir / "LosslessScaling.exe") || !fs::is_regular_file(dir / "LosslessScaling.dll")) {
        return FilesMissing;
    }
    auto path = dir / "Lossless.dll";
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
        return FilesMissing;
    }
    std::unique_ptr<void, decltype(&CloseHandle)> lock(file, CloseHandle);
    // Steam builds 19655272 and 27515791 have different model and capture IDs.
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length) || (length.QuadPart != 7521280 && length.QuadPart != 6267904)) {
        return Unsupported;
    }
    std::string image(size_t(length.QuadPart), '\0');
    modern = length.QuadPart == 6267904;
    DWORD bytes{};
    const char* expected = "626B196D799606CD4250B7B29E04228692AB70CF56A5D1BBB56D748C8219F0EB";
    if (modern) {
        expected = "91BF76C28891DE37B93EBF34C21B4F195DA518A0A6F69E9F5DD642E04BB0D540";
    }
    if (!ReadFile(file, image.data(), DWORD(image.size()), &bytes, nullptr) || bytes != image.size() ||
        sha256(image) != expected) {
        return Unsupported;
    }
    // Keep relative config.ini lookup consistent from DLL initialization onward.
    fs::current_path(dir);
    dll = LoadLibraryExW(path.c_str(), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dll) {
        return LoadFailed;
    }
    return Ok;
}

int verifyInstallation(fs::path& library, HMODULE& dll, bool& modern) {
    if (sizeof(void*) != 8) {
        return Unsupported;
    }
#ifdef CHI_STEAM_HELPER
    fs::path steam = SteamHelper::CallRegister2Steam();
#else
    wchar_t root[1024]{};
    DWORD size = sizeof root;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, root, &size) !=
        ERROR_SUCCESS) {
        return SteamMissing;
    }
    fs::path steam = root;
#endif
    if (!localRoot(steam) || !fs::is_regular_file(steam / "steam.exe")) {
        return SteamMissing;
    }
    DWORD account{}, bytes = sizeof account;
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser", RRF_RT_REG_DWORD,
                     nullptr, &account, &bytes) != ERROR_SUCCESS ||
        !account) {
        return NoUser;
    }
#ifdef CHI_STEAM_HELPER
    SteamHelper helper;
    if (!helper.VerSteamID(std::to_string(account))) {
        return NoUser;
    }
    auto owner = helper.ConvertToSteam64ID(std::to_string(account));
#else
    if (!fs::is_directory(steam / "userdata" / std::to_string(account))) {
        return NoUser;
    }
    auto owner = std::to_string(76561197960265728ull + account);
#endif
    // Cached paths skip the library scan, never the account, manifest or binary checks.
    int failure = NotInstalled;
    if (!library.empty()) {
        try {
            failure = loadVerified(library, owner, dll, modern);
            if (!failure) {
                return Ok;
            }
        } catch (const fs::filesystem_error&) {
            failure = FilesMissing;
        }
    }
    auto index = steamFile(steam / "steamapps/libraryfolders.vdf");
    if (!index.contains("libraryfolders") || !index["libraryfolders"].is_object()) {
        if (failure == NotInstalled) {
            return IndexMissing;
        }
        return failure;
    }
    for (auto& entry : index["libraryfolders"]) {
        if (!entry.is_object() || !entry["apps"].contains("993090") || !entry["path"].is_string()) {
            continue;
        }
        fs::path candidate = wide(entry["path"]);
        if (candidate == library) {
            continue;
        }
        int result = loadVerified(candidate, owner, dll, modern);
        if (!result) {
            library = std::move(candidate);
            return Ok;
        }
        if (result != NotInstalled) {
            failure = result;
        }
    }
    return failure;
}

// LosslessScaling UI.Core uses a process-wide callback without a context pointer.
// Keep it independent of Host lifetime, including during shutdown.
struct Report {
    int status = -1, width{}, height{}, outWidth{}, outHeight{}, error{};
    bool operator==(const Report&) const = default;
};
std::mutex reportMutex;
Report lastReport;
std::atomic<bool> reportChanged{};
void __cdecl onStatus(int state, HWND, int w, int h, int ow, int oh, bool, float, int error) {
    std::lock_guard lock(reportMutex);
    Report next{state, w, h, ow, oh, error};
    if (next != lastReport) {
        lastReport = next;
        reportChanged.store(true, std::memory_order_release);
    }
}

// WGC 的后续进度回调不能覆盖尚未交给消息线程的首个错误。
void __cdecl onLsfg4WgcStatus(int state, HWND, int w, int h, int ow, int oh, bool, float, int error) {
    std::lock_guard lock(reportMutex);
    if (lastReport.error) {
        return;
    }
    Report next{state, w, h, ow, oh, error};
    if (next != lastReport) {
        lastReport = next;
        reportChanged.store(true, std::memory_order_release);
    }
}

// 每个子进程只承载一个会话。两次取快照之间的 1 -> 2 不能丢掉背景窗重排请求。
bool backdropPending = false;
void __cdecl onLsfg4DxgiStatus(int state, HWND, int w, int h, int ow, int oh, bool, float, int error) {
    std::lock_guard lock(reportMutex);
    Report next{state, w, h, ow, oh, error};
    if (next == lastReport) {
        return;
    }
    if (state == 1) {
        backdropPending = true;
    }
    lastReport = next;
    reportChanged.store(true, std::memory_order_release);
}

// 只有消息线程读取快照。读写双方都在锁内更新标志，避免清掉刚到的回调。
void readReport(Report& snapshot, bool* arrange = nullptr) {
    if (reportChanged.load(std::memory_order_acquire)) {
        std::lock_guard lock(reportMutex);
        snapshot = lastReport;
        if (arrange && backdropPending) {
            *arrange = true;
            backdropPending = false;
        }
        reportChanged.store(false, std::memory_order_relaxed);
    }
}

template <class F> F entry(HMODULE module, const char* name) {
    auto address = GetProcAddress(module, name);
    if (!address) {
        throw LoadFailed;
    }
    return std::bit_cast<F>(address);
}

// These exports control the entire output session. There is no texture-in / texture-out API.
using Apply = void(__cdecl*)(int, int, int, int, float, bool, int, bool, int, int, int, float, float, int, bool, bool,
                             bool, bool, int, int, bool, bool, int, int, bool, int, int, int, int, int, int, bool, int);
// One anonymous mapping for one isolated child. No profile, username or token crosses the boundary.
struct Channel {
    wchar_t library[1024]{};
    HWND hwnd{};
    DWORD pid{}, parent{};
    int model{}, factor{}, osd{}, latency{}, queue{}, flowScale{100};
    int scaling{}, subtype{}, sharpness{};
    int dllLifetime{};
    int settingsDiagnostic{};
    char settingsLog[1024]{};
    std::atomic<bool> settingsReady{};
    float target{}, ratio{};
    bool supports4{}, fast{}, adaptive{}, clip{}, nosync{}, vrr{}, hdr{}, dxgi{}, followRefresh{};
    bool fill{};
    std::atomic<bool> stop{}, hide{};
    std::atomic<int> result{-1}, state{-1}, width{}, height{}, outWidth{}, outHeight{};
    // 1/2: Activate；3/4: UnInit；5/6: FreeLibrary；7/8: COM 公寓关闭前后。
    std::atomic<int> shutdownStage{};
    int resumeBackdrop{};
    int wgcReports{};
    std::atomic<unsigned> reportSequence{};
};
static_assert(std::atomic<int>::is_always_lock_free && std::atomic<bool>::is_always_lock_free);
static_assert(std::atomic<unsigned>::is_always_lock_free);

// 状态码可以连续不变。单写者用奇数标记写入中，父进程遇到半份报告就等下一轮。
bool readWgcReport(const Channel& c, Report& r) {
    unsigned before = c.reportSequence.load();
    if (before & 1) {
        return false;
    }
    Report next{c.state, c.width, c.height, c.outWidth, c.outHeight};
    if (before != c.reportSequence.load()) {
        return false;
    }
    r = next;
    return true;
}

// 仅记录显式启用诊断的预览模型首次实际调用，不把会话计数误当作画质证据。
void reportLsfg4Settings(Channel& channel, int model, int capture, int mode, int sync, int factor, int flow,
                        int queue, int latency, bool fast, bool hdr, bool vrr, bool clip, int fit,
                        float scale, float target) noexcept {
    if (channel.settingsDiagnostic != 1) {
        return;
    }
    channel.settingsDiagnostic = 2;
    try {
        Json j = Json::object();
        j["event"] = "lsfg4_sdk_settings";
        if (channel.model == 2) {
            j["event"] = "lsfg31_sdk_settings";
        }
        j["native_model"] = model;
        j["capture_api"] = capture;
        j["mode"] = mode;
        j["sync"] = sync;
        j["factor"] = factor;
        j["flow_scale"] = flow;
        j["queue"] = queue;
        j["latency"] = latency;
        j["fast"] = fast;
        j["hdr"] = hdr;
        j["vrr"] = vrr;
        j["clip"] = clip;
        j["fit"] = fit;
        j["scale"] = scale;
        j["target"] = target;
        auto text = j.dump();
        if (text.size() < std::size(channel.settingsLog)) {
            memcpy(channel.settingsLog, text.c_str(), text.size() + 1);
            channel.settingsReady.store(true, std::memory_order_release);
        }
    } catch (...) {
        // 可选诊断失败不能改变已启动 SDK 会话的行为。
    }
}

// 子进程只继承匿名映射，不继承协议管道。一次实参诊断由父进程输出，避免丢失或管道泄漏。
void forwardSettings(Channel& channel) noexcept {
    if (channel.settingsReady.exchange(false, std::memory_order_acquire)) {
        fprintf(stderr, "%s\n", channel.settingsLog);
        fflush(stderr);
    }
}

void waitForDxgiOutput(Channel& c, HANDLE parent);

// DXGI 排除了输出窗，但仍能采到黑色背景窗。只调整本工作进程的背景窗，
// 目标切到后台时不干预用户的窗口顺序。
bool arrangeDxgiBackdrop(HWND target) {
    if (GetForegroundWindow() != target) {
        return false;
    }
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, L"LosslessScalingBlk", nullptr));) {
        DWORD pid{};
        GetWindowThreadProcessId(w, &pid);
        if (pid != GetCurrentProcessId() || !IsWindowVisible(w)) {
            continue;
        }
        return SetWindowPos(w, target, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER) !=
               FALSE;
    }
    return false;
}


int hostSession(Channel& c) {
    fs::path library(c.library);
    HMODULE dll{};
    bool& modern = c.supports4;
    int result = verifyInstallation(library, dll, modern);
    if (result) {
        return result;
    }
    auto release = [&](HMODULE handle) {
        c.shutdownStage = 5;
        FreeLibrary(handle);
        c.shutdownStage = 6;
    };
    std::unique_ptr<std::remove_pointer_t<HMODULE>, decltype(release)> module(dll, release);
    if (!modern) {
        c.dllLifetime = 0;
        c.settingsDiagnostic = 0;
    }
    if (c.dllLifetime == 1 && modern) {
        // 隔离进程仍会先后关闭 STA 与进程 MTA。COM 清理可能调用 DLL 中的代码，
        // 因此候选路径将已核验的 DLL 固定到子进程退出，不能在 UnInit 后提前卸载。
        HMODULE keep{};
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                               reinterpret_cast<LPCWSTR>(dll), &keep)) {
            return LoadFailed;
        }
    }
    if (!modern && c.model == 1) {
        return Unsupported;
    }
    // Capture checks VerifyVersionInfoW in the host's manifest context, even after a successful Init.
    auto supportsBuild = entry<bool(__cdecl*)(DWORD)>(dll, "IsWindowsBuildAtLeast");
    if (!supportsBuild(19041)) {
        return CaptureUnavailable;
    }
    int nativeModel = c.model;
    if (!modern && nativeModel) {
        --nativeModel;
    }
    const int capture = int(modern == c.dxgi);
    auto init = entry<bool(__cdecl*)(decltype(&onStatus))>(dll, "Init");
    auto uninit = entry<void(__cdecl*)()>(dll, "UnInit");
    auto activate = entry<bool(__cdecl*)(HWND)>(dll, "Activate");
    auto apply = entry<Apply>(dll, "ApplySettings");
    auto refresh = entry<float(__cdecl*)()>(dll, "GetDwmRefreshRate");
    MSG pending{};
    PeekMessageW(&pending, nullptr, 0, 0, PM_NOREMOVE);
    auto callback = onStatus;
    bool wgcReports = false;
    if (c.resumeBackdrop == 1) {
        if (modern) {
            if (nativeModel == 1) {
                if (capture == 1) {
                    callback = onLsfg4DxgiStatus;
                }
            }
        }
    } else if (c.wgcReports == 1) {
        if (modern) {
            if (nativeModel == 1) {
                if (capture == 0) {
                    callback = onLsfg4WgcStatus;
                    wgcReports = true;
                }
            }
        }
    }
    if (!init(callback)) {
        return InitFailed;
    }
    struct Session {
        decltype(uninit) close;
        Channel& channel;
        ~Session() {
            channel.shutdownStage = 3;
            close();
            channel.shutdownStage = 4;
        }
    } session{uninit, c};

    if (library.native().size() >= std::size(c.library)) {
        return FilesMissing;
    }
    wcscpy_s(c.library, library.c_str());
    if (!c.hwnd) {
        return Ok;
    }
    winrt::handle parent(OpenProcess(SYNCHRONIZE, FALSE, c.parent));
    if (!parent) {
        return WorkerFailed;
    }
    HWND hwnd = c.hwnd;
    bool started = false, hidden = c.hide;
    bool arrangeBackdrop = false;
    Report previous, r;
    ULONGLONG deadline = 0;
    HANDLE parentHandle = parent.get();
    if (WaitForSingleObject(parentHandle, 0) != WAIT_TIMEOUT) {
        return Ok;
    }
    while (!c.stop && alive(hwnd, c.pid)) {
        MSG msg{};
        int count = 0;
        while ((!wgcReports || count < 32) && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                return Ok;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
            if (wgcReports) {
                ++count;
                if (c.stop) {
                    break;
                }
            }
        }
        if (wgcReports && (c.stop || WaitForSingleObject(parentHandle, 0) != WAIT_TIMEOUT || !alive(hwnd, c.pid))) {
            break;
        }
        if (!started || hidden != c.hide) {
            hidden = c.hide;
            float target = c.target;
            if (c.followRefresh) {
                float hz = refresh();
                if (hz >= 24) {
                    if (c.vrr) {
                        hz -= 3;
                    }
                    target = std::clamp(hz, 24.f, 360.f);
                }
            }
            int mode = int(c.model && c.adaptive);
            if (c.model == 3) {
                mode = c.factor - 2;
            }
            float ratio = c.ratio;
            if (ratio == -1) {
                MONITORINFO monitor{sizeof(MONITORINFO)};
                RECT area{};
                if (!GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &monitor) ||
                    !GetClientRect(hwnd, &area) || !area.right || !area.bottom) {
                    return InitFailed;
                }
                auto& rect = monitor.rcMonitor;
                ratio = float(std::min((rect.right - rect.left) / area.right, (rect.bottom - rect.top) / area.bottom));
            }
            int fit = 0;
            float scale = 1.f;
            if (ratio > 0) {
                scale = ratio;
            } else if (c.fill) {
                // 复现本机 3.3 原版的自动填充配置，保留该配置中的 1.5 倍参数。
                // TODO(LS)：用非等宽高比的动态源核对填充边界，并复测 3.2.2 的适配行为。
                fit = 1;
                scale = 1.5f;
            }
            int sync = 2;
            if (c.nosync || c.vrr) {
                sync = 0;
            }
            apply(ratio > 0, fit, c.scaling, c.subtype, scale, false, c.sharpness, false, nativeModel, c.fast, mode,
                  float(c.factor), target, c.flowScale, c.clip, false, false, false, sync, c.latency, c.vrr, c.hdr,
                  capture, c.queue, c.osd && !hidden, 0, 0, 0, 0, 0, 0, false, 0);
            reportLsfg4Settings(c, nativeModel, capture, mode, sync, c.factor, c.flowScale,
                               c.queue, c.latency, c.fast, c.hdr, c.vrr, c.clip, fit, scale, target);
        }
        if (!started) {
            {
                std::lock_guard lock(reportMutex);
                lastReport = {};
                backdropPending = false;
                reportChanged.store(false, std::memory_order_relaxed);
            }
            if (!alive(hwnd, c.pid) || c.stop) {
                return Ok;
            }
            if (!activate(hwnd)) {
                return InitFailed;
            }
            arrangeBackdrop = modern && c.dxgi;
            if (arrangeBackdrop) {
                waitForDxgiOutput(c, parent.get());
            }
            started = true;
            previous = {};
            deadline = GetTickCount64() + 8000;
            c.state = 0;
        }
        if (callback == onLsfg4DxgiStatus) {
            readReport(r, &arrangeBackdrop);
        } else {
            readReport(r);
        }
        {
            if (r.error || (r.status < 0 && GetTickCount64() > deadline)) {
                return InitFailed;
            }
            if (r.status == 0) {
                if (previous.status < 0) {
                    return InitFailed;
                }
                return Ok;
            }
            if (modern && c.dxgi && r.status == 1) {
                arrangeBackdrop = true;
            }
            if (arrangeBackdrop && r.status == 2 && arrangeDxgiBackdrop(hwnd)) {
                arrangeBackdrop = false;
            }
            if (r.status >= 1 && previous != r) {
                previous = r;
                if (wgcReports) {
                    ++c.reportSequence;
                }
                c.width = r.width;
                c.height = r.height;
                c.outWidth = r.outWidth;
                c.outHeight = r.outHeight;
                c.state = r.status;
                if (wgcReports) {
                    ++c.reportSequence;
                }
            }
        }
        if (wgcReports && count == 32) {
            continue;
        }
        // 父进程退出和窗口消息共用一次等待，保留轮询停止请求的超时上限。
        DWORD wake = MsgWaitForMultipleObjects(1, &parentHandle, FALSE, 30, QS_ALLINPUT);
        if (wake != WAIT_TIMEOUT && wake != WAIT_OBJECT_0 + 1) {
            break;
        }
    }
    // 主动结束时先关闭输出。Fast 模式仍可能有呈现回调在途，直接 UnInit 偶发异常退出。
    // 只在本子进程中泵消息，等待有上限，父进程仍保留超时回收。
    if (wgcReports && started && c.stop) {
        // 停止可能跳过本轮 readReport。按已收到的最新状态决定是否再切换输出。
        readReport(previous);
        if (previous.error) {
            return InitFailed;
        }
        r = previous;
    }
    if (started && c.stop && alive(hwnd, c.pid) && previous.status == 2) {
        c.shutdownStage = 1;
        activate(hwnd);
        c.shutdownStage = 2;
        auto until = GetTickCount64() + 900;
        while (GetTickCount64() < until) {
            MSG msg{};
            int count = 0;
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (wgcReports && (msg.message == WM_QUIT || GetTickCount64() >= until)) {
                    return Ok;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
                if (wgcReports && ++count == 32) {
                    break;
                }
            }
            readReport(r);
            if (r.status <= 0) {
                break;
            }
            if (wgcReports) {
                if (WaitForSingleObject(parentHandle, 0) != WAIT_TIMEOUT) {
                    break;
                }
                if (count == 32) {
                    continue;
                }
            }
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
        }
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
    if (!InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) {
        return {};
    }
    auto exe = program(GetCurrentProcessId());
    auto cmd = std::format(L"\"{}\" --lsfg-host {}", exe.native(), reinterpret_cast<uintptr_t>(channel));
    PROCESS_INFORMATION process{};
    bool ok =
        UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, &channel,
                                  sizeof channel, nullptr, nullptr) &&
        CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, TRUE, EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW,
                       nullptr, nullptr, &startup.StartupInfo, &process);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!ok) {
        return {};
    }
    CloseHandle(process.hThread);
    return winrt::handle(process.hProcess);
}

// The DLL's Enabled callback is a session status. Sample work submitted by this PID separately.
struct GpuAdapter {
    LUID id;
    ULONG nodes, sources, segments;
};

std::vector<GpuAdapter> gpuAdapters(HWND target) {
    std::vector<GpuAdapter> adapters;
    auto monitor = MonitorFromWindow(target, MONITOR_DEFAULTTONEAREST);
    winrt::com_ptr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(factory.put())))) {
        return adapters;
    }
    for (UINT i = 0;; ++i) {
        winrt::com_ptr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, adapter.put()))) {
            break;
        }
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            continue;
        }
        // Hybrid drivers may expose the same process counters through both adapters.
        bool attached = false;
        for (UINT j = 0;; ++j) {
            winrt::com_ptr<IDXGIOutput> output;
            if (FAILED(adapter->EnumOutputs(j, output.put()))) {
                break;
            }
            DXGI_OUTPUT_DESC screen{};
            if (SUCCEEDED(output->GetDesc(&screen)) && screen.AttachedToDesktop && screen.Monitor == monitor) {
                attached = true;
                break;
            }
        }
        if (!attached) {
            continue;
        }
        D3DKMT_QUERYSTATISTICS q{};
        q.Type = D3DKMT_QUERYSTATISTICS_ADAPTER;
        q.AdapterLuid = desc.AdapterLuid;
        if (D3DKMTQueryStatistics(&q) < 0) {
            continue;
        }
        auto& info = q.QueryResult.AdapterInformation;
        adapters.push_back({desc.AdapterLuid, info.NodeCount, info.VidPnSourceCount, info.NbSegments});
        break;
    }
    return adapters;
}

int64_t gpuTicks(const std::vector<GpuAdapter>& adapters, HANDLE process, std::vector<int64_t>* nodes = nullptr) {
    int64_t gpu = -1;
    for (auto& a : adapters) {
        D3DKMT_QUERYSTATISTICS q{};
        q.AdapterLuid = a.id;
        q.hProcess = process;
        q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_NODE;
        for (ULONG i = 0; i < a.nodes; ++i) {
            q.QueryProcessNode.NodeId = i;
            int64_t ticks = -1;
            if (D3DKMTQueryStatistics(&q) >= 0) {
                ticks = q.QueryResult.ProcessNodeInformation.RunningTime.QuadPart;
            }
            if (ticks >= 0) {
                gpu = std::max<int64_t>(0, gpu) + ticks;
            }
            if (nodes) {
                nodes->push_back(ticks);
            }
        }
    }
    return gpu;
}

int64_t presentCount(const std::vector<GpuAdapter>& adapters, HANDLE process) {
    int64_t frames = -1;
    for (auto& a : adapters) {
        D3DKMT_QUERYSTATISTICS q{};
        q.AdapterLuid = a.id;
        q.hProcess = process;
        q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_VIDPNSOURCE;
        for (ULONG i = 0; i < a.sources; ++i) {
            q.QueryProcessVidPnSource.VidPnSourceId = i;
            if (D3DKMTQueryStatistics(&q) >= 0) {
                frames = std::max<int64_t>(0, frames) + q.QueryResult.ProcessVidPnSourceInformation.Frame;
            }
        }
    }
    return frames;
}

// DXGI queues a foreground event for LosslessScalingBlk during startup. Processing
// it before the rendering thread is ready can suspend the session permanently.
// Let the worker present first. Some drivers expose no counters, so bound the wait.
void waitForDxgiOutput(Channel& c, HANDLE parent) {
    const auto deadline = GetTickCount64() + 800;
    auto adapters = gpuAdapters(c.hwnd);
    auto process = GetCurrentProcess();
    auto initial = presentCount(adapters, process);
    while (!c.stop && GetTickCount64() < deadline) {
        if (WaitForSingleObject(parent, 20) != WAIT_TIMEOUT || !alive(c.hwnd, c.pid)) {
            break;
        }
        if (initial >= 0 && presentCount(adapters, process) >= initial + 4) {
            break;
        }
    }
}

// 仅供父进程区分手动暂停和正常退出，不是子进程的退出码。
int isolated(fs::path& library, std::stop_token stop = {}, Host* host = nullptr, HWND hwnd = nullptr, DWORD pid = 0,
             const Config* cfg = nullptr, bool* supports4 = nullptr) {
    SECURITY_ATTRIBUTES attributes{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    winrt::handle file(
        CreateFileMappingW(INVALID_HANDLE_VALUE, &attributes, PAGE_READWRITE, 0, sizeof(Channel), nullptr));
    if (!file) {
        return WorkerFailed;
    }
    auto view = mapChannel(file.get());
    if (!view) {
        return WorkerFailed;
    }
    Channel& c = *std::construct_at(view.get());
    if (library.native().size() < std::size(c.library)) {
        wcscpy_s(c.library, library.c_str());
    }
    c.parent = GetCurrentProcessId();
    bool hidden = false;
    if (host) {
        hidden = host->hide.load();
        c.hide = hidden;
    }
    ClipGuard cursor;
    bool manageCursor = false;
    if (cfg) {
        c.hwnd = hwnd;
        c.pid = pid;
        if (auto filter = cfg->scaling) {
            c.scaling = filter->type;
            c.subtype = filter->subtype;
            c.sharpness = int(std::round(std::min(cfg->strength, 1.f) * filter->sharpness));
            c.ratio = std::clamp(cfg->ratio, -1.f, 10.f);
            c.fill = cfg->lsFill;
        }
        if (cfg->fg) {
            if (cfg->model == "lsfg4") {
                c.model = 1;
            } else if (cfg->model == "lsfg") {
                c.model = 2;
            } else {
                c.model = 3;
            }
        }
        if (cfg->implementationStandard == 103) {
            if (cfg->model == "lsfg") {
                if (cfg->fg) {
                    c.dllLifetime = 1;
                    c.settingsDiagnostic = 1;
                }
            } else if (cfg->model == "lsfg4") {
                if (cfg->fg) {
                    c.dllLifetime = 1;
                    c.settingsDiagnostic = 1;
                }
            }
        } else if (cfg->implementationStandard == 2147483647) {
            if (cfg->model == "lsfg") {
                if (cfg->fg) {
                    c.dllLifetime = 1;
                }
            } else if (cfg->model == "lsfg4") {
                if (cfg->fg) {
                    c.dllLifetime = 1;
                    c.settingsDiagnostic = 1;
                    if (cfg->dxgi) {
                        c.resumeBackdrop = 1;
                    } else {
                        c.wgcReports = 1;
                    }
                }
            }
        }
        c.factor = cfg->factor;
        if (c.model == 1 || c.model == 2) {
            c.flowScale = cfg->lsFlowScale;
        }
        c.fast = c.model && cfg->fast;
        c.adaptive = cfg->adaptive || cfg->pacer;
        c.target = float(cfg->target);
        c.followRefresh = cfg->fg && cfg->followRefresh;
        int version = cfg->implementationStandard;
        if (version == 100) {
            c.clip = cfg->clip;
        } else if (version == 101) {
            c.clip = cfg->clip;
        } else if (version == 102) {
            c.clip = cfg->clip;
        } else if (version == 103) {
            c.clip = cfg->clip;
        } else if (version == 2147483647) {
            // 子进程被强杀时没机会解锁，改由父进程管。
            manageCursor = cfg->clip;
            c.clip = false;
        }
        c.nosync = cfg->nosync;
        c.vrr = cfg->vrr;
        c.hdr = cfg->hdr;
        c.dxgi = cfg->dxgi;
        c.osd = cfg->osd;
        c.queue = cfg->queue - 1;
        c.latency = cfg->latency;
    }
    auto child = launch(file.get());
    if (!child) {
        return WorkerFailed;
    }
    // Also stop the owned worker if monitoring or publishing throws.
    struct ChildGuard {
        HANDLE process;
        Channel& channel;
        ~ChildGuard() {
            if (WaitForSingleObject(process, 0) != WAIT_TIMEOUT) {
                return;
            }
            channel.stop = true;
            if (WaitForSingleObject(process, 500) == WAIT_TIMEOUT) {
                TerminateProcess(process, WorkerFailed);
                WaitForSingleObject(process, 1000);
            }
        }
    } guard{child.get(), c};
    const DWORD workerPid = GetProcessId(child.get());
    auto deadline = GetTickCount64() + 12000;
    Report previous;
    std::optional<std::vector<GpuAdapter>> adapters;
    ULONGLONG lastSample = 0, lastProgress = 0;
    int64_t lastGpu = -1, lastFrames = -1;
    bool pausing = false;
    while (WaitForSingleObject(child.get(), 25) == WAIT_TIMEOUT) {
        forwardSettings(c);
        if (!c.stop && (stop.stop_requested() || (host && host->pause))) {
            pausing = !stop.stop_requested();
            c.stop = true;
            deadline = GetTickCount64() + 500;
            if (host) {
                deadline += 2500;
            }
        }
        if (manageCursor) {
            cursor.updateLossless(hwnd, pid, !c.stop && c.state == 2);
        }
        if ((c.stop || c.state <= 0) && GetTickCount64() >= deadline) {
            TerminateProcess(child.get(), TimedOut);
            WaitForSingleObject(child.get(), 1000);
            return TimedOut;
        }
        if (!host || c.stop) {
            continue;
        }
        // 只有父进程写入 hide。重复写入会使子进程读取的共享缓存行失效。
        bool requested = host->hide.load();
        if (requested != hidden) {
            hidden = requested;
            c.hide = hidden;
        }
        Report r;
        if (c.wgcReports == 1) {
            if (!readWgcReport(c, r)) {
                continue;
            }
        } else {
            r = Report{c.state, c.width, c.height, c.outWidth, c.outHeight};
        }
        auto now = GetTickCount64();
        if (r.status < 0 || (r == previous && (r.status == 0 || now - lastSample < 500))) {
            continue;
        }
        if (!adapters) {
            adapters = gpuAdapters(c.hwnd);
        }
        auto gpu = gpuTicks(*adapters, child.get());
        auto frames = presentCount(*adapters, child.get());
        if (previous.status != 2 || gpu != lastGpu || frames != lastFrames) {
            lastProgress = now;
        }
        lastGpu = gpu;
        lastFrames = frames;
        lastSample = now;
        previous = r;
        if (r.status > 0) {
            deadline = now + 12000;
        }
        const char* state = "starting";
        if (r.status == 2) {
            state = "running";
        }
        if (r.status == 1) {
            state = "paused";
        }
        const char* model = "off";
        if (cfg->fg) {
            model = cfg->model.c_str();
        }
        // 直接填充对象，避免初始化列表为每对键值构造临时 JSON 数组。
        Json sample = Json::object();
        sample["state"] = state;
        sample["gpu_ticks"] = gpu;
        sample["present_count"] = frames;
        sample["output_idle"] = r.status == 2 && gpu >= 0 && now - lastProgress >= 3000;
        sample["scaling"] = c.scaling;
        sample["scaling_subtype"] = c.subtype;
        sample["renderer"] = "lsfg";
        sample["worker_pid"] = workerPid;
        sample["width"] = r.width;
        sample["height"] = r.height;
        sample["output_width"] = r.outWidth;
        sample["output_height"] = r.outHeight;
        auto& generation = sample["generation"];
        generation["model"] = model;
        generation["fast"] = c.fast;
        generation["host_dll_lifetime"] = c.dllLifetime;
        publish(*host, std::move(sample));
    }
    DWORD code{};
    forwardSettings(c);
    // An unexpected process exit can have the same exit code as a successful probe.
    if (!GetExitCodeProcess(child.get(), &code) || code >= std::size(messages) || c.result != int(code)) {
        fprintf(stderr, "LSFG worker exit: code=0x%08lX result=%d shutdown_stage=%d\n",
                code, c.result.load(), c.shutdownStage.load());
        return WorkerFailed;
    }
    if (code != Ok) {
        fprintf(stderr, "LSFG worker error: code=%lu shutdown_stage=%d\n", code, c.shutdownStage.load());
    }
    if (!code && pausing) {
        return manualPause;
    }
    if (!code && !host) {
        library = c.library;
        if (supports4) {
            *supports4 = c.supports4;
        }
    }
    return int(code);
}
} // namespace

Json losslessActivity(DWORD pid) {
    winrt::handle process(OpenProcess(PROCESS_QUERY_INFORMATION | SYNCHRONIZE, FALSE, pid));
    if (!process || (_wcsicmp(program(pid).filename().c_str(), L"LosslessScaling.exe") &&
                     program(pid) != program(GetCurrentProcessId()))) {
        throw std::runtime_error("lsFilesMissing");
    }
    auto target = GetForegroundWindow();
    auto adapters = gpuAdapters(target);
    if (!target || adapters.empty()) {
        throw std::runtime_error("lsWorkerFailed");
    }
    auto id = adapters.front().id;
    Json memory = Json::array();
    for (ULONG i = 0; i < adapters.front().segments; ++i) {
        D3DKMT_QUERYSTATISTICS q{};
        q.Type = D3DKMT_QUERYSTATISTICS_PROCESS_SEGMENT;
        q.AdapterLuid = id;
        q.hProcess = process.get();
        q.QueryProcessSegment.SegmentId = i;
        if (D3DKMTQueryStatistics(&q) >= 0) {
            memory.push_back(q.QueryResult.ProcessSegmentInformation.BytesCommitted);
        } else {
            memory.push_back(nullptr);
        }
    }
    std::vector<int64_t> initial, current;
    auto gpu = gpuTicks(adapters, process.get(), &initial);
    auto frames = presentCount(adapters, process.get());
    auto start = GetTickCount64();
    if (WaitForSingleObject(process.get(), 1000) != WAIT_TIMEOUT) {
        throw std::runtime_error("lsWorkerFailed");
    }
    auto nextGpu = gpuTicks(adapters, process.get(), &current);
    auto delta = [](int64_t a, int64_t b) -> int64_t {
        if (a < 0 || b < a) {
            return -1;
        }
        return b - a;
    };
    for (size_t i = 0; i < current.size(); ++i) {
        current[i] = delta(initial[i], current[i]);
    }
    auto nextFrames = presentCount(adapters, process.get());
    return {{"pid", pid},
            {"adapter_luid", (uint64_t(DWORD(id.HighPart)) << 32) | id.LowPart},
            {"segment_bytes", memory},
            {"focus", GetForegroundWindow() == target},
            {"nodes", current},
            {"elapsed_ms", GetTickCount64() - start},
            {"gpu_ticks_delta", delta(gpu, nextGpu)},
            {"present_delta", delta(frames, nextFrames)}};
}

const char* lsfgMessage(int code) {
    if (unsigned(code) >= std::size(messages)) {
        return messages[WorkerFailed];
    }
    return messages[code];
}

int verifyLossless(fs::path& library, bool& supports4, std::stop_token stop) try {
    return isolated(library, stop, nullptr, nullptr, 0, nullptr, &supports4);
} catch (...) {
    return WorkerFailed;
}

int lsfgHost(std::wstring_view args) try {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    winrt::handle file(reinterpret_cast<HANDLE>(std::stoull(std::wstring(args))));
    auto view = mapChannel(file.get());
    if (!view || program(view->parent) != program(GetCurrentProcessId())) {
        return WorkerFailed;
    }
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    int code;
    try {
        code = hostSession(*view);
    } catch (Result error) {
        code = error;
    } catch (...) {
        code = WorkerFailed;
    }
    view->shutdownStage = 7;
    winrt::uninit_apartment();
    view->shutdownStage = 8;
    view->result = code;
    return code;
} catch (...) {
    return WorkerFailed;
}

void runLsfg(std::stop_token stop, Host& host, HWND hwnd, DWORD pid, const Config& cfg) {
    auto library = host.lsfgLibrary;
    if (library.empty()) {
        throw std::runtime_error("engine.lsfgMissing");
    }
    // Activate 是异步切换，旧会话的结束回调没有代次，快速恢复时可能被当成新会话失败。
    // 等旧进程完成 UnInit 后再报告暂停。恢复时重新核对安装，停止和目标关闭优先。
    while (!stop.stop_requested() && alive(hwnd, pid)) {
        int code = isolated(library, stop, &host, hwnd, pid, &cfg);
        if (stop.stop_requested() || code == Ok) {
            return;
        }
        if (code != manualPause) {
            throw std::runtime_error(lsfgMessage(code));
        }
        publish(host, {{"state", "paused"}, {"renderer", "lsfg"}});
        while (host.pause && !stop.stop_requested() && alive(hwnd, pid)) {
            Sleep(25);
        }
        if (!stop.stop_requested() && alive(hwnd, pid)) {
            publish(host, {{"state", "resuming"}, {"renderer", "lsfg"}});
        }
    }
}
} // namespace chihaya
