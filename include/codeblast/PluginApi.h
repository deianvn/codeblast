#pragma once

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define CODEBLAST_PLUGIN_ABI_VERSION 1u

#if defined(_WIN32)
#define CODEBLAST_PLUGIN_EXPORT __declspec(dllexport)
#else
#define CODEBLAST_PLUGIN_EXPORT __attribute__((visibility("default")))
#endif

typedef enum CodeBlastTokenKind {
    CODEBLAST_TOKEN_CUSTOM       = 0,  // use explicit r,g,b,a from span
    CODEBLAST_TOKEN_PLAIN        = 1,
    CODEBLAST_TOKEN_KEYWORD      = 2,
    CODEBLAST_TOKEN_TYPE         = 3,  // primitives (int, float) & user types (MyClass, std::string)
    CODEBLAST_TOKEN_FUNCTION     = 4,
    CODEBLAST_TOKEN_STRING       = 5,
    CODEBLAST_TOKEN_COMMENT      = 6,
    CODEBLAST_TOKEN_NUMBER       = 7,
    CODEBLAST_TOKEN_PREPROCESSOR = 8,
    CODEBLAST_TOKEN_NAMESPACE    = 9,  // qualified symbols like std::cout, System.out
    CODEBLAST_TOKEN_PROPERTY     = 10, // member/field access (obj.field, ptr->member, field_)
    CODEBLAST_TOKEN_CONSTANT       = 11, // UPPER_CASE or kCamelCase constants
    CODEBLAST_TOKEN_OPERATOR       = 12,
    CODEBLAST_TOKEN_INCLUDE_HEADER = 13  // #include <vector> / "header.hpp"
} CodeBlastTokenKind;

typedef struct CodeBlastStyleSpan {
    size_t startCol;
    size_t length;
    uint8_t r;
    uint8_t g;
    uint8_t b;
    uint8_t a;
    uint8_t underline;
    uint8_t tokenKind; // CodeBlastTokenKind; 0 = use explicit RGBA, non-zero = map via active Theme syntax palette
} CodeBlastStyleSpan;

typedef struct CodeBlastRange {
    size_t startLine;
    size_t startCol;
    size_t endLine;
    size_t endCol;
} CodeBlastRange;

#define CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION   1000
#define CODEBLAST_COMPLETION_PRIORITY_LOCAL_SYMBOL      750
#define CODEBLAST_COMPLETION_PRIORITY_WORKSPACE_FUNC    500
#define CODEBLAST_COMPLETION_PRIORITY_WORKSPACE_SYM     350
#define CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API      150
#define CODEBLAST_COMPLETION_PRIORITY_KEYWORD            50

typedef struct CodeBlastCompletion {
    const char* label;
    const char* insertText;
    const char* detail;
    const char* kindBadge;
    int32_t priority; // Higher ranks first; local functions use CODEBLAST_COMPLETION_PRIORITY_LOCAL_FUNCTION
} CodeBlastCompletion;

typedef struct CodeBlastArchNode {
    const char* id;        // stable ID (e.g. "k8s:deploy/api-gateway")
    const char* name;      // display name ("api-gateway")
    const char* kindBadge; // short badge ("K8S", "SVC", "ING", "DEP")
    const char* category;  // e.g. "Kubernetes Deployment"
    const char* version;   // e.g. "replicas: 3" or image tag
    const char* repoUrl;   // optional URL or manifest path
    const char* details;   // shown in the Architecture Info Dialog
} CodeBlastArchNode;

typedef struct CodeBlastArchEdge {
    const char* fromId;
    const char* toId;
    const char* label;
} CodeBlastArchEdge;

typedef struct CodeBlastDiagnostic {
    const char* filePath;
    size_t oneBasedLine;
    size_t oneBasedCol;
    uint8_t severity;       // 0 = Info, 1 = Warning, 2 = Error
    const char* ruleId;     // e.g. "CB-LONG-FN"
    const char* symbolName; // optional function/class name
    const char* message;    // concise problem summary
    const char* fixHint;    // actionable fix guidance for AI Fix Prompt
} CodeBlastDiagnostic;

typedef void (*CodeBlastEmitStyleFn)(const CodeBlastStyleSpan* span, void* userData);
typedef void (*CodeBlastEmitCompletionFn)(const CodeBlastCompletion* item, void* userData);
typedef void (*CodeBlastEmitArchNodeFn)(const CodeBlastArchNode* node, void* userData);
typedef void (*CodeBlastEmitArchEdgeFn)(const CodeBlastArchEdge* edge, void* userData);
typedef void (*CodeBlastEmitDiagnosticFn)(const CodeBlastDiagnostic* diag, void* userData);

typedef struct CodeBlastFileTemplate {
    const char* id;         // e.g. "cpp/class", "java/class", "kotlin/data_class"
    const char* label;      // e.g. "C++ Class (.hpp + .cpp)"
    const char* defaultExt; // e.g. ".hpp", ".java", ".kt", ".py"
} CodeBlastFileTemplate;

typedef struct CodeBlastLanguagePlugin {
    const char* languageId;    // e.g. "cpp", "kotlin", "python"
    const char* displayName;   // e.g. "C++20", "Kotlin", "Python"
    const char* fileBadge;     // e.g. "CPP", "KT", "PY"
    const char* extensionsCsv; // e.g. ".cpp,.hpp,.h,.cc,.cxx,.c"

    // Tokenizes & styles one line of plain text.
    void (*highlightLine)(
        const char* line,
        size_t len,
        CodeBlastEmitStyleFn emit,
        void* userData
    );

    // Optional smart double-click selection (word, balanced block, string literal, etc.).
    // Returns 1 if `outRange` was populated, 0 to fall back to default selection.
    int (*selectOnDoubleClick)(
        const char* const* lines,
        size_t lineCount,
        size_t clickLine,
        size_t clickCol,
        CodeBlastRange* outRange
    );

    // Emits language-specific autocomplete suggestions matching `prefix`.
    void (*complete)(
        const char* prefix,
        CodeBlastEmitCompletionFn emit,
        void* userData
    );

    // Optional context-aware autocomplete: receives the active buffer & cursor position
    // so the plugin can extract local functions, types, and variables and rank them by priority.
    void (*completeInContext)(
        const char* const* lines,
        size_t lineCount,
        size_t cursorLine,
        size_t cursorCol,
        const char* prefix,
        CodeBlastEmitCompletionFn emit,
        void* userData
    );

    // Optional plugin-provided file creation templates (e.g. C++ Class, Java Interface, Kotlin Data Class).
    size_t (*listFileTemplates)(
        CodeBlastFileTemplate* outTemplates,
        size_t maxTemplates
    );

    // Generates the file(s) for `templateId` & `symbolName` inside `targetDir`.
    // Writes the primary created file path into `outPrimaryFile` and returns 1 on success, 0 on failure.
    int (*generateFileTemplate)(
        const char* templateId,
        const char* symbolName,
        const char* targetDir,
        char* outPrimaryFile,
        size_t maxPrimaryFile
    );

    // Optional buffer-aware semantic highlighter: receives the full buffer and target line index
    // so the plugin can parse declared classes/structs/enums/typedefs/aliases and multi-line comments.
    void (*highlightLineInContext)(
        const char* const* lines,
        size_t lineCount,
        size_t lineIndex,
        CodeBlastEmitStyleFn emit,
        void* userData
    );
} CodeBlastLanguagePlugin;

typedef struct CodeBlastArchPlugin {
    const char* pluginId;    // e.g. "arch_kubernetes"
    const char* displayName; // e.g. "Kubernetes Architecture Discovery"

    // Scans `workspaceRoot` and emits discovered architecture nodes and edges.
    void (*discoverWorkspace)(
        const char* workspaceRoot,
        CodeBlastEmitArchNodeFn emitNode,
        CodeBlastEmitArchEdgeFn emitEdge,
        void* userData
    );
} CodeBlastArchPlugin;

typedef struct CodeBlastDiagnosticsPlugin {
    const char* pluginId;    // e.g. "diag_quality"
    const char* displayName; // e.g. "Code Quality & Fix Analyzer"

    // Analyzes a single source buffer and emits potential issues with fix hints.
    void (*analyzeFile)(
        const char* filePath,
        const char* const* lines,
        size_t lineCount,
        CodeBlastEmitDiagnosticFn emit,
        void* userData
    );
} CodeBlastDiagnosticsPlugin;

typedef struct CodeBlastAiUsage {
    int8_t hasQuota;           // 1 if real quota/credits were retrieved, 0 otherwise
    double creditsUsed;        // used credits/amount
    double creditsLimit;       // total credit limit (0 if unknown)
    double creditsRemaining;   // remaining credits
    char unit[32];             // e.g. "credits", "USD", "reqs"
    char planLabel[48];        // e.g. "Team", "Pro", "PAYG", "CLI"
    char resetLabel[48];       // e.g. "Resets monthly", "Live session"
    char statusDetail[96];     // concise detail text
} CodeBlastAiUsage;

typedef struct CodeBlastAiAgentPlugin {
    const char* agentId;     // e.g. "ai_antigravity", "ai_codex"
    const char* displayName; // e.g. "Antigravity", "Codex"
    const char* badge;       // short dock badge e.g. "AGY", "CDX"
    const char* cliCommand;  // executable name checked on PATH e.g. "agy", "codex"
    const char* installHint; // shown if CLI is not installed yet
    uint8_t accentR;
    uint8_t accentG;
    uint8_t accentB;

    // Writes the shell command to start an interactive PTY session in `workspaceRoot`.
    void (*buildInteractiveCommand)(
        const char* workspaceRoot,
        char* outCmd,
        size_t outCap
    );

    // Writes the shell command to run a single prompt non-interactively and print output.
    void (*buildPromptCommand)(
        const char* workspaceRoot,
        const char* prompt,
        char* outCmd,
        size_t outCap
    );

    // Optional: queries current usage & remaining credits for this agent.
    // Returns 1 if `outUsage` was populated, 0 otherwise.
    int (*queryUsage)(
        const char* workspaceRoot,
        CodeBlastAiUsage* outUsage
    );

    // Optional: writes a platform-appropriate command to automatically install this CLI
    // (detecting available tools like brew/npm/curl/PowerShell) and launch it.
    void (*buildInstallCommand)(
        char* outCmd,
        size_t outCap
    );
} CodeBlastAiAgentPlugin;

typedef struct CodeBlastPluginDescriptor {
    uint32_t abiVersion; // Must equal CODEBLAST_PLUGIN_ABI_VERSION
    const char* name;
    const char* version;
    const CodeBlastLanguagePlugin* languagePlugin;       // Nullable
    const CodeBlastArchPlugin* archPlugin;               // Nullable
    const CodeBlastDiagnosticsPlugin* diagnosticsPlugin; // Nullable
    const CodeBlastAiAgentPlugin* aiAgentPlugin;         // Nullable
} CodeBlastPluginDescriptor;

// Every shared-library plugin (.dylib / .so / .dll) exports this entry point.
typedef const CodeBlastPluginDescriptor* (*CodeBlastPluginEntryFn)(void);
#define CODEBLAST_PLUGIN_ENTRY_SYMBOL "codeblast_plugin_descriptor"

#ifdef __cplusplus
}
#endif
