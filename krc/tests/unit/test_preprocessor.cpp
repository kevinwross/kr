#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "doctest.h"
#include "krc/frontend/diagnostics.h"
#include "krc/frontend/preprocessor.h"
#include "krc/frontend/source_manager.h"
#include "krc/target/target.h"

using krc::frontend::DiagnosticEngine;
using krc::frontend::Preprocessor;
using krc::frontend::SourceManager;
using krc::frontend::Token;

namespace {

struct Preprocessed {
    std::vector<Token> tokens;
    bool had_errors = false;
    std::vector<std::string> messages;
};

Preprocessed preprocess(std::string source,
                        std::vector<std::filesystem::path> include_paths = {}) {
    SourceManager sources;
    DiagnosticEngine diagnostics(sources);
    const auto file = sources.add_buffer("test.c", std::move(source));
    Preprocessor::Options options;
    options.include_paths = std::move(include_paths);
    Preprocessor processor(sources, diagnostics, krc::target::get_target(krc::target::TargetId::Kr32),
                           std::move(options));
    auto tokens = processor.preprocess(file);
    std::vector<std::string> messages;
    messages.reserve(diagnostics.diagnostics().size());
    for (const auto& diagnostic : diagnostics.diagnostics()) {
        messages.push_back(diagnostic.message);
    }
    return Preprocessed{std::move(tokens), diagnostics.has_errors(), std::move(messages)};
}

std::string text_of(const std::vector<Token>& tokens) {
    std::string result;
    for (const auto& token : tokens) {
        if (!result.empty()) {
            result.push_back(' ');
        }
        result += token.text;
    }
    return result;
}

bool mentions(const Preprocessed& result, std::string_view text) {
    for (const auto& message : result.messages) {
        if (message.find(text) != std::string::npos) {
            return true;
        }
    }
    return false;
}

}  // namespace

TEST_CASE("preprocessor expands object and function macros") {
    const auto object = preprocess("#define VALUE 42\nint x = VALUE;\n");
    CHECK_FALSE(object.had_errors);
    CHECK(text_of(object.tokens) == "int x = 42 ;");

    const auto function = preprocess("#define ADD(a, b) ((a) + (b))\nint x = ADD(1, 2);\n");
    CHECK_FALSE(function.had_errors);
    CHECK(text_of(function.tokens) == "int x = ( ( 1 ) + ( 2 ) ) ;");
}

TEST_CASE("preprocessor keeps continued directive lines together") {
    // C-01/F2: the lexer splices backslash-newline but records the continuation
    // tokens on the next physical line. Directive collection must follow the
    // splice, not the recorded line number, or the replacement list is cut short
    // and the body leaks out as ordinary source.
    const auto macro = preprocess("#define ADD(a, b) \\\n"
                                  "    ((a) + (b))\n"
                                  "int x = ADD(1, 2);\n");
    CHECK_FALSE(macro.had_errors);
    CHECK(text_of(macro.tokens) == "int x = ( ( 1 ) + ( 2 ) ) ;");

    const auto conditional = preprocess("#if 0 || \\\n"
                                        "    1\n"
                                        "int selected;\n"
                                        "#endif\n");
    CHECK_FALSE(conditional.had_errors);
    CHECK(text_of(conditional.tokens) == "int selected ;");
}

TEST_CASE("preprocessor supports stringize and token pasting") {
    const auto stringized = preprocess("#define STR(x) #x\nSTR(hello)\n");
    CHECK_FALSE(stringized.had_errors);
    REQUIRE(stringized.tokens.size() == 1);
    CHECK(stringized.tokens[0].text == "\"hello\"");

    const auto pasted = preprocess("#define CAT(a, b) a##b\nCAT(foo, bar)\n");
    CHECK_FALSE(pasted.had_errors);
    REQUIRE(pasted.tokens.size() == 1);
    CHECK(pasted.tokens[0].text == "foobar");
    CHECK(pasted.tokens[0].kind == krc::frontend::TokenKind::Identifier);
}

TEST_CASE("preprocessor evaluates conditionals") {
    const auto source = R"(
#if 1
int selected;
#else
int rejected;
#endif

#ifdef ENABLED
int enabled;
#endif

#ifndef ENABLED
int disabled;
#endif
)";
    const auto result = preprocess(source);
    CHECK_FALSE(result.had_errors);
    CHECK(text_of(result.tokens) == "int selected ; int disabled ;");
}

TEST_CASE("preprocessor evaluates defined and target macros") {
    const auto result = preprocess("#if defined(__kr32__) && __STDC_VERSION__ >= 201112L\nint ok;\n#endif\n");
    CHECK_FALSE(result.had_errors);
    CHECK(text_of(result.tokens) == "int ok ;");
}

TEST_CASE("preprocessor includes headers and honors pragma once") {
    const auto header = std::filesystem::current_path() / "krc_preprocessor_test_header.h";
    {
        std::ofstream file(header, std::ios::binary | std::ios::trunc);
        REQUIRE(file);
        file << "#pragma once\nint header_value;\n";
    }

    const auto result = preprocess("#include <krc_preprocessor_test_header.h>\n"
                                   "#include <krc_preprocessor_test_header.h>\n"
                                   "int main_value;\n",
                                   {std::filesystem::current_path()});
    std::error_code error;
    std::filesystem::remove(header, error);

    CHECK_FALSE(result.had_errors);
    CHECK(text_of(result.tokens) == "int header_value ; int main_value ;");
}

TEST_CASE("preprocessor honors include guards in headers") {
    const auto header = std::filesystem::current_path() / "krc_preprocessor_guard_header.h";
    {
        std::ofstream file(header, std::ios::binary | std::ios::trunc);
        REQUIRE(file);
        file << "#ifndef KRC_PREPROCESSOR_GUARD_HEADER\n"
                "#define KRC_PREPROCESSOR_GUARD_HEADER\n"
                "int guarded_value;\n"
                "#endif\n";
    }

    const auto result = preprocess("#include <krc_preprocessor_guard_header.h>\n"
                                   "#include <krc_preprocessor_guard_header.h>\n"
                                   "int main_value;\n",
                                   {std::filesystem::current_path()});
    std::error_code error;
    std::filesystem::remove(header, error);

    CHECK_FALSE(result.had_errors);
    CHECK(text_of(result.tokens) == "int guarded_value ; int main_value ;");
}

TEST_CASE("preprocessor applies #line to __LINE__ and __FILE__") {
    const auto result = preprocess("#line 100 \"virtual.c\"\n__FILE__ __LINE__;\n");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.tokens.size() == 3);
    CHECK(result.tokens[0].text == "\"virtual.c\"");
    CHECK(result.tokens[1].text == "100");
    CHECK(result.tokens[2].text == ";");
}

TEST_CASE("preprocessor provides deterministic date and time macros") {
    const auto result = preprocess("__DATE__ __TIME__\n");
    CHECK_FALSE(result.had_errors);
    REQUIRE(result.tokens.size() == 2);
    CHECK(result.tokens[0].text == "\"Jan  1 1970\"");
    CHECK(result.tokens[1].text == "\"00:00:00\"");
}

TEST_CASE("preprocessor evaluates __has_include") {
    const auto header = std::filesystem::current_path() / "krc_has_include_header.h";
    {
        std::ofstream file(header, std::ios::binary | std::ios::trunc);
        REQUIRE(file);
        file << "int has_include_value;\n";
    }

    const auto result = preprocess("#if __has_include(<krc_has_include_header.h>)\n"
                                   "int present;\n"
                                   "#endif\n"
                                   "#if !__has_include(<missing_has_include_header.h>)\n"
                                   "int absent;\n"
                                   "#endif\n",
                                   {std::filesystem::current_path()});
    std::error_code error;
    std::filesystem::remove(header, error);

    CHECK_FALSE(result.had_errors);
    CHECK(text_of(result.tokens) == "int present ; int absent ;");
}

TEST_CASE("preprocessor reports a missing header") {
    const auto result = preprocess("#include <missing_header_for_krc_test.h>\n");
    CHECK(result.had_errors);
}

TEST_CASE("preprocessor reports #error") {
    const auto result = preprocess("#error deliberate failure\n");
    CHECK(result.had_errors);
}

TEST_CASE("preprocessor decodes octal and standard character escapes") {
    // M-01: a leading-zero octal escape was shadowed by the '0' branch, and
    // \\a/\\b/\\f/\\v were unhandled in #if character constants.
    const auto result = preprocess(
        "#if '\\012' == 10 && '\\a' == 7 && '\\b' == 8 && '\\f' == 12 && "
        "'\\v' == 11 && '\\x1f' == 31\n"
        "int escapes_ok;\n"
        "#endif\n");
    CHECK_FALSE(result.had_errors);
    CHECK(text_of(result.tokens) == "int escapes_ok ;");
}

TEST_CASE("preprocessor diagnoses overflow and out-of-range shifts") {
    // M-02: IfParser evaluated with unchecked signed arithmetic (host UB).
    CHECK(preprocess("#if 1 << 64\nint x;\n#endif\n").had_errors);
    CHECK(preprocess("#if 1 >> 64\nint x;\n#endif\n").had_errors);
    CHECK(preprocess("#if 9223372036854775807 + 1\nint x;\n#endif\n").had_errors);
    CHECK(preprocess("#if 9223372036854775807 * 2\nint x;\n#endif\n").had_errors);
    CHECK(preprocess("#if -9223372036854775807 - 2\nint x;\n#endif\n").had_errors);
    CHECK_FALSE(preprocess("#if (1 << 4) == 16 && (32 >> 2) == 8\nint ok;\n#endif\n")
                    .had_errors);
}

TEST_CASE("preprocessor expands macros in include directives") {
    // DGX Low: #include names were not macro-expanded.
    const auto root = std::filesystem::current_path() / "krc_preprocessor_macro_include_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    error.clear();
    std::filesystem::create_directories(root, error);
    REQUIRE_FALSE(error);
    {
        std::ofstream header(root / "krc_macro_include_header.h",
                             std::ios::binary | std::ios::trunc);
        REQUIRE(header);
        header << "int macro_header;\n";
    }
    const auto result = preprocess(
        "#define HDR <krc_macro_include_header.h>\n"
        "#define STRF \"krc_macro_include_header.h\"\n"
        "#include HDR\n"
        "#include STRF\n",
        {root});
    std::filesystem::remove_all(root, error);

    CHECK_FALSE(result.had_errors);
    CHECK(text_of(result.tokens) == "int macro_header ; int macro_header ;");
}

TEST_CASE("preprocessor limits include nesting depth") {
    // H-04/F5: recursion was bounded only by #pragma once, so a chain of headers
    // without guards recursed without limit and eventually overflowed the host
    // stack. A chain longer than the include depth limit must be diagnosed.
    const auto root = std::filesystem::current_path() / "krc_preprocessor_depth_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    error.clear();
    std::filesystem::create_directories(root, error);
    REQUIRE_FALSE(error);

    constexpr int kChainLength = 220;
    for (int index = 0; index < kChainLength; ++index) {
        std::ofstream file(root / ("depth_" + std::to_string(index) + ".h"),
                           std::ios::binary | std::ios::trunc);
        REQUIRE(file);
        if (index + 1 < kChainLength) {
            file << "#include \"depth_" << (index + 1) << ".h\"\n";
        } else {
            file << "int deepest_value;\n";
        }
    }
    const auto result = preprocess("#include <depth_0.h>\n", {root});
    std::filesystem::remove_all(root, error);

    CHECK(result.had_errors);
    CHECK(mentions(result, "include"));
    CHECK(text_of(result.tokens).find("deepest_value") == std::string::npos);
}

TEST_CASE("preprocessor reports include cycles") {
    // Two unguarded headers that include each other used to recurse until the
    // process ran out of stack. The active include stack now diagnoses the edge
    // that would repeat a file already being preprocessed.
    const auto root = std::filesystem::current_path() / "krc_preprocessor_cycle_test";
    std::error_code error;
    std::filesystem::remove_all(root, error);
    error.clear();
    std::filesystem::create_directories(root, error);
    REQUIRE_FALSE(error);
    {
        std::ofstream a(root / "cycle_a.h", std::ios::binary | std::ios::trunc);
        REQUIRE(a);
        a << "#include \"cycle_b.h\"\n";
        std::ofstream b(root / "cycle_b.h", std::ios::binary | std::ios::trunc);
        REQUIRE(b);
        b << "#include \"cycle_a.h\"\n";
    }
    const auto result = preprocess("#include <cycle_a.h>\n", {root});
    std::filesystem::remove_all(root, error);

    CHECK(result.had_errors);
    CHECK(mentions(result, "cycle"));
}
