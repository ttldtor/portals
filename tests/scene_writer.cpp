// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include "support/vt_oracle.hpp"
#include <portals/scene_writer.hpp>
#include <portals/source_budget.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <barrier>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {
using namespace portals;
int failures{};

void check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::cerr << message << '\n';
  }
}

// Independent qualified fake raster protocol, deliberately not SIXEL. Cell writes
// erase graphics; DCS carries a local pixel rectangle and a fixture color. This
// checks presentation semantics rather than comparing encoder output with itself.
class MixedOracle {
public:
  MixedOracle() : cells(8, 3), pixels(16 * 9, 0) {
  }

  void feed(std::string_view bytes) {
    for (const auto byte : bytes) {
      if (state == State::ESCAPE) {
        if (byte == 'P') {
          dcs.clear();
          state = State::DCS;
        } else if (byte == '[') {
          csi = "\x1b[";
          state = State::CSI;
        } else {
          throw std::runtime_error("unexpected fake protocol escape");
        }

        continue;
      }

      if (state == State::CSI) {
        csi += byte;

        if (byte >= '@' && byte <= '~') {
          if (csi == "\x1b[?2026h") {
            check(!synchronized, "synchronized output nested unexpectedly");
            visible_pixels = pixels;
            synchronized = true;
            state = State::GROUND;

            continue;
          }

          if (csi == "\x1b[?2026l") {
            check(synchronized, "synchronized output ended without begin");
            synchronized = false;
            state = State::GROUND;

            continue;
          }

          if (csi == "\x1b[2J") {
            std::fill(pixels.begin(), pixels.end(), 0);
          }

          cells.feed(csi);
          state = State::GROUND;
        }

        continue;
      }

      if (state == State::DCS) {
        if (byte == '\x1b') {
          state = State::DCS_ESCAPE;
        } else {
          dcs += byte;
        }

        continue;
      }

      if (state == State::DCS_ESCAPE) {
        if (byte != '\\') {
          throw std::runtime_error("bad fake protocol terminator");
        }

        draw();
        state = State::GROUND;

        continue;
      }

      if (byte == '\x1b') {
        state = State::ESCAPE;

        continue;
      }

      if (byte >= ' ' && byte <= '~') {
        ++cell_writes;
        const auto cursor = cells.snapshot().cursor;

        rectangle(cursor.x * 2, cursor.y * 3, 2, 3, 0);
      }

      cells.feed({&byte, 1});
    }
  }

  int at(int x, int y) const {
    return pixels.at(static_cast<std::size_t>(y * 16 + x));
  }

  int visibleAt(int x, int y) const {
    return synchronized ? visible_pixels.at(static_cast<std::size_t>(y * 16 + x)) : at(x, y);
  }

  test_support::VtOracle cells;
  std::size_t cell_writes{};
  bool synchronized{};

private:
  void rectangle(int x, int y, int width, int height, int color) {
    if (x < 0 || y < 0 || width < 0 || height < 0 || x + width > 16 || y + height > 9) {
      throw std::runtime_error("fake protocol outside viewport");
    }

    for (int py = y; py < y + height; ++py) {
      for (int px = x; px < x + width; ++px) {
        pixels[static_cast<std::size_t>(py * 16 + px)] = color;
      }
    }
  }

  void draw() {
    std::istringstream input(dcs);
    int x{}, y{}, width{}, height{}, color{};

    if (!(input >> x >> y >> width >> height >> color)) {
      throw std::runtime_error("bad fake protocol rectangle");
    }

    const auto cursor = cells.snapshot().cursor;

    rectangle(cursor.x * 2 + x, cursor.y * 3 + y, width, height, color);
  }

  enum class State {
    GROUND,
    ESCAPE,
    CSI,
    DCS,
    DCS_ESCAPE
  };
  State state{State::GROUND};
  std::vector<int> pixels;
  std::vector<int> visible_pixels;
  std::string csi;
  std::string dcs;
};

class Output final : public FrameOutput {
public:
  std::expected<void, TerminalError> submit(std::string value) override {
    ++submissions;

    if (reject) {
      return std::unexpected(TerminalError{TerminalErrorKind::OUTPUT_PENDING});
    }

    if (!bytes.empty()) {
      throw std::runtime_error("concurrent output batch");
    }

    bytes = std::move(value);
    last_batch = bytes;

    return {};
  }

  TerminalWrite flush(TerminalDeadline, std::stop_token stop) override {
    if (throws) {
      throw std::runtime_error("injected output failure");
    }

    if (stop.stop_requested()) {
      return {TerminalStatus::STOPPED, 0, bytes.size(), {}};
    }

    const auto count = std::min(limit, bytes.size());

    oracle.feed(std::string_view(bytes).substr(0, count));
    accepted += std::string_view(bytes).substr(0, count);
    bytes.erase(0, count);

    if (uncertain) {
      return {TerminalStatus::DEADLINE, 0, bytes.size(), TerminalError{TerminalErrorKind::SYSTEM}};
    }

    if (lie) {
      return {TerminalStatus::PROGRESS, count + 1, bytes.size(), {}};
    }

    return {bytes.empty() ? completed_status : pending_status, count, bytes.size(), {}};
  }

  MixedOracle oracle;
  std::size_t limit{std::numeric_limits<std::size_t>::max()};
  TerminalStatus pending_status{TerminalStatus::DEADLINE};
  TerminalStatus completed_status{TerminalStatus::PROGRESS};
  int submissions{};
  bool reject{};
  bool uncertain{};
  bool lie{};
  bool throws{};
  std::string bytes;
  std::string accepted;
  std::string last_batch;
};

class Renderer final : public RasterRenderer {
public:
  ~Renderer() override {
    if (released_after_leases) {
      *released_after_leases =
        resources_at_destruction->usage().resident_bytes == 0 && domain_at_destruction.usage().encoded_bytes == 0;
    }
  }

  RasterWriterProfile profile() const noexcept override {
    return {7, 9, true, true, true, false, opaque_updates};
  }

  std::expected<RasterPayload, SceneWriterError> prepare(const RasterCommand &command, RasterPreparation &preparation,
                                                         std::stop_token) override {
    ++calls;

    if (throws) {
      throw std::runtime_error("injected provider failure");
    }

    const auto &clip = command.clip;
    const auto payload = "\x1bP" + std::to_string(clip.x % 2) + " " + std::to_string(clip.y % 3) + " " +
                         std::to_string(clip.width) + " " + std::to_string(clip.height) + " " +
                         std::to_string(command.image.pixels().front()) + "\x1b\\";
    auto buffer = preparation.allocateEncoded(payload.size());

    if (!buffer) {
      return std::unexpected(buffer.error());
    }

    if (request_stop) {
      request_stop->request_stop();
    }

    const auto work = preparation.spend(payload.size());

    if (!work) {
      return std::unexpected(work.error());
    }

    std::ranges::copy(payload, buffer->bytes().begin());

    return std::move(*buffer).seal();
  }

  int calls{};
  bool throws{};
  bool opaque_updates{};
  std::stop_source *request_stop{};
  RasterContext *resources_at_destruction{};
  RasterPreparationDomain domain_at_destruction;
  bool *released_after_leases{};
};

struct Fixture {
  RasterContext context = std::move(*RasterContext::create());
  RasterPreparationDomain preparation = std::move(*RasterPreparationDomain::create());
  std::shared_ptr<Renderer> renderer = std::make_shared<Renderer>();
  RasterPaintGeometry geometry{{2, 3}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, context.domainId()};
  SceneStamp stamp{1, 1, 1, 9, 7};

  SceneFrameWriterOptions options() const {
    SceneFrameWriterOptions value;

    value.geometry = geometry;
    value.preparation = preparation;
    value.profile = renderer->profile();
    value.output_capacity_bytes = value.limits.max_output_bytes;

    return value;
  }

  RasterImage image(int color) {
    auto mutable_image = context.makeBuffer({2, 3});

    if (!mutable_image) {
      std::exit(2);
    }

    std::ranges::fill(mutable_image->pixels(), static_cast<std::uint8_t>(color));

    return std::move(*std::move(*mutable_image).seal());
  }

  PreparedScene prepared(int row, int color = 1, char text = 'a', bool neighbor = false) {
    auto scene = SceneFrame::from({8, 3}, {}, geometry, stamp);
    const auto clip = *CellRect::from({0, 0}, {8, 3});
    auto label = GraphemeText::from(std::string(1, text));
    const RenderCommand command = TextCommand{{0, 0}, *label, clip};

    if (!scene || !scene->submit(std::span(&command, 1))) {
      std::exit(2);
    }

    const auto add_image = [&](int x, int y, int value) {
      RasterCommand raster{image(value), {0, 0, 2, 3}, {x, y, 2, 3}, {x, y, 2, 3}, clip, geometry, 1};

      if (!scene->submit(std::move(raster))) {
        std::exit(2);
      }
    };

    if (row >= 0) {
      add_image(4, row * 3, color);
    }

    if (neighbor) {
      add_image(10, 0, 8);
    }

    auto result = prepareSceneFrame(*scene);

    if (!result) {
      std::cerr << "scene prepare failure " << static_cast<int>(result.error().kind) << '\n';
      std::exit(2);
    }

    return std::move(*result);
  }

  PreparedSceneOutput output(int row, int color = 1, char text = 'a', bool neighbor = false) {
    auto result = prepareSceneOutput(prepared(row, color, text, neighbor), renderer, preparation);

    if (!result) {
      std::cerr << "output prepare failure " << static_cast<int>(result.error().kind) << '\n';
      std::exit(2);
    }

    return std::move(*result);
  }
};

void qualifiedOpaqueUpdates() {
  for (const bool qualified : {false, true}) {
    Fixture fixture;
    Output output;

    fixture.renderer->opaque_updates = qualified;

    SceneFrameWriter writer(output, fixture.options());

    check(writer.submit(fixture.output(0, 1, 'a', true), fixture.stamp).has_value(), "accept opaque update baseline");
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    output.oracle.cell_writes = 0;

    check(writer.submit(fixture.output(0, 2, 'a', true), fixture.stamp).has_value(), "accept stable-footprint content");

    if (qualified) {
      output.limit = 1;

      for (int step = 0; step < 512; ++step) {
        const auto result = writer.flush(TerminalDeadline::max());

        check(output.oracle.at(4, 0) != 0 && output.oracle.at(10, 0) == 8,
              "opaque update exposed an erased image or neighbor during partial output");

        if (step == 0) {
          auto newer = fixture.output(0, 9, 'a', true);
          const auto busy = writer.submit(std::move(newer), fixture.stamp);

          check(!busy && busy.error().kind == SceneWriterErrorKind::PENDING && newer.valid(),
                "opaque update consumed a newer scene before its pending suffix completed");
        }

        if (result.status == TerminalStatus::PROGRESS) {
          break;
        }
      }

      check(output.oracle.cell_writes == 0, "qualified same-footprint update rewrote unchanged cell rows");
    } else {
      static_cast<void>(writer.flush(TerminalDeadline::max()));
      check(output.oracle.cell_writes > 0, "unqualified provider lost conservative row cleanup");
    }

    check(output.oracle.at(4, 0) == 2, "opaque content update did not reach the writer");
    output.limit = std::numeric_limits<std::size_t>::max();
    output.oracle.cell_writes = 0;

    check(writer.submit(fixture.output(0, 3, 'b', true), fixture.stamp).has_value(), "accept text and image update");
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    check(output.oracle.cell_writes > 0 && output.oracle.at(4, 0) == 3 && output.oracle.at(10, 0) == 8 &&
            output.oracle.cells.snapshot().cells[0].glyph == "b",
          "changed text did not erase/repaint its row and neighboring graphics");

    check(writer.submit(fixture.output(1, 4, 'b', true), fixture.stamp).has_value(), "accept moved opaque image");
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    check(output.oracle.at(4, 0) == 0 && output.oracle.at(4, 3) == 4 && output.oracle.at(10, 0) == 8,
          "qualified update left an old extent after movement");

    check(writer.submit(fixture.output(-1, 0, 'b', false), fixture.stamp).has_value(), "accept removed opaque images");
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    check(output.oracle.at(4, 3) == 0 && output.oracle.at(10, 0) == 0,
          "qualified update left stale pixels after image removal");
  }
}

void lateBaselineAndDamage() {
  Fixture fixture;
  Output output;
  SceneFrameWriter writer(output, fixture.options());
  auto a = fixture.output(0);

  check(writer.submit(std::move(a), fixture.stamp).has_value() && !a.valid(), "admission consumes one owning scene");
  check(output.submissions == 0 && writer.committedFrame() == nullptr, "submit neither outputs nor commits");
  check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS, "initial mixed output completes");
  check(output.oracle.at(4, 0) == 1 && output.oracle.at(4, 3) == 0, "first image covers only its row");

  auto b = fixture.output(1, 2, 'b');

  check(writer.submit(std::move(b), fixture.stamp).has_value(), "accept second mixed scene");
  output.limit = 5;
  check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::DEADLINE,
        "second scene retains partial suffix");

  auto c = fixture.output(2, 3, 'c');
  auto busy = writer.submit(std::move(c), fixture.stamp);

  check(!busy && busy.error().kind == SceneWriterErrorKind::PENDING && c.valid(),
        "prepared newer scene is retained while B remains pending");
  check(writer.committedFrame()->at({0, 0})->glyph == "a", "partial B retains historical A cells");
  output.limit = std::numeric_limits<std::size_t>::max();
  check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS, "B commits its exact suffix");
  check(output.oracle.at(4, 0) == 0 && output.oracle.at(4, 3) == 2, "B erases A and presents its own image");
  check(writer.submit(std::move(c), fixture.stamp).has_value(), "C admitted after B completion");
  check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS, "C completes");
  check(output.oracle.at(4, 3) == 0 && output.oracle.at(4, 6) == 3,
        "late C transaction clears committed B rather than obsolete A");
  check(output.oracle.cells.snapshot().cells[0].glyph == "c", "mixed output restores latest real text");
}

void neighborAndLegacyCleanup() {
  Fixture fixture;
  Output output;
  SceneFrameWriter writer(output, fixture.options());

  check(writer.submit(fixture.output(0, 1, 'a', true), fixture.stamp).has_value(),
        "accept two image Canvas placements");
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  check(output.oracle.at(10, 0) == 8, "neighbor image is initially present");
  check(writer.submit(fixture.output(1, 2, 'a', true), fixture.stamp).has_value(), "move first image only");
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  check(output.oracle.at(10, 0) == 8 && output.oracle.at(4, 0) == 0 && output.oracle.at(4, 3) == 2,
        "row erase restores the untouched neighboring Canvas image");

  auto cells = CellBuffer::from({8, 3});
  const auto text = GraphemeText::from("z");

  check(cells->put({0, 0}, *text, 0).has_value(), "prepare legacy cell frame");
  check(writer.submit(std::move(*cells)).has_value(), "mixed writer accepts legacy cells");
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  check(output.oracle.at(10, 0) == 0 && output.oracle.at(4, 3) == 0, "legacy cells remove all old graphics");
  check(writer.committedFrame()->at({0, 0})->glyph == "z", "legacy cells become committed after cleanup");
}

void staleAndPreparationFailures() {
  Fixture fixture;
  Output output;
  SceneFrameWriter writer(output, fixture.options());
  auto prepared = fixture.output(0);
  auto stale = fixture.stamp;

  ++stale.occlusion;

  const auto rejected = writer.submit(std::move(prepared), stale);

  check(!rejected && rejected.error().kind == SceneWriterErrorKind::STALE_SCENE && prepared.valid(),
        "stale structural stamps retain caller preparation");
  check(output.submissions == 0 && writer.committedFrame() == nullptr, "stale admission has no transport effects");
  check(writer.submit(std::move(prepared), fixture.stamp).has_value(), "matching stamps accept retained preparation");
  static_cast<void>(writer.flush(TerminalDeadline::max()));

  auto source = fixture.prepared(1);

  fixture.renderer->throws = true;

  auto failed = prepareSceneOutput(std::move(source), fixture.renderer, fixture.preparation);

  check(!failed && failed.error().kind == SceneWriterErrorKind::PREPARATION_FAILED && source.valid(),
        "provider exception leaves owning scene usable");
  check(writer.committedFrame()->at({0, 0})->glyph == "a", "preparation failure preserves committed belief");

  fixture.renderer->throws = false;
  RasterPreparationLimits limits;

  limits.max_encoded_bytes = 1;
  failed = prepareSceneOutput(std::move(source), fixture.renderer, *RasterPreparationDomain::create(limits));
  check(!failed && failed.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT && source.valid(),
        "encoded allocation cap rejects without consuming scene");

  std::stop_source stopped;

  stopped.request_stop();
  failed = prepareSceneOutput(std::move(source), fixture.renderer, fixture.preparation, stopped.get_token());
  check(!failed && failed.error().kind == SceneWriterErrorKind::CANCELLED && source.valid(),
        "cancelled preparation preserves owning scene");

  auto options = fixture.options();

  options.geometry.revision += 1;
  SceneFrameWriter changed_geometry(output, options);
  auto output_frame = fixture.output(0);
  const auto bad_geometry = changed_geometry.submit(std::move(output_frame), fixture.stamp);

  check(!bad_geometry && bad_geometry.error().kind == SceneWriterErrorKind::STALE_SCENE && output_frame.valid(),
        "geometry revision mismatch preserves caller");
}

void allKnownPrefixes(bool synchronize) {
  Fixture fixture;
  Output reference;
  auto options = fixture.options();

  options.synchronized_updates = synchronize;

  SceneFrameWriter first(reference, options);

  static_cast<void>(first.submit(fixture.output(0), fixture.stamp));
  static_cast<void>(first.flush(TerminalDeadline::max()));
  const auto total = reference.last_batch.size();

  for (std::size_t split = 0; split <= total; ++split) {
    Output output;
    SceneFrameWriter writer(output, options);

    check(writer.submit(fixture.output(0), fixture.stamp).has_value(), "accept frame for every output prefix");
    output.limit = split;

    const auto partial = writer.flush(TerminalDeadline::max());

    if (split < total) {
      check(partial.status == TerminalStatus::DEADLINE && writer.pending() && writer.committedFrame() == nullptr,
            "every CSI/DCS/payload prefix stays uncommitted");

      std::stop_source stop;

      stop.request_stop();
      check(writer.flush(TerminalDeadline::max(), stop.get_token()).status == TerminalStatus::STOPPED &&
              writer.pending(),
            "known stop retains suffix and frame");
      output.limit = std::numeric_limits<std::size_t>::max();
      check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS, "resume exact known suffix");
    }

    check(output.submissions == 1 && !writer.pending() && writer.committedFrame() != nullptr,
          "all prefixes commit once with exactly one transport submission");
    check(output.oracle.at(4, 0) == 1 && output.oracle.cells.snapshot().cells[0].glyph == "a",
          "every split produces complete text and image semantics");
  }
}

void synchronizedTransactions() {
  constexpr std::string_view BEGIN = "\x1b[?2026h";
  constexpr std::string_view END = "\x1b[?2026l";

  for (const bool synchronize : {false, true}) {
    Fixture fixture;
    Output output;
    auto options = fixture.options();

    options.synchronized_updates = synchronize;

    SceneFrameWriter writer(output, options);

    check(writer.submit(fixture.output(0), fixture.stamp).has_value(), "synchronized baseline admitted");
    check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS, "synchronized baseline completed");
    check(output.last_batch.starts_with(BEGIN) == synchronize && output.last_batch.ends_with(END) == synchronize,
          "synchronized transaction envelope does not match opt-in");

    for (const auto row : {0, 1}) {
      const auto *baseline = writer.committedFrame();

      check(writer.submit(fixture.output(row, 2 + row), fixture.stamp).has_value(),
            "same-footprint fresh image or moved image admitted");
      output.limit = 1;

      for (int step = 0; step < 4096; ++step) {
        const auto result = writer.flush(TerminalDeadline::max());

        if (result.status == TerminalStatus::PROGRESS) {
          break;
        }

        check(writer.pending() && writer.committedFrame() == baseline,
              "synchronized transaction committed before its final byte");

        if (synchronize) {
          check(output.oracle.visibleAt(4, 0) == (row == 0 ? 1 : 2),
                "synchronized update exposed cleared old pixels before END");
        }
      }

      check(!writer.pending() && !output.oracle.synchronized && output.oracle.at(4, row * 3) == 2 + row,
            "synchronized transaction did not finish exact suffix");
    }

    const auto submissions = output.submissions;
    const auto accepted = output.accepted;

    check(writer.submit(fixture.output(-1), fixture.stamp).has_value(), "cell-only removal of raster admitted");
    output.limit = std::numeric_limits<std::size_t>::max();
    static_cast<void>(writer.flush(TerminalDeadline::max()));

    check(writer.submit(fixture.output(-1), fixture.stamp).has_value(), "unchanged cells accepted");
    check(writer.flush(TerminalDeadline::max()).status == TerminalStatus::PROGRESS,
          "unchanged synchronized cells complete");
    check(output.submissions == submissions + 1 && output.accepted != accepted,
          "empty synchronized transaction emitted an extra envelope");
  }

  Fixture fixture;
  Output plain;
  SceneFrameWriter reference(plain, fixture.options());

  static_cast<void>(reference.submit(fixture.output(0), fixture.stamp));
  static_cast<void>(reference.flush(TerminalDeadline::max()));

  Output capped;
  auto options = fixture.options();

  options.synchronized_updates = true;
  options.limits.max_output_bytes = plain.last_batch.size() + BEGIN.size() + END.size() - 1;

  SceneFrameWriter limited(capped, options);
  auto scene = fixture.output(0);
  const auto rejected = limited.submit(std::move(scene), fixture.stamp);

  check(!rejected && rejected.error().kind == SceneWriterErrorKind::OUTPUT_LIMIT && scene.valid() &&
          capped.submissions == 0 && capped.accepted.empty(),
        "synchronized envelope was not included in pre-admission byte cap");
}

void unknownProgressAndCaps(bool synchronize) {
  Fixture fixture;
  auto failure_options = fixture.options();

  failure_options.synchronized_updates = synchronize;

  for (int failure = 0; failure < 5; ++failure) {
    Output output;
    SceneFrameWriter writer(output, failure_options);

    check(writer.submit(fixture.output(0), fixture.stamp).has_value(), "accept frame before transport failure");
    output.uncertain = failure == 0;
    output.lie = failure == 1;
    output.reject = failure == 2;
    output.throws = failure == 3;

    if (failure == 4) {
      output.completed_status = TerminalStatus::PENDING;
    }

    try {
      const auto result = writer.flush(TerminalDeadline::max());

      check(failure != 3 && result.status == TerminalStatus::FAILED, "uncertain/inconsistent transport fails");
    } catch (const std::runtime_error &) {
      check(failure == 3, "only injected transport exception propagates");
    }

    check(writer.poisoned() && !writer.pending() && writer.committedFrame() == nullptr,
          "unknown effects poison all committed and pending belief");

    auto next = fixture.output(1);
    const auto rejected = writer.submit(std::move(next), fixture.stamp);

    check(!rejected && rejected.error().kind == SceneWriterErrorKind::POISONED && next.valid(),
          "poisoned writer never consumes or replays a newer scene");
  }

  Output output;
  auto options = fixture.options();

  options.limits.max_output_bytes = 1;
  SceneFrameWriter limited(output, options);
  auto frame = fixture.output(0);
  const auto cap = limited.submit(std::move(frame), fixture.stamp);

  check(!cap && cap.error().kind == SceneWriterErrorKind::OUTPUT_LIMIT && frame.valid() && output.submissions == 0,
        "late transaction output cap preserves caller without I/O");

  options = fixture.options();
  options.output_capacity_bytes = 0;
  check(!validateSceneWriterOptions(options), "custom output capacity must be explicit");
  options = fixture.options();
  options.profile.screen_clear_erases_graphics = false;
  check(!validateSceneWriterOptions(options), "unqualified screen clear is rejected before terminal open");
}

void sharedPreparationDomain() {
  Fixture fixture;
  auto sample = fixture.output(0);
  const auto one = fixture.preparation.usage().encoded_bytes;
  RasterPreparationLimits limits;

  limits.max_encoded_bytes = one * 2;
  fixture.preparation = std::move(*RasterPreparationDomain::create(limits));
  auto a = fixture.output(0, 1);
  auto b = fixture.output(1, 2);

  check(fixture.preparation.usage().encoded_bytes == one * 2,
        "two simultaneous preparations share an exact resident cap");
  auto c_scene = fixture.prepared(2, 3);
  auto rejected = prepareSceneOutput(std::move(c_scene), fixture.renderer, fixture.preparation);

  check(!rejected && rejected.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT && c_scene.valid(),
        "third ready preparation cannot get a separate resident quota");

  Output output;
  SceneFrameWriter writer(output, fixture.options());

  check(writer.submit(std::move(a), fixture.stamp).has_value(), "admit A with shared resident charge");
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  check(writer.submit(std::move(b), fixture.stamp).has_value(), "admit B while A remains committed");
  output.limit = 1;
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  rejected = prepareSceneOutput(std::move(c_scene), fixture.renderer, fixture.preparation);
  check(!rejected && rejected.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT,
        "committed A plus pending B still exhaust the shared encoding quota");
  output.limit = std::numeric_limits<std::size_t>::max();
  static_cast<void>(writer.flush(TerminalDeadline::max()));
  auto c = prepareSceneOutput(std::move(c_scene), fixture.renderer, fixture.preparation);

  check(c.has_value() && fixture.preparation.usage().encoded_bytes == one * 2,
        "B commit releases A's last charge and admits C without quota growth");

  auto foreign_domain = *RasterPreparationDomain::create();
  auto foreign_scene = fixture.prepared(0);
  auto foreign = prepareSceneOutput(std::move(foreign_scene), fixture.renderer, foreign_domain);
  const auto rejected_foreign = writer.submit(std::move(*foreign), fixture.stamp);

  check(!rejected_foreign && rejected_foreign.error().kind == SceneWriterErrorKind::STALE_SCENE && foreign->valid(),
        "matching scene stamps cannot admit a preparation from another budget domain");
}

void budgetLeasesAndPublication() {
  RasterPreparationLimits limits;

  limits.max_encoded_bytes = 8;
  limits.max_scratch_bytes = 8;
  RasterPreparation preparation(limits);
  auto allocation = preparation.allocateEncoded(8);

  check(allocation.has_value(), "exact encoded allocation admitted");
  auto payload = std::move(*allocation).seal();

  check(payload.has_value() && allocation->bytes().empty(), "sealing removes writable access");
  auto alias = *payload;

  payload = RasterPayload{};
  check(!preparation.allocateEncoded(1), "an immutable alias retains the exact allocation charge");
  alias = RasterPayload{};
  check(preparation.allocateEncoded(8).has_value(), "last real owner releases encoded charge");

  auto scratch = preparation.allocateScratch(8);

  check(scratch.has_value() && !std::move(*scratch).seal(), "scratch cannot escape as encoded payload");

  Fixture fixture;
  auto snapshot = SceneFrame::from({8, 3}, {}, fixture.geometry, fixture.stamp);

  snapshot->setPublication(12);
  auto composed = prepareSceneFrame(*snapshot);
  auto output_frame = prepareSceneOutput(std::move(*composed), fixture.renderer, fixture.preparation);

  snapshot->setPublication(13);
  Output output;
  SceneFrameWriter writer(output, fixture.options());

  check(writer.submit(std::move(*output_frame), fixture.stamp).has_value(),
        "newer source publication alone does not stale completed preparation");
}

void cancellationReleasesOnlyActualLeases() {
  Fixture fixture;
  auto scene = fixture.prepared(0);
  const auto before = fixture.preparation.usage();
  std::stop_source stop;

  fixture.renderer->request_stop = &stop;

  const auto cancelled = prepareSceneOutput(std::move(scene), fixture.renderer, fixture.preparation, stop.get_token());
  const auto after = fixture.preparation.usage();

  check(!cancelled && cancelled.error().kind == SceneWriterErrorKind::CANCELLED && scene.valid(),
        "provider cancellation after encoded allocation preserves the scene");
  check(after.encoded_bytes == before.encoded_bytes && after.scratch_bytes == before.scratch_bytes &&
          after.metadata_bytes == before.metadata_bytes && after.allocations == before.allocations,
        "cancelled batch releases actual encoded/record/envelope leases without growing global charges");

  auto options = fixture.options();
  Output output;

  options.max_transaction_work = 1;
  SceneFrameWriter limited(output, options);
  fixture.renderer->request_stop = nullptr;
  auto prepared = fixture.output(0);
  const auto work_rejected = limited.submit(std::move(prepared), fixture.stamp);

  check(!work_rejected && work_rejected.error().kind == SceneWriterErrorKind::WORK_LIMIT && prepared.valid() &&
          output.submissions == 0 && limited.committedFrame() == nullptr,
        "transaction work preflight rejects without consuming a prepared scene or touching transport");
}

void providerOutlivesPreparedLeases() {
  Fixture fixture;
  bool released_after_leases{};
  const std::weak_ptr<Renderer> provider = fixture.renderer;

  fixture.renderer->resources_at_destruction = &fixture.context;
  fixture.renderer->domain_at_destruction = fixture.preparation;
  fixture.renderer->released_after_leases = &released_after_leases;
  Output output;

  {
    SceneFrameWriter writer(output, fixture.options());
    auto frame = fixture.output(0);

    fixture.renderer.reset();
    check(!provider.expired(), "ready preparation keeps its provider alive");
    check(writer.submit(std::move(frame), fixture.stamp).has_value(), "admit preparation retaining its provider");
    check(!provider.expired(), "pending frame keeps its provider alive");
    static_cast<void>(writer.flush(TerminalDeadline::max()));
    check(!provider.expired(), "committed frame keeps its provider alive");
  }

  check(provider.expired() && released_after_leases,
        "provider destruction occurs only after every prepared RGB/payload lease is released");
}

void additionalProviderCancellation() {
  auto domain = RasterPreparationDomain::create();

  check(domain.has_value(), "create shared cancellation domain");

  if (!domain) {
    return;
  }

  RasterPreparation preparation(*domain);
  const auto baseline = domain->usage();
  std::stop_source providerStop;

  providerStop.request_stop();

  const auto encoded = preparation.allocateEncoded(8192, providerStop.get_token());
  const auto scratch = preparation.allocateScratch(8192, providerStop.get_token());
  const auto after = domain->usage();

  check(!encoded && encoded.error().kind == SceneWriterErrorKind::CANCELLED && !scratch &&
          scratch.error().kind == SceneWriterErrorKind::CANCELLED,
        "independent provider token cancels both allocation services");
  check(after.encoded_bytes == baseline.encoded_bytes && after.scratch_bytes == baseline.scratch_bytes &&
          after.metadata_bytes == baseline.metadata_bytes && after.allocations == baseline.allocations,
        "cancelled provider allocation preserves every domain charge");

  auto active = preparation.allocateEncoded(8);

  check(active.has_value(), "additional token does not permanently cancel the preparation batch");
}

void sharedWorkAdmission() {
  constexpr std::size_t WORKERS = 4;
  constexpr std::size_t ATTEMPTS = 2000;
  constexpr std::size_t UNITS = 7;
  constexpr std::size_t ADMISSIONS = 3500;
  constexpr std::size_t REMAINDER = 3;
  RasterPreparationLimits limits;

  limits.max_work = ADMISSIONS * UNITS + REMAINDER;

  RasterPreparation preparation(limits);
  std::barrier start(static_cast<std::ptrdiff_t>(WORKERS));
  std::atomic<std::size_t> admitted{};
  std::atomic<bool> wrong_error{};
  std::array<std::thread, WORKERS> workers;

  for (auto &worker : workers) {
    worker = std::thread([&] {
      start.arrive_and_wait();

      for (std::size_t attempt = 0; attempt < ATTEMPTS; ++attempt) {
        const auto result = preparation.spend(UNITS);

        if (result) {
          ++admitted;
        } else if (result.error().kind != SceneWriterErrorKind::WORK_LIMIT) {
          wrong_error = true;
        }
      }
    });
  }

  for (auto &worker : workers) {
    worker.join();
  }

  check(admitted == ADMISSIONS && !wrong_error, "shared preparation work admission exceeded or lost its exact cap");
  check(preparation.spend(REMAINDER).has_value(), "failed work reservations consumed the final remainder");

  const auto exhausted = preparation.spend(1);
  const auto overflowing = preparation.spend(std::numeric_limits<std::size_t>::max());

  check(!exhausted && exhausted.error().kind == SceneWriterErrorKind::WORK_LIMIT && !overflowing &&
          overflowing.error().kind == SceneWriterErrorKind::WORK_LIMIT && preparation.spend(0).has_value(),
        "exhausted work admission wrapped, overran or rejected a zero-work cancellation probe");
}

void sharedPreparationRoot() {
  auto root = SourceBudget::create({.maxBytes = 16 * 1024});

  check(root.has_value(), "shared preparation root creation failed");

  if (!root) {
    return;
  }

  const auto baseline = (*root)->usage().bytes;
  RasterPreparationLimits limits;

  limits.max_encoded_bytes = 1024;
  limits.max_scratch_bytes = 1024;
  limits.max_metadata_bytes = 4096;
  limits.budget = *root;

  constexpr std::size_t QUOTA = 6144;
  std::optional<RasterPayload> retained;

  {
    auto domain = RasterPreparationDomain::create(limits);

    check(domain && domain->budget() == *root, "preparation root was not retained");

    if (!domain) {
      return;
    }

    check((*root)->usage().bytes == baseline + QUOTA, "complete preparation quota was not precharged");

    auto text = (*root)->reserve({4096, 0, 0, 0});
    auto denied = RasterPreparationDomain::create(limits);

    check(text && !denied && denied.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT,
          "text and preparation domains did not share one capacity limit");
    check((*root)->usage().bytes == baseline + QUOTA + 4096, "failed preparation admission leaked root credit");

    RasterPreparation preparation(*domain);
    auto buffer = preparation.allocateEncoded(128);

    check(buffer.has_value(), "shared-root encoded buffer failed");

    if (!buffer) {
      return;
    }

    auto payload = std::move(*buffer).seal();

    check(payload.has_value(), "shared-root payload seal failed");

    if (!payload) {
      return;
    }

    retained = *payload;
  }

  check(retained && retained->bytes().size() == 128 && (*root)->usage().bytes == baseline + QUOTA,
        "payload alias released the preparation quota before its storage");
  retained.reset();
  check((*root)->usage().bytes == baseline, "final preparation payload did not release root quota");

  limits.max_encoded_bytes = std::numeric_limits<std::size_t>::max();

  auto overflow = RasterPreparationDomain::create(limits);

  check(!overflow && overflow.error().kind == SceneWriterErrorKind::RESOURCE_LIMIT &&
          (*root)->usage().bytes == baseline,
        "preparation root reservation overflowed or changed usage on failure");
}
} // namespace

int main() {
  sharedPreparationRoot();
  sharedWorkAdmission();
  qualifiedOpaqueUpdates();
  lateBaselineAndDamage();
  neighborAndLegacyCleanup();
  staleAndPreparationFailures();
  allKnownPrefixes(false);
  allKnownPrefixes(true);
  synchronizedTransactions();
  unknownProgressAndCaps(false);
  unknownProgressAndCaps(true);
  budgetLeasesAndPublication();
  sharedPreparationDomain();
  cancellationReleasesOnlyActualLeases();
  providerOutlivesPreparedLeases();
  additionalProviderCancellation();

  return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
