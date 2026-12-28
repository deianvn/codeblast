#include "codeblast/PluginApi.h"
#include "PluginHelpers.hpp"

#include <string_view>
#include <unordered_set>

namespace {

const std::unordered_set<std::string_view>& cppKeywords() {
    static const std::unordered_set<std::string_view> kKeywords {
        "auto", "break", "case", "catch", "class", "const", "constexpr", "continue", "default",
        "delete", "do", "else", "enum", "explicit", "extern", "false", "for", "friend", "if",
        "inline", "mutable", "namespace", "new", "noexcept", "nullptr", "operator", "override",
        "private", "protected", "public", "return", "sizeof", "static", "struct", "switch",
        "template", "this", "throw", "true", "try", "typename", "using", "virtual", "while"
    };
    return kKeywords;
}

void cppHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    static const std::unordered_set<std::string_view> kTypes {
        "bool", "char", "double", "float", "int", "long", "short", "unsigned", "void",
        "size_t", "uint8_t", "uint16_t", "uint32_t", "uint64_t", "int32_t", "int64_t",
        "string", "string_view", "vector", "optional", "unique_ptr", "shared_ptr", "span"
    };
    codeblast::plugin_util::highlightRuleDriven({ line, len }, "//", '#', cppKeywords(), kTypes, emit, userData);
}

static constexpr CodeBlastCompletion kCppBuiltins[] = {
    { "#include <>", "#include <>", "C++ preprocessor", "INC", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "#pragma once", "#pragma once", "Header guard", "INC", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "std::vector", "std::vector<>", "<vector>", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "std::string", "std::string", "<string>", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "std::string_view", "std::string_view", "<string_view>", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "std::optional", "std::optional<>", "<optional>", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "std::unique_ptr", "std::unique_ptr<>", "<memory>", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "std::shared_ptr", "std::shared_ptr<>", "<memory>", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "std::unordered_map", "std::unordered_map<>", "<unordered_map>", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "constexpr", "constexpr ", "C++20 keyword", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "namespace", "namespace ", "C++20 keyword", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "noexcept", "noexcept", "C++20 keyword", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "return", "return ", "C++20 keyword", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
};

void cppComplete(const char* prefix, CodeBlastEmitCompletionFn emit, void* userData) {
    codeblast::plugin_util::completeWithLocalPriority(
        nullptr, 0, 0, 0, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::CppLike,
        cppKeywords(),
        kCppBuiltins, sizeof(kCppBuiltins) / sizeof(kCppBuiltins[0]),
        emit, userData
    );
}

void cppCompleteInContext(
    const char* const* lines, size_t lineCount,
    size_t cursorLine, size_t cursorCol,
    const char* prefix,
    CodeBlastEmitCompletionFn emit, void* userData
) {
    codeblast::plugin_util::completeWithLocalPriority(
        lines, lineCount, cursorLine, cursorCol, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::CppLike,
        cppKeywords(),
        kCppBuiltins, sizeof(kCppBuiltins) / sizeof(kCppBuiltins[0]),
        emit, userData
    );
}

const CodeBlastLanguagePlugin kCppLang {
    "cpp",
    "C++20 (Plugin)",
    "CPP",
    ".cpp,.cc,.cxx,.c,.hpp,.h,.hh,.hxx",
    &cppHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &cppComplete,
    &cppCompleteInContext
};

const CodeBlastPluginDescriptor kDescriptor {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "CodeBlast C++20 Language Plugin",
    "1.0.0",
    &kCppLang,
    nullptr,
    nullptr,
    nullptr
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
