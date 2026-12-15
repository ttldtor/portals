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
