#pragma once
#include "Settings.h"
#include <mutex>
#include <thread>
#include <memory>
#include <optional>

namespace chihaya {
std::string utf8(std::wstring_view);
std::wstring wide(std::string_view);
Json windows();
std::optional<CropRect> detectClient(HWND hwnd, int w, int h);
Json sharedProfile(Json);
Json gameProfile(const fs::path&);
bool matchesProgram(const Json&, const fs::path&);
fs::path gamePath(const fs::path& dir, std::wstring name, bool unique);
void exportProfiles(const fs::path& path, const std::vector<fs::path>& files);
void exportYaml(const fs::path& path, const Json& data);
bool migrateProfiles(const fs::path& dir);
fs::path restoreProfiles(const fs::path& dir, const fs::path& path, int standard = defaultImplementationStandard());
Json adapters();
Json screens();
std::string sha256(std::string_view);
#if defined(_WIN32) && defined(CHI_PREVIEW_BUILD)
int chihayaCudaHost();
#endif
inline std::string titleKey(std::string_view title) { return sha256(title); }
std::pair<UINT, UINT> parseKey(std::string);
fs::path profilesDir();
fs::path program(DWORD);
bool alive(HWND window, DWORD pid);

// NinaUI owns all windows on its UI thread. The render thread borrows only
// the output handle and publishes display requests for the next UI tick.
// TODO: set false to restore upstream pointer behavior on every renderer.
inline constexpr bool fixOutputPointer=true;
struct Surface {
    RECT bounds;
    bool full, dxgi;
    HWND source{}, drag{};
    CropRect crop{};
    bool windowFrame{};
    float ratio{};
    std::atomic<HWND> hwnd{};
    std::atomic<bool> visible{}, closed{}, failed{};
    std::string title; // protected by Host::mutex
};
struct Host {
    std::shared_ptr<Surface> surface;
    std::mutex mutex;
    Json state = {{"state", "idle"}};
    std::atomic<bool> pause{}, hide{}, requestedPlus{};
    // 跟 state 一起加锁。版本号用来区分开、关、再开的两次开启请求。
    uint64_t plusRevision = 0;
    std::string switchError;
#ifdef CHI_VULKAN
    // 每个 Host 同时只有一个 worker。按声明逆序析构，先停 worker，最后才销毁设备。
    std::shared_ptr<struct VulkanDevice> vulkan;
#endif
    bool usingLossless = false;
    int implementationStandard = defaultImplementationStandard();
    fs::path lsfgLibrary; // set by the UI only after an opt-in and a successful probe
    std::jthread worker;
};
void publish(Host&, Json);
Json status(Host&);
Json command(Host&, const Json&);
Json captureSnapshot(HWND, bool dxgi);
int engineMain();
void render(std::stop_token, Host&, HWND, DWORD, Config&);
bool testSwitch();
int verifyLossless(fs::path& library, bool& supports4, std::stop_token stop = {});
Json losslessActivity(DWORD pid);
int lsfgHost(std::wstring_view args);
const char* lsfgMessage(int code);
void runLsfg(std::stop_token, Host&, HWND, DWORD, const Config&);
int testRenderer();
int samplePreview();
int testModels();
int testConvolutionCandidate(int mode = 0);
int testFrayxelStandardRing(bool anchor = false, bool performance = false);
int testRife426Quality(int sceneOnly = 0);
int testFsr3(bool lowPower);
int testCore();
int settingsProbe();
} // namespace chihaya
