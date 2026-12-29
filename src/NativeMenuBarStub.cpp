#include "NativeMenuBar.hpp"

namespace codeblast {

NativeMenuBar::~NativeMenuBar() {
    clear();
}

bool NativeMenuBar::isAvailable() noexcept {
    return false;
}

bool NativeMenuBar::install(const std::vector<NativeTopMenu>&) {
    return false;
}

std::vector<std::string> NativeMenuBar::drainPendingActions() {
    return {};
}

void NativeMenuBar::clear() {
    installed_ = false;
}

void NativeMenuBar::setWindowTitle(const std::string&) {}
void NativeMenuBar::setAppIcon(const std::string&) {}

} // namespace codeblast
