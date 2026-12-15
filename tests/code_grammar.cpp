// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/code_syntax.hpp>
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <future>
#include <limits>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string_view>
#include <thread>
#include <utility>

namespace {
using namespace portals;
constexpr std::size_t MAX_SOURCE_BYTES = 512;
constexpr std::size_t MAX_EXAMPLE_BYTES = 168;
constexpr std::size_t PAGE_BYTES = 17;
constexpr std::size_t OUTPUT_RUNS = 256;

struct Oracle {
  std::string_view lexeme;
  std::string_view role;
  std::size_t occurrence{}; ///< Zero-based exact substring occurrence, including text in comments.
};

struct Example {
  std::string_view profile;
  std::string_view language;
  std::string_view source;
  std::span<const Oracle> expected;
};

#include "fixtures/code_language_examples.inc"

static_assert(std::size(EXAMPLES) == 100);

/** @brief Tiny immutable fixture; the borrowed literal outlives every worker and session. */
class ExampleProvider final : public ByteDocumentProvider {
public:
  explicit ExampleProvider(std::string_view source) : text(source) {
  }

  const std::string_view text;
  std::atomic<std::size_t> observations{}, opens{}, closes{}, reads{}, seals{}, maxRead{};
  std::atomic<bool> foreignSessionDestruction{};

  ByteDocumentCapabilities capabilities() const noexcept override {
    return {.seekable = true, .immutable = true, .readSessions = true, .independentReadSessions = true};
  }

  std::expected<ByteDocumentMetadata, DocumentError> metadata(std::stop_token stop) override {
    ++observations;

    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED});

    return ByteDocumentMetadata{1, text.size()};
  }

  std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &, std::span<std::byte>,
                                                    std::stop_token) override {
    return std::unexpected(DocumentError{SourceError::UNSUPPORTED});
  }

  class Session final : public ByteDocumentReadSession {
  public:
    explicit Session(ExampleProvider &owner) : owner_(owner), worker_(std::this_thread::get_id()) {
    }

    ~Session() override {
      if (worker_ != std::this_thread::get_id())
        owner_.foreignSessionDestruction = true;

      ++owner_.closes;
    }

    ByteDocumentMetadata metadata() const noexcept override {
      return {1, owner_.text.size()};
    }

    std::expected<ByteReadResult, DocumentError> read(const ByteReadCommand &command, std::span<std::byte> destination,
                                                      std::stop_token stop) override {
      if (stop.stop_requested())
        return std::unexpected(DocumentError{SourceError::CANCELLED});

      if (command.dataRevision != 1 || command.offset > owner_.text.size())
        return std::unexpected(DocumentError{SourceError::INVALID_ARGUMENT});

      ++owner_.reads;
      auto maximum = owner_.maxRead.load();

      while (maximum < destination.size() && !owner_.maxRead.compare_exchange_weak(maximum, destination.size())) {
      }

      const auto count =
        static_cast<std::size_t>(std::min<std::uint64_t>(destination.size(), owner_.text.size() - command.offset));

      if (count)
        std::memcpy(destination.data(), owner_.text.data() + static_cast<std::size_t>(command.offset), count);

      return ByteReadResult{count, command.offset + count == owner_.text.size()};
    }

    std::expected<void, DocumentError> seal(std::stop_token stop) override {
      if (stop.stop_requested())
        return std::unexpected(DocumentError{SourceError::CANCELLED});

      ++owner_.seals;

      return {};
    }

  private:
    ExampleProvider &owner_;
    std::thread::id worker_;
  };

  std::expected<std::unique_ptr<ByteDocumentReadSession>, DocumentError>
  openReadSession(std::stop_token stop) override {
    if (stop.stop_requested())
      return std::unexpected(DocumentError{SourceError::CANCELLED});

    ++opens;

    return std::unique_ptr<ByteDocumentReadSession>(new Session(*this));
  }
};

struct Roles {
  std::array<std::string_view, MAX_SOURCE_BYTES> bytes{};
  std::array<unsigned char, MAX_SOURCE_BYTES> coverage{};
  std::optional<CodeSyntaxFailure> failure;
  std::size_t projections{};
};

bool acceptProjection(Roles &roles, std::span<const CodeSyntaxRun> output, const CodeSyntaxProjection &progress,
                      std::uint64_t cursor, std::uint64_t end) {
  const auto invalid = [&] {
    roles.failure = DocumentError{SourceError::INVALID_REPLY};
    return false;
  };

  if (progress.produced > output.size() || progress.nextSourceOffset <= cursor || progress.nextSourceOffset > end ||
      (progress.complete && progress.nextSourceOffset != end))
    return invalid();

  for (const auto &run : output.first(progress.produced)) {
    if (!run.sourceLength || run.role.empty() ||
        run.sourceLength > std::numeric_limits<std::uint64_t>::max() - run.sourceOffset)
      return invalid();

    const auto first = std::max(cursor, run.sourceOffset);
    const auto last = std::min(progress.nextSourceOffset, run.sourceOffset + run.sourceLength);

    for (auto position = first; position < last; ++position) {
      if (position >= roles.bytes.size() || ++roles.coverage[static_cast<std::size_t>(position)] != 1)
        return invalid();

      roles.bytes[static_cast<std::size_t>(position)] = run.role;
    }
  }

  ++roles.projections;

  return true;
}

void checkCredits(const std::shared_ptr<SourceBudget> &budget, SourceBudgetUsage baseline) {
  const auto actual = budget->usage();

  CHECK(actual.bytes == baseline.bytes);
  CHECK(actual.pages == baseline.pages);
  CHECK(actual.work == baseline.work);
  CHECK(actual.consumers == baseline.consumers);
}

Roles fullRoles(std::string_view profileName, std::string_view text, std::size_t outputCapacity = OUTPUT_RUNS) {
  REQUIRE(text.size() <= MAX_SOURCE_BYTES);
  REQUIRE(outputCapacity > 0);
  REQUIRE(outputCapacity <= OUTPUT_RUNS);
  auto budgetResult = SourceBudget::create({.maxBytes = 32 * 1024 * 1024, .maxConsumers = 16});

  REQUIRE(budgetResult.has_value());
  auto budget = *budgetResult;
  auto provider = std::make_shared<ExampleProvider>(text);
  auto sourceResult = ByteDocumentSource::create(provider, budget, {.maxPageBytes = PAGE_BYTES});

  REQUIRE(sourceResult.has_value());
  auto source = std::move(*sourceResult);
  const auto baseline = budget->usage();

  CHECK(provider->observations == 0);
  CHECK(provider->opens == 0);
  CHECK(provider->reads == 0);
  auto roles = std::async(std::launch::async, [source, profileName, text, outputCapacity] {
                 Roles result;
                 CodeSyntaxOptions options;

                 options.language = findCodeLanguage(profileName);
                 options.decoder.explicitEncoding = DocumentEncoding::UTF8;
                 options.decoder.recognizeBom = false;
                 options.decoder.policy = DocumentDecodePolicy::STRICT_MODE;
                 options.lexerBytes = 4 * 1024 * 1024;
                 options.projectionBytes = MAX_SOURCE_BYTES;

                 // The artifact and every heavy owning temporary are created, projected and
                 // destroyed inside this worker. Only static role views escape to the test.
                 auto artifact = CodeSyntaxDocument::create(source, options);

                 if (!artifact) {
                   result.failure = artifact.error();
                   return result;
                 }

                 std::array<CodeSyntaxRun, OUTPUT_RUNS> output{};
                 std::uint64_t cursor{};

                 while (cursor < text.size()) {
                   const auto projected =
                     (*artifact)->project(cursor, text.size(), std::span(output).first(outputCapacity));

                   if (!projected) {
                     result.failure = projected.error();
                     return result;
                   }

                   if (!acceptProjection(result, output, *projected, cursor, text.size()))
                     return result;

                   cursor = projected->nextSourceOffset;
                 }

                 return result;
               }).get();

  checkCredits(budget, baseline);
  CHECK(provider->opens == provider->closes);
  CHECK_FALSE(provider->foreignSessionDestruction);
  CHECK(provider->maxRead <= PAGE_BYTES);

  if (!roles.failure) {
    CHECK(provider->opens >= 2);
    CHECK(provider->opens == provider->seals);
    CHECK(provider->reads > 0);
  }

  return roles;
}

Roles previewRoles(std::string_view profileName, std::string_view text) {
  REQUIRE(text.size() <= MAX_SOURCE_BYTES);
  auto budgetResult = SourceBudget::create({.maxBytes = 32 * 1024 * 1024});

  REQUIRE(budgetResult.has_value());
  auto budget = *budgetResult;
  const auto baseline = budget->usage();
  auto roles = std::async(std::launch::async, [budget, profileName, text] {
                 Roles result;
                 std::array<DecodedScalar, MAX_SOURCE_BYTES> input{};

                 for (std::size_t index = 0; index < text.size(); ++index) {
                   const auto value = static_cast<unsigned char>(text[index]);

                   if (value >= 0x80) {
                     result.failure = DocumentError{SourceError::INVALID_ARGUMENT};
                     return result;
                   }

                   input[index] = {static_cast<char32_t>(value), index, 1, false};
                 }

                 CodeSyntaxPreviewOptions options;

                 options.language = findCodeLanguage(profileName);
                 options.maxCanonicalBytes = MAX_SOURCE_BYTES;
                 options.lexerBytes = 4 * 1024 * 1024;
                 std::array<CodeSyntaxRun, OUTPUT_RUNS> output{};
                 std::uint64_t cursor{};

                 while (cursor < text.size()) {
                   options.projectionBegin = cursor;
                   const auto projected = previewCodeSyntax(std::span(input).first(text.size()), budget, options,
                                                            std::span(output).first(1));

                   if (!projected) {
                     result.failure = projected.error();
                     return result;
                   }

                   if (!acceptProjection(result, output, *projected, cursor, text.size()))
                     return result;

                   cursor = projected->nextSourceOffset;
                 }

                 return result;
               }).get();

  checkCredits(budget, baseline);

  return roles;
}

void checkComplete(const Roles &roles, std::string_view text) {
  if (roles.failure) {
    INFO("source failure=", static_cast<int>(roles.failure->source.code),
         ", native=", roles.failure->source.native.value());

    if (roles.failure->decoding) {
      INFO("decode offset=", roles.failure->decoding->errorOffset);
      CHECK_FALSE(roles.failure.has_value());
    } else {
      CHECK_FALSE(roles.failure.has_value());
    }

    return;
  }

  for (std::size_t byte = 0; byte < text.size(); ++byte) {
    CAPTURE(byte);
    CHECK(roles.coverage[byte] == 1);
    CHECK_FALSE(roles.bytes[byte].empty());
  }
}

void expectRange(const Roles &roles, std::size_t first, std::size_t length, std::string_view expected,
                 bool positive = true) {
  REQUIRE(first <= MAX_SOURCE_BYTES);
  REQUIRE(length <= MAX_SOURCE_BYTES - first);

  for (auto position = first; position < first + length; ++position) {
    INFO("position=", position, ", expected=", expected, ", positive=", positive, ", actual=", roles.bytes[position]);
    CHECK(roles.coverage[position] == 1);

    if (positive)
      CHECK(roles.bytes[position] == expected);
    else
      CHECK(roles.bytes[position] != expected);
  }
}

std::size_t locate(std::string_view source, std::string_view lexeme, std::size_t from = 0) {
  const auto position = source.find(lexeme, from);

  REQUIRE(position != std::string_view::npos);

  return position;
}

/** @brief Find the requested zero-based exact match, counting overlapping substrings too. */
std::optional<std::size_t> occurrenceOffset(std::string_view source, std::string_view lexeme, std::size_t occurrence) {
  if (lexeme.empty())
    return {};

  std::size_t from{};

  for (std::size_t index = 0;; ++index) {
    const auto position = source.find(lexeme, from);

    if (position == std::string_view::npos)
      return {};

    if (index == occurrence)
      return position;

    // A nonempty match starts before source.size(), so this cannot overflow.
    from = position + 1;
  }
}

template <class Check> void regression(std::string_view profile, std::string_view source, Check assertions) {
  const auto full = fullRoles(profile, source, 1);
  const auto preview = previewRoles(profile, source);

  checkComplete(full, source);
  checkComplete(preview, source);

  if (full.failure || preview.failure)
    return;

  assertions(full);
  assertions(preview);
  CHECK(full.projections > 1);
  CHECK(preview.projections > 1);

  for (std::size_t byte = 0; byte < source.size(); ++byte) {
    CAPTURE(byte);
    CHECK(full.bytes[byte] == preview.bytes[byte]);
  }
}
} // namespace

TEST_CASE("one hundred distinct languages qualify with and without terminal line breaks") {
  std::set<std::string_view> languages;
  std::set<std::string_view> profiles;
  std::size_t executed{}, qualified{};
  std::size_t expectedEofVariants{}, executedEofVariants{}, qualifiedEofVariants{};

  for (const auto &example : EXAMPLES) {
    INFO("language=", example.language, ", profile=", example.profile, ", source=", example.source);
    CHECK(languages.insert(example.language).second);
    CHECK(profiles.insert(example.profile).second);
    REQUIRE(example.source.size() <= MAX_EXAMPLE_BYTES);
    const auto *profile = findCodeLanguage(example.profile);

    REQUIRE(profile != nullptr);
    CHECK(profile->name == example.profile);
    auto withoutLineBreak = example.source;

    while (!withoutLineBreak.empty() && (withoutLineBreak.back() == '\r' || withoutLineBreak.back() == '\n'))
      withoutLineBreak.remove_suffix(1);

    if (withoutLineBreak != example.source)
      ++expectedEofVariants;

    const std::array sources{example.source, withoutLineBreak};

    for (std::size_t variant = 0; variant < sources.size(); ++variant) {
      if (variant && withoutLineBreak == example.source)
        continue;

      INFO("terminal line breaks removed=", variant != 0);
      const auto roles = fullRoles(example.profile, sources[variant]);

      if (variant)
        ++executedEofVariants;
      else
        ++executed;

      checkComplete(roles, sources[variant]);

      if (roles.failure)
        continue;

      if (variant)
        ++qualifiedEofVariants;
      else
        ++qualified;

      for (const auto &oracle : example.expected) {
        INFO("lexeme=", oracle.lexeme, ", role=", oracle.role, ", occurrence=", oracle.occurrence);
        const auto position = occurrenceOffset(sources[variant], oracle.lexeme, oracle.occurrence);

        REQUIRE_MESSAGE(position.has_value(), "Expected lexeme occurrence is outside the source fixture");
        expectRange(roles, *position, oracle.lexeme.size(), oracle.role);
      }
    }
  }

  CHECK(executed == 100);
  CHECK(qualified == 100);
  CHECK(expectedEofVariants > 0);
  CHECK(executedEofVariants == expectedEofVariants);
  CHECK(qualifiedEofVariants == expectedEofVariants);
  CHECK(languages.size() == 100);
  CHECK(profiles.size() == 100);
}

TEST_CASE("Asymptote numbers stop before identifier digits and repeated exponents") {
  static constexpr std::string_view SOURCE =
    "42 3.14 .5 1e-3 2E+4\n\"42 .5 1e-3\" // 42 3.14\nfoo123 1e2e3 1E2E3 /* 42 .5 */\n";

  regression("asy", SOURCE, [](const Roles &roles) {
    for (const auto number : {"42", "3.14", ".5", "1e-3", "2E+4"})
      expectRange(roles, locate(SOURCE, number), std::string_view(number).size(), "syntax.number");

    constexpr std::string_view STRING = "\"42 .5 1e-3\"";
    constexpr std::string_view LINE_COMMENT = "// 42 3.14";
    constexpr std::string_view BLOCK_COMMENT = "/* 42 .5 */";

    expectRange(roles, locate(SOURCE, STRING), STRING.size(), "syntax.string");
    expectRange(roles, locate(SOURCE, LINE_COMMENT), LINE_COMMENT.size(), "syntax.comment");
    expectRange(roles, locate(SOURCE, BLOCK_COMMENT), BLOCK_COMMENT.size(), "syntax.comment");
    expectRange(roles, locate(SOURCE, "foo123"), 6, "syntax.number", false);

    for (const auto repeated : {"1e2e3", "1E2E3"}) {
      const auto first = locate(SOURCE, repeated);

      expectRange(roles, first, 3, "syntax.number");
      expectRange(roles, first + 3, 2, "syntax.number", false);
    }
  });
}

TEST_CASE("MetaPost percent marker and appended number styles protect quoted and btex text") {
  static constexpr std::string_view SOURCE =
    "% comment 42 .5\n.5 42 z1 ..\n\"quoted 42 .5 %\"\nbtex 42 .5 % body etex;\n";

  regression("metapost", SOURCE, [](const Roles &roles) {
    constexpr std::string_view COMMENT = "% comment 42 .5";
    const auto numeric = locate(SOURCE, ".5 42 z1 ..");

    expectRange(roles, locate(SOURCE, COMMENT), COMMENT.size(), "syntax.comment");
    expectRange(roles, numeric, 2, "syntax.number");
    expectRange(roles, numeric + 3, 2, "syntax.number");
    expectRange(roles, numeric + 7, 1, "syntax.number");
    expectRange(roles, numeric + 6, 1, "syntax.number", false);
    expectRange(roles, numeric + 9, 2, "syntax.number", false);
    constexpr std::string_view QUOTED = "\"quoted 42 .5 %\"";
    constexpr std::string_view TEX = "42 .5 % body";
    const auto tex = locate(SOURCE, TEX, locate(SOURCE, "btex"));

    expectRange(roles, locate(SOURCE, QUOTED), QUOTED.size(), "syntax.number", false);
    expectRange(roles, locate(SOURCE, QUOTED), QUOTED.size(), "syntax.comment", false);
    expectRange(roles, tex, TEX.size(), "syntax.number", false);
    expectRange(roles, tex, TEX.size(), "syntax.comment", false);
  });
}

TEST_CASE("Magik decimal and integer roles do not color separators labels strings or identifier suffixes") {
  static constexpr std::string_view SOURCE = "42 3.14 42.foo . foo1 @label1\n\"42 3.14 foo1 @label1\" # 42 .5\n";

  regression("magiksf", SOURCE, [](const Roles &roles) {
    expectRange(roles, 0, 2, "syntax.number");
    expectRange(roles, locate(SOURCE, "3.14"), 4, "syntax.number");
    const auto member = locate(SOURCE, "42.foo");

    expectRange(roles, member, 2, "syntax.number");
    expectRange(roles, member + 2, 4, "syntax.number", false);
    expectRange(roles, locate(SOURCE, "foo1"), 4, "syntax.number", false);
    expectRange(roles, locate(SOURCE, "@label1"), 7, "syntax.number", false);
    constexpr std::string_view STRING = "\"42 3.14 foo1 @label1\"";
    constexpr std::string_view COMMENT = "# 42 .5";

    expectRange(roles, locate(SOURCE, STRING), STRING.size(), "syntax.string");
    expectRange(roles, locate(SOURCE, COMMENT), COMMENT.size(), "syntax.comment");
  });
}

TEST_CASE("PowerBASIC preprocessor role requires the first nonindentation byte of a line") {
  static constexpr std::string_view SOURCE =
    "#COMPILE EXE\n \t #INCLUDE \"file.inc\"\nPRINT \"#COMPILE\"\n' #COMPILE comment\nx# 1# foo #INCLUDE \"mid\"\n";

  regression("powerbasic", SOURCE, [](const Roles &roles) {
    constexpr std::string_view COMPILE = "#COMPILE EXE";
    constexpr std::string_view INCLUDE = "#INCLUDE \"file.inc\"";
    constexpr std::string_view STRING = "\"#COMPILE\"";
    constexpr std::string_view COMMENT = "' #COMPILE comment";
    const auto indentation = locate(SOURCE, " \t #INCLUDE");

    expectRange(roles, locate(SOURCE, COMPILE), COMPILE.size(), "syntax.preprocessor");
    expectRange(roles, indentation, 3, "syntax.normal");
    expectRange(roles, locate(SOURCE, INCLUDE), INCLUDE.size(), "syntax.preprocessor");
    expectRange(roles, locate(SOURCE, STRING), STRING.size(), "syntax.string");
    expectRange(roles, locate(SOURCE, COMMENT), COMMENT.size(), "syntax.comment");
    expectRange(roles, locate(SOURCE, "x#"), 2, "syntax.preprocessor", false);
    expectRange(roles, locate(SOURCE, "1#"), 2, "syntax.preprocessor", false);
    expectRange(roles, locate(SOURCE, "#INCLUDE", locate(SOURCE, "foo #")), 8, "syntax.preprocessor", false);
  });
}

TEST_CASE("Gui4Cli dispatches commands after comments and bounds its EOF sentinel") {
  constexpr std::string_view SOURCES[] = {"Window \"Demo\"\n",
                                          "// Window comment\nWindow \"Demo\"\n",
                                          "// Window comment\r\n\r\nWindow \"Demo\"",
                                          "/* Window block */\nWindow \"Demo\"",
                                          "Window \"Window string\"\nEndWindow",
                                          "Window \"Demo\"\nPrint \"trailing\\"};

  for (const auto source : SOURCES) {
    CAPTURE(source);
    regression("gui4cli", source, [&](const Roles &roles) {
      const auto command = source.find("Window \"");
      REQUIRE(command != std::string_view::npos);
      expectRange(roles, command, 6, "syntax.keyword");
      if (source.starts_with("//"))
        expectRange(roles, locate(source, "Window"), 6, "syntax.comment");
      if (source.starts_with("/*"))
        expectRange(roles, locate(source, "Window"), 6, "syntax.comment");
      if (source.find("Window string") != std::string_view::npos)
        expectRange(roles, locate(source, "Window string"), 13, "syntax.string");
    });
  }
}

TEST_CASE("Standard ML terminal operators remain inside the original byte extent") {
  constexpr std::string_view SOURCES[] = {"val n = (2 + 3)", "val n = 2", "val s = \"done\"", "val n = 2 (* closed *)",
                                          "val n = 2\n"};
  for (const auto source : SOURCES) {
    CAPTURE(source);
    regression("sml", source, [](const Roles &) {
    });
  }
}
