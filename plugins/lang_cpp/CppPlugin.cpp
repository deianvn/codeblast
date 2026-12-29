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

const std::unordered_set<std::string_view>& cppTypes() {
    static const std::unordered_set<std::string_view> kTypes {
        "bool", "char", "char8_t", "char16_t", "char32_t", "wchar_t",
        "double", "float", "int", "long", "short", "signed", "unsigned", "void",
        "size_t", "ptrdiff_t", "ssize_t", "intptr_t", "uintptr_t",
        "int8_t", "int16_t", "int32_t", "int64_t",
        "uint8_t", "uint16_t", "uint32_t", "uint64_t",
        "string", "string_view", "vector", "array", "deque", "list", "map", "set",
        "unordered_map", "unordered_set", "pair", "tuple", "variant", "any",
        "optional", "unique_ptr", "shared_ptr", "weak_ptr", "span", "function",
        "mutex", "thread", "atomic", "path", "ostream", "istream", "fstream", "stringstream"
    };
    return kTypes;
}

void cppHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    codeblast::plugin_util::highlightRuleDriven(
        { line, len }, "//", '#', cppKeywords(), cppTypes(), emit, userData,
        codeblast::plugin_util::SemanticLangFamily::Cpp
    );
}

void cppHighlightLineInContext(
    const char* const* lines, size_t lineCount, size_t lineIndex,
    CodeBlastEmitStyleFn emit, void* userData
) {
    codeblast::plugin_util::highlightSemanticLine(
        lines, lineCount, lineIndex,
        codeblast::plugin_util::SemanticLangFamily::Cpp,
        "//", '#', cppKeywords(), cppTypes(), emit, userData
    );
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

size_t cppListTemplates(CodeBlastFileTemplate* out, size_t maxOut) {
    static constexpr CodeBlastFileTemplate kTemplates[] = {
        { "cpp/class",  "C++ Class (.hpp + .cpp)", ".hpp" },
        { "cpp/header", "C++ Header (.hpp)",       ".hpp" },
        { "cpp/source", "C++ Source (.cpp)",       ".cpp" },
    };
    const size_t n = std::min(maxOut, std::size(kTemplates));
    for (size_t i = 0; i < n; ++i) out[i] = kTemplates[i];
    return n;
}

int cppGenerateTemplate(const char* templateId, const char* symbolName, const char* targetDir, char* outPrimary, size_t maxPrimary) {
    if (!templateId || !symbolName || !*symbolName || !targetDir) return 0;
    const std::string tid(templateId);
    const std::string name(symbolName);
    const std::filesystem::path dir(targetDir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);

    std::filesystem::path primary;
    if (tid == "cpp/class") {
        const auto hpp = dir / (name + ".hpp");
        const auto cpp = dir / (name + ".cpp");
        {
            std::ofstream f(hpp);
            if (!f) return 0;
            f << "#pragma once\n\nclass " << name << " {\npublic:\n    " << name << "() = default;\n    ~" << name << "() = default;\n\nprivate:\n};\n";
        }
        {
            std::ofstream f(cpp);
            if (f) {
                f << "#include \"" << name << ".hpp\"\n";
            }
        }
        primary = hpp;
    } else if (tid == "cpp/header") {
        primary = dir / (name.find('.') != std::string::npos ? name : (name + ".hpp"));
        std::ofstream f(primary);
        if (!f) return 0;
        f << "#pragma once\n\n";
    } else if (tid == "cpp/source") {
        primary = dir / (name.find('.') != std::string::npos ? name : (name + ".cpp"));
        std::ofstream f(primary);
        if (!f) return 0;
        f << "// " << primary.filename().string() << "\n";
    } else {
        return 0;
    }
    if (outPrimary && maxPrimary > 0) {
        std::snprintf(outPrimary, maxPrimary, "%s", primary.string().c_str());
    }
    return 1;
}

const CodeBlastLanguagePlugin kCppLang {
    "cpp",
    "C++20 (Plugin)",
    "CPP",
    ".cpp,.cc,.cxx,.c,.hpp,.h,.hh,.hxx",
    &cppHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &cppComplete,
    &cppCompleteInContext,
    &cppListTemplates,
    &cppGenerateTemplate,
    &cppHighlightLineInContext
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
