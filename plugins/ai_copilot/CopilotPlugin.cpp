#include "codeblast/PluginApi.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

namespace {

std::string shellSingleQuote(const char* raw) {
    std::string out = "'";
    if (raw) {
        for (const char* p = raw; *p; ++p) {
            if (*p == '\'') out += "'\\''";
            else out.push_back(*p);
        }
    }
    out.push_back('\'');
    return out;
}

void writeCmd(const std::string& cmd, char* outCmd, size_t outCap) {
    if (!outCmd || outCap == 0) return;
    std::snprintf(outCmd, outCap, "%s", cmd.c_str());
}

bool parseJsonNumber(const std::string& json, const std::string& key, double& outVal) {
    const std::string pat = "\"" + key + "\"";
    const auto kpos = json.find(pat);
    if (kpos == std::string::npos) return false;
    const auto colon = json.find(':', kpos + pat.size());
    if (colon == std::string::npos) return false;
    std::size_t p = colon + 1;
    while (p < json.size() && (json[p] == ' ' || json[p] == '\t')) ++p;
    try {
        outVal = std::stod(json.substr(p));
        return true;
    } catch (...) {
        return false;
    }
}

bool parseJsonString(const std::string& json, const std::string& key, std::string& outVal) {
    const std::string pat = "\"" + key + "\"";
    const auto kpos = json.find(pat);
    if (kpos == std::string::npos) return false;
    const auto colon = json.find(':', kpos + pat.size());
    if (colon == std::string::npos) return false;
    const auto q1 = json.find('"', colon + 1);
    if (q1 == std::string::npos) return false;
    const auto q2 = json.find('"', q1 + 1);
    if (q2 == std::string::npos) return false;
    outVal = json.substr(q1 + 1, q2 - q1 - 1);
    return true;
}

void copilotBuildInteractive(const char* workspaceRoot, char* outCmd, size_t outCap) {
    std::string cmd;
    if (workspaceRoot && *workspaceRoot) {
        cmd = "cd " + shellSingleQuote(workspaceRoot) + " && copilot";
    } else {
        cmd = "copilot";
    }
    writeCmd(cmd, outCmd, outCap);
}

void copilotBuildPrompt(const char* workspaceRoot, const char* prompt, char* outCmd, size_t outCap) {
    std::string cmd;
    if (workspaceRoot && *workspaceRoot) {
        cmd += "cd " + shellSingleQuote(workspaceRoot) + " && ";
    }
    cmd += "copilot -p " + shellSingleQuote(prompt) + " 2>&1";
    writeCmd(cmd, outCmd, outCap);
}

int copilotQueryUsage(const char*, CodeBlastAiUsage* outUsage) {
    if (!outUsage) return 0;
    std::memset(outUsage, 0, sizeof(*outUsage));
    std::snprintf(outUsage->unit, sizeof(outUsage->unit), "reqs");
    std::snprintf(outUsage->planLabel, sizeof(outUsage->planLabel), "GitHub Copilot");
    std::snprintf(outUsage->resetLabel, sizeof(outUsage->resetLabel), "Session tracking");

    // 1. Check explicit environment quota overrides (COPILOT_CREDITS_USED / COPILOT_CREDITS_LIMIT)
    const char* envUsed = std::getenv("COPILOT_CREDITS_USED");
    const char* envLimit = std::getenv("COPILOT_CREDITS_LIMIT");
    if (envUsed && envLimit) {
        try {
            const double used = std::max(0.0, std::stod(envUsed));
            const double limit = std::max(0.0, std::stod(envLimit));
            outUsage->hasQuota = 1;
            outUsage->creditsUsed = used;
            outUsage->creditsLimit = limit;
            outUsage->creditsRemaining = std::max(0.0, limit - used);
            if (const char* envPlan = std::getenv("COPILOT_PLAN"); envPlan && *envPlan) {
                std::snprintf(outUsage->planLabel, sizeof(outUsage->planLabel), "%s", envPlan);
            }
            std::snprintf(outUsage->resetLabel, sizeof(outUsage->resetLabel), "Quota active");
            std::snprintf(outUsage->statusDetail, sizeof(outUsage->statusDetail), "Loaded from COPILOT_CREDITS env");
            return 1;
        } catch (...) {}
    }

    // 2. Check local Copilot usage cache (~/.copilot/usage.json)
    if (const char* home = std::getenv("HOME"); home && *home) {
        std::ifstream f(std::string(home) + "/.copilot/usage.json");
        if (f) {
            std::ostringstream ss;
            ss << f.rdbuf();
            const std::string json = ss.str();
            double used = 0.0, limit = 0.0, remaining = 0.0;
            const bool hasUsed = parseJsonNumber(json, "creditsUsed", used);
            const bool hasLimit = parseJsonNumber(json, "creditsLimit", limit);
            const bool hasRem = parseJsonNumber(json, "creditsRemaining", remaining);
            if (hasLimit && (hasUsed || hasRem)) {
                outUsage->hasQuota = 1;
                outUsage->creditsLimit = std::max(0.0, limit);
                outUsage->creditsUsed = hasUsed ? std::max(0.0, used) : std::max(0.0, limit - remaining);
                outUsage->creditsRemaining = hasRem ? std::max(0.0, remaining) : std::max(0.0, limit - outUsage->creditsUsed);
                std::string plan, reset;
                if (parseJsonString(json, "plan", plan)) {
                    std::snprintf(outUsage->planLabel, sizeof(outUsage->planLabel), "%s", plan.c_str());
                }
                if (parseJsonString(json, "reset", reset)) {
                    std::snprintf(outUsage->resetLabel, sizeof(outUsage->resetLabel), "%s", reset.c_str());
                }
                std::snprintf(outUsage->statusDetail, sizeof(outUsage->statusDetail), "Synced from ~/.copilot/usage.json");
                return 1;
            }
        }
    }

    outUsage->hasQuota = 0;
    const bool hasToken = (std::getenv("GITHUB_TOKEN") != nullptr || std::getenv("GH_TOKEN") != nullptr);
    std::snprintf(outUsage->planLabel, sizeof(outUsage->planLabel), "%s",
        hasToken ? "GitHub Copilot" : "Copilot");
    std::snprintf(outUsage->statusDetail, sizeof(outUsage->statusDetail), "%s",
        hasToken ? "GitHub token detected (tracking session usage)" : "Live quota unavailable (install/login copilot)");
    return 1;
}

void copilotBuildInstall(char* outCmd, size_t outCap) {
#if defined(_WIN32)
    writeCmd(
        "where winget >nul 2>&1 && winget install GitHub.Copilot || "
        "npm install -g @github/copilot",
        outCmd, outCap
    );
#elif defined(__APPLE__)
    writeCmd(
        "(if command -v brew >/dev/null 2>&1; then "
        "brew install copilot-cli; "
        "elif command -v npm >/dev/null 2>&1; then "
        "npm install -g @github/copilot; "
        "elif command -v curl >/dev/null 2>&1; then "
        "curl -fsSL https://gh.io/copilot-install | bash; "
        "else echo 'Please install Homebrew, Node.js (npm), or curl first.'; exit 1; fi) && "
        "export PATH=\"$HOME/.local/bin:/opt/homebrew/bin:/usr/local/bin:$PATH\" && copilot",
        outCmd, outCap
    );
#else
    writeCmd(
        "(if command -v npm >/dev/null 2>&1; then "
        "npm install -g @github/copilot; "
        "elif command -v curl >/dev/null 2>&1; then "
        "curl -fsSL https://gh.io/copilot-install | bash; "
        "elif command -v wget >/dev/null 2>&1; then "
        "wget -qO- https://gh.io/copilot-install | bash; "
        "else echo 'Please install npm, curl, or wget first.'; exit 1; fi) && "
        "export PATH=\"$HOME/.local/bin:/usr/local/bin:$PATH\" && copilot",
        outCmd, outCap
    );
#endif
}

const CodeBlastAiAgentPlugin kCopilotAgent = {
    "ai_copilot",
    "Copilot",
    "CPL",
    "copilot",
    "Click 'Install CLI' above to automatically install GitHub Copilot CLI (`copilot`) and sign in.",
    139, 92, 246, // Violet-indigo accent
    copilotBuildInteractive,
    copilotBuildPrompt,
    copilotQueryUsage,
    copilotBuildInstall
};

const CodeBlastPluginDescriptor kDescriptor = {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "codeblast_ai_copilot",
    "1.0.0",
    nullptr,
    nullptr,
    nullptr,
    &kCopilotAgent
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
