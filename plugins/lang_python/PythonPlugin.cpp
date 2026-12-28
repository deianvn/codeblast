#include "codeblast/PluginApi.h"
#include "PluginHelpers.hpp"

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

void pyHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    static const std::unordered_set<std::string_view> kTypes {
        "Any", "Dict", "List", "Optional", "Set", "Tuple", "bool", "bytes", "dict", "float",
        "int", "list", "object", "set", "str", "tuple"
    };
    codeblast::plugin_util::highlightRuleDriven({ line, len }, "#", '@', pyKeywords(), kTypes, emit, userData);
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

const CodeBlastLanguagePlugin kPyLang {
    "python",
    "Python (Plugin)",
    "PY",
    ".py,.pyi",
    &pyHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &pyComplete,
    &pyCompleteInContext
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
