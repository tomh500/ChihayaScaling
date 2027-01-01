#pragma once
#include "ChihayaScaling.h"
#include <NinaUI>
#include <optional>

namespace chihaya {
namespace ui = NinaUI;

struct Preview {
    std::shared_ptr<Surface> current;
    std::optional<ui::Window> window;
    bool visible = false;
};
void syncPreview(Preview&, Host&);
void configureOutput(ui::Window&, Surface&);
void showOutput(ui::Window&);
void setIcon(ui::Window&);
ui::Size mainSize();
void resizeMain(ui::Window&, ui::Window&, ui::Button&);
void setDraftUi(ui::Window&, int standard);
void updatePage(ui::Window&, const std::function<void()>&);
bool supportsEnhancedRenderer();
int boostRenderer(std::wstring_view args);
int gpuPriority();
DWORD setGpuPriority(int level);
std::string systemFont();
bool styleInput(ui::Widget&,bool dark);
void titleTheme(ui::Window&,bool dark);
void styleToggleParent(ui::Window&,bool&);
void replaceLabels(ui::ComboBox&, const ui::WidgetOptions&);
void centerDialog(ui::Window& owner, ui::Window& shade, ui::Window& dialog);
void focusCancelShortcut(ui::Window &win, ui::Window &form, ui::Button &start, bool enable);
void hudShortcuts(ui::Window&, ui::Window&, ui::Button&, ui::Button&);
void animate(ui::Widget&);
struct Transition {
    using Clock = std::chrono::steady_clock;
    Clock::time_point since{};
    float start = 0, target = 0;
    float sample(float value, float milliseconds = 160);
};
bool inputFocused(ui::Widget&);
bool inputExpanded(ui::ComboBox&);
void trackInputSelection(ui::ComboBox&);
std::optional<int> takeInputSelection(ui::ComboBox&);
struct RegionEdit;
void embedForm(ui::Window&, ui::Window&, bool& dark, RegionEdit&);
void showAppIcon(ui::Window&, bool visible, int x, int y, int size, bool dark);
bool showBadge(ui::Window&, bool visible, int layout, int offset, bool dark,std::function<void()>&);
bool showComparison(ui::Window&,int x,int y,int width,int height,int chart = 0);
void openFluxLink(ui::Window&);
bool firstInstance(ui::Window&);
bool startupToTray();
bool setStartupToTray(bool enabled);
struct Tray {
    HWND owner{};
    HWND restoreTarget{};
    std::function<void()> close,quit;
    void attach(ui::Window&);
    bool hide();
    void restore();
    void restoreTo(ui::Window*);
    ~Tray();
};
bool openLicense(ui::Window&);
struct Hotkeys {
    unsigned pending = 0, registered = 0;
    Json foreground;
    Json autoGrabForeground;
    bool autoGrabExternal = false;
};
std::string bindKeys(ui::Window&, Hotkeys&, const Json&, int standard);
bool pointerPosition(ui::Window&, ui::Point&);
struct CropEditor;
Json foregroundTarget();
std::shared_ptr<CropEditor> openCrop(Host&, Json target, bool dxgi, const Json& crop, bool dark);
void themeCrop(CropEditor&, bool dark);
bool pollCrop(std::shared_ptr<CropEditor>&, Json& crop, std::string& error);
std::string cropSummary(const Json&);

struct RegionEdit {
    Json areas = Json::array(), initial;
    std::vector<Json> past, future;
    void replace(Json next);
    void step(bool redo);
    std::string reference;
    bool active = false, dragging = false;
    int x = 0, y = 0, tx = 0, ty = 0;
    Json bounds() const { return {std::min(x, tx), std::min(y, ty), std::max(x, tx), std::max(y, ty)}; }
};
void beginRegion(RegionEdit&, ui::Point);
void moveRegion(RegionEdit&, ui::Point, bool);
void drawRegions(ui::Canvas&, ui::Window&, RegionEdit&);
} // namespace chihaya
