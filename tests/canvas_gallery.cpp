// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "../examples/canvas_gallery/scene.hpp"
#include "../examples/canvas_gallery/session.hpp"
#include "../examples/frame_stream/support.hpp"
#include "support/vt_oracle.hpp"

#ifdef PORTALS_CANVAS_GALLERY_SIXEL
#  include <portals/sixel.hpp>
#endif

#include <cstdlib>
#include <iostream>
#include <source_location>
#include <utility>
#include <vector>

namespace {
using namespace portals;
using namespace std::chrono_literals;

template <class T, class E>
T take(std::expected<T, E> result, std::source_location origin = std::source_location::current()) {
  if (!result) {
    if constexpr (std::same_as<E, ApplicationError>) {
      std::cerr << frame_stream_example::applicationFailure(result.error()) << '\n';
    }

    throw std::runtime_error(std::format("Gallery test failed at line {}", origin.line()));
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

void check(bool value, const char *message) {
  if (!value) {
    throw std::runtime_error(message);
  }
}

class Terminal final : public ApplicationReadyTerminal {
public:
  std::vector<InputEvent> input;
  std::string rawInput;
  std::vector<std::string> batches;
  std::string pending;
  std::uint64_t time{};
  bool closed{};

  TerminalRead poll(std::stop_token) override {
    time += 40;
    TerminalRead result;

    result.status = input.empty() && rawInput.empty() ? TerminalStatus::DEADLINE : TerminalStatus::PROGRESS;
    result.events = std::exchange(input, {});
    result.bytes = std::exchange(rawInput, {});
    return result;
  }

  std::expected<CellSize, TerminalError> size() const override {
    return CellSize{80, 32};
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    if (!pending.empty()) {
      return std::unexpected(TerminalError{TerminalErrorKind::OUTPUT_PENDING});
    }

    pending = std::move(bytes);
    return {};
  }

  TerminalWrite flushReady(std::stop_token) override {
    // Exercise output retirement across many ready-only flushes.
    const auto count = std::min<std::size_t>(pending.size(), 257);

    if (!pending.empty()) {
      if (batchStart_) {
        batches.emplace_back();
        batchStart_ = false;
      }

      batches.back().append(pending, 0, count);
      pending.erase(0, count);
    }

    batchStart_ = pending.empty();
    return {pending.empty() ? TerminalStatus::PROGRESS : TerminalStatus::DEADLINE, count, pending.size(), {}};
  }

  std::expected<void, TerminalError> close() noexcept override {
    closed = true;
    return {};
  }

private:
  bool batchStart_{true};
};

KeyEvent key(InputKey code, bool shift = false) {
  KeyEvent result;

  result.key = code;
  result.action = KeyAction::PRESS;
  result.modifiers.shift = shift;
  return result;
}

struct Fixture {
  std::unique_ptr<BackgroundPool> pool = take(BackgroundPool::create());
  RasterContext resources = take(RasterContext::create());
  Terminal terminal;
  std::unique_ptr<Application> app;
  std::unique_ptr<ManagedScene> scene;
  std::unique_ptr<canvas_gallery::GalleryScene> gallery;

  explicit Fixture(bool graphics) {
    ApplicationOptions options;

    options.framesPerSecond = 25;
    options.backgroundExecutor = pool.get();
#ifdef PORTALS_CANVAS_GALLERY_SIXEL
    if (graphics) {
      constexpr RasterWriterProfile PROFILE{1, 1, true, true, true, true};

      options.raster.emplace();
      options.raster->renderer = take(createSixelRenderer(PROFILE));
      options.raster->writer.profile = PROFILE;
      options.raster->writer.geometry = {{2, 4}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
      options.raster->writer.output_capacity_bytes = options.terminal.max_output_bytes;
      options.raster->writer.limits.max_output_bytes = options.terminal.max_output_bytes;
    }
#endif
    app = take(Application::create(options, {[](void *context) noexcept {
                                               return static_cast<Terminal *>(context)->time;
                                             },
                                             &terminal}));
    scene = take(ManagedScene::create(*app));
    gallery = std::make_unique<canvas_gallery::GalleryScene>(*app, *scene, resources, graphics);
    gallery->startSource();
    take(app->start(*scene, terminal));
  }

  ~Fixture() {
    if (app && !terminal.closed) {
      app->requestStop();
      for (int attempt = 0; attempt < 500 && !terminal.closed; ++attempt) {
        (void)app->step();
        std::this_thread::sleep_for(1ms);
      }
    }

    if (gallery) {
      gallery->stopSource();
    }

    scene.reset();
    gallery.reset();
    app.reset();
  }

  template <class Predicate> void until(Predicate done) {
    for (int attempt = 0; attempt < 4000; ++attempt) {
      take(app->step());
      if (done()) {
        return;
      }
      std::this_thread::sleep_for(1ms);
    }

    throw std::runtime_error("Gallery step deadline expired");
  }

  void press(InputKey code, bool shift = false) {
    terminal.input.push_back(key(code, shift));
    take(app->step());
  }

  std::vector<FrameStreamSnapshot> streams() {
    std::vector<FrameStreamSnapshot> result;
    std::vector<Node<Widget>> pending{app->root()};

    while (!pending.empty()) {
      const auto node = pending.back();

      pending.pop_back();
      const auto snapshot = take(app->tree().inspect(node));

      pending.insert(pending.end(), snapshot.children.begin(), snapshot.children.end());
      take(app->tree().read(node, [&](const Widget &widget) {
        if (const auto *view = dynamic_cast<const CanvasView *>(&widget)) {
          result.push_back(view->snapshot());
        }
      }));
    }

    return result;
  }
};

CellStyle renderedStyle(Fixture &fixture, Node<Widget> node) {
  test_support::VtOracle screen(80, 32);

  for (const auto &batch : fixture.terminal.batches) {
    screen.feed(batch);
  }

  const auto geometry = take(fixture.app->tree().inspect(node)).geometry;
  const auto point = geometry.surface.origin();
  const auto snapshot = screen.snapshot();

  return snapshot.cells.at(static_cast<std::size_t>(point.y * snapshot.size.width + point.x)).style;
}

void checkVisibleFocus() {
  Fixture fixture(false);

  fixture.until([&] {
    return !fixture.terminal.batches.empty() && fixture.terminal.pending.empty();
  });
  const auto first = take(fixture.app->router().focused());
  const auto firstStyle = renderedStyle(fixture, first);
  auto before = fixture.terminal.batches.size();

  // Feed real VT bytes through InputDecoder, not an already-decoded KeyEvent.
  fixture.terminal.rawInput = "\t";
  fixture.until([&] {
    return fixture.terminal.batches.size() > before && fixture.terminal.pending.empty();
  });
  const auto second = take(fixture.app->router().focused());
  const auto firstUnfocused = renderedStyle(fixture, first);
  const auto secondFocused = renderedStyle(fixture, second);

  check(first != second, "VT Tab did not advance logical focus");
  check(firstStyle.background && firstUnfocused.background && firstStyle.background != firstUnfocused.background &&
          firstStyle.background == secondFocused.background && firstStyle.foreground != firstStyle.background,
        "Logical focus changed but terminal output has no contrasting focus background");
  before = fixture.terminal.batches.size();
  fixture.terminal.rawInput = "\x1b[Z";
  fixture.until([&] {
    return fixture.terminal.batches.size() > before && fixture.terminal.pending.empty();
  });
  check(take(fixture.app->router().focused()) == first && renderedStyle(fixture, first) == firstStyle,
        "VT Shift+Tab did not restore the visible focus style");
}

void checkControls(bool graphics) {
  Fixture fixture(graphics);

  fixture.until([&] {
    return !fixture.terminal.batches.empty() && fixture.terminal.pending.empty();
  });

  if (graphics) {
    fixture.until([&] {
      const auto streams = fixture.streams();

      return streams.size() == 2 && std::ranges::all_of(streams, [](const auto &stream) {
               return stream.committed_sequence > 0;
             });
    });
  }
  const auto first = take(fixture.app->router().focused());

  check(first != Node<Widget>{}, "Initial button has no focus");
  fixture.press(InputKey::TAB);
  const auto second = take(fixture.app->router().focused());

  check(first != second, "Tab did not advance gallery focus");
  fixture.press(InputKey::TAB, true);
  check(take(fixture.app->router().focused()) == first, "Shift+Tab did not restore gallery focus");

  // Exercise the real Images button through input routing, then restore it.
  if (graphics) {
    fixture.gallery->pause(true);
    auto before = fixture.terminal.batches.size();

    fixture.press(InputKey::ENTER);
    fixture.until([&] {
      return fixture.terminal.batches.size() > before && fixture.terminal.pending.empty();
    });
    check(fixture.terminal.batches.back().find("\x1bP") == std::string::npos, "Images button did not hide SIXEL");
    before = fixture.terminal.batches.size();

    fixture.press(InputKey::ENTER);
    fixture.until([&] {
      return fixture.terminal.batches.size() > before && fixture.terminal.pending.empty() &&
             fixture.terminal.batches.back().find("\x1bP") != std::string::npos;
    });
  }

  auto beforeDialog = fixture.terminal.batches.size();

  take(fixture.gallery->showDialog());
  fixture.until([&] {
    return fixture.terminal.batches.size() > beforeDialog && fixture.terminal.pending.empty();
  });
  check(take(fixture.app->router().focused()) != first, "Modal did not capture focus");
  beforeDialog = fixture.terminal.batches.size();

  fixture.press(InputKey::ESCAPE);
  check(take(fixture.app->router().focused()) == first, "Closing modal did not restore button focus");
  fixture.until([&] {
    return fixture.terminal.batches.size() > beforeDialog && fixture.terminal.pending.empty();
  });

  if (graphics) {
    check(fixture.terminal.batches.back().find("\x1bP") != std::string::npos, "Closing modal did not restore graphics");
    const auto streams = fixture.streams();
    const auto still = std::ranges::find_if(streams, [](const auto &stream) {
      return stream.source == FrameSourceCause::EOF_REACHED;
    });

    check(streams.size() == 2 && still != streams.end() && still->committed_sequence == 1 && still->outcome &&
            still->outcome->status == FramePresentationStatus::DRAINED,
          "Static EOF image was not retained across modal composition");
  }

  if (graphics) {
    fixture.gallery->pause(true);
    take(fixture.gallery->setImagesVisible(false));
    const auto before = fixture.terminal.batches.size();

    fixture.until([&] {
      return fixture.terminal.batches.size() > before && fixture.terminal.pending.empty();
    });
    check(fixture.terminal.batches.back().find("\x1bP") == std::string::npos, "Hidden views still emitted SIXEL");
    take(fixture.gallery->setImagesVisible(true));
    fixture.until([&] {
      return fixture.terminal.pending.empty() && fixture.terminal.batches.back().find("\x1bP") != std::string::npos;
    });
    const auto &batch = fixture.terminal.batches.back();
    const auto firstImage = batch.find("\x1bP");

    check(firstImage != std::string::npos && batch.find("\x1bP", firstImage + 2) != std::string::npos,
          "Restoring both views emitted fewer than two images");
  }

  fixture.press(InputKey::F10);
  fixture.until([&] {
    return fixture.terminal.closed;
  });
  fixture.gallery->stopSource();
  check(!fixture.gallery->sourceFailed(), "Orderly gallery shutdown reported a source failure");
}
} // namespace

int main() {
  try {
    checkVisibleFocus();
    ApplicationError resize{
      ApplicationPhase::INPUT,
      TerminalError{TerminalErrorKind::INPUT_PROTOCOL, 0, 0, TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED},
      {}};

    check(canvas_gallery::shouldRenegotiate(resize), "Clean geometry retirement must negotiate a new session");
    resize.restoration = TerminalError{TerminalErrorKind::SYSTEM, 123};
    check(!canvas_gallery::shouldRenegotiate(resize), "Restoration failure must prevent another session");
    check(frame_stream_example::applicationFailure(resize).find("restoration_native=123") != std::string::npos,
          "Restoration failure lost its native diagnostic");
    check(!canvas_gallery::shouldRenegotiate({ApplicationPhase::FLUSH, TerminalError{TerminalErrorKind::SYSTEM}, {}}),
          "Unrelated output failure must not restart a session");
    checkControls(false);
#ifdef PORTALS_CANVAS_GALLERY_SIXEL
    checkControls(true);
#endif
    std::cout << "Canvas gallery: focus, modal, visibility and shutdown passed\n";
    return EXIT_SUCCESS;
  } catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return EXIT_FAILURE;
  }
}
