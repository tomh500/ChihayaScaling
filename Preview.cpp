#include "pch.h"
#include "Ui.h"
#include "Strings.h"

namespace chihaya {
// The same timer callback serves both the main app and the JSON engine.
// Do not hold the engine lock across a UI call (it may dispatch more events).
void syncPreview(Preview& preview, Host& host) {
    std::shared_ptr<Surface> next;
    std::string title;
    {
        std::lock_guard lock(host.mutex);
        next = host.surface;
        if (next) title.swap(next->title);
    }
    if (preview.current != next) {
        preview.window.reset();
        preview.current = next;
        preview.visible = false;
        if (next) {
            try {
                auto& window = preview.window.emplace(ui::WindowOptions{tr("previewTitle"), {800, 480}, false});
                window.on_close([next] { next->closed = true; });
                window.on_key([next](ui::Key key) {
                    if (key == ui::Key::Escape) next->closed = true;
                });
                configureOutput(window, *next);
            } catch (...) {
                next->failed = true;
                preview.window.reset();
            }
        }
    }
    if (!next || next->closed || next->failed || !preview.window || !preview.window->valid()) return;
    if (!title.empty()) preview.window->title(title);
    bool visible = next->visible;
    if (visible == preview.visible) return;
    if (visible)
        showOutput(*preview.window);
    else
        preview.window->hide();
    preview.visible = visible;
}
} // namespace chihaya
