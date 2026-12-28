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

void setColor(kit2d::Graphics& g, kit2d::Color c) {
    g.setColor(c.r, c.g, c.b, c.a);
}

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
}

bool AiAgentView::handleFrame(kitui::RectF viewport, const kit2d::EventFrame& frame, bool hasFocus) {
    ensureStarted();

    if (!cliAvailable_) {
        for (const auto& ptrInput : frame.pointerEvents) {
            if (const auto* ptr = std::get_if<kit2d::PointerEvent>(&ptrInput)) {
                if (!viewport.contains(ptr->x, ptr->y) || !ptr->leftClick) continue;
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
    }

    const float topUsed = cliAvailable_ ? 0.0f : 32.0f;
    const kitui::RectF termRect { viewport.x, viewport.y + topUsed, viewport.w, std::max(0.0f, viewport.h - topUsed) };
    return ptyTerminal_.handleFrame(termRect, frame, hasFocus);
}

void AiAgentView::render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF viewport, bool hasFocus) {
    if (viewport.w <= 0.0f || viewport.h <= 0.0f) return;
    ensureStarted();

    installBtnRect_ = {};
    restartBtnRect_ = {};
    usageRefreshBtnRect_ = {};

    float topUsed = 0.0f;
    if (!cliAvailable_) {
        // Show install controls ONLY when the CLI is not installed.
        topUsed = 32.0f;
        const kitui::RectF bar { viewport.x, viewport.y, viewport.w, topUsed };
        setColor(g, theme.surfaceElevated);
        g.fillRect(kitui::draw::toIntRect(bar));
        setColor(g, theme.border);
        g.fillRect(kitui::draw::toIntRect({ bar.x, bar.bottom() - 1.0f, bar.w, 1.0f }));

        usageRefreshBtnRect_ = { bar.right() - 78.0f, bar.y + 4.0f, 70.0f, 24.0f };
        kitui::draw::drawButton(g, theme, usageRefreshBtnRect_, "Refresh", kitui::ButtonVariant::Secondary, false, true);

        float textRight = usageRefreshBtnRect_.x - 10.0f;
        if (canAutoInstall()) {
            installBtnRect_ = { usageRefreshBtnRect_.x - 106.0f, bar.y + 4.0f, 98.0f, 24.0f };
            kitui::draw::drawButton(g, theme, installBtnRect_, "Install CLI", kitui::ButtonVariant::Primary, false, true);
            textRight = installBtnRect_.x - 10.0f;
        }

        kitui::draw::drawTextFitted(
            g, displayName_ + " CLI (" + cliCommand_ + ") not installed",
            static_cast<int>(bar.x) + 10, static_cast<int>(bar.y) + 9,
            static_cast<int>(std::max(60.0f, textRight - bar.x - 10.0f)),
            1, kit2d::Color { 251, 191, 36, 255 }
        );
    }

    // Clean full-panel PTY terminal (only DockLayout's title bar sits above it when installed)
    const kitui::RectF termRect { viewport.x, viewport.y + topUsed, viewport.w, std::max(0.0f, viewport.h - topUsed) };
    ptyTerminal_.render(g, theme, termRect, hasFocus);
}

} // namespace codeblast
