// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/mixed_document.hpp>
#include <portals/scheduler.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <limits>
#include <semaphore>
#include <stdexcept>
#include <vector>

namespace {
using namespace portals;

template <class T, class E> T take(std::expected<T, E> result) {
  REQUIRE(result.has_value());

  return std::move(*result);
}

template <class F> auto worker(F &&function) {
  return std::async(std::launch::async, std::forward<F>(function)).get();
}

constexpr MixedDocumentOptions OPTIONS{16 * 1024, 8, 4096, 8, 4096};

class Provider final : public MixedDocumentProvider {
public:
  explicit Provider(std::shared_ptr<SourceBudget> root)
      : credit_(take(root->reserve({4096, 0, 0, 0}))), root_(std::move(root)) {
  }

  std::shared_ptr<SourceBudget> budget() const noexcept override {
    return root_;
  }

  bool remapsAnchors() const noexcept override {
    return remap;
  }

  bool hasGlobalOrigin() const noexcept override {
    return globalOrigin;
  }

  std::expected<MixedReadResult, SourceError> read(const MixedReadCommand &command, MixedSliceBuilder &out,
                                                   std::stop_token stop) override {
    ++calls;

    if (readFunction) {
      return readFunction(command, out, stop);
    }

    if (command.revision.dataRevision != revision) {
      return std::unexpected(SourceError::REVISION_CHANGED);
    }

    const auto added = out.text({1, 1}, 0, "abcd", true);

    if (!added) {
      return std::unexpected(added.error());
    }

    return MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END};
  }

  std::expected<MixedAnchorResolution, SourceError> resolve(const MixedAnchor &anchor, std::uint64_t target,
                                                            std::stop_token) override {
    ++resolutions;

    if (deleted) {
      return std::unexpected(SourceError::ROW_NOT_FOUND);
    }

    auto resolved = anchor;

    resolved.revision = target;

    if (mappedAnchor) {
      resolved = *mappedAnchor;
    }

    if (badResolution) {
      resolved.position = MixedImagePosition{{2, 1}, 0};
    }

    return MixedAnchorResolution{resolved, mappedCursor.value_or(SourceCursor{anchor.resource.identity, {0, 0}}),
                                 context};
  }

  SourceCredit credit_;
  std::shared_ptr<SourceBudget> root_;
  std::function<std::expected<MixedReadResult, SourceError>(const MixedReadCommand &, MixedSliceBuilder &,
                                                            std::stop_token)>
    readFunction;
  std::uint64_t revision{1};
  std::atomic<std::size_t> calls{};
  std::size_t resolutions{};
  bool remap{};
  bool deleted{};
  bool badResolution{};
  bool globalOrigin{true};
  std::optional<MixedBlockContext> context;
  std::optional<MixedAnchor> mappedAnchor;
  std::optional<SourceCursor> mappedCursor;
};

struct Fixture {
  std::shared_ptr<SourceBudget> root = take(SourceBudget::create());
  std::shared_ptr<Provider> provider = std::make_shared<Provider>(root);
  std::shared_ptr<MixedDocumentSource> source = take(MixedDocumentSource::create(provider, root, OPTIONS));

  MixedDocumentSlice load(MixedReadRequest request) {
    return take(worker([&] {
      return source->load(request);
    }));
  }
};

MixedAnchor textAnchor(const MixedDocumentSource &source, std::uint64_t revision = 1, std::uint64_t offset = 0) {
  return {source.resource(), revision, MixedTextPosition{{1, 1}, offset}};
}
} // namespace

TEST_CASE("word hyphenation returns bounded original byte boundaries") {
  const auto english = hyphenateWord("reformation", TextHyphenationLanguage::ENGLISH_US);

  CHECK(std::vector<std::uint16_t>(english.boundaries().begin(), english.boundaries().end()) ==
        std::vector<std::uint16_t>{3, 5, 7});
  const auto russian = hyphenateWord("черносливом", TextHyphenationLanguage::RUSSIAN);

  CHECK(std::vector<std::uint16_t>(russian.boundaries().begin(), russian.boundaries().end()) ==
        std::vector<std::uint16_t>{6, 10, 16});
  const auto upper = hyphenateWord("ЧЕРНОСЛИВОМ", TextHyphenationLanguage::RUSSIAN);

  CHECK(upper.byteOffsets == russian.byteOffsets);
  CHECK(upper.count == russian.count);
  CHECK(hyphenateWord("hyphenation", TextHyphenationLanguage::ENGLISH_US).count > 0);
  CHECK(hyphenateWord("представление", TextHyphenationLanguage::RUSSIAN).count > 0);
  CHECK(hyphenateWord("project", TextHyphenationLanguage::ENGLISH_US).count == 0);

  for (const auto language : {TextHyphenationLanguage::NONE, TextHyphenationLanguage::ENGLISH_US,
                              TextHyphenationLanguage::RUSSIAN, static_cast<TextHyphenationLanguage>(99)}) {
    for (const auto text : {"", "a", "ab", "https://reformation.example", "word123", "реformation", "e\xcc\x81", "\xd0",
                            "a\xff", "word_word", "reformation,"}) {
      CHECK(hyphenateWord(text, language).count == 0);
    }

    CHECK(hyphenateWord(std::string(WordHyphenation::MAX_WORD_LETTERS + 1, 'a'), language).count == 0);
  }
}

TEST_CASE("mixed resolved block context is owning canonical exact-revision metadata") {
  Fixture fixture;
  const auto current = textAnchor(*fixture.source);
  const MixedAnchor previous{fixture.source->resource(), 1, MixedImagePosition{{2, 1}, 0}};

  fixture.provider->context = MixedBlockContext{previous, current};
  bool invalid{};

  SUBCASE("cross-kind predecessor survives page pinning") {
    auto slice = fixture.load(take(fixture.source->begin(1, {}, current)));

    REQUIRE(slice.blockContext());
    CHECK(slice.blockContext()->previousBlockStart == previous);
    CHECK(slice.blockContext()->lastBlockStart == current);
    fixture.provider->context.reset();
    CHECK(slice.blockContext()->previousBlockStart == previous);
  }

  SUBCASE("absence means unsupported rather than first block") {
    fixture.provider->context.reset();
    CHECK_FALSE(fixture.load(take(fixture.source->begin(1, {}, current))).blockContext());
  }

  SUBCASE("null predecessor proves the first block") {
    fixture.provider->context->previousBlockStart.reset();
    CHECK_FALSE(fixture.load(take(fixture.source->begin(1, {}, current))).blockContext()->previousBlockStart);
  }

  SUBCASE("noncanonical text hint is rejected before read") {
    fixture.provider->context->lastBlockStart = textAnchor(*fixture.source, 1, 1);
    invalid = true;
  }

  SUBCASE("noncanonical image hint is rejected") {
    std::get<MixedImagePosition>(fixture.provider->context->previousBlockStart->position).fraction = 1;
    invalid = true;
  }

  SUBCASE("stale hint revision is rejected") {
    fixture.provider->context->lastBlockStart.revision = 2;
    invalid = true;
  }

  SUBCASE("wrong namespace is rejected") {
    ++fixture.provider->context->lastBlockStart.resource.lineage;
    invalid = true;
  }

  SUBCASE("invalid block identity is rejected") {
    std::get<MixedImagePosition>(fixture.provider->context->previousBlockStart->position).block = {};
    invalid = true;
  }

  SUBCASE("self predecessor is rejected") {
    fixture.provider->context->previousBlockStart = current;
    invalid = true;
  }

  SUBCASE("last block cannot change the current block kind") {
    fixture.provider->context->lastBlockStart.position = MixedImagePosition{{1, 1}, 0};
    invalid = true;
  }

  if (invalid) {
    const auto request = take(fixture.source->begin(1, {}, current));

    CHECK(worker([&] {
            return fixture.source->load(request);
          }).error() == SourceError::INVALID_REPLY);
    CHECK(fixture.provider->calls == 0);
  }
}

TEST_CASE("mixed source is cold and enforces source/worker affinity") {
  Fixture fixture;

  CHECK(fixture.provider->calls == 0);
  CHECK_FALSE(take(fixture.source->snapshot()).valid());

  auto request = take(fixture.source->begin(1));

  CHECK(fixture.source->load(request).error() == SourceError::WRONG_THREAD);
  CHECK(worker([&] {
          return fixture.source->begin(1);
        }).error() == SourceError::WRONG_THREAD);
  CHECK(worker([&] {
          return fixture.source->snapshot();
        }).error() == SourceError::WRONG_THREAD);

  auto slice = fixture.load(request);

  CHECK(fixture.provider->calls == 1);
  CHECK(worker([&] {
          return fixture.source->publish(slice);
        }).error() == SourceError::WRONG_THREAD);
  REQUIRE(fixture.source->publish(slice));
  CHECK(take(fixture.source->snapshot()).request().generation == request.generation);
}

TEST_CASE("mixed global origin is an explicit cold capability with a checked text start") {
  Fixture fixture;

  CHECK_FALSE(fixture.provider->MixedDocumentProvider::hasGlobalOrigin());
  CHECK(fixture.source->hasGlobalOrigin());

  fixture.provider->globalOrigin = false;

  CHECK(fixture.source->hasGlobalOrigin());

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    (void)out.text({1, 1}, 12, "abcd", true);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  const auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_REPLY);

  auto localSource = take(MixedDocumentSource::create(fixture.provider, fixture.root, OPTIONS));
  const auto localRequest = take(localSource->begin(1));

  CHECK_FALSE(localSource->hasGlobalOrigin());
  CHECK(worker([&] {
    return localSource->load(localRequest);
  }));
}

TEST_CASE("mixed slices copy borrowed bytes spans and links and outlive their source") {
  Fixture fixture;
  const auto anchor = textAnchor(*fixture.source, 1, 2);

  fixture.provider->readFunction = [anchor](const auto &command, auto &out, auto) {
    std::array<char, 4> bytes{'a', 'b', 'c', 'd'};
    std::array<MixedTextSpan, 1> spans{{{1, 3, {.bold = true}, anchor}}};
    const auto added = out.text({1, 1}, 0, {bytes.data(), bytes.size()}, true, spans, {.italic = true});

    bytes.fill('x');
    spans[0].begin = 0;

    if (!added) {
      return std::expected<MixedReadResult, SourceError>(std::unexpected(added.error()));
    }

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  const auto before = fixture.root->usage();
  auto slice = fixture.load(take(fixture.source->begin(1)));
  auto alias = slice;

  REQUIRE(fixture.source->publish(slice));
  CHECK(fixture.root->usage().pages == before.pages + 1);
  CHECK(fixture.root->usage().work == 0);

  fixture.source.reset();
  fixture.provider.reset();
  slice = {};

  const auto &text = std::get<MixedTextFragment>(alias.fragments().front());

  CHECK(text.bytes == "abcd");
  CHECK(text.style.italic);
  REQUIRE(text.spans.size() == 1);
  CHECK(text.spans[0].begin == 1);
  CHECK(text.spans[0].end == 3);
  CHECK(text.spans[0].style.bold);
  REQUIRE(text.spans[0].link);
  CHECK(*text.spans[0].link == anchor);
  CHECK(fixture.root->usage().pages == 1);

  alias = {};

  CHECK(fixture.root->usage().pages == 0);
  CHECK(fixture.root->usage().consumers == 0);
  CHECK(fixture.root->usage().bytes == SourceBudget::ROOT_METADATA_BYTES);
}

TEST_CASE("mixed text paragraphs exceed page and work limits without whole paragraph storage") {
  Fixture fixture;
  constexpr std::uint64_t EXTENT = 1024 * 1024 + 7;

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    const auto offset = command.start.kind == SourceAnchorKind::ENTRY ? 0 : command.start.cursor.token[0];
    const auto count = static_cast<std::size_t>(std::min<std::uint64_t>(4096, EXTENT - offset));
    std::array<char, 4096> bytes{};

    bytes.fill('q');

    const auto added = out.text({1, 1}, offset, {bytes.data(), count}, offset + count == EXTENT);

    if (!added) {
      return std::expected<MixedReadResult, SourceError>(std::unexpected(added.error()));
    }

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {offset + count, 0}},
                      offset + count == EXTENT ? SourceEdge::FINAL_END : SourceEdge::MORE});
  };

  auto request = take(fixture.source->begin(1));
  std::uint64_t received{};

  for (;;) {
    auto slice = fixture.load(request);

    REQUIRE(slice.fragments().size() == 1);

    const auto &text = std::get<MixedTextFragment>(slice.fragments().front());

    CHECK(text.offset == received);
    received += text.bytes.size();
    CHECK(fixture.root->usage().pages == 1);
    CHECK(fixture.root->usage().bytes < 64 * 1024);

    if (slice.continuation().edge == SourceEdge::FINAL_END) {
      CHECK(text.blockEnd);
      break;
    }

    CHECK_FALSE(text.blockEnd);
    request.start = {SourceAnchorKind::CURSOR, slice.continuation().next, {}};
  }

  CHECK(received == EXTENT);
  CHECK(fixture.root->usage().pages == 0);
}

TEST_CASE("mixed builder permits contiguous fragments and rejects duplicate or gapped block identities") {
  Fixture fixture;

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    (void)out.text({1, 1}, 0, "a", false);
    (void)out.text({1, 1}, 1, "b", false);
    (void)out.text({1, 1}, 2, "c", true);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto slice = fixture.load(take(fixture.source->begin(1)));

  REQUIRE(slice.fragments().size() == 3);

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    (void)out.text({1, 1}, 0, "a", false);
    (void)out.text({1, 1}, 2, "b", true);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_REPLY);
}

TEST_CASE("failed ignored append cannot publish a partial mixed page") {
  Fixture fixture;
  const auto first = fixture.load(take(fixture.source->begin(1)));

  REQUIRE(fixture.source->publish(first));

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    (void)out.text({1, 1}, 0, "good", true);
    const std::array<MixedTextSpan, 1> badSpans{{{0, 20, {}, {}}}};

    (void)out.text({2, 1}, 0, "bad", true, badSpans);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  const auto before = fixture.root->usage();
  const auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_ARGUMENT);
  CHECK(take(fixture.source->snapshot()).request().generation == first.request().generation);
  CHECK(fixture.root->usage().bytes == before.bytes);
  CHECK(fixture.root->usage().pages == before.pages);
  CHECK(fixture.root->usage().work == 0);
}

TEST_CASE("mixed source rejects stale generation revision and foreign publication") {
  Fixture fixture;
  auto first = fixture.load(take(fixture.source->begin(1)));

  REQUIRE(fixture.source->publish(first));

  const auto oldRequest = take(fixture.source->begin(1));
  const auto newRequest = take(fixture.source->begin(1));
  auto oldSlice = fixture.load(oldRequest);

  CHECK(fixture.source->publish(oldSlice).error() == SourceError::REVISION_CHANGED);
  CHECK(take(fixture.source->snapshot()).request().generation == first.request().generation);

  auto newSlice = fixture.load(newRequest);

  REQUIRE(fixture.source->publish(newSlice));
  fixture.provider->revision = 2;

  const auto revisionRequest = take(fixture.source->begin(2));

  CHECK(fixture.source->publish(newSlice).error() == SourceError::REVISION_CHANGED);
  CHECK(fixture.source->begin(1).error() == SourceError::REVISION_CHANGED);

  auto revisionSlice = fixture.load(revisionRequest);

  REQUIRE(fixture.source->publish(revisionSlice));
  CHECK(take(fixture.source->snapshot()).request().revision.dataRevision == 2);

  Fixture foreign;

  CHECK(foreign.source->publish(revisionSlice).error() == SourceError::STALE_SOURCE);
  CHECK(worker([&] {
          return foreign.source->load(revisionRequest);
        }).error() == SourceError::STALE_SOURCE);
}

TEST_CASE("mixed anchor resolution rejects stale namespace removed blocks and unsupported remap") {
  Fixture fixture;
  auto anchor = textAnchor(*fixture.source, 1, 2);
  auto request = take(fixture.source->begin(1, {}, anchor));
  auto slice = fixture.load(request);

  REQUIRE(slice.revealedAnchor());
  CHECK(*slice.revealedAnchor() == anchor);
  CHECK(fixture.provider->resolutions == 1);

  request = take(fixture.source->begin(2, {}, anchor));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::REVISION_CHANGED);
  CHECK(fixture.provider->resolutions == 1);

  fixture.provider->remap = true;
  fixture.provider->revision = 2;
  CHECK_FALSE(fixture.source->remapsAnchors());
  fixture.source = take(MixedDocumentSource::create(fixture.provider, fixture.root, OPTIONS));
  CHECK(fixture.source->remapsAnchors());
  anchor = textAnchor(*fixture.source, 1, 2);
  request = take(fixture.source->begin(2, {}, anchor));
  slice = fixture.load(request);

  CHECK(slice.revealedAnchor()->revision == 2);

  fixture.provider->deleted = true;

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::ROW_NOT_FOUND);

  fixture.provider->deleted = false;
  fixture.provider->badResolution = true;

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_REPLY);

  auto incompatible = anchor;

  ++incompatible.resource.lineage;

  CHECK(fixture.source->begin(2, {}, incompatible).error() == SourceError::STALE_SOURCE);
}

TEST_CASE("mixed explicit remapping preserves block identity across text and image representations") {
  for (const bool toImage : {false, true}) {
    for (const std::uint64_t targetRevision : {1, 2}) {
      CAPTURE(toImage);
      CAPTURE(targetRevision);
      Fixture fixture;

      fixture.provider->remap = true;
      fixture.provider->revision = targetRevision;
      fixture.source = take(MixedDocumentSource::create(fixture.provider, fixture.root, OPTIONS));

      const auto original = toImage ? textAnchor(*fixture.source, 1, 3)
                                    : MixedAnchor{fixture.source->resource(), 1, MixedImagePosition{{1, 1}, 12345}};
      const auto actual = toImage ? MixedAnchor{fixture.source->resource(), targetRevision,
                                                MixedImagePosition{{1, 1}, MixedImagePosition::IMAGE_END / 2}}
                                  : textAnchor(*fixture.source, targetRevision, 2);
      const auto blockStart = toImage
                                ? MixedAnchor{fixture.source->resource(), targetRevision, MixedImagePosition{{1, 1}, 0}}
                                : textAnchor(*fixture.source, targetRevision);

      fixture.provider->mappedAnchor = actual;
      fixture.provider->context = MixedBlockContext{std::nullopt, blockStart};

      auto raster = take(RasterContext::create({.budget = fixture.root}));
      auto buffer = take(raster.makeBuffer({2, 2}));
      const auto image = take(std::move(buffer).seal());

      fixture.provider->readFunction = [toImage, image](const auto &command, auto &out, auto) {
        const auto appended = toImage ? out.image({1, 1}, image) : out.text({1, 1}, 0, "abcd", true);

        if (!appended) {
          return std::expected<MixedReadResult, SourceError>(std::unexpected(appended.error()));
        }

        return std::expected<MixedReadResult, SourceError>(
          MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
      };

      const auto request = take(fixture.source->begin(targetRevision, {}, original));
      auto slice = fixture.load(request);

      CHECK(slice.request().reveal == original);
      CHECK(slice.revealedAnchor() == actual);
      REQUIRE(slice.blockContext());
      CHECK(slice.blockContext()->lastBlockStart == blockStart);
      REQUIRE(slice.fragments().size() == 1);
      CHECK(std::holds_alternative<MixedImageFragment>(slice.fragments().front()) == toImage);
      CHECK(fixture.provider->calls == 1);
      REQUIRE(fixture.source->publish(slice));
      CHECK(take(fixture.source->snapshot()).revealedAnchor() == actual);
    }
  }
}

TEST_CASE("mixed kind remapping requires the capability captured at source creation") {
  Fixture fixture;
  const auto original = textAnchor(*fixture.source, 1, 2);

  fixture.provider->mappedAnchor = MixedAnchor{fixture.source->resource(), 1, MixedImagePosition{{1, 1}, 0}};

  SUBCASE("default capability rejects a changed kind") {
    CHECK_FALSE(fixture.source->remapsAnchors());
  }

  SUBCASE("changing the provider flag cannot enable an existing source") {
    fixture.provider->remap = true;
    CHECK_FALSE(fixture.source->remapsAnchors());
  }

  const auto request = take(fixture.source->begin(1, {}, original));
  const auto result = worker([&] {
    return fixture.source->load(request);
  });

  REQUIRE_FALSE(result);
  CHECK(result.error() == SourceError::INVALID_REPLY);
  CHECK(fixture.provider->calls == 0);
}

TEST_CASE("mixed explicit kind remapping rejects foreign identities and stale context before reading") {
  Fixture fixture;

  fixture.provider->remap = true;
  fixture.provider->revision = 2;
  fixture.source = take(MixedDocumentSource::create(fixture.provider, fixture.root, OPTIONS));

  const auto original = textAnchor(*fixture.source, 1, 2);
  const MixedAnchor actual{fixture.source->resource(), 2, MixedImagePosition{{1, 1}, 0}};

  fixture.provider->mappedAnchor = actual;
  fixture.provider->context = MixedBlockContext{std::nullopt, actual};

  SUBCASE("another block") {
    std::get<MixedImagePosition>(fixture.provider->mappedAnchor->position).block.value = 2;
  }

  SUBCASE("another block generation") {
    ++std::get<MixedImagePosition>(fixture.provider->mappedAnchor->position).block.generation;
  }

  SUBCASE("another resource") {
    ++fixture.provider->mappedAnchor->resource.identity.instance;
  }

  SUBCASE("another resource lineage") {
    ++fixture.provider->mappedAnchor->resource.lineage;
  }

  SUBCASE("another target revision") {
    fixture.provider->mappedAnchor->revision = 1;
  }

  SUBCASE("fraction outside the image") {
    std::get<MixedImagePosition>(fixture.provider->mappedAnchor->position).fraction = MixedImagePosition::IMAGE_END + 1;
  }

  SUBCASE("cursor from another source") {
    auto cursor = SourceCursor{fixture.source->resource().identity, {0, 0}};

    ++cursor.source.epoch;
    fixture.provider->mappedCursor = cursor;
  }

  SUBCASE("last block context still claims the original kind") {
    fixture.provider->context->lastBlockStart = textAnchor(*fixture.source, 2);
  }

  const auto request = take(fixture.source->begin(2, {}, original));
  const auto result = worker([&] {
    return fixture.source->load(request);
  });

  REQUIRE_FALSE(result);
  CHECK(result.error() == SourceError::INVALID_REPLY);
  CHECK(fixture.provider->calls == 0);
  CHECK(fixture.root->usage().pages == 0);
  CHECK(fixture.root->usage().work == 0);
}

TEST_CASE("mixed image pins charge full shared owner after context source and alias retire") {
  Fixture fixture;
  auto context = take(RasterContext::create({.budget = fixture.root}));
  auto mutableImage = take(context.makeBuffer({32, 16}));
  auto image = take(std::move(mutableImage).seal());

  fixture.provider->readFunction = [image](const auto &command, auto &out, auto) {
    const auto added = out.image({7, 1}, image, RgbColor{40, 44, 52});

    if (!added) {
      return std::expected<MixedReadResult, SourceError>(std::unexpected(added.error()));
    }

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto slice = fixture.load(take(fixture.source->begin(1)));
  CHECK(std::get<MixedImageFragment>(slice.fragments().front()).transparent_color ==
        std::optional<RgbColor>{RgbColor{40, 44, 52}});
  auto imageAlias = std::get<MixedImageFragment>(slice.fragments().front()).image;

  image = {};
  context.close();
  fixture.provider.reset();
  fixture.source.reset();

  CHECK(imageAlias.pixels().size() == 32 * 16 * 3);
  CHECK(imageAlias.budget() == fixture.root);
  CHECK(fixture.root->usage().pages == 1);

  slice = {};

  CHECK(fixture.root->usage().pages == 0);

  const auto charged = fixture.root->usage().bytes;

  imageAlias = {};

  CHECK(fixture.root->usage().bytes < charged);
}

TEST_CASE("mixed image rejects foreign and unbudgeted owners without retaining a page") {
  Fixture fixture;
  auto context = take(RasterContext::create());
  auto writable = take(context.makeBuffer({1, 1}));
  const auto image = take(std::move(writable).seal());

  fixture.provider->readFunction = [image](const auto &command, auto &out, auto) {
    (void)out.image({7, 1}, image);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  const auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_ARGUMENT);
  CHECK(fixture.root->usage().pages == 0);
}

TEST_CASE("mixed source checks admission before provider and retains old plus pending capacity") {
  Fixture fixture;
  auto first = fixture.load(take(fixture.source->begin(1)));

  REQUIRE(fixture.source->publish(first));

  const auto available = fixture.root->options().maxBytes - fixture.root->usage().bytes;
  auto pressure = take(fixture.root->reserve({available, 0, 0, 0}));
  const auto calls = fixture.provider->calls.load();
  const auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::WOULD_BLOCK);
  CHECK(fixture.provider->calls == calls);
  CHECK(take(fixture.source->snapshot()).request().generation == first.request().generation);

  pressure = {};

  auto pending = fixture.load(request);

  CHECK(fixture.root->usage().pages == 2);
  REQUIRE(fixture.source->publish(pending));
  first = {};

  CHECK(fixture.root->usage().pages == 1);
}

TEST_CASE("mixed cancellation and callback failures roll back page and work credit") {
  Fixture fixture;
  auto request = take(fixture.source->begin(1));
  const auto before = fixture.root->usage().bytes;
  std::stop_source stop;

  stop.request_stop();

  CHECK(worker([&] {
          return fixture.source->load(request, stop.get_token());
        }).error() == SourceError::CANCELLED);
  CHECK(fixture.provider->calls == 0);

  fixture.provider->readFunction = [](const auto &, auto &, auto) -> std::expected<MixedReadResult, SourceError> {
    throw std::bad_alloc();
  };

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::NO_MEMORY);
  CHECK(fixture.root->usage().bytes == before);

  fixture.provider->readFunction = [](const auto &, auto &, auto) -> std::expected<MixedReadResult, SourceError> {
    throw std::runtime_error("provider failure");
  };

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::CALLBACK_FAILED);
  CHECK(fixture.root->usage().bytes == before);
  CHECK(fixture.root->usage().work == 0);
}

TEST_CASE("mixed source serializes concurrent worker provider callbacks") {
  Fixture fixture;
  std::atomic<unsigned> active{};
  std::atomic<bool> overlapped{};
  std::binary_semaphore entered(0);
  std::binary_semaphore release(0);
  using Result = std::expected<MixedDocumentSlice, SourceError>;
  std::future<Result> first;
  std::future<Result> second;

  struct Cleanup {
    std::binary_semaphore &release;
    bool opened{};

    void open() {
      if (!opened) {
        opened = true;
        release.release();
      }
    }

    ~Cleanup() {
      open();
    }
  } cleanup{release};

  std::atomic<unsigned> calls{};

  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    if (active.fetch_add(1) != 0) {
      overlapped = true;
    }

    if (!calls++) {
      entered.release();
      release.acquire();
    }
    const auto added = out.text({1, 1}, 0, "abcd", true);

    --active;

    if (!added) {
      return std::expected<MixedReadResult, SourceError>(std::unexpected(added.error()));
    }

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  const auto request = take(fixture.source->begin(1));
  first = std::async(std::launch::async, [source = fixture.source, request] {
    return source->load(request);
  });
  REQUIRE(entered.try_acquire_for(std::chrono::seconds(2)));
  second = std::async(std::launch::async, [source = fixture.source, request] {
    return source->load(request);
  });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);

  while (fixture.root->usage().work != 2 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }

  REQUIRE(fixture.root->usage().work == 2);
  CHECK(active == 1);
  CHECK(fixture.root->usage().pages == 1);
  cleanup.open();

  REQUIRE(first.get());
  REQUIRE(second.get());
  CHECK_FALSE(overlapped.load());
  CHECK(calls == 2);
}

TEST_CASE("mixed source rejects empty MORE foreign continuation and invalid option shapes") {
  Fixture fixture;

  fixture.provider->readFunction = [](const auto &command, auto &, auto) {
    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::MORE});
  };

  const auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::NO_PROGRESS);

  fixture.provider->readFunction = [](const auto &, auto &out, auto) {
    (void)out.text({1, 1}, 0, "abcd", true);

    return std::expected<MixedReadResult, SourceError>(MixedReadResult{{{123, 1}, {1, 0}}, SourceEdge::FINAL_END});
  };

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_REPLY);
  CHECK(fixture.source->begin(0).error() == SourceError::INVALID_ARGUMENT);
  CHECK(MixedDocumentSource::create(fixture.provider, fixture.root, {.maxFragments = 0}).error() ==
        SourceError::INVALID_ARGUMENT);
  CHECK(MixedDocumentSource::create(fixture.provider, fixture.root,
                                    {.maxFragments = std::numeric_limits<std::size_t>::max()})
          .error() == SourceError::INVALID_ARGUMENT);
}

TEST_CASE("mixed raw fragments preserve split UTF8 and reject offset overflow and unfinished block escape") {
  Fixture fixture;

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    (void)out.text({1, 1}, 0, "\xF0\x9F", false);
    (void)out.text({1, 1}, 2, "\x98\x80", true);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto slice = fixture.load(take(fixture.source->begin(1)));

  REQUIRE(slice.fragments().size() == 2);
  CHECK(std::get<MixedTextFragment>(slice.fragments()[0]).bytes == "\xF0\x9F");
  CHECK(std::get<MixedTextFragment>(slice.fragments()[1]).bytes == "\x98\x80");

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    (void)out.text({1, 1}, std::numeric_limits<std::uint64_t>::max(), "a", true);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_ARGUMENT);

  fixture.provider->readFunction = [](const auto &command, auto &out, auto) {
    (void)out.text({1, 1}, 0, "a", false);
    (void)out.text({2, 1}, 0, "b", true);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_REPLY);
}

TEST_CASE("mixed provider validates cursor revision and late cancellation prevents sealing") {
  Fixture fixture;
  std::stop_source stop;

  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    if (command.start.kind == SourceAnchorKind::CURSOR &&
        command.start.cursor.token[1] != command.revision.dataRevision) {
      return std::expected<MixedReadResult, SourceError>(std::unexpected(SourceError::REVISION_CHANGED));
    }

    (void)out.text({1, 1}, 0, "abcd", true);
    stop.request_stop();

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, command.revision.dataRevision}}, SourceEdge::FINAL_END});
  };

  const auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request, stop.get_token());
        }).error() == SourceError::CANCELLED);
  CHECK(fixture.root->usage().pages == 0);
  CHECK(fixture.root->usage().work == 0);

  auto next =
    take(fixture.source->begin(2, {SourceAnchorKind::CURSOR, {fixture.source->resource().identity, {1, 1}}, {}}));

  CHECK(worker([&] {
          return fixture.source->load(next);
        }).error() == SourceError::REVISION_CHANGED);
}

TEST_CASE("mixed per-read limits reach provider and builder before any copied payload") {
  Fixture fixture;
  constexpr MixedReadLimits LIMITS{2, 1, 1};

  for (unsigned mode = 0; mode != 4; ++mode) {
    MixedReadLimits observed;
    std::size_t remainingBytes{};
    std::size_t remainingFragments{};

    fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
      observed = {command.maxTextBytes, command.maxFragments, command.maxSpans};

      if (mode == 0) {
        const std::array<MixedTextSpan, 1> spans{{{0, 2, {.bold = true}, {}}}};

        (void)out.text({1, 1}, 0, "ab", true, spans);
      } else if (mode == 1) {
        (void)out.text({1, 1}, 0, "abc", true);
      } else if (mode == 2) {
        (void)out.text({1, 1}, 0, "a", true);
        (void)out.text({2, 1}, 0, "b", true);
      } else {
        const std::array<MixedTextSpan, 2> spans{{{0, 1, {.bold = true}, {}}, {1, 2, {.italic = true}, {}}}};

        (void)out.text({1, 1}, 0, "ab", true, spans);
      }

      remainingBytes = out.remainingTextBytes();
      remainingFragments = out.remainingFragments();

      return std::expected<MixedReadResult, SourceError>(
        MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
    };

    const auto request = take(fixture.source->begin(1, {}, {}, LIMITS));
    auto result = worker([&] {
      return fixture.source->load(request);
    });

    CHECK(observed == LIMITS);

    if (mode == 0) {
      REQUIRE(result);
      CHECK(remainingBytes == 0);
      CHECK(remainingFragments == 0);
      REQUIRE(result->fragments().size() == 1);
      CHECK(std::get<MixedTextFragment>(result->fragments().front()).spans.size() == 1);
    } else {
      REQUIRE_FALSE(result);
      CHECK(result.error() == SourceError::PAGE_TOO_LARGE);
      CHECK(fixture.root->usage().pages == 0);
      CHECK(fixture.root->usage().work == 0);
    }
  }
}

TEST_CASE("mixed per-read defaults and oversized overrides preserve fixed source page admission") {
  Fixture fixture;
  constexpr auto MAX = std::numeric_limits<std::size_t>::max();

  for (const auto limits : {MixedReadLimits{}, MixedReadLimits{MAX, MAX, MAX}}) {
    MixedReadLimits observed;

    fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
      observed = {command.maxTextBytes, command.maxFragments, command.maxSpans};
      (void)out.text({1, 1}, 0, "abcd", true);

      return std::expected<MixedReadResult, SourceError>(
        MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
    };

    const auto before = fixture.root->usage().bytes;
    const auto request = take(fixture.source->begin(1, {}, {}, limits));
    auto slice = fixture.load(request);

    CHECK(observed == MixedReadLimits{OPTIONS.maxTextBytes, OPTIONS.maxFragments, OPTIONS.maxSpans});
    CHECK(slice.request().limits == limits);
    CHECK(fixture.root->usage().bytes - before == OPTIONS.pageBytes);
    CHECK(fixture.root->usage().work == 0);
  }
}

TEST_CASE("mixed publication matches exact per-read limits without replacing last good slice") {
  Fixture fixture;
  auto previous = fixture.load(take(fixture.source->begin(1)));

  REQUIRE(fixture.source->publish(previous));

  const auto request = take(fixture.source->begin(1, {}, {}, {.maxTextBytes = 8}));
  auto altered = request;

  altered.limits.maxTextBytes = 16;

  auto alteredSlice = fixture.load(altered);

  CHECK(fixture.source->publish(alteredSlice).error() == SourceError::REVISION_CHANGED);
  CHECK(take(fixture.source->snapshot()).request().generation == previous.request().generation);

  auto matching = fixture.load(request);

  REQUIRE(fixture.source->publish(matching));
  CHECK(take(fixture.source->snapshot()).request().limits == request.limits);
}

TEST_CASE("mixed paragraph format is owning validated and fixed through an empty continuation end") {
  Fixture fixture;
  MixedParagraphFormat format;

  format.wrap = MixedParagraphWrap::WORD;
  format.hyphenation = TextHyphenationLanguage::RUSSIAN;
  format.alignment = MixedParagraphAlignment::RIGHT;
  format.leftInset = 0.1;
  format.firstLineIndent = -0.05;
  format.spaceBefore = 0.6;
  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    REQUIRE(out.text({1, 1}, 0, "text", false, {}, {}, format));
    REQUIRE(out.text({1, 1}, 4, {}, true, {}, {}, format));

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto slice = fixture.load(take(fixture.source->begin(1)));

  REQUIRE(slice.fragments().size() == 2);
  CHECK(std::get<MixedTextFragment>(slice.fragments()[0]).format == format);
  CHECK(std::get<MixedTextFragment>(slice.fragments()[1]).format == format);

  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    REQUIRE(out.text({1, 1}, 0, "text", false, {}, {}, format));

    auto other = format;

    other.hyphenation = TextHyphenationLanguage::ENGLISH_US;
    CHECK(out.text({1, 1}, 4, {}, true, {}, {}, other).error() == SourceError::INVALID_REPLY);

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  const auto request = take(fixture.source->begin(1));

  CHECK(worker([&] {
          return fixture.source->load(request);
        }).error() == SourceError::INVALID_REPLY);
}

TEST_CASE("paragraph background is fixed across source fragments") {
  Fixture fixture;
  MixedParagraphFormat format;
  format.rowBackground = RgbColor{2, 4, 6};

  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    REQUIRE(out.text({1, 1}, 0, "x", false, {}, {}, format));
    auto other = format;
    other.rowBackground = RgbColor{2, 4, 7};
    const auto rejected = out.text({1, 1}, 1, {}, true, {}, {}, other);
    REQUIRE_FALSE(rejected);
    CHECK(rejected.error() == SourceError::INVALID_REPLY);
    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto request = take(fixture.source->begin(1));
  CHECK(std::async(std::launch::async,
                   [source = fixture.source, request] {
                     return source->load(request);
                   })
          .get()
          .error() == SourceError::INVALID_REPLY);
}

TEST_CASE("invalid mixed paragraph fields fail before copying and poison the page") {
  for (unsigned field = 0; field != 6; ++field) {
    Fixture fixture;
    MixedParagraphFormat format;

    switch (field) {
    case 0:
      format.leftInset = std::numeric_limits<double>::quiet_NaN();
      break;
    case 1:
      format.spaceAfter = std::numeric_limits<double>::infinity();
      break;
    case 2:
      format.wrap = static_cast<MixedParagraphWrap>(99);
      break;
    case 3:
      format.tabColumns = 0;
      break;
    case 4:
      format.tabColumns = std::numeric_limits<std::uint32_t>::max();
      break;
    default:
      format.hyphenation = static_cast<TextHyphenationLanguage>(99);
      break;
    }

    fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
      const auto bytes = out.remainingTextBytes();
      const auto fragments = out.remainingFragments();

      CHECK(out.text({1, 1}, 0, "invalid", true, {}, {}, format).error() == SourceError::INVALID_ARGUMENT);
      CHECK(out.remainingTextBytes() == bytes);
      CHECK(out.remainingFragments() == fragments);
      CHECK(out.text({1, 1}, 0, "valid", true).error() == SourceError::INVALID_ARGUMENT);

      return std::expected<MixedReadResult, SourceError>(
        MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
    };

    const auto request = take(fixture.source->begin(1));
    const auto before = fixture.root->usage().bytes;

    CHECK(worker([&] {
            return fixture.source->load(request);
          }).error() == SourceError::INVALID_ARGUMENT);
    CHECK(fixture.root->usage().bytes == before);
    CHECK(fixture.root->usage().work == 0);
  }
}

TEST_CASE("mixed provider same-thread load reentry rejects before admission") {
  Fixture fixture;
  const auto request = take(fixture.source->begin(1));
  std::weak_ptr<MixedDocumentSource> weak = fixture.source;

  fixture.provider->readFunction = [&, weak](const auto &command, auto &out, auto) {
    const auto source = weak.lock();
    const auto before = fixture.root->usage();
    const auto epoch = fixture.root->capacityEpoch();
    const auto nested = source->load(request);
    const auto after = fixture.root->usage();

    CHECK_FALSE(nested);
    CHECK(nested.error() == SourceError::WOULD_BLOCK);
    CHECK(after.bytes == before.bytes);
    CHECK(after.pages == before.pages);
    CHECK(after.work == before.work);
    CHECK(fixture.root->capacityEpoch() == epoch);
    REQUIRE(out.text({1, 1}, 0, "outer", true));

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto slice = fixture.load(request);

  CHECK(std::get<MixedTextFragment>(slice.fragments()[0]).bytes == "outer");
  CHECK(fixture.provider->calls == 1);
}

TEST_CASE("a cancelled mixed permit waiter neither hoards a page nor releases the active callback") {
  bool handoff{};

  SUBCASE("cancel while the first callback remains blocked") {
  }
  SUBCASE("race cancellation with the permit handoff") {
    handoff = true;
  }

  using Result = std::expected<MixedDocumentSlice, SourceError>;
  Fixture fixture;
  const auto request = take(fixture.source->begin(1));
  std::binary_semaphore entered(0);
  std::binary_semaphore release(0);
  std::stop_source cancellation;
  std::future<Result> first;
  std::future<Result> second;

  struct Cleanup {
    std::binary_semaphore &release;
    std::stop_source &cancel;
    bool opened{};

    void open() {
      if (!opened) {
        opened = true;
        release.release();
      }
    }

    ~Cleanup() {
      cancel.request_stop();
      open();
    }
  } cleanup{release, cancellation};

  std::atomic<unsigned> active{};
  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    CHECK(active.fetch_add(1) == 0);

    if (fixture.provider->calls == 1) {
      entered.release();
      release.acquire();
    }

    REQUIRE(out.text({1, 1}, 0, "first", true));
    --active;

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  first = std::async(std::launch::async, [source = fixture.source, request] {
    return source->load(request);
  });
  REQUIRE(entered.try_acquire_for(std::chrono::seconds(2)));
  second = std::async(std::launch::async, [source = fixture.source, request, token = cancellation.get_token()] {
    return source->load(request, token);
  });

  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);

  while (fixture.root->usage().work != 2 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }

  REQUIRE(fixture.root->usage().work == 2);
  CHECK(fixture.root->usage().pages == 1);

  if (handoff) {
    cleanup.open();
  }

  cancellation.request_stop();
  REQUIRE(second.wait_for(std::chrono::seconds(2)) == std::future_status::ready);
  const auto cancelled = second.get();

  if (handoff) {
    CHECK((cancelled || cancelled.error() == SourceError::CANCELLED));
  } else {
    CHECK(cancelled.error() == SourceError::CANCELLED);
    CHECK(active == 1);
    CHECK(fixture.provider->calls == 1);
    CHECK(fixture.root->usage().work == 1);
  }

  cleanup.open();
  REQUIRE(first.get());
  CHECK(active == 0);
  CHECK(fixture.root->usage().work == 0);
}

TEST_CASE("mixed provider temporary credit release wakes an armed observer on success error and throw") {
  for (unsigned outcome = 0; outcome != 3; ++outcome) {
    Fixture fixture;
    auto scheduler = take(Scheduler::create());
    auto scope = take(scheduler->makeScope());
    unsigned callbacks{};
    auto connection = take(scheduler->connect<int>(scope, [&](auto) {
      ++callbacks;
    }));
    auto observer = take(fixture.root->observeCapacity(connection.publisher));
    bool ready{};

    fixture.provider->readFunction = [&](const auto &command, auto &out,
                                         auto) -> std::expected<MixedReadResult, SourceError> {
      {
        const auto free = fixture.root->options().maxBytes - fixture.root->usage().bytes;
        auto temporary = take(fixture.root->reserve({free, 0, 0, 0}));

        REQUIRE(observer.arm({1, 0, 0, 0}));
        CHECK_FALSE(observer.takeReady());
      }

      ready = observer.takeReady();

      if (outcome == 1) {
        return std::unexpected(SourceError::IO_ERROR);
      }

      if (outcome == 2) {
        throw std::runtime_error("provider rollback");
      }

      REQUIRE(out.text({1, 1}, 0, "ready", true));

      return MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END};
    };

    const auto request = take(fixture.source->begin(1));
    const auto baseline = fixture.root->usage().bytes;
    auto result = worker([source = fixture.source, request] {
      return source->load(request);
    });

    CHECK(ready);
    CHECK(callbacks == 0);

    if (outcome) {
      CHECK(result.error() == (outcome == 1 ? SourceError::IO_ERROR : SourceError::CALLBACK_FAILED));
      CHECK(fixture.root->usage().bytes == baseline);
    } else {
      REQUIRE(result);
      CHECK(fixture.root->usage().bytes == baseline + OPTIONS.pageBytes);
    }

    result = std::unexpected(SourceError::CLOSED);
    CHECK(fixture.root->usage().bytes == baseline);
    CHECK(fixture.root->usage().work == 0);
    REQUIRE(scheduler->dispatch());
    CHECK(callbacks == 0);

    fixture.provider->readFunction = {};
    REQUIRE(fixture.load(take(fixture.source->begin(1))).valid());
  }
}

TEST_CASE("retiring UI source ownership does not join a running provider or destroy its permit") {
  Fixture fixture;
  const auto request = take(fixture.source->begin(1));
  std::binary_semaphore entered(0);
  std::binary_semaphore release(0);
  using Result = std::expected<MixedDocumentSlice, SourceError>;
  std::future<Result> pending;

  struct Cleanup {
    std::binary_semaphore &release;
    bool opened{};

    void open() {
      if (!opened) {
        opened = true;
        release.release();
      }
    }

    ~Cleanup() {
      open();
    }
  } cleanup{release};

  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    entered.release();
    release.acquire();
    REQUIRE(out.text({1, 1}, 0, "owned", true));

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  std::weak_ptr<MixedDocumentSource> source = fixture.source;
  std::weak_ptr<Provider> provider = fixture.provider;

  pending = std::async(std::launch::async, [owner = fixture.source, request] {
    return owner->load(request);
  });
  REQUIRE(entered.try_acquire_for(std::chrono::seconds(2)));
  fixture.source.reset();
  fixture.provider.reset();
  CHECK_FALSE(source.expired());
  CHECK_FALSE(provider.expired());
  CHECK(pending.wait_for(std::chrono::milliseconds(0)) == std::future_status::timeout);
  cleanup.open();
  auto result = pending.get();

  pending = {};
  REQUIRE(result);
  CHECK(source.expired());
  CHECK(provider.expired());
  CHECK(std::get<MixedTextFragment>(result->fragments().front()).bytes == "owned");
  CHECK(fixture.root->usage().work == 0);
}

TEST_CASE("mixed page admission failure after claiming the permit releases it for the next worker") {
  Fixture fixture;
  const auto request = take(fixture.source->begin(1));
  const auto free = fixture.root->options().maxBytes - fixture.root->usage().bytes;
  auto pressure = take(fixture.root->reserve({free - OPTIONS.envelopeBytes, 0, 0, 0}));
  const auto pressured = fixture.root->usage().bytes;

  CHECK(worker([source = fixture.source, request] {
          return source->load(request);
        }).error() == SourceError::WOULD_BLOCK);
  CHECK(fixture.provider->calls == 0);
  CHECK(fixture.root->usage().bytes == pressured);
  CHECK(fixture.root->usage().work == 0);
  pressure = {};
  REQUIRE(fixture.load(take(fixture.source->begin(1))).valid());
}

TEST_CASE("an active mixed provider reports capacity pressure while an admitted waiter retains only control credit") {
  Fixture fixture;
  const auto request = take(fixture.source->begin(1));
  std::binary_semaphore entered(0);
  std::binary_semaphore release(0);
  using Result = std::expected<MixedDocumentSlice, SourceError>;
  std::future<Result> first;
  std::future<Result> second;

  struct Cleanup {
    std::binary_semaphore &release;
    bool opened{};

    void open() {
      if (!opened) {
        opened = true;
        release.release();
      }
    }

    ~Cleanup() {
      open();
    }
  } cleanup{release};

  std::atomic<unsigned> calls{};

  fixture.provider->readFunction = [&](const auto &command, auto &out,
                                       auto) -> std::expected<MixedReadResult, SourceError> {
    if (!calls++) {
      entered.release();
      release.acquire();
      const auto free = fixture.root->options().maxBytes - fixture.root->usage().bytes;
      auto pressure = take(fixture.root->reserve({free, 0, 0, 0}));
      const auto decode = fixture.root->reserve({1, 0, 0, 0});

      REQUIRE_FALSE(decode);

      return std::unexpected(decode.error());
    }

    REQUIRE(out.text({1, 1}, 0, "second", true));

    return MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END};
  };

  first = std::async(std::launch::async, [source = fixture.source, request] {
    return source->load(request);
  });
  REQUIRE(entered.try_acquire_for(std::chrono::seconds(2)));
  second = std::async(std::launch::async, [source = fixture.source, request] {
    return source->load(request);
  });
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);

  while (fixture.root->usage().work != 2 && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::yield();
  }

  REQUIRE(fixture.root->usage().work == 2);
  CHECK(fixture.root->usage().pages == 1);
  cleanup.open();
  CHECK(first.get().error() == SourceError::WOULD_BLOCK);
  REQUIRE(second.get());
  CHECK(calls == 2);
  CHECK(fixture.root->usage().work == 0);
}
