#include "codeblast/PluginApi.h"
#include "PluginHelpers.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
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

const std::unordered_set<std::string_view>& ktTypes() {
    static const std::unordered_set<std::string_view> kTypes {
        "Any", "Array", "Boolean", "Byte", "Char", "Double", "Float", "Flow", "Int",
        "List", "Long", "Map", "MutableList", "MutableMap", "MutableSet", "MutableStateFlow",
        "Nothing", "Pair", "Result", "Set", "Short", "StateFlow", "String", "Triple", "Unit"
    };
    return kTypes;
}

void ktHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    codeblast::plugin_util::highlightRuleDriven(
        { line, len }, "//", '@', ktKeywords(), ktTypes(), emit, userData,
        codeblast::plugin_util::SemanticLangFamily::Kotlin
    );
}

void ktHighlightLineInContext(
    const char* const* lines, size_t lineCount, size_t lineIndex,
    CodeBlastEmitStyleFn emit, void* userData
) {
    codeblast::plugin_util::highlightSemanticLine(
        lines, lineCount, lineIndex,
        codeblast::plugin_util::SemanticLangFamily::Kotlin,
        "//", '@', ktKeywords(), ktTypes(), emit, userData
    );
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

std::string inferKotlinPackage(const std::filesystem::path& dir) {
    const std::string s = dir.generic_string();
    for (const char* marker : { "/src/main/kotlin/", "/src/main/java/", "/src/test/kotlin/", "/kotlin/" }) {
        if (const auto pos = s.find(marker); pos != std::string::npos) {
            std::string pkg = s.substr(pos + std::strlen(marker));
            while (!pkg.empty() && pkg.back() == '/') pkg.pop_back();
            std::replace(pkg.begin(), pkg.end(), '/', '.');
            return pkg;
        }
    }
    return {};
}

size_t ktListTemplates(CodeBlastFileTemplate* out, size_t maxOut) {
    static constexpr CodeBlastFileTemplate kTemplates[] = {
        { "kotlin/class",      "Kotlin Class",      ".kt" },
        { "kotlin/data_class", "Kotlin Data Class", ".kt" },
    };
    const size_t n = std::min(maxOut, std::size(kTemplates));
    for (size_t i = 0; i < n; ++i) out[i] = kTemplates[i];
    return n;
}

int ktGenerateTemplate(const char* templateId, const char* symbolName, const char* targetDir, char* outPrimary, size_t maxPrimary) {
    if (!templateId || !symbolName || !*symbolName || !targetDir) return 0;
    const std::string tid(templateId);
    const std::string name(symbolName);
    const std::filesystem::path dir(targetDir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto file = dir / (name + ".kt");
    std::ofstream f(file);
    if (!f) return 0;
    const std::string pkg = inferKotlinPackage(dir);
    if (!pkg.empty()) f << "package " << pkg << "\n\n";
    if (tid == "kotlin/data_class") {
        f << "data class " << name << "(\n    val id: String\n)\n";
    } else {
        f << "class " << name << " {\n}\n";
    }
    if (outPrimary && maxPrimary > 0) {
        std::snprintf(outPrimary, maxPrimary, "%s", file.string().c_str());
    }
    return 1;
}

const CodeBlastLanguagePlugin kKotlinLang {
    "kotlin",
    "Kotlin (Plugin)",
    "KT",
    ".kt,.kts",
    &ktHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &ktComplete,
    &ktCompleteInContext,
    &ktListTemplates,
    &ktGenerateTemplate,
    &ktHighlightLineInContext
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
