#include "pch.h"
#include "Ui.h"
#include "Resource.h"
#include <nina/native.h>
#include <shlobj.h>
#include <dwmapi.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <format>
#include <set>
#include <commctrl.h>
#include <charconv>
#include <bcrypt.h>
#include "Strings.h"

namespace chihaya {
fs::path profilesDir() {
    PWSTR path = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &path))) return {};
    fs::path root(path);
    CoTaskMemFree(path);
    return root / "ChihayaScaling" / "Profiles";
}

fs::path program(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::wstring buf(32768, 0);
    DWORD n = DWORD(buf.size());
    if (!QueryFullProcessImageNameW(process, 0, buf.data(), &n)) n = 0;
    CloseHandle(process);
    buf.resize(n);
    return buf;
}

// NinaUI 1.0 has no window icon, global hotkey or pointer-up API.
// Keep the borrowed native handle local to the Windows adapter.
static HWND handle(ui::Window& win) { return static_cast<HWND>(ui::native::handle(win)); }
void setIcon(ui::Window& win) {
    SendMessageW(handle(win), WM_SETICON, ICON_SMALL,
                 LPARAM(LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDI_SMALL))));
}
// NinaUI Canvas accepts image paths, while the VS application icon lives in the executable.
void showAppIcon(ui::Window& win, bool visible, int x, int y, int size) {
    constexpr int iconId = 0x5c11;
    auto parent = handle(win);
    HWND control = GetDlgItem(parent, iconId);
    if (!visible) {
        if (control) ShowWindow(control, SW_HIDE);
        return;
    }
    auto px = [dpi = GetDpiForWindow(parent)](int n) { return MulDiv(n, dpi, 96); };
    auto module = GetModuleHandleW(nullptr);
    if (!control)
        control = CreateWindowExW(0, L"STATIC", nullptr, WS_CHILD | SS_ICON | SS_REALSIZECONTROL, 0, 0, 0, 0,
                                  parent, reinterpret_cast<HMENU>(INT_PTR(iconId)), module, nullptr);
    if (!control) return;
    auto icon = LoadImageW(module, MAKEINTRESOURCEW(IDI_CHIHAYASCALING), IMAGE_ICON, px(size), px(size), LR_SHARED);
    SendMessageW(control, STM_SETICON, reinterpret_cast<WPARAM>(icon), 0);
    SetWindowPos(control, nullptr, px(x), px(y), px(size), px(size), SWP_NOACTIVATE | SWP_SHOWWINDOW);
}
bool pointerPosition(ui::Window& win, ui::Point& position) {
    HWND hwnd = handle(win);
    POINT pt{};
    if (!GetCursorPos(&pt) || !ScreenToClient(hwnd, &pt)) return false;
    auto dpi = GetDpiForWindow(hwnd);
    position = {MulDiv(pt.x, 96, dpi), MulDiv(pt.y, 96, dpi)};
    int primary = GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON;
    return (GetAsyncKeyState(primary) & 0x8000) != 0;
}

// NinaUI scrolls the controls but leaves the canvas fixed. Repaint the section
// headings at the same offset immediately after a native scroll notification.
static LRESULT CALLBACK optionsProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, optionsProc, id);
    auto result = DefSubclassProc(hwnd, msg, w, l);
    if (msg == WM_MOUSEWHEEL || (msg == WM_VSCROLL && !l)) InvalidateRect(hwnd, nullptr, FALSE);
    return result;
}
void embedOptions(ui::Window& parent, ui::Window& options, ui::Rect area) {
    // The public API has scrollable windows but no nested ScrollViewer.
    auto child = handle(options);
    auto px = [dpi = GetDpiForWindow(handle(parent))](int n) { return MulDiv(n, dpi, 96); };
    SetWindowLongPtrW(child, GWL_STYLE, WS_CHILD | WS_CLIPCHILDREN | WS_CLIPSIBLINGS | WS_VSCROLL);
    SetWindowLongPtrW(child, GWL_EXSTYLE, WS_EX_CONTROLPARENT);
    SetParent(child, handle(parent));
    if (GetParent(child) != handle(parent) || !SetWindowSubclass(child, optionsProc, 2, 0) ||
        !SetWindowPos(child, nullptr, px(area.position.x), px(area.position.y), px(area.size.width),
                      px(area.size.height), SWP_FRAMECHANGED | SWP_NOACTIVATE))
        throw std::runtime_error("options");
}

// DXGI requires an HWND, physical monitor bounds, click-through styles and
// capture exclusion. NinaUI owns the window and handles every window event.
void configureOutput(ui::Window& win, Surface& s) {
    HWND hwnd = handle(win);
    auto b = s.bounds;
    int w = b.right - b.left, h = b.bottom - b.top;
    int offset = s.full ? 0 : 48;
    DWORD style = s.full ? WS_POPUP : WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU;
    DWORD ex = WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
    if (s.full) ex |= WS_EX_LAYERED | WS_EX_TRANSPARENT;
    SetWindowLongPtrW(hwnd, GWL_STYLE, style);
    SetWindowLongPtrW(hwnd, GWL_EXSTYLE, ex);
    if (!SetWindowPos(hwnd, HWND_TOPMOST, b.left + offset, b.top + offset, s.full ? w : std::min(w, 1024),
                      s.full ? h : std::min(h, 640), SWP_NOACTIVATE | SWP_FRAMECHANGED) ||
        (s.full && !SetLayeredWindowAttributes(hwnd, 0, 255, LWA_ALPHA)) ||
        (s.dxgi && !SetWindowDisplayAffinity(hwnd, WDA_EXCLUDEFROMCAPTURE)))
        throw std::runtime_error("engine.surface");
    s.hwnd = hwnd;
}
void showOutput(ui::Window& win) {
    // SW_SHOW would activate the preview and pause the game.
    ShowWindow(handle(win), SW_SHOWNOACTIVATE);
}

std::string utf8(std::wstring_view s) {
    std::string text(3 * s.size(), 0);
    text.resize(
        WideCharToMultiByte(CP_UTF8, 0, s.data(), int(s.size()), text.data(), int(text.size()), nullptr, nullptr));
    return text;
}
std::wstring wide(std::string_view s) {
    std::wstring text(s.size(), 0);
    text.resize(MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), text.data(), int(text.size())));
    return text;
}

static BOOL CALLBACK collect(HWND window, LPARAM data) {
    DWORD pid = 0, cloaked = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId() || !IsWindowVisible(window) || IsIconic(window) ||
        (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
        return TRUE;
    DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof cloaked);
    wchar_t title[512];
    int n = GetWindowTextW(window, title, 512);
    if (!cloaked && n)
        reinterpret_cast<Json*>(data)->push_back(
            {{"title", utf8(title)}, {"hwnd", std::to_string(uintptr_t(window))}, {"pid", pid}});
    return TRUE;
}
Json windows() {
    auto list = Json::array();
    EnumWindows(collect, reinterpret_cast<LPARAM>(&list));
    return list;
}
bool alive(HWND window, DWORD pid) {
    DWORD current = 0;
    return pid && pid != GetCurrentProcessId() && GetWindowThreadProcessId(window, &current) && pid == current;
}
Json adapters() {
    using Microsoft::WRL::ComPtr;
    auto list = Json::array();
    std::set<std::string> seen;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return list;
    for (UINT i = 0;; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        if (FAILED(factory->EnumAdapters1(i, &adapter))) break;
        DXGI_ADAPTER_DESC1 d{};
        if (FAILED(adapter->GetDesc1(&d)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
        auto id = std::format("{:04x}:{:04x}", d.VendorId, d.DeviceId);
        if (seen.insert(id).second) list.push_back({{"id", id}, {"name", utf8(d.Description)}});
    }
    return list;
}
// FluxScale stores the SHA-256 of the UTF-8 window title, not a transient HWND.
std::string titleKey(std::string text) {
    BCRYPT_ALG_HANDLE algorithm{};
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0) return {};
    BYTE digest[32];
    auto result =
        BCryptHash(algorithm, nullptr, 0, reinterpret_cast<BYTE*>(text.data()), ULONG(text.size()), digest, 32);
    BCryptCloseAlgorithmProvider(algorithm, 0);
    if (result < 0) return {};
    std::string hash;
    for (BYTE byte : digest) hash += std::format("{:02X}", byte);
    return hash;
}
std::pair<UINT, UINT> parseKey(std::string s) {
    for (char& c : s)
        if (c >= 'a' && c <= 'z') c -= 32;
    UINT mods = 0;
    std::string_view text = s;
    for (;;) {
        size_t split = text.find('+');
        auto part = text.substr(0, split);
        while (part.starts_with(' ')) part.remove_prefix(1);
        while (part.ends_with(' ')) part.remove_suffix(1);
        if (split == text.npos) {
            if (part.starts_with('F')) {
                UINT n = 0;
                auto end = part.data() + part.size();
                auto result = std::from_chars(part.data() + 1, end, n);
                if (result.ec == std::errc{} && result.ptr == end && n && n <= 24 && n != 12)
                    return {mods, VK_F1 + n - 1};
            }
            if (mods && part.size() == 1 && ((part[0] >= 'A' && part[0] <= 'Z') || (part[0] >= '0' && part[0] <= '9')))
                return {mods, UINT(part[0])};
            return {};
        }
        UINT flag = part == "CTRL" ? MOD_CONTROL : part == "ALT" ? MOD_ALT : part == "SHIFT" ? MOD_SHIFT : 0;
        if (!flag || (mods & flag)) return {};
        mods |= flag;
        text.remove_prefix(split + 1);
    }
}

static LRESULT CALLBACK hotkeyProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l, UINT_PTR id, DWORD_PTR data) {
    if (msg == WM_HOTKEY && w >= 0x4651 && w <= 0x4653) {
        auto& keys = *reinterpret_cast<Hotkeys*>(data);
        unsigned bit = 1u << (w - 0x4651);
        if (keys.registered & bit) {
            keys.pending |= bit;
            return 0;
        }
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, hotkeyProc, id);
    return DefSubclassProc(hwnd, msg, w, l);
}
std::string bindKeys(ui::Window& win, Hotkeys& keys, const Json& s) {
    HWND hwnd = handle(win);
    auto clear = [&] {
        for (int i = 0; i < 3; ++i)
            if (keys.registered & (1u << i)) UnregisterHotKey(hwnd, 0x4651 + i);
        keys = {};
    };
    clear();
    RemoveWindowSubclass(hwnd, hotkeyProc, 1);
    if (s.at("ToggleEnabled") != true && s.at("PauseEnabled") != true && s.at("OsdEnabled") != true) return {};
    if (!SetWindowSubclass(hwnd, hotkeyProc, 1, reinterpret_cast<DWORD_PTR>(&keys))) return tr("disabled");
    int count = 0;
    for (auto prefix : {"Toggle", "Pause", "Osd"}) {
        int id = 0x4651 + count++;
        if (s.at(std::string(prefix) + "Enabled") != true) continue;
        auto text = s.at(std::string(prefix) + "Key").get<std::string>();
        auto [mods, key] = parseKey(text);
        if (!key || !RegisterHotKey(hwnd, id, mods | MOD_NOREPEAT, key)) {
            clear();
            auto msg = tr(key ? "taken" : "invalid");
            msg.replace(msg.find("{0}"), 3, text);
            return msg + " · " + tr("disabled");
        }
        keys.registered |= 1u << (id - 0x4651);
    }
    return {};
}

static BOOL CALLBACK listScreen(HMONITOR, HDC, LPRECT r, LPARAM data) {
    auto& list = *reinterpret_cast<Json*>(data);
    list.push_back({{"key", std::format("{},{}", r->left, r->top)},
                    {"title", std::format("{}  ·  {} × {}", list.size() + 1, r->right - r->left, r->bottom - r->top)}});
    return TRUE;
}
Json screens() {
    auto list = Json::array();
    EnumDisplayMonitors(nullptr, nullptr, listScreen, reinterpret_cast<LPARAM>(&list));
    return list;
}
} // namespace chihaya
