// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "../src/widgets/windowed_line_edit_state.hpp"
#include <doctest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <limits>
#include <new>
#include <string>
#include <thread>

namespace {
constexpr std::size_t MAX_TRACKED_ALLOCATIONS = 128;

struct Allocation {
  void *address{};
  std::size_t bytes{};
};

struct AllocationLedger {
  std::array<Allocation, MAX_TRACKED_ALLOCATIONS> entries{};
  std::size_t live{};
  std::size_t peak{};
  bool active{};
  bool overflow{};

  void record(void *address, std::size_t bytes) noexcept {
    if (!active) {
      return;
    }

    for (auto &entry : entries) {
      if (!entry.address) {
        if (bytes > std::numeric_limits<std::size_t>::max() - live) {
          overflow = true;

          return;
        }

        entry = {address, bytes};
        live += bytes;
        peak = std::max(peak, live);

        return;
      }
    }

    overflow = true;
  }

  void retire(void *address) noexcept {
    for (auto &entry : entries) {
      if (entry.address == address && address) {
        live -= entry.bytes;
        entry = {};

        return;
      }
    }
  }
};

thread_local AllocationLedger ledger;
thread_local bool failAllocations{};

struct TrackingScope {
  TrackingScope() noexcept {
    ledger = {};
    ledger.active = true;
  }

  ~TrackingScope() {
    ledger.active = false;
  }
};

struct ConstructionPeak {
  std::size_t initial{};
  std::size_t incremental{};
  std::size_t combined{};
  bool complete{};
};

ConstructionPeak measureConstruction(std::size_t clusters) {
  // The caller-owned source is outside the measurement. The estimate also
  // covers owning text copies and metadata/proxy allocations made by from().
  const std::string source(clusters, 'x');
  const portals::TextLimits limits{clusters, clusters, clusters, clusters};
  ConstructionPeak result;

  {
    TrackingScope tracking;

    {
      auto retained = portals::GraphemeText::from(source, {}, limits);

      if (!retained) {
        return result;
      }

      result.initial = ledger.peak;

      const auto baseline = ledger.live;

      ledger.peak = baseline;

      auto replacement = portals::GraphemeText::from(source, {}, limits);

      if (!replacement) {
        return result;
      }

      result.combined = ledger.peak;
      result.incremental = ledger.peak - baseline;
    }

    result.complete = !ledger.overflow && ledger.live == 0;
  }

  return result;
}
} // namespace

// This executable is isolated from other tests. Tracking uses a fixed TLS table,
// never allocates itself, and counts allocator requests rather than heap/RSS cost.
void *operator new(std::size_t bytes) {
  if (failAllocations) {
    throw std::bad_alloc();
  }

  if (void *address = std::malloc(bytes ? bytes : 1)) {
    ledger.record(address, bytes);

    return address;
  }

  throw std::bad_alloc();
}

void *operator new[](std::size_t bytes) {
  return ::operator new(bytes);
}

void operator delete(void *address) noexcept {
  ledger.retire(address);
  std::free(address);
}

void operator delete[](void *address) noexcept {
  ::operator delete(address);
}

void operator delete(void *address, std::size_t) noexcept {
  ::operator delete(address);
}

void operator delete[](void *address, std::size_t) noexcept {
  ::operator delete(address);
}

TEST_CASE("windowed editor reserves metadata construction peaks at supported vector growth seams") {
  static_assert(alignof(portals::Grapheme) <= alignof(std::max_align_t));

  // Includes libstdc++ doubling and the qualified MSVC 1.5x growth seams.
  constexpr std::array<std::size_t, 8> GROWTH_SEAM_COUNTS{1024, 1025, 1066, 1067, 1599, 1600, 2048, 2049};

  for (const auto clusters : GROWTH_SEAM_COUNTS) {
    const auto estimate = portals::detail::windowedEditorFrameBytes(clusters, clusters);

    REQUIRE(estimate.has_value());

    const auto measured = measureConstruction(clusters);

    CAPTURE(clusters);
    CAPTURE(measured.initial);
    CAPTURE(measured.incremental);
    CAPTURE(measured.combined);
    CAPTURE(*estimate);
    REQUIRE(measured.complete);
    CHECK(measured.initial <= *estimate);
    CHECK(measured.incremental <= *estimate);
    CHECK(measured.combined <= 2 * *estimate);
  }
}

TEST_CASE("windowed editor rejects overflowing frame reservations before allocation") {
  const auto maximum = std::numeric_limits<std::size_t>::max();

  CHECK_FALSE(portals::detail::windowedEditorFrameBytes(maximum, 1));
  CHECK_FALSE(portals::detail::windowedEditorFrameBytes(1, maximum));
}

TEST_CASE("windowed editor keeps its accepted receipt after post-commit allocation refusal") {
  constexpr std::size_t MAX_WORKER_TURNS = 4096;

  struct Report {
    bool setup{};
    bool accepted{};
    bool finished{};
    bool applied{};
    bool noMemory{};
    bool unchangedAfterReceipt{};
    bool exactText{};
    bool threw{};
  } report;

  std::jthread worker([&] {
    using namespace portals;
    using namespace portals::detail;

    try {
      auto budget = SourceBudget::create();

      if (!budget) {
        return;
      }

      auto provider = std::make_shared<MemoryDocumentProvider>(std::make_shared<const std::string>("tail"));
      auto model = EditableDocument::create(provider, *budget);
      auto retained = (*budget)->reserve({WINDOWED_EDITOR_METADATA_BYTES, 0, 0, 1});

      if (!model || !retained) {
        return;
      }

      WindowedLineEditOptions options;

      options.maxWindowBytes = 128;

      WindowedEditorWorker coordinator(std::move(*retained), *model, options, {}, {1, 1});
      const auto makeCommand = [&](WindowedLineEditCommand kind, std::string_view text) {
        auto credit = (*budget)->reserve({WINDOWED_EDITOR_METADATA_BYTES + text.size(), 0, 0, 0});

        if (!credit) {
          return std::shared_ptr<WindowedEditorCommand>{};
        }

        auto command = std::make_shared<WindowedEditorCommand>();

        command->credit = std::move(*credit);
        command->kind = kind;
        command->sequence = kind == WindowedLineEditCommand::REFRESH ? 0 : 1;
        command->version = coordinator.observation.version;
        command->selection = coordinator.selection;
        command->size = text.size();

        if (!text.empty()) {
          command->bytes = std::make_unique<char[]>(text.size());
          std::copy(text.begin(), text.end(), command->bytes.get());
        }

        return command;
      };
      auto initial = makeCommand(WindowedLineEditCommand::REFRESH, {});

      if (!initial) {
        return;
      }

      coordinator.start(initial, 40);

      for (std::size_t turn = 0; turn < MAX_WORKER_TURNS && !coordinator.terminal; ++turn) {
        coordinator.ready.store(false, std::memory_order_release);
        coordinator.turn({});
      }

      if (!coordinator.terminal || coordinator.result.error) {
        return;
      }

      // The visible previous frame remains owning while a replacement is prepared.
      const auto previousFrame = coordinator.frame;

      if (!previousFrame) {
        return;
      }

      auto insert = makeCommand(WindowedLineEditCommand::INSERT, "A");

      if (!insert) {
        return;
      }

      report.setup = true;
      coordinator.start(insert, 40);

      for (std::size_t turn = 0; turn < MAX_WORKER_TURNS && !insert->receipt && !coordinator.terminal; ++turn) {
        coordinator.ready.store(false, std::memory_order_release);
        coordinator.turn({});
      }

      if (!insert->receipt) {
        return;
      }

      report.accepted = true;
      const auto accepted = *insert->receipt;

      // Fail only subsequent worker projection. Construction/admission and commit
      // already finished, so no caller-owned payload or UI object needs to survive.
      failAllocations = true;

      for (std::size_t turn = 0; turn < MAX_WORKER_TURNS && !coordinator.terminal; ++turn) {
        coordinator.ready.store(false, std::memory_order_release);
        coordinator.turn({});
      }

      failAllocations = false;
      report.finished = coordinator.terminal && coordinator.ready.load();
      report.applied = coordinator.result.outcome == WindowedLineEditOutcome::APPLIED && coordinator.result.receipt &&
                       coordinator.result.receipt->version == accepted.version;

      if (coordinator.result.error) {
        const auto &error = *coordinator.result.error;

        report.noMemory =
          error.source == SourceError::NO_MEMORY ||
          (error.document && error.document->source && error.document->source->code == SourceError::NO_MEMORY);
      }

      // A repeated service turn must not retry the already accepted mutation.
      coordinator.turn({});

      const auto observed = (*model)->observe();

      if (!observed) {
        return;
      }

      report.unchangedAfterReceipt = observed->version == accepted.version;

      std::array<std::byte, 5> bytes{};
      std::size_t done{};
      bool finalEnd{};

      // A piece-table read may initialize only the inserted piece before the
      // following baseline piece. Accumulate prefixes, never infer EOF from one.
      while (done < bytes.size()) {
        const auto read = (*model)->read({observed->version.revision, done}, std::span(bytes).subspan(done), {});

        if (!read || !read->bytesRead || read->bytesRead > bytes.size() - done) {
          return;
        }

        done += read->bytesRead;
        finalEnd = read->finalEnd;
      }

      report.exactText =
        finalEnd && std::string_view(reinterpret_cast<const char *>(bytes.data()), bytes.size()) == "Atail";
    } catch (...) {
      failAllocations = false;
      report.threw = true;
    }
  });

  worker.join();

  REQUIRE_FALSE(report.threw);
  REQUIRE(report.setup);
  REQUIRE(report.accepted);
  CHECK(report.finished);
  CHECK(report.applied);
  CHECK(report.noMemory);
  CHECK(report.unchangedAfterReceipt);
  CHECK(report.exactText);
}
