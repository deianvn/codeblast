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

const std::unordered_set<std::string_view>& javaKeywords() {
    static const std::unordered_set<std::string_view> kKeywords {
        "abstract", "assert", "break", "case", "catch", "class",
        "const", "continue", "default", "do", "else", "enum", "extends", "false",
        "final", "finally", "for", "if", "implements", "import", "instanceof",
        "interface", "native", "new", "non-sealed", "null", "package", "permits",
        "private", "protected", "public", "record", "return", "sealed", "static",
        "strictfp", "super", "switch", "synchronized", "this", "throw", "throws", "transient",
        "true", "try", "var", "volatile", "while", "yield"
    };
    return kKeywords;
}

const std::unordered_set<std::string_view>& javaTypes() {
    static const std::unordered_set<std::string_view> kTypes {
        "boolean", "byte", "char", "double", "float", "int", "long", "short", "void",
        "ArrayList", "Boolean", "Byte", "CharSequence", "Character", "Collection",
        "CompletableFuture", "Double", "Duration", "Exception", "Float", "HashMap",
        "HashSet", "Instant", "Integer", "Iterable", "List", "Long", "Map", "Object",
        "Optional", "Path", "Runnable", "RuntimeException", "Set", "Short", "Stream",
        "String", "StringBuilder", "System", "Thread", "Throwable", "UUID"
    };
    return kTypes;
}

void javaHighlightLine(const char* line, size_t len, CodeBlastEmitStyleFn emit, void* userData) {
    codeblast::plugin_util::highlightRuleDriven(
        { line, len }, "//", '@', javaKeywords(), javaTypes(), emit, userData,
        codeblast::plugin_util::SemanticLangFamily::Java
    );
}

void javaHighlightLineInContext(
    const char* const* lines, size_t lineCount, size_t lineIndex,
    CodeBlastEmitStyleFn emit, void* userData
) {
    codeblast::plugin_util::highlightSemanticLine(
        lines, lineCount, lineIndex,
        codeblast::plugin_util::SemanticLangFamily::Java,
        "//", '@', javaKeywords(), javaTypes(), emit, userData
    );
}

static constexpr CodeBlastCompletion kJavaBuiltins[] = {
    { "public class", "public class Name {\n    \n}", "Java class", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "public record", "public record Name() {}", "Java record", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "public interface", "public interface Name {\n    \n}", "Java interface", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "public static void main", "public static void main(String[] args) {\n    \n}", "Entry point", "KW", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "import", "import ", "Java import", "INC", CODEBLAST_COMPLETION_PRIORITY_KEYWORD },
    { "@Override", "@Override", "Annotation", "INC", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "String", "String", "java.lang", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "List", "List<>", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "ArrayList", "ArrayList<>()", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "Map", "Map<>", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "HashMap", "HashMap<>()", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "Optional", "Optional<>", "java.util", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "CompletableFuture", "CompletableFuture<>", "java.util.concurrent", "TY", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
    { "System.out.println", "System.out.println();", "java.lang", "FN", CODEBLAST_COMPLETION_PRIORITY_LANGUAGE_API },
};

void javaComplete(const char* prefix, CodeBlastEmitCompletionFn emit, void* userData) {
    codeblast::plugin_util::completeWithLocalPriority(
        nullptr, 0, 0, 0, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::CppLike,
        javaKeywords(),
        kJavaBuiltins, sizeof(kJavaBuiltins) / sizeof(kJavaBuiltins[0]),
        emit, userData
    );
}

void javaCompleteInContext(
    const char* const* lines, size_t lineCount,
    size_t cursorLine, size_t cursorCol,
    const char* prefix,
    CodeBlastEmitCompletionFn emit, void* userData
) {
    codeblast::plugin_util::completeWithLocalPriority(
        lines, lineCount, cursorLine, cursorCol, prefix,
        codeblast::plugin_util::LocalSyntaxStyle::CppLike,
        javaKeywords(),
        kJavaBuiltins, sizeof(kJavaBuiltins) / sizeof(kJavaBuiltins[0]),
        emit, userData
    );
}

std::string inferJavaPackage(const std::filesystem::path& dir) {
    const std::string s = dir.generic_string();
    for (const char* marker : { "/src/main/java/", "/src/test/java/", "/java/" }) {
        if (const auto pos = s.find(marker); pos != std::string::npos) {
            std::string pkg = s.substr(pos + std::strlen(marker));
            while (!pkg.empty() && pkg.back() == '/') pkg.pop_back();
            std::replace(pkg.begin(), pkg.end(), '/', '.');
            return pkg;
        }
    }
    return {};
}

size_t javaListTemplates(CodeBlastFileTemplate* out, size_t maxOut) {
    static constexpr CodeBlastFileTemplate kTemplates[] = {
        { "java/class",     "Java Class",     ".java" },
        { "java/interface", "Java Interface", ".java" },
    };
    const size_t n = std::min(maxOut, std::size(kTemplates));
    for (size_t i = 0; i < n; ++i) out[i] = kTemplates[i];
    return n;
}

int javaGenerateTemplate(const char* templateId, const char* symbolName, const char* targetDir, char* outPrimary, size_t maxPrimary) {
    if (!templateId || !symbolName || !*symbolName || !targetDir) return 0;
    const std::string tid(templateId);
    const std::string name(symbolName);
    const std::filesystem::path dir(targetDir);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    const auto file = dir / (name + ".java");
    std::ofstream f(file);
    if (!f) return 0;
    const std::string pkg = inferJavaPackage(dir);
    if (!pkg.empty()) f << "package " << pkg << ";\n\n";
    if (tid == "java/interface") {
        f << "public interface " << name << " {\n}\n";
    } else {
        f << "public class " << name << " {\n}\n";
    }
    if (outPrimary && maxPrimary > 0) {
        std::snprintf(outPrimary, maxPrimary, "%s", file.string().c_str());
    }
    return 1;
}

const CodeBlastLanguagePlugin kJavaLang {
    "java",
    "Java (Plugin)",
    "JAVA",
    ".java",
    &javaHighlightLine,
    &codeblast::plugin_util::smartDoubleClickBraceLanguage,
    &javaComplete,
    &javaCompleteInContext,
    &javaListTemplates,
    &javaGenerateTemplate,
    &javaHighlightLineInContext
};

const CodeBlastPluginDescriptor kDescriptor {
    CODEBLAST_PLUGIN_ABI_VERSION,
    "CodeBlast Java Language Plugin",
    "1.0.0",
    &kJavaLang,
    nullptr,
    nullptr,
    nullptr
};

} // namespace

extern "C" CODEBLAST_PLUGIN_EXPORT const CodeBlastPluginDescriptor* codeblast_plugin_descriptor(void) {
    return &kDescriptor;
}
