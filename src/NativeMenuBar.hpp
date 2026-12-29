#pragma once

#include <string>
#include <vector>

namespace codeblast {

struct NativeMenuItem {
    std::string id;
    std::string label;
    std::string shortcut;
    bool separator { false };
    std::vector<NativeMenuItem> submenu;
};

struct NativeTopMenu {
    std::string id;
    std::string label;
    std::vector<NativeMenuItem> items;
};

// Cross-platform bridge for native desktop system menu bars (AppKit NSMenu on macOS).
// On unsupported platforms or headless test runs (SDL_VIDEODRIVER=dummy), install() returns false
// and IdeApp falls back seamlessly to its in-window menu bar.
class NativeMenuBar {
public:
    NativeMenuBar() = default;
    ~NativeMenuBar();

    NativeMenuBar(const NativeMenuBar&) = delete;
    NativeMenuBar& operator=(const NativeMenuBar&) = delete;

    static bool isAvailable() noexcept;

    bool install(const std::vector<NativeTopMenu>& menus);
    std::vector<std::string> drainPendingActions();
    void clear();

    static void setWindowTitle(const std::string& title);
    static void setAppIcon(const std::string& iconPath);

private:
    bool installed_ { false };
};

} // namespace codeblast
