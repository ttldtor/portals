// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/code_language.hpp>

#include <algorithm>
#include <array>
#include <tuple>

namespace portals {
namespace {
struct LanguageRecord {
  std::string_view name;                ///< Canonical profile identifier.
  std::string_view lexer;               ///< Backend metadata identity.
  std::array<const char *, 9> keywords; ///< Static keyword sets from the generated source corpus.
};

using Alias = CodeLanguageAlias;

struct LegacyStyle {
  std::string_view lexer;
  int style;
  std::string_view name;
};

#include "../../vendor/code-language-data/catalogue.inc"

constexpr char lower(char value) noexcept {
  return value >= 'A' && value <= 'Z' ? static_cast<char>(value + ('a' - 'A')) : value;
}

constexpr bool separator(char value) noexcept {
  return value == ' ' || value == '\t' || value == '_' || value == '-';
}

bool equalName(std::string_view left, std::string_view right) noexcept {
  std::size_t a{}, b{};

  for (;;) {
    while (a < left.size() && separator(left[a])) {
      ++a;
    }

    while (b < right.size() && separator(right[b])) {
      ++b;
    }

    if (a == left.size() || b == right.size()) {
      return a == left.size() && b == right.size();
    }

    if (lower(left[a++]) != lower(right[b++])) {
      return false;
    }
  }
}

bool identifier(char ch) noexcept {
  const auto folded = lower(ch);
  return (folded >= 'a' && folded <= 'z') || (ch >= '0' && ch <= '9') || ch == '_';
}

bool contains(std::string_view text, std::string_view part, bool wholeWord = false) noexcept {
  if (part.empty() || part.size() > text.size()) {
    return false;
  }
  for (std::size_t offset = 0; offset <= text.size() - part.size(); ++offset) {
    if (wholeWord && ((offset != 0 && identifier(text[offset - 1])) ||
                      (offset + part.size() != text.size() && identifier(text[offset + part.size()])))) {
      continue;
    }
    if (std::equal(part.begin(), part.end(), text.begin() + static_cast<std::ptrdiff_t>(offset),
                   [](char left, char right) {
                     return lower(left) == lower(right);
                   })) {
      return true;
    }
  }
  return false;
}

std::string_view namedStyleRole(std::string_view tags, std::string_view name) noexcept {
  const auto has = [&](std::string_view key) {
    return contains(tags, key, true) || contains(name, key);
  };
  if (has("comment"))
    return "syntax.comment";
  if (has("error"))
    return "syntax.error";
  if (has("preprocessor") || has("directive"))
    return "syntax.preprocessor";
  if (has("string") || has("character") || has("regex"))
    return "syntax.string";
  if (has("number") || has("numeric") || has("integer") || has("float"))
    return "syntax.number";
  if (has("type") || has("class"))
    return "syntax.type";
  if (has("keyword") || has("reserved") || contains(name, "word"))
    return "syntax.keyword";
  if (has("function") || has("method"))
    return "syntax.function";
  if (has("tag"))
    return "syntax.tag";
  if (has("attribute"))
    return "syntax.attribute";
  if (has("operator"))
    return "syntax.operator";
  if (has("punctuation"))
    return "syntax.punctuation";
  if (has("variable"))
    return "syntax.variable";
  return "syntax.normal";
}

std::string_view legacyStyleRole(std::string_view lexer, std::string_view name) noexcept {
  if (lexer == "diff") {
    if (equalName(name, "added") || equalName(name, "patch_add"))
      return "syntax.diff-added";
    if (equalName(name, "deleted") || equalName(name, "patch_delete") || equalName(name, "removed_patch_add") ||
        equalName(name, "removed_patch_delete"))
      return "syntax.diff-removed";
    if (equalName(name, "header") || equalName(name, "position") || equalName(name, "command") ||
        equalName(name, "changed"))
      return "syntax.diff-header";
  }
  if (lexer == "json") {
    if (name == "propertyname")
      return "syntax.attribute";
    if (name == "uri" || name == "compactiri" || name == "escapesequence")
      return "syntax.string";
  }
  if (lexer == "lisp" && (name == "symbol" || name == "special"))
    return "syntax.variable";
  if (name == "stringeol")
    return "syntax.error";
  if (lexer == "fsharp" && (name == "verbatim" || name == "format_spec"))
    return "syntax.string";
  return namedStyleRole({}, name);
}
} // namespace

std::span<const CodeLanguageProfile> codeLanguageProfiles() noexcept {
  return LANGUAGE_CATALOGUE;
}

std::span<const CodeLanguageAlias> codeLanguageAliases() noexcept {
  return LANGUAGE_ALIASES;
}

const CodeLanguageProfile *findCodeLanguage(std::string_view name) noexcept {
  for (const auto &alias : LANGUAGE_ALIASES) {
    if (equalName(name, alias.name)) {
      name = alias.canonical;
      break;
    }
  }
  for (const auto &profile : LANGUAGE_CATALOGUE) {
    if (equalName(name, profile.name))
      return &profile;
  }
  return nullptr;
}

std::string_view canonicalCodeLanguage(std::string_view name) noexcept {
  const auto *profile = findCodeLanguage(name);
  return profile ? profile->name : std::string_view{};
}

std::span<const char *const> codeLanguageKeywords(std::string_view name) noexcept {
  const auto *profile = findCodeLanguage(name);
  if (profile) {
    for (const auto &record : LANGUAGE_RECORDS) {
      if (record.name == profile->name)
        return record.keywords;
    }
  }
  return {};
}

std::string_view codeStyleRole(std::string_view lexer, int style, std::string_view tags,
                               std::string_view name) noexcept {
  if (style < 0) {
    return "syntax.normal";
  }
  if (!tags.empty() || !name.empty()) {
    constexpr std::string_view DIFF_PREFIX = "SCE_DIFF_";
    if (lexer == "diff" && name.size() >= DIFF_PREFIX.size() &&
        equalName(name.substr(0, DIFF_PREFIX.size()), DIFF_PREFIX)) {
      // The pinned diff module uses broad default/string tags. Its named style
      // carries the more precise addition/removal/header semantics.
      return legacyStyleRole(lexer, name.substr(DIFF_PREFIX.size()));
    }
    return namedStyleRole(tags, name);
  }
  const auto key = std::tuple(lexer, style);
  const auto found = std::lower_bound(std::begin(LEGACY_STYLES), std::end(LEGACY_STYLES), key,
                                      [](const LegacyStyle &entry, const auto &wanted) {
                                        return std::tie(entry.lexer, entry.style) < wanted;
                                      });
  if (found == std::end(LEGACY_STYLES) || found->lexer != lexer || found->style != style) {
    return "syntax.normal";
  }
  return legacyStyleRole(lexer, found->name);
}
} // namespace portals
