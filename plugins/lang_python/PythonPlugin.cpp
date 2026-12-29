#include "codeblast/PluginApi.h"
#include "PluginHelpers.hpp"

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <unordered_set>

namespace {

const std::unordered_set<std::string_view>& pyKeywords() {
    static const std::unordered_set<std::string_view> kKeywords {
        "and", "as", "assert", "async", "await", "break", "class", "continue", "def", "del",
        "elif", "else", "except", "False", "finally", "for", "from", "global", "if", "import",
        "in", "is", "lambda", "None", "not", "or", "pass", "raise", "return", "True", "try",
        "while", "with", "yield"
    };
    return kKeywords;
}

const std::unordered_set<std::string_view>& pyTypes() {
    static const std::unordered_set<std::string_view> kTypes {
        "Any", "Callable", "Dict", "Iterable", "List", "Optional", "Path", "Sequence", "Set",
        "Tuple", "Union", "bool", "bytearray", "bytes", "complex", "dict", "float",
        "frozenset", "int", "list", "object", "set", "str", "tuple", "type"
    };
    return kTypes;
}

void pyHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    codeblast::plugin_util::highlightRuleDriven(
        { line, len }, "#", '@', pyKeywords(), pyTypes(), emit, userData,
        codeblast::plugin_util::SemanticLangFamily::Python
    );
}

void pyHighlightLineInContext(
    const char* const* lines, size_t lineCount, size_t lineIndex,
    CodeBlastEmitStyleFn emit, void* userData
) {
    codeblast::plugin_util::highlightSemanticLine(
        lines, lineCount, lineIndex,
        codeblast::plugin_util::SemanticLangFamily::Python,
        "#", '@', pyKeywords(), pyTypes(), emit, userData
    );
}

static constexpr CodeBlastCompletion kPyBuiltins[] = {
    { "def", "def name():\n    ", "Python function", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "async def", "async def name():\n    ", "Async function", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "class", "class Name:\n    ", "Python class", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "@dataclass", "@dataclass", "dataclasses", "INC", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "Optional", "Optional[]", "typing", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "Path", "Path()", "pathlib", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
};

void pyComplete(const char* prefix, CodeBlastEmitCompletionFn emit, void* userData) {
    codeblast::plugin_util::completeWithLocalPriority(
        nullptr, 0, 0, 0, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::Python,
        pyKeywords(),
        kPyBuiltins, sizeof(kPyBuiltins) / sizeof(kPyBuiltins[0]),
        emit, userData
    );
}

void pyCompleteInContext(
    const char* const* lines, size_t lineCount,
    size_t cursorLine, size_t cursorCol,
    const char* prefix,
    CodeBlastEmitCompletionFn emit, void* userData
) {
    codeblast::plugin_util::completeWithLocalPriority(
        lines, lineCount, cursorLine, cursorCol, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::Python,
        pyKeywords(),
        kPyBuiltins, sizeof(kPyBuiltins) / sizeof(kPyBuiltins[0]),
        emit, userData
    );
}

size_t pyListTemplates(CodeBlastFileTemplate* out, size_t maxOut) {
    static constexpr CodeBlastFileTemplate kTemplates[] = {
        { "python/class",  "Python Class",  ".py" },
        { "python/module", "Python Module", ".py" },
    };
    const size_t n = std::min(maxOut, std::size(kTemplates));
    for (size_t i = 0; i < n; ++i) out[i] = kTemplates[i];
    return n;
}

int pyGenerateTemplate(const char* templateId, const char* symbolName, const char* targetDir, char* outPrimary, size_t maxPrimary) {
    if (!templateId || !symbolName || !*symbolName || !targetDir) return 0;
    const std::string tid(templateId);
    const std::string name(symbolName);
    const std::filesystem::path dir(targetDir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto file = dir / (name.find('.') != std::string::npos ? name : (name + ".py"));
    std::ofstream f(file);
    if (!f) return 0;
    if (tid == "python/class") {
        f << "class " << name << ":\n    def __init__(self) -> None:\n        pass\n";
    } else {
        f << "\"\"\"" << name << " module.\"\"\"\n\n";
    }
    if (outPrimary && maxPrimary > 0) {
        std::snprintf(outPrimary, maxPrimary, "%s", file.string().c_str());
    }
    return 1;
}

const CodeBlastLanguagePlugin kPyLang {
    "python",
    "Python (Plugin)",
    "PY",
    ".py,.pyi",
    &pyHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &pyComplete,
    &pyCompleteInContext,
    &pyListTemplates,
    &pyGenerateTemplate,
    &pyHighlightLineInContext
};

const CodeBlastPluginDescriptor kDescriptor {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "CodeBlast Python Language Plugin",
    "1.0.0",
    &kPyLang,
    nullptr,
    nullptr,
    nullptr
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
