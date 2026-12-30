#include "AiAgentView.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <sstream>
#if !defined(_WIN32)
#include <unistd.h>
#endif

namespace codeblast {
namespace {

bool commandExistsOnPath(const std::string& cmd) {
    if (cmd.empty()) return false;
#if defined(_WIN32)
    const std::string check = "where " + cmd + " >nul 2>&1";
    return std::system(check.c_str()) == 0;
#else
    std::string searchPath;
    if (const char* home = std::getenv("HOME")) {
        searchPath += std::string(home) + "/.local/bin:";
        searchPath += std::string(home) + "/.agy/bin:";
    }
    searchPath += "/opt/homebrew/bin:/usr/local/bin";
    if (const char* envPath = std::getenv("PATH")) {
        searchPath += ":";
        searchPath += envPath;
    }
    std::size_t start = 0;
    while (start <= searchPath.size()) {
        const auto colon = searchPath.find(':', start);
        const std::string dir = (colon == std::string::npos)
            ? searchPath.substr(start)
            : searchPath.substr(start, colon - start);
        if (!dir.empty()) {
            const std::filesystem::path candidate = std::filesystem::path(dir) / cmd;
            if (::access(candidate.c_str(), X_OK) == 0) return true;
        }
        if (colon == std::string::npos) break;
        start = colon + 1;
    }
    return false;
#endif
}

} // namespace

AiAgentView::AiAgentView(const CodeBlastAiAgentPlugin& plugin, std::filesystem::path workspaceRoot)
    : plugin_(&plugin),
      agentId_(plugin.agentId ? plugin.agentId : "ai_agent"),
      displayName_(plugin.displayName ? plugin.displayName : "AI Agent"),
      badge_(plugin.badge ? plugin.badge : "AI"),
      cliCommand_(plugin.cliCommand ? plugin.cliCommand : ""),
      installHint_(plugin.installHint ? plugin.installHint : ""),
      accentColor_{ plugin.accentR, plugin.accentG, plugin.accentB, 255 },
      workspaceRoot_(std::move(workspaceRoot)) {
    checkCliAvailability();
    refreshUsage();
}

AiAgentView::~AiAgentView() {
    ptyTerminal_.stop();
}

void AiAgentView::checkCliAvailability() {
    cliAvailable_ = commandExistsOnPath(cliCommand_);
}

void AiAgentView::setWorkspaceRoot(const std::filesystem::path& root) {
    workspaceRoot_ = root;
    if (started_) {
        restart();
    }
}

void AiAgentView::ensureStarted() {
    if (started_ && ptyTerminal_.isRunning()) return;
    checkCliAvailability();
    started_ = ptyTerminal_.start(workspaceRoot_.string());
    if (!started_) return;

    if (cliAvailable_ && plugin_ && plugin_->buildInteractiveCommand) {
        char cmdBuf[1024] {};
        plugin_->buildInteractiveCommand(workspaceRoot_.string().c_str(), cmdBuf, sizeof(cmdBuf));
        if (cmdBuf[0] != '\0') {
            ptyTerminal_.writeInput(std::string(cmdBuf) + "\n");
        }
    } else {
        ptyTerminal_.feedOutput(
            "\x1b[33m[" + displayName_ + "] `" + cliCommand_ + "` not found on PATH.\r\n" +
            installHint_ + "\x1b[0m\r\n"
        );
    }
}

void AiAgentView::restart() {
    ptyTerminal_.stop();
    ptyTerminal_.clear();
    started_ = false;
    ensureStarted();
}

bool AiAgentView::installCli() {
    if (!plugin_ || !plugin_->buildInstallCommand) return false;
    ensureStarted();
    char cmdBuf[2048] {};
    plugin_->buildInstallCommand(cmdBuf, sizeof(cmdBuf));
    if (cmdBuf[0] == '\0') return false;
    ptyTerminal_.feedOutput("\x1b[36m[CodeBlast] Installing " + displayName_ + " CLI...\x1b[0m\r\n");
    return ptyTerminal_.writeInput(std::string(cmdBuf) + "\n");
}

void AiAgentView::refreshUsage() {
    CodeBlastAiUsage raw {};
    bool queried = false;
    if (plugin_ && plugin_->queryUsage) {
        queried = (plugin_->queryUsage(workspaceRoot_.string().c_str(), &raw) != 0);
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (queried) {
        usage_.hasQuota = (raw.hasQuota != 0);
        usage_.creditsUsed = raw.creditsUsed;
        usage_.creditsLimit = raw.creditsLimit;
        usage_.creditsRemaining = raw.creditsRemaining;
        usage_.unit = raw.unit[0] ? raw.unit : "credits";
        usage_.planLabel = raw.planLabel[0] ? raw.planLabel : displayName_;
        usage_.resetLabel = raw.resetLabel[0] ? raw.resetLabel : "Session tracking";
        usage_.statusDetail = raw.statusDetail;
    } else {
        usage_.hasQuota = false;
        usage_.planLabel = displayName_;
        usage_.resetLabel = "Session tracking";
        usage_.statusDetail = "Live PTY session";
    }
}

AiUsageSnapshot AiAgentView::usageSnapshot() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return usage_;
}

std::string AiAgentView::compactUsageLabel() const {
    const auto u = usageSnapshot();
    std::ostringstream oss;
    oss << badge_ << ": ";
    if (u.hasQuota && u.creditsLimit > 0.0) {
        const int remInt = static_cast<int>(std::lround(u.creditsRemaining));
        const int pctLeft = static_cast<int>(std::lround((1.0 - u.usedFraction()) * 100.0));
        oss << remInt << " " << u.unit << " (" << pctLeft << "% left)";
    } else {
        oss << u.sessionPrompts << " reqs";
        if (u.sessionEstTokens > 0) {
            oss << " ~" << u.sessionEstTokens << "t";
        }
    }
    return oss.str();
}

std::string AiAgentView::lastTerminalLine() const {
    const auto lines = ptyTerminal_.plainLines();
    for (auto it = lines.rbegin(); it != lines.rend(); ++it) {
        if (!it->empty()) return it->substr(0, 220);
    }
    return cliAvailable_ ? ("Auto-launching `" + cliCommand_ + "`") : installHint_;
}

void AiAgentView::sendPrompt(const std::string& prompt) {
    if (prompt.empty()) return;
    ensureStarted();
    {
        std::lock_guard<std::mutex> lock(mutex_);
        ++usage_.sessionPrompts;
        usage_.sessionEstTokens += std::max<std::size_t>(1, prompt.size() / 4);
    }
    ptyTerminal_.writeInput(prompt + "\n");
    const auto now = std::chrono::steady_clock::now();
    turnActive_ = true;
    sawTurnOutput_ = false;
    lastTurnBusyAt_ = now;
    typedCharsSinceEnter_ = 0;
    if (onTurnStarted_) onTurnStarted_(displayName_);
}

bool AiAgentView::handleHeaderControls(kitui::RectF headerRect, kitui::RectF layoutBtnRect, const kit2d::EventFrame& frame) {
    usageRefreshBtnRect_ = {};
    installBtnRect_ = {};
    if (cliAvailable_) return false;

    const float btnH = layoutBtnRect.h > 0.0f ? layoutBtnRect.h : std::max(18.0f, headerRect.h - 8.0f);
    const float btnY = layoutBtnRect.h > 0.0f ? layoutBtnRect.y : (headerRect.y + 4.0f);
    usageRefreshBtnRect_ = { layoutBtnRect.x - 66.0f - 6.0f, btnY, 66.0f, btnH };
    installBtnRect_ = canAutoInstall()
        ? kitui::RectF { usageRefreshBtnRect_.x - 84.0f - 6.0f, btnY, 84.0f, btnH }
        : kitui::RectF {};

    for (const auto& ptrInput : frame.pointerEvents) {
        if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
            if (!ptr->leftClick) continue;
            if (canAutoInstall() && installBtnRect_.contains(ptr->x, ptr->y)) {
                installCli();
                return true;
            }
            if (usageRefreshBtnRect_.contains(ptr->x, ptr->y)) {
                checkCliAvailability();
                refreshUsage();
                if (cliAvailable_) {
                    restart();
                }
                return true;
            }
        }
    }
    return false;
}

void AiAgentView::renderHeaderControls(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF headerRect, kitui::RectF layoutBtnRect) {
    installBtnRect_ = {};
    restartBtnRect_ = {};
    usageRefreshBtnRect_ = {};
    if (cliAvailable_) return;

    const float btnH = layoutBtnRect.h > 0.0f ? layoutBtnRect.h : std::max(18.0f, headerRect.h - 8.0f);
    const float btnY = layoutBtnRect.h > 0.0f ? layoutBtnRect.y : (headerRect.y + 4.0f);

    usageRefreshBtnRect_ = { layoutBtnRect.x - 66.0f - 6.0f, btnY, 66.0f, btnH };
    kitui::draw::drawButton(g, theme, usageRefreshBtnRect_, "Refresh", kitui::ButtonVariant::Secondary, false, true);

    if (canAutoInstall()) {
        installBtnRect_ = { usageRefreshBtnRect_.x - 84.0f - 6.0f, btnY, 84.0f, btnH };
        kitui::draw::drawButton(g, theme, installBtnRect_, "Install CLI", kitui::ButtonVariant::Primary, false, true);
    }
}

void AiAgentView::tickTurnState() {
    if (!turnActive_) return;
    const auto now = std::chrono::steady_clock::now();
    if (ptyTerminal_.isBusy()) {
        sawTurnOutput_ = true;
        lastTurnBusyAt_ = now;
    } else if (sawTurnOutput_ &&
               std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTurnBusyAt_).count() >= 3000) {
        turnActive_ = false;
        sawTurnOutput_ = false;
        if (onTurnFinished_) onTurnFinished_(displayName_);
    }
}

bool AiAgentView::handleFrame(kitui::RectF viewport, const kit2d::EventFrame& frame, bool hasFocus) {
    ensureStarted();
    const auto now = std::chrono::steady_clock::now();
    if (hasFocus) {
        for (const auto& ev : frame.controls) {
            if (const auto* k = std::get_if<kit2d::KeyEvent>(&ev)) {
                if (!k->pressed) continue;
                if (k->key == kit2d::Key::Backspace) {
                    if (typedCharsSinceEnter_ > 0) --typedCharsSinceEnter_;
                } else if (k->key == kit2d::Key::Enter || k->key == kit2d::Key::KeypadEnter) {
                    // Treat Enter after >= 2 typed characters (and not already mid-turn) as a real prompt submission
                    if (typedCharsSinceEnter_ >= 2 && !turnActive_) {
                        turnActive_ = true;
                        sawTurnOutput_ = false;
                        lastTurnBusyAt_ = now;
                        if (onTurnStarted_) onTurnStarted_(displayName_);
                    }
                    typedCharsSinceEnter_ = 0;
                } else if (k->text >= 32 && k->text <= 126) {
                    ++typedCharsSinceEnter_;
                }
            }
        }
    }
    tickTurnState();
    return ptyTerminal_.handleFrame(viewport, frame, hasFocus);
}

void AiAgentView::render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF viewport, bool hasFocus) {
    if (viewport.w <= 0.0f || viewport.h <= 0.0f) return;
    ensureStarted();
    ptyTerminal_.render(g, theme, viewport, hasFocus);
}

} // namespace codeblast
