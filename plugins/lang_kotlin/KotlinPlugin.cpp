#include "codeblast/PluginApi.h"
#include "PluginHelpers.hpp"

#include <string_view>
#include <unordered_set>

namespace {

const std::unordered_set<std::string_view>& ktKeywords() {
    static const std::unordered_set<std::string_view> kKeywords {
        "as", "break", "by", "catch", "class", "companion", "const", "continue", "data", "do",
        "else", "enum", "false", "finally", "for", "fun", "if", "import", "in", "init", "inline",
        "interface", "internal", "is", "null", "object", "open", "override", "package", "private",
        "protected", "public", "return", "sealed", "super", "suspend", "this", "throw", "true",
        "try", "typealias", "val", "var", "when", "while"
    };
    return kKeywords;
}

void ktHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    static const std::unordered_set<std::string_view> kTypes {
        "Any", "Boolean", "Byte", "Char", "Double", "Float", "Int", "List", "Long", "Map",
        "MutableList", "StateFlow", "String", "Unit"
    };
    codeblast::plugin_util::highlightRuleDriven({ line, len }, "//", '@', ktKeywords(), kTypes, emit, userData);
}

static constexpr CodeBlastCompletion kKtBuiltins[] = {
    { "fun", "fun name() {\n    \n}", "Kotlin function", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "override fun", "override fun name() {\n    \n}", "Kotlin override", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "data class", "data class Name()", "Kotlin data class", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "sealed interface", "sealed interface ", "Kotlin sealed", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "suspend fun", "suspend fun ", "Coroutine", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "import", "import ", "Kotlin import", "INC", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "@Composable", "@Composable", "Jetpack Compose", "INC", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "StateFlow", "StateFlow<>", "kotlinx.coroutines", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "MutableStateFlow", "MutableStateFlow()", "kotlinx.coroutines", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "Flow", "Flow<>", "kotlinx.coroutines", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "List", "List<>", "kotlin.collections", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "MutableList", "MutableList<>", "kotlin.collections", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "LaunchedEffect", "LaunchedEffect(Unit) {\n    \n}", "Jetpack Compose", "FN", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
};

void ktComplete(const char* prefix, CodeBlastEmitCompletionFn emit, void* userData) {
    codeblast::plugin_util::completeWithLocalPriority(
        nullptr, 0, 0, 0, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::Kotlin,
        ktKeywords(),
        kKtBuiltins, sizeof(kKtBuiltins) / sizeof(kKtBuiltins[0]),
        emit, userData
    );
}

void ktCompleteInContext(
    const char* const* lines, size_t lineCount,
    size_t cursorLine, size_t cursorCol,
    const char* prefix,
    CodeBlastEmitCompletionFn emit, void* userData
) {
    codeblast::plugin_util::completeWithLocalPriority(
        lines, lineCount, cursorLine, cursorCol, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::Kotlin,
        ktKeywords(),
        kKtBuiltins, sizeof(kKtBuiltins) / sizeof(kKtBuiltins[0]),
        emit, userData
    );
}

const CodeBlastLanguagePlugin kKotlinLang {
    "kotlin",
    "Kotlin (Plugin)",
    "KT",
    ".kt,.kts",
    &ktHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &ktComplete,
    &ktCompleteInContext
};

const CodeBlastPluginDescriptor kDescriptor {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "CodeBlast Kotlin Language Plugin",
    "1.0.0",
    &kKotlinLang,
    nullptr,
    nullptr,
    nullptr
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
