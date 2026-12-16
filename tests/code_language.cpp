// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/code_language.hpp>

#include <algorithm>
#include <set>
#include <string_view>

TEST_CASE("code language catalogue exposes immutable canonical profiles") {
  const auto profiles = portals::codeLanguageProfiles();
  std::set<std::string_view> unique;

  CHECK(profiles.size() >= 100);

  for (const auto &profile : profiles) {
    CHECK_FALSE(profile.name.empty());
    CHECK_FALSE(profile.lexer.empty());
    CHECK(unique.insert(profile.name).second);
    CHECK(portals::canonicalCodeLanguage(profile.name) == profile.name);
  }

  CHECK(profiles.data() == portals::codeLanguageProfiles().data());
}

TEST_CASE("author and source aliases share D FSharp and common language identities") {
  CHECK(portals::canonicalCodeLanguage("D") == "d");
  CHECK(portals::canonicalCodeLanguage("F#") == "fsharp");
  CHECK(portals::canonicalCodeLanguage("F-Sharp") == "fsharp");
  CHECK(portals::canonicalCodeLanguage(" C_PLUS_PLUS ") == "cpp");
  CHECK(portals::canonicalCodeLanguage("C++") == "cpp");
  CHECK(portals::canonicalCodeLanguage("C Sharp") == "csharp");
  CHECK(portals::canonicalCodeLanguage("python3") == "python");
  CHECK(portals::canonicalCodeLanguage("Standard ML") == "sml");
  CHECK(portals::canonicalCodeLanguage("caml") == "ocaml");
  CHECK(portals::canonicalCodeLanguage("vb") == "visualbasic");
  CHECK(portals::canonicalCodeLanguage("ps") == "postscript");
  CHECK(portals::canonicalCodeLanguage("postscript") == "postscript");
  CHECK(portals::canonicalCodeLanguage("unknown-language").empty());
  CHECK(portals::canonicalCodeLanguage("").empty());
  CHECK(portals::canonicalCodeLanguage(std::string_view("D\0bad", 5)).empty());
}

TEST_CASE("named runtime styles take precedence over pinned legacy metadata") {
  CHECK(portals::codeStyleRole("d", 6, "string", "") == "syntax.string");
  CHECK(portals::codeStyleRole("d", 6, "", "unknown") == "syntax.normal");
  CHECK(portals::codeStyleRole("unknown", 3, "keyword", "") == "syntax.keyword");
  CHECK(portals::codeStyleRole("d", -1, "keyword", "") == "syntax.normal");
  CHECK(portals::codeStyleRole("d", 256) == "syntax.normal");
  CHECK(portals::codeStyleRole("unknown", 1) == "syntax.normal");
  CHECK(portals::codeStyleRole("", 0, "notkeyword", "") == "syntax.normal");
}

TEST_CASE("legacy D FSharp JSON Lisp and diff roles use pinned numeric style identities") {
  // Numeric inputs are the public IDs in the pinned LexicalStyles.iface corpus.
  constexpr int D_WORD = 6, D_NUMBER = 5, D_NESTED_COMMENT = 4, D_STRING = 10;
  constexpr int FSHARP_KEYWORD = 1, FSHARP_NUMBER = 13, FSHARP_STRING = 15, FSHARP_VERBATIM = 16;
  CHECK(portals::codeStyleRole("d", D_WORD) == "syntax.keyword");
  CHECK(portals::codeStyleRole("d", D_NUMBER) == "syntax.number");
  CHECK(portals::codeStyleRole("d", D_NESTED_COMMENT) == "syntax.comment");
  CHECK(portals::codeStyleRole("d", D_STRING) == "syntax.string");
  CHECK(portals::codeStyleRole("fsharp", FSHARP_KEYWORD) == "syntax.keyword");
  CHECK(portals::codeStyleRole("fsharp", FSHARP_NUMBER) == "syntax.number");
  CHECK(portals::codeStyleRole("fsharp", FSHARP_STRING) == "syntax.string");
  CHECK(portals::codeStyleRole("fsharp", FSHARP_VERBATIM) == "syntax.string");
  CHECK(portals::codeStyleRole("json", 4) == "syntax.attribute");
  CHECK(portals::codeStyleRole("json", 13) == "syntax.error");
  CHECK(portals::codeStyleRole("lisp", 5) == "syntax.variable");
  CHECK(portals::codeStyleRole("diff", 6) == "syntax.diff-added");
  CHECK(portals::codeStyleRole("diff", 9) == "syntax.diff-removed");
}

TEST_CASE("runtime diff style names retain semantics beyond broad upstream tags") {
  CHECK(portals::codeStyleRole("diff", 6, "default", "SCE_DIFF_ADDED") == "syntax.diff-added");
  CHECK(portals::codeStyleRole("diff", 5, "default", "SCE_DIFF_DELETED") == "syntax.diff-removed");
  CHECK(portals::codeStyleRole("diff", 3, "literal string", "SCE_DIFF_HEADER") == "syntax.diff-header");
  CHECK(portals::codeStyleRole("diff", 10, "default", "SCE_DIFF_REMOVED_PATCH_ADD") == "syntax.diff-removed");
  CHECK(portals::codeStyleRole("diff", 11, "default", "SCE_DIFF_REMOVED_PATCH_DELETE") == "syntax.diff-removed");
  CHECK(portals::codeStyleRole("diff", 1, "comment", "SCE_DIFF_COMMENT") == "syntax.comment");
  CHECK(portals::codeStyleRole("diff", 6, "literal string", "other") == "syntax.string");
}

TEST_CASE("shared keyword facts and alias views retain static profile storage") {
  CHECK(portals::codeLanguageAliases().data() == portals::codeLanguageAliases().data());
  const auto *d = portals::findCodeLanguage("D");
  REQUIRE(d != nullptr);
  CHECK(d->name == "d");
  CHECK(d == portals::findCodeLanguage("d"));
  CHECK(portals::findCodeLanguage("unknown-language") == nullptr);
  const auto words = portals::codeLanguageKeywords("D");
  REQUIRE(words.size() == 9);
  CHECK(std::string_view(words.front()).find(" immutable ") != std::string_view::npos);
  CHECK(words.data() == portals::codeLanguageKeywords("d").data());
  CHECK(portals::codeLanguageKeywords("unknown-language").empty());
  for (const auto &alias : portals::codeLanguageAliases()) {
    CHECK(portals::findCodeLanguage(alias.canonical) != nullptr);
    CHECK(portals::canonicalCodeLanguage(alias.name) == alias.canonical);
  }
}

TEST_CASE("lexer-specific legacy style roles use pinned numeric identities") {
  // Numeric IDs come from the pinned LexicalStyles.iface corpus.
  CHECK(portals::codeStyleRole("cmake", 5) == "syntax.keyword");    // SCE_CMAKE_COMMANDS
  CHECK(portals::codeStyleRole("cmake", 6) == "syntax.keyword");    // SCE_CMAKE_PARAMETERS
  CHECK(portals::codeStyleRole("csound", 6) == "syntax.keyword");   // SCE_CSOUND_OPCODE
  CHECK(portals::codeStyleRole("csound", 7) == "syntax.keyword");   // SCE_CSOUND_HEADERSTMT
  CHECK(portals::codeStyleRole("scriptol", 4) == "syntax.comment"); // SCE_SCRIPTOL_CSTYLE
  CHECK(portals::codeStyleRole("ps", 12) == "syntax.string");       // SCE_PS_TEXT
  CHECK(portals::codeStyleRole("metapost", 4) == "syntax.keyword"); // SCE_METAPOST_COMMAND
  CHECK(portals::codeStyleRole("css", 6) == "syntax.attribute");    // CSS1 property identifier
  CHECK(portals::codeStyleRole("css", 15) == "syntax.attribute");   // CSS2 property identifier
  CHECK(portals::codeStyleRole("css", 17) == "syntax.attribute");   // CSS3 property identifier
  CHECK(portals::codeStyleRole("css", 19) == "syntax.attribute");   // extended property identifier
  CHECK(portals::codeStyleRole("css", 1) == "syntax.tag");
  CHECK(portals::codeStyleRole("css", 2) == "syntax.type");         // existing class projection unchanged
  CHECK(portals::codeStyleRole("css", 3) == "syntax.type");         // existing pseudoclass projection unchanged
  CHECK(portals::codeStyleRole("css", 7) == "syntax.normal");       // unknown_identifier is not attribute
  CHECK(portals::codeStyleRole("css", 8) == "syntax.normal");       // generic value unchanged
  CHECK(portals::codeStyleRole("yaml", 2) == "syntax.attribute");   // key/identifier
  CHECK(portals::codeStyleRole("haskell", 8) == "syntax.type");     // capital (approximate editor class)
  CHECK(portals::codeStyleRole("tcl", 5) == "syntax.string");       // in_quote
  CHECK(portals::codeStyleRole("markdown", 6) == "syntax.heading"); // HEADER1
  CHECK(portals::codeStyleRole("markdown", 7) == "syntax.heading"); // HEADER2
  CHECK(portals::codeStyleRole("markdown", 2) == "syntax.markup");  // STRONG1
  CHECK(portals::codeStyleRole("markdown", 4) == "syntax.markup");  // EM1
  CHECK(portals::codeStyleRole("markdown", 19) == "syntax.string"); // CODE
  CHECK(portals::codeStyleRole("markdown", 20) == "syntax.string"); // CODE2
  CHECK(portals::codeStyleRole("markdown", 21) == "syntax.string"); // CODEBK
  CHECK(portals::codeStyleRole("forth", 4) == "syntax.keyword");    // control
  CHECK(portals::codeStyleRole("gui4cli", 6) == "syntax.keyword");  // control
  CHECK(portals::codeStyleRole("gui4cli", 7) == "syntax.keyword");  // command
  CHECK(portals::codeStyleRole("gui4cli", 3) == "syntax.keyword");  // built-in global declaration
  CHECK(portals::codeStyleRole("nsis", 5) == "syntax.function");    // function remains function
}

TEST_CASE("named runtime style metadata retains precedence and lexer-specific projections") {
  // YAML LexYAML lexicalClasses actual runtime metadata.
  CHECK(portals::codeStyleRole("yaml", 2, "identifier", "SCE_YAML_IDENTIFIER") == "syntax.attribute");
  CHECK(portals::codeStyleRole("yaml", 3, "keyword", "SCE_YAML_KEYWORD") == "syntax.keyword");
  CHECK(portals::codeStyleRole("yaml", 4, "number", "SCE_YAML_NUMBER") == "syntax.number");
  CHECK(portals::codeStyleRole("yaml", 2, "comment", "SCE_YAML_IDENTIFIER") == "syntax.comment");
  // Markdown LexMarkdown lexicalClasses actual runtime metadata (tags "default").
  CHECK(portals::codeStyleRole("markdown", 6, "default", "SCE_MARKDOWN_HEADER1") == "syntax.heading");
  CHECK(portals::codeStyleRole("markdown", 11, "default", "SCE_MARKDOWN_HEADER6") == "syntax.heading");
  CHECK(portals::codeStyleRole("markdown", 2, "default", "SCE_MARKDOWN_STRONG1") == "syntax.markup");
  CHECK(portals::codeStyleRole("markdown", 3, "default", "SCE_MARKDOWN_STRONG2") == "syntax.markup");
  CHECK(portals::codeStyleRole("markdown", 4, "default", "SCE_MARKDOWN_EM1") == "syntax.markup");
  CHECK(portals::codeStyleRole("markdown", 5, "default", "SCE_MARKDOWN_EM2") == "syntax.markup");
  CHECK(portals::codeStyleRole("markdown", 19, "default", "SCE_MARKDOWN_CODE") == "syntax.string");
  CHECK(portals::codeStyleRole("markdown", 20, "default", "SCE_MARKDOWN_CODE2") == "syntax.string");
  CHECK(portals::codeStyleRole("markdown", 21, "default", "SCE_MARKDOWN_CODEBK") == "syntax.string");
  CHECK(portals::codeStyleRole("markdown", 0, "default", "SCE_MARKDOWN_DEFAULT") == "syntax.normal");
  CHECK(portals::codeStyleRole("markdown", 4, "keyword", "SCE_MARKDOWN_EM1") == "syntax.keyword");
  // Actual CSS style names when supplied as names, and NSIS function preservation.
  CHECK(portals::codeStyleRole("css", 6, "identifier", "SCE_CSS_IDENTIFIER") == "syntax.attribute");
  CHECK(portals::codeStyleRole("nsis", 5, "", "SCE_NSIS_FUNCTION") == "syntax.function");
  // Additions are keyed by exact lexer and do not change unrelated profiles.
  CHECK(portals::codeStyleRole("python", 5, "", "commands") == "syntax.normal");
  CHECK(portals::codeStyleRole("python", 6, "", "SCE_CMAKE_COMMANDS") == "syntax.normal");
  CHECK(portals::codeStyleRole("unknown", 6, "", "identifier") == "syntax.normal");
  CHECK(portals::codeStyleRole("diff", 6, "default", "SCE_DIFF_ADDED") == "syntax.diff-added");
}

TEST_CASE("private MetaPost numeric fallback does not override runtime metadata") {
  CHECK(portals::codeStyleRole("metapost", 0) == "syntax.normal");
  CHECK(portals::codeStyleRole("metapost", 4) == "syntax.keyword");
  CHECK(portals::codeStyleRole("metapost", 7) == "syntax.comment");
  CHECK(portals::codeStyleRole("metapost", 8) == "syntax.number");
  CHECK(portals::codeStyleRole("metapost", 8, "string", "") == "syntax.string");
  CHECK(portals::codeStyleRole("metapost", 7, "default", "") == "syntax.normal");
  CHECK(portals::codeStyleRole("unknown", 7) == "syntax.normal");
}

TEST_CASE("Gui4Cli built-in command classes retain language semantics and runtime precedence") {
  for (const int style : {3, 4, 6, 7})
    CHECK(portals::codeStyleRole("gui4cli", style) == "syntax.keyword");
  CHECK(portals::codeStyleRole("gui4cli", 5) == "syntax.attribute");
  CHECK(portals::codeStyleRole("gui4cli", 8) == "syntax.string");
  CHECK(portals::codeStyleRole("gui4cli", 3, "comment", "SCE_GC_GLOBAL") == "syntax.comment");
  CHECK(portals::codeStyleRole("gui4cli", 3, "default", "SCE_GC_GLOBAL") == "syntax.keyword");
  CHECK(portals::codeStyleRole("gui4cli", 3, "", "unknown") == "syntax.normal");
  CHECK(portals::codeStyleRole("unknown", 3, "default", "global") == "syntax.normal");
}
