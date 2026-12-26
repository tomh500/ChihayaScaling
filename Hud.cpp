// NinaUI port of FluxScale HudEditor. Positions are normalized to 0..10000.
#include "pch.h"
#include "Ui.h"
#include "Strings.h"

namespace chihaya {

void RegionEdit::replace(Json next) {
    if (areas == next) {
        return;
    }
    if (past.size() >= 64) {
        past.erase(past.begin());
    }
    past.push_back(std::move(areas));
    areas = std::move(next);
    future.clear();
}

void RegionEdit::step(bool redo) {
    auto* from = &past;
    auto* to = &future;
    if (redo) {
        from = &future;
        to = &past;
    }
    if (from->empty() || dragging || !active) {
        return;
    }
    to->push_back(std::move(areas));
    areas = std::move(from->back());
    from->pop_back();
}

void beginRegion(RegionEdit& edit, ui::Point p) {
    if (!edit.active || edit.areas.size() >= 16 || p.x < leftHud || p.x > leftHud + hudWidth || p.y < topHud ||
        p.y > topHud + hudHeight) {
        return;
    }
    edit.dragging = true;
    moveRegion(edit, p, true);
    edit.x = edit.tx;
    edit.y = edit.ty;
}
void moveRegion(RegionEdit& edit, ui::Point p, bool held) {
    if (!edit.dragging) {
        return;
    }
    auto normalize = [](int n, int limit) { return (std::clamp(n, 0, limit) * 10000 + limit / 2) / limit; };
    edit.tx = normalize(p.x - leftHud, hudWidth);
    edit.ty = normalize(p.y - topHud, hudHeight);
    if (!held) {
        edit.dragging = false;
        if (abs(edit.x - edit.tx) > 20 && abs(edit.y - edit.ty) > 20) {
            auto next = edit.areas;
            next.push_back(edit.bounds());
            edit.replace(std::move(next));
        }
    }
}
void drawRegions(ui::Canvas& canvas, ui::Window& win, RegionEdit& edit) {
    ui::Rect area{{leftHud, topHud}, {hudWidth, hudHeight}};
    canvas.fill_rect(area, {28, 38, 55});
    if (!edit.reference.empty()) {
        try {
            canvas.draw_image(area, edit.reference);
        } catch (...) {
            canvas.draw_text(area, tr("imageError"), ui::colors::white);
        }
    }
    auto draw = [&](const Json& r) {
        auto [x, y, u, v] = r.get<std::array<int, 4>>();
        int left = MulDiv(x, hudWidth, 10000), top = MulDiv(y, hudHeight, 10000);
        ui::Rect box{{leftHud + left, topHud + top},
                     {std::max(1, MulDiv(u, hudWidth, 10000) - left), std::max(1, MulDiv(v, hudHeight, 10000) - top)}};
        if (win.backend() != ui::GraphicsBackend::GDI) {
            canvas.fill_rect(box, {68, 231, 212, 70});
        } else if (edit.reference.empty()) {
            canvas.fill_rect(box, {39, 91, 98});
        }
        canvas.draw_rect(box, {68, 231, 212});
    };
    for (auto& r : edit.areas) {
        draw(r);
    }
    if (edit.dragging) {
        draw(edit.bounds());
    }
}

} // namespace chihaya
