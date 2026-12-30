#pragma once

#include "codeblast/PluginApi.h"
#include <kitterm/ui/TerminalView.hpp>
#include "kitui/Theme.hpp"
#include "kitui/Types.hpp"
#include "kitui/Widgets.hpp"

#include <kit2d/core/Events.hpp>
#include <kit2d/core/Graphics.hpp>

#include <filesystem>
#include <mutex>
#include <string>

namespace codeblast {

struct AiUsageSnapshot {
    bool hasQuota { false };
    double creditsUsed { 0.0 };
    double creditsLimit { 0.0 };
    double creditsRemaining { 0.0 };
    std::string unit { "credits" };
    std::string planLabel;
    std::string resetLabel;
    std::string statusDetail;
    std::size_t sessionPrompts { 0 };
    std::size_t sessionEstTokens { 0 };

    double usedFraction() const noexcept {
        if (!hasQuota || creditsLimit <= 0.0) return 0.0;
        return std::clamp(creditsUsed / creditsLimit, 0.0, 1.0);
    }
};

// Plugin-driven preconfigured AI Agent Terminal view:
// automatically starts a dedicated PTY running the agent CLI (`agy`, `codex`, `copilot`, `claude`)
// inside the active workspace.
class AiAgentView {
public:
    AiAgentView(const CodeBlastAiAgentPlugin& plugin, std::filesystem::path workspaceRoot);
    ~AiAgentView();

    AiAgentView(const AiAgentView&) = delete;
    AiAgentView& operator=(const AiAgentView&) = delete;

    std::string agentId() const { return agentId_; }
    std::string displayName() const { return displayName_; }
    std::string badge() const { return badge_; }
    std::string cliCommand() const { return cliCommand_; }
    std::string panelId() const { return "panel/ai/" + agentId_; }
    bool isCliAvailable() const noexcept { return cliAvailable_; }
    bool isRunning() const noexcept { return ptyTerminal_.isRunning(); }
    using TurnCallback = std::function<void(const std::string& agentName)>;

    void setOnTurnStarted(TurnCallback cb) { onTurnStarted_ = std::move(cb); }
    void setOnTurnFinished(TurnCallback cb) { onTurnFinished_ = std::move(cb); }
    void tickTurnState();
    bool isTurnActive() const noexcept { return turnActive_; }
    bool isBusy() const noexcept { return ptyTerminal_.isBusy() || turnActive_; }

    void setWorkspaceRoot(const std::filesystem::path& root);
    void ensureStarted();
    void restart();
    bool installCli();
    bool canAutoInstall() const noexcept { return plugin_ && plugin_->buildInstallCommand != nullptr; }
    void sendPrompt(const std::string& prompt);
    void checkCliAvailability();
    void refreshUsage();

    AiUsageSnapshot usageSnapshot() const;
    std::string compactUsageLabel() const;
    std::string lastTerminalLine() const;
    kit2d::Color accentColor() const noexcept { return accentColor_; }
    kitterm::ui::TerminalView& terminal() noexcept { return ptyTerminal_; }

    bool handleHeaderControls(kitui::RectF headerRect, kitui::RectF layoutBtnRect, const kit2d::EventFrame& frame);
    void renderHeaderControls(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF headerRect, kitui::RectF layoutBtnRect);

    bool handleFrame(kitui::RectF viewport, const kit2d::EventFrame& frame, bool hasFocus);
    void render(kit2d::Graphics& g, const kitui::Theme& theme, kitui::RectF viewport, bool hasFocus);

private:
    const CodeBlastAiAgentPlugin* plugin_ { nullptr };
    std::string agentId_;
    std::string displayName_;
    std::string badge_;
    std::string cliCommand_;
    std::string installHint_;
    kit2d::Color accentColor_ { 56, 189, 248, 255 };

    std::filesystem::path workspaceRoot_;
    bool cliAvailable_ { false };
    bool started_ { false };

    mutable std::mutex mutex_;
    AiUsageSnapshot usage_;
    kitterm::ui::TerminalView ptyTerminal_;

    // Cached interactive rects
    kitui::RectF installBtnRect_ {};
    kitui::RectF restartBtnRect_ {};
    kitui::RectF usageRefreshBtnRect_ {};

    TurnCallback onTurnStarted_;
    TurnCallback onTurnFinished_;
    int typedCharsSinceEnter_ { 0 };
    bool turnActive_ { false };
    bool sawTurnOutput_ { false };
    std::chrono::steady_clock::time_point lastTurnBusyAt_ {};
};

} // namespace codeblast
