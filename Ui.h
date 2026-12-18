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
void showAppIcon(ui::Window&, bool visible, int x, int y, int size);
void embedOptions(ui::Window& parent, ui::Window& options, ui::Rect area);
struct Hotkeys {
    unsigned pending = 0, registered = 0;
};
std::string bindKeys(ui::Window&, Hotkeys&, const Json&);
bool pointerPosition(ui::Window&, ui::Point&);
struct CropEditor;
std::shared_ptr<CropEditor> openCrop(Host&, Json target, bool dxgi, const Json& crop);
bool pollCrop(std::shared_ptr<CropEditor>&, Json& crop, std::string& error);
std::string cropSummary(const Json&);

struct RegionEdit {
    Json areas = Json::array(), initial;
    std::string reference;
    bool active = false, dragging = false;
    int x = 0, y = 0, tx = 0, ty = 0;
    Json bounds() const { return {std::min(x, tx), std::min(y, ty), std::max(x, tx), std::max(y, ty)}; }
};
void beginRegion(RegionEdit&, ui::Point);
void moveRegion(RegionEdit&, ui::Point, bool);
void drawRegions(ui::Canvas&, ui::Window&, RegionEdit&);
} // namespace chihaya
