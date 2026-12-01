// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>
#include <portals/mixed_document.hpp>

#include <array>
#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <limits>
#include <stdexcept>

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

    if (badResolution) {
      resolved.position = MixedImagePosition{{1, 1}, 0};
    }

    return MixedAnchorResolution{resolved, {anchor.resource.identity, {0, 0}}};
  }

  SourceCredit credit_;
  std::shared_ptr<SourceBudget> root_;
  std::function<std::expected<MixedReadResult, SourceError>(const MixedReadCommand &, MixedSliceBuilder &,
                                                            std::stop_token)>
    readFunction;
  std::uint64_t revision{1};
  std::size_t calls{};
  std::size_t resolutions{};
  bool remap{};
  bool deleted{};
  bool badResolution{};
  bool globalOrigin{true};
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
  const auto anchor = textAnchor(*fixture.source, 1, 2);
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

TEST_CASE("mixed image pins charge full shared owner after context source and alias retire") {
  Fixture fixture;
  auto context = take(RasterContext::create({.budget = fixture.root}));
  auto mutableImage = take(context.makeBuffer({32, 16}));
  auto image = take(std::move(mutableImage).seal());

  fixture.provider->readFunction = [image](const auto &command, auto &out, auto) {
    const auto added = out.image({7, 1}, image);

    if (!added) {
      return std::expected<MixedReadResult, SourceError>(std::unexpected(added.error()));
    }

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  auto slice = fixture.load(take(fixture.source->begin(1)));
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
  const auto calls = fixture.provider->calls;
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

  fixture.provider->readFunction = [&](const auto &command, auto &out, auto) {
    if (active.fetch_add(1) != 0) {
      overlapped = true;
    }

    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    const auto added = out.text({1, 1}, 0, "abcd", true);

    --active;

    if (!added) {
      return std::expected<MixedReadResult, SourceError>(std::unexpected(added.error()));
    }

    return std::expected<MixedReadResult, SourceError>(
      MixedReadResult{{command.revision.source, {1, 0}}, SourceEdge::FINAL_END});
  };

  const auto request = take(fixture.source->begin(1));
  auto first = std::async(std::launch::async, [&] {
    return fixture.source->load(request);
  });
  auto second = std::async(std::launch::async, [&] {
    return fixture.source->load(request);
  });

  REQUIRE(first.get());
  REQUIRE(second.get());
  CHECK_FALSE(overlapped.load());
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
