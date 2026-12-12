// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/application.hpp>
#include <portals/background.hpp>
#include <portals/grid.hpp>
#include <portals/layout.hpp>

#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <source_location>
#include <stdexcept>
#include <string_view>
#include <thread>

namespace {
using namespace portals;

void check(bool value, const char *message) {
  if (!value) {
    std::cerr << message << '\n';
    std::abort();
  }
}

template <class T, class E>
T take(std::expected<T, E> result, std::source_location location = std::source_location::current()) {
  if (!result) {
    std::cerr << location.function_name() << ':' << location.line() << " unexpected component error\n";

    if constexpr (std::same_as<E, ApplicationError>) {
      std::cerr << "application phase=" << static_cast<int>(result.error().phase)
                << " cause=" << result.error().cause.index() << '\n';

      if (const auto *tree = std::get_if<TreeError>(&result.error().cause)) {
        std::cerr << "tree=" << static_cast<int>(*tree) << '\n';
      }
    } else if constexpr (std::same_as<E, RasterError>) {
      std::cerr << "raster kind=" << static_cast<int>(result.error().kind)
                << " phase=" << static_cast<int>(result.error().phase) << '\n';
    }

    std::abort();
  }

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

class ManualExecutor final : public BackgroundExecutor {
public:
  std::shared_ptr<BackgroundJob> job;
  std::vector<std::shared_ptr<BackgroundJob>> retained;
  std::uint64_t epoch{};
  std::size_t attempts{}, accepted{};
  bool busy{};

  std::expected<BackgroundTicket, BackgroundError> submit(std::unique_ptr<BackgroundJob> &input) override {
    ++attempts;

    if (busy || job) {
      return std::unexpected(BackgroundError::WOULD_BLOCK);
    }

    job = std::move(input);
    ++accepted;

    return BackgroundTicket(job);
  }

  void service() noexcept override {
  }

  std::uint64_t capacityEpoch() const noexcept override {
    return epoch;
  }

  void finish(bool retain = false) {
    check(bool(job), "no admitted preparation");

    if (!job->stopToken().stop_requested()) {
      job->run(job->stopToken());
      take(job->publish());
    }

    if (retain) {
      retained.push_back(job);
    }

    job.reset();
    ++epoch;
  }
};

class Renderer final : public RasterRenderer {
public:
  struct Gate {
    std::mutex mutex;
    std::condition_variable condition;
    bool entered{}, released{};
  };

  std::shared_ptr<Gate> gate;
  bool reject{};
  std::optional<CanvasPixelRect> destination;

  RasterWriterProfile profile() const noexcept override {
    return {1, 1, true, true, true};
  }

  std::expected<RasterPayload, SceneWriterError> prepare(const RasterCommand &command, RasterPreparation &budget,
                                                         std::stop_token) override {
    destination = command.destination;

    if (gate) {
      std::unique_lock lock(gate->mutex);

      gate->entered = true;
      gate->condition.notify_all();
      gate->condition.wait(lock, [&] {
        return gate->released;
      });
    }

    if (reject) {
      return std::unexpected(SceneWriterError{SceneWriterErrorKind::RESOURCE_LIMIT, command.image.id()});
    }

    const char payload[]{'\x1b', 'P', 'q', static_cast<char>('A' + command.image.pixels()[0]), '\x1b', '\\'};
    auto allocation = budget.allocateEncoded(sizeof(payload));

    if (!allocation) {
      return std::unexpected(allocation.error());
    }

    std::memcpy(allocation->bytes().data(), payload, sizeof(payload));

    return std::move(*allocation).seal();
  }
};

class Terminal final : public ApplicationReadyTerminal {
public:
  enum class OutputFailure {
    NONE,
    SUBMIT_ERROR,
    SUBMIT_THROW,
    FLUSH_ERROR,
    FLUSH_THROW,
    FLUSH_STATUS
  };

  OutputFailure failure{OutputFailure::NONE};
  std::uint64_t time{};
  std::uint64_t tick{40};
  std::uint64_t flush_tick{};
  std::vector<std::uint64_t> submissions;
  std::string pending, output;
  std::size_t chunk{SIZE_MAX};
  bool eof{}, closed{};
  CellSize viewport{4, 2};
  std::optional<CellSize> resize;

  SchedulerClock clock() {
    return {[](void *context) noexcept {
              return static_cast<Terminal *>(context)->time;
            },
            this};
  }

  TerminalRead poll(std::stop_token) override {
    time += tick;

    TerminalRead result;

    result.status = eof ? TerminalStatus::END_OF_INPUT : TerminalStatus::DEADLINE;

    if (resize) {
      viewport = *resize;
      result.resized = std::exchange(resize, {});
    }

    return result;
  }

  std::expected<CellSize, TerminalError> size() const override {
    return viewport;
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    if (failure == OutputFailure::SUBMIT_THROW) {
      throw std::runtime_error("submit failed");
    }
    if (failure == OutputFailure::SUBMIT_ERROR) {
      return std::unexpected(TerminalError{TerminalErrorKind::SYSTEM});
    }
    check(pending.empty(), "writer replaced an accepted suffix");
    submissions.push_back(time);
    pending = std::move(bytes);

    return {};
  }

  TerminalWrite flushReady(std::stop_token) override {
    if (failure == OutputFailure::FLUSH_THROW) {
      throw std::runtime_error("flush failed");
    }
    if (failure == OutputFailure::FLUSH_ERROR || failure == OutputFailure::FLUSH_STATUS) {
      return {TerminalStatus::FAILED, 0, pending.size(),
              failure == OutputFailure::FLUSH_ERROR ? std::optional{TerminalError{TerminalErrorKind::SYSTEM}}
                                                    : std::nullopt};
    }
    time += flush_tick;

    const auto count = std::min(chunk, pending.size());

    output.append(pending, 0, count);
    pending.erase(0, count);

    return {pending.empty() ? TerminalStatus::PROGRESS : TerminalStatus::DEADLINE, count, pending.size(), {}};
  }

  std::expected<void, TerminalError> close() noexcept override {
    closed = true;

    return {};
  }
};

struct Fixture {
  RasterContext resources = take(RasterContext::create());
  std::shared_ptr<Renderer> renderer = std::make_shared<Renderer>();
  ManualExecutor executor;
  Terminal terminal;
  ApplicationScene scene;
  std::unique_ptr<Application> app;
  Node<Widget> host;
  std::vector<FramePresentationOutcome> outcomes;

  explicit Fixture(std::size_t views = 4, std::size_t metadataBytes = 64 * 1024, bool providedExecutor = true,
                   bool realClock = false, bool nonblockingOutput = false) {
    ApplicationOptions options;
    ApplicationRasterOptions raster;

    raster.renderer = renderer;
    raster.writer.geometry = {{1, 1}, 1, RasterGeometryProvenance::EXPLICIT_OVERRIDE, resources.domainId()};
    raster.writer.profile = renderer->profile();
    raster.writer.limits.max_output_bytes = options.terminal.max_output_bytes;
    raster.writer.output_capacity_bytes = options.terminal.max_output_bytes;
    raster.max_stream_views = views;
    raster.max_stream_metadata_bytes = metadataBytes;
    raster.nonblocking_output = nonblockingOutput;
    options.raster = raster;
    options.framesPerSecond = 25;
    options.backgroundExecutor = providedExecutor ? &executor : nullptr;
    options.scheduler.data_capacity = options.scheduler.control_capacity = 1;
    app = take(Application::create(options, realClock ? SchedulerClock{} : terminal.clock()));
    host = take(app->tree().emplace<Overlay>(app->root()));
  }

  RasterImage image(std::uint8_t value = 0) {
    auto buffer = take(resources.makeBuffer({1, 1}));

    buffer.pixels()[0] = value;

    return take(std::move(buffer).seal());
  }

  Node<CanvasView> attach(FrameConsumer &consumer) {
    return take(app->canvasView(host, std::move(consumer), {true, [this](FramePresentationOutcome outcome) {
                                                              outcomes.push_back(outcome);
                                                            }}));
  }

  FrameStreamSnapshot snapshot(Node<CanvasView> view) {
    FrameStreamSnapshot result;

    take(app->tree().read(view, [&](const auto &widget) {
      result = widget.snapshot();
    }));

    return result;
  }

  void start() {
    take(app->start(scene, terminal));
  }

  void step() {
    (void)take(app->step());
  }

  void complete() {
    for (int iteration = 0; iteration < 40 && outcomes.empty(); ++iteration) {
      step();

      if (executor.job) {
        executor.finish();
      }
    }
  }
};

class ProgressTerminal final : public ApplicationTerminal {
public:
  explicit ProgressTerminal(Fixture &fixture) : fixture_(fixture) {
  }

  std::function<void()> onRead;
  std::vector<std::pair<std::size_t, TerminalDeadline>> deadlines;
  std::vector<TerminalDeadline> fallbackDeadlines;
  bool supported{true}, fallbackOnce{}, neverComplete{};
  std::size_t batch{}, calls{}, fallbackCalls{};

  TerminalRead read(TerminalDeadline, std::stop_token stop) override {
    check(fixture_.terminal.time < 10000, "progress fixture failed to finish its bounded replay");

    if (fixture_.executor.job) {
      fixture_.executor.finish();
    }

    if (onRead) {
      onRead();
    }

    if (!fixture_.outcomes.empty()) {
      fixture_.terminal.eof = true;
    }

    return fixture_.terminal.poll(stop);
  }

  std::expected<CellSize, TerminalError> size() const override {
    return fixture_.terminal.size();
  }

  std::expected<void, TerminalError> submit(std::string bytes) override {
    ++batch;
    readyAt_ = fixture_.terminal.time + 7;

    return fixture_.terminal.submit(std::move(bytes));
  }

  std::optional<TerminalWrite> progressOutput(TerminalDeadline deadline, std::stop_token stop) override {
    ++calls;

    if (!supported) {
      return std::nullopt;
    }

    deadlines.emplace_back(batch, deadline);

    if (fallbackOnce && calls == 2) {
      return std::nullopt;
    }

    if (neverComplete || fixture_.terminal.time < readyAt_) {
      return TerminalWrite{TerminalStatus::PENDING, 0, fixture_.terminal.pending.size(), {}};
    }

    return fixture_.terminal.flushReady(stop);
  }

  TerminalWrite flush(TerminalDeadline deadline, std::stop_token stop) override {
    ++fallbackCalls;
    fallbackDeadlines.push_back(deadline);

    const auto previousChunk = fixture_.terminal.chunk;

    fixture_.terminal.chunk = 1;

    auto result = fixture_.terminal.flushReady(stop);

    fixture_.terminal.chunk = previousChunk;

    return result;
  }

  std::expected<void, TerminalError> close() noexcept override {
    return fixture_.terminal.close();
  }

private:
  Fixture &fixture_;
  std::uint64_t readyAt_{};
};

void progressiveOutputDeadlineAndFallback() {
  Fixture f(4, 64 * 1024, true, false, true);
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);
  ProgressTerminal terminal(f);
  bool second{};

  terminal.fallbackOnce = true;
  f.terminal.tick = 1;
  terminal.onRead = [&] {
    if (!second && f.snapshot(view).committed_sequence == 1) {
      second = true;
      take(stream.producer.publish(f.image(2)));
      take(stream.producer.finish());
    }
  };

  take(stream.producer.publish(f.image(1)));
  take(f.app->run(f.scene, terminal));
  check(f.terminal.closed && second && f.outcomes.size() == 1 &&
          f.outcomes.front().status == FramePresentationStatus::DRAINED,
        "supported progress failed to drain both owning frames");
  check(terminal.batch == 2 && terminal.fallbackCalls == 1 && terminal.calls > 3,
        "progress fallback duplicated output or did not retain pending work");

  const auto first = terminal.deadlines.front().second;
  std::optional<TerminalDeadline> secondDeadline;

  for (const auto &[batch, deadline] : terminal.deadlines) {
    if (batch == 1) {
      check(deadline == first, "partial progress renewed the first batch deadline");
    } else {
      if (!secondDeadline) {
        secondDeadline = deadline;
      }

      check(deadline == *secondDeadline, "partial progress renewed the second batch deadline");
    }
  }

  check(terminal.fallbackDeadlines.front() == first && secondDeadline && *secondDeadline > first,
        "protocol fallback lost its deadline or the next batch reused it");
}

void unsupportedOutputKeepsLegacyDeadlines() {
  Fixture f(4, 64 * 1024, true, false, true);
  auto stream = take(f.resources.makeFrameStream());

  f.attach(stream.consumer);

  ProgressTerminal terminal(f);

  terminal.supported = false;
  f.terminal.tick = 1;
  take(stream.producer.publish(f.image()));
  take(stream.producer.finish());
  take(f.app->run(f.scene, terminal));
  check(terminal.deadlines.empty() && terminal.fallbackCalls == terminal.calls && terminal.calls > 1,
        "unsupported progress performed output or skipped its single legacy fallback");
  check(terminal.fallbackDeadlines.back() > terminal.fallbackDeadlines.front(),
        "never-supported host acquired a fixed progress deadline");
}

void progressiveOutputCannotRenewExpiredBudget() {
  Fixture f(4, 64 * 1024, true, false, true);
  auto stream = take(f.resources.makeFrameStream());

  f.attach(stream.consumer);

  ProgressTerminal terminal(f);

  terminal.neverComplete = true;
  f.terminal.tick = 100;
  take(stream.producer.publish(f.image()));
  take(stream.producer.finish());

  const auto result = f.app->run(f.scene, terminal);

  check(!result && result.error().phase == ApplicationPhase::FLUSH &&
          std::get<TerminalError>(result.error().cause).kind == TerminalErrorKind::OUTPUT_TIMEOUT,
        "a pending custom adapter silently renewed the whole-batch output budget");
  check(f.terminal.closed && f.outcomes.size() == 1 && f.outcomes.front().status == FramePresentationStatus::FAILED &&
          terminal.calls < 30,
        "expired progressive output acknowledged a frame or failed to stop bounded replay");
}

void boundedImageFit() {
  const auto fit = [](CanvasPixelSize source, bool allowUpscale, bool center, CanvasPixelRect expected) {
    Fixture f;
    auto stream = take(f.resources.makeFrameStream());
    CanvasViewOptions options;

    options.allowUpscale = allowUpscale;
    options.center = center;
    options.onFinished = [&](auto outcome) {
      f.outcomes.push_back(outcome);
    };

    take(f.app->canvasView(f.host, std::move(stream.consumer), options));
    auto buffer = take(f.resources.makeBuffer({source.width, source.height}));

    take(stream.producer.publish(take(std::move(buffer).seal())));
    take(stream.producer.finish());
    f.start();
    f.complete();
    check(f.renderer->destination == expected, "CanvasView fitting exceeded its scale policy or lost centering");
  };

  fit({1, 1}, true, true, {1, 0, 2, 2});
  fit({1, 1}, false, true, {1, 0, 1, 1});
  fit({1, 1}, false, false, {0, 0, 1, 1});
  fit({8, 4}, false, true, {0, 0, 4, 2});
}

void latestAndDrain() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  f.terminal.tick = 0;
  f.start();
  std::size_t published{};
  std::size_t observedJobs{};
  std::uint64_t admittedAt{};

  // Discrete event replay: source 60 Hz, encoder takes 40 ms, UI never waits.
  for (std::uint64_t time = 0; time < 1000; ++time) {
    f.terminal.time = time;

    if (published < 60 && time == published * 1000 / 60) {
      take(stream.producer.publish(f.image(static_cast<std::uint8_t>(published++))));
    }

    if (f.executor.job && time - admittedAt >= 40) {
      check(!f.executor.job->stopToken().stop_requested(), "source cadence cancelled valid work");
      f.executor.finish();
    }

    f.step();

    if (f.executor.accepted != observedJobs) {
      observedJobs = f.executor.accepted;
      admittedAt = time;
    }
  }

  check(published == 60 && f.executor.accepted > 1 && f.executor.accepted < published,
        "slow preparation starved or failed to coalesce source frames");
  take(stream.producer.finish());
  f.terminal.tick = 40;
  f.complete();
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::DRAINED, "latest EOF did not drain");
  check(f.snapshot(view).committed_sequence == 60, "latest source sequence was not committed");
  check(f.snapshot(view).committed_frames > 0 && f.snapshot(view).committed_frames < 60,
        "coalesced sequence gaps were counted as committed frames");
  check(f.terminal.output.find("\x1bPq|\x1b\\") != std::string::npos, "latest frame did not reach output");
}

void zeroEofAndLateAttach() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);
  auto queueScope = take(f.app->scheduler().makeScope());
  auto data = take(f.app->scheduler().connect<int>(queueScope, [](auto) {
  }));
  auto control = take(f.app->scheduler().connect<int>(
    queueScope,
    [](auto) {
    },
    SchedulerLane::CONTROL));

  take(data.publisher.publish(std::make_shared<const int>(1)));
  take(control.publisher.publish(std::make_shared<const int>(1)));

  take(stream.producer.finish());
  f.start();
  f.step();
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::DRAINED,
        "zero-frame EOF did not drain");
  check(f.snapshot(view).committed_sequence == 0, "zero-frame EOF invented a commit");
  check(f.snapshot(view).committed_frames == 0, "zero-frame EOF invented a committed frame");

  Fixture late;
  auto closed = take(late.resources.makeFrameStream());

  take(closed.producer.publish(late.image()));
  take(closed.producer.finish());
  late.attach(closed.consumer);
  late.start();
  late.complete();
  check(late.outcomes.size() == 1 && late.outcomes[0].status == FramePresentationStatus::SKIPPED_NOT_ATTACHED,
        "late attachment rewrote terminal outcome");
}

void partialPending() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  f.terminal.chunk = 1;
  take(stream.producer.publish(f.image()));
  take(stream.producer.finish());
  f.start();
  f.step();
  f.executor.finish();
  f.step();
  check(!f.snapshot(view).outcome && f.snapshot(view).committed_sequence == 0, "EOF drained before partial output");
  check(f.snapshot(view).committed_frames == 0, "partial output counted a committed frame");
  f.terminal.chunk = SIZE_MAX;
  f.complete();
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::DRAINED, "partial pending lost EOF");
}

void hiddenAndRemoval() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  take(f.app->tree().setVisible(view, false));
  take(stream.producer.publish(f.image()));
  take(stream.producer.finish());
  f.start();
  f.step();
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::SKIPPED_NOT_VISIBLE,
        "hidden EOF did not skip");
  take(f.app->tree().setVisible(view, true));

  for (int iteration = 0; iteration < 8; ++iteration) {
    if (f.executor.job) {
      f.executor.finish();
    }

    f.step();
  }

  check(f.outcomes.size() == 1 && f.terminal.output.find("\x1bPqA\x1b\\") != std::string::npos,
        "late reveal lost final image or repeated terminal observation");

  Fixture removed;
  auto first = take(removed.resources.makeFrameStream());
  auto firstView = removed.attach(first.consumer);

  take(first.producer.publish(removed.image()));
  removed.start();
  removed.step();
  take(removed.app->tree().remove(firstView));
  auto second = take(removed.resources.makeFrameStream());

  removed.attach(second.consumer);
  take(second.producer.publish(removed.image(1)));
  removed.step();
  check(removed.executor.accepted == 1 && removed.executor.job->stopToken().stop_requested(),
        "cancelled preparation released its slot before worker exit");
  removed.executor.finish();
  removed.step();
  check(removed.executor.accepted == 2 && removed.outcomes.empty(),
        "retired view received a callback or blocked recreate");
}

void rejectedAttachAndBusyRetry() {
  Fixture f(1);
  auto first = take(f.resources.makeFrameStream());
  auto second = take(f.resources.makeFrameStream());

  f.attach(first.consumer);
  check(!f.app->canvasView(f.app->root(), std::move(second.consumer)), "view bound was ignored");
  check(second.consumer.snapshot().consumer_alive && !second.consumer.snapshot().attached,
        "rejection consumed endpoint");
  take(first.producer.publish(f.image()));
  f.executor.busy = true;
  f.start();
  f.step();

  for (int index = 0; index < 20; ++index) {
    f.step();
  }

  check(f.executor.attempts == 1, "busy executor retried without a capacity change");
  f.executor.busy = false;
  ++f.executor.epoch;
  f.step();
  check(f.executor.accepted == 1, "capacity change did not retry retained intent");
}

void sourceFailureAndCancellation() {
  for (bool failed : {false, true}) {
    Fixture f;
    auto stream = take(f.resources.makeFrameStream());

    f.attach(stream.consumer);

    if (failed) {
      take(stream.producer.fail({RasterErrorKind::WORK_LIMIT, RasterErrorPhase::SOURCE, {}}));
    } else {
      take(stream.producer.cancel());
    }

    f.start();
    f.step();
    check(f.outcomes.size() == 1, "source terminal observation missing");
    check(f.outcomes[0].status == (failed ? FramePresentationStatus::FAILED : FramePresentationStatus::CANCELLED),
          "source failure and cancellation were conflated");
    check(!failed || f.outcomes[0].source_error->phase == RasterErrorPhase::SOURCE, "source diagnostic phase was lost");
  }
}

void completedJobRetainedAndStructuralInvalidation() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  take(stream.producer.publish(f.image()));
  f.start();
  f.step();
  f.executor.finish(true);
  take(f.app->tree().setVisible(view, false));
  f.step();
  check(f.executor.accepted == 2, "completed retained job held admission after run exit");
  check(f.terminal.output.empty(), "structurally stale output reached writer");
  take(stream.producer.finish());
  f.step();
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::SKIPPED_NOT_VISIBLE,
        "hide before late completion did not skip EOF");
}

void pendingBThenReadyC() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  take(stream.producer.publish(f.image(1)));
  f.start();
  f.step();
  f.executor.finish();
  f.terminal.chunk = 1;
  f.step();
  take(stream.producer.publish(f.image(2)));
  take(stream.producer.finish());
  f.step();
  check(f.executor.accepted == 2, "writer pending blocked independent owning preparation");
  f.executor.finish();
  f.step();
  check(f.snapshot(view).committed_sequence == 0 && f.outcomes.empty(), "ready C replaced pending B");
  f.terminal.chunk = SIZE_MAX;
  f.complete();
  const auto first = f.terminal.output.find("\x1bPqB\x1b\\");
  const auto second = f.terminal.output.find("\x1bPqC\x1b\\");

  check(first != std::string::npos && second > first && second != std::string::npos, "B/C output order lost");
  check(f.snapshot(view).committed_sequence == 2 && f.outcomes.size() == 1, "C did not commit against completed B");
}

void streamDeadlineUsesSubmission() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  f.terminal.tick = 0;
  f.terminal.flush_tick = 20;
  f.terminal.time = 100;
  take(stream.producer.publish(f.image(1)));
  f.start();
  f.step();
  f.executor.finish();
  f.step();
  check(f.snapshot(view).committed_sequence == 1 && f.terminal.time == 120,
        "first frame did not commit after its simulated output delay");
  take(stream.producer.publish(f.image(2)));
  f.terminal.time = 139;
  f.step();
  check(!f.executor.job, "stream preparation bypassed its submission-based FPS deadline");
  f.terminal.time = 140;
  f.step();
  check(bool(f.executor.job), "completed output added another frame interval before stream preparation");
  f.executor.finish();
  f.step();
  check(f.snapshot(view).committed_sequence == 2, "second frame did not retain its own commit identity");

  f.terminal.time = 500;
  take(stream.producer.publish(f.image(3)));
  f.step();
  f.executor.finish();
  f.step();
  take(stream.producer.publish(f.image(4)));
  f.terminal.time = 539;
  f.step();
  check(!f.executor.job, "late stream output caught up against an old deadline");
  f.terminal.time = 540;
  f.step();
  check(bool(f.executor.job), "late stream output added completion time to its next deadline");
  f.executor.finish();
  take(stream.producer.finish());
  f.step();
  f.step();
  check(f.terminal.submissions == std::vector<std::uint64_t>{100, 140, 500, 540},
        "stream submissions lost their FPS cap or acquired an output-completion cooldown");
  check(f.snapshot(view).committed_sequence == 4 && f.outcomes.size() == 1 &&
          f.outcomes.front().status == FramePresentationStatus::DRAINED,
        "submission-based stream deadline broke final EOF drain");
}

void sharedImageOcclusion() {
  Fixture f;
  auto first = take(f.resources.makeFrameStream());
  auto second = take(f.resources.makeFrameStream());
  auto firstView = f.attach(first.consumer);
  auto secondView = f.attach(second.consumer);
  auto shared = f.image();
  const auto resident = f.resources.usage().resident_bytes;

  take(first.producer.publish(shared));
  take(second.producer.publish(shared));
  take(first.producer.finish());
  take(second.producer.finish());
  f.start();
  f.step();
  f.executor.finish();

  for (int index = 0; index < 8 && f.outcomes.size() < 2; ++index) {
    f.step();
  }

  check(f.outcomes.size() == 2, "shared image views did not complete independently");
  check(f.snapshot(firstView).outcome->status == FramePresentationStatus::SKIPPED_NOT_VISIBLE,
        "occluded binding was matched by shared image identity");
  check(f.snapshot(secondView).outcome->status == FramePresentationStatus::DRAINED,
        "visible shared binding did not drain");
  check(f.resources.usage().resident_bytes == resident, "shared image aliases duplicated resident accounting");
}

void runningCancellationKeepsAdmission() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);
  auto gate = std::make_shared<Renderer::Gate>();

  f.renderer->gate = gate;
  take(stream.producer.publish(f.image()));
  f.start();
  f.step();

  auto job = f.executor.job;
  std::jthread worker([job] {
    job->run(job->stopToken());
  });

  {
    std::unique_lock lock(gate->mutex);

    check(gate->condition.wait_for(lock, std::chrono::seconds(5),
                                   [&] {
                                     return gate->entered;
                                   }),
          "worker did not enter");
  }

  take(f.app->tree().remove(view));
  auto replacement = take(f.resources.makeFrameStream());

  f.attach(replacement.consumer);
  take(replacement.producer.publish(f.image(1)));

  for (int iteration = 0; iteration < 5; ++iteration) {
    f.step();
  }

  check(f.executor.accepted == 1 && job->stopToken().stop_requested(), "running cancellation released admission early");

  {
    std::lock_guard lock(gate->mutex);

    gate->released = true;
  }

  gate->condition.notify_all();
  worker.join();
  f.executor.retained.push_back(std::move(f.executor.job));
  ++f.executor.epoch;
  f.step();
  check(f.executor.accepted == 2 && f.outcomes.empty(), "run exit did not release slot or called retired view");
}

void preparationFailurePreservesPhase() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());

  f.attach(stream.consumer);
  f.renderer->reject = true;
  take(stream.producer.publish(f.image()));
  f.start();
  f.step();
  f.executor.finish();
  auto failed = f.app->step();

  check(!failed && f.outcomes.size() == 1, "preparation failure was not observed before retirement");
  check(f.outcomes[0].source == FrameSourceCause::OPEN &&
          f.outcomes[0].presentation_error->kind == RasterErrorKind::RESOURCE_LIMIT &&
          f.outcomes[0].presentation_error->phase == RasterErrorPhase::PREPARE,
        "preparation cause/phase was lost or rewritten as source failure");
}

class Offscreen final : public Widget, public Layout {
public:
  bool outside{true};

  std::expected<CellSize, TreeError> childAvailable(CellSize available) const override {
    return available;
  }

  std::expected<CellSize, TreeError> measureChildren(std::span<const MeasuredChild>) const override {
    return CellSize{4, 2};
  }

  std::expected<std::vector<CellRect>, TreeError> arrangeChildren(std::span<const MeasuredChild> children,
                                                                  CellSize) const override {
    return std::vector<CellRect>(children.size(), take(CellRect::from({outside ? 20 : 0, 0}, {4, 2})));
  }
};

void offscreenSourceAndResourceCleanup() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto parent = take(f.app->tree().emplace<Offscreen>(f.host));
  auto view = take(f.app->canvasView(parent, std::move(stream.consumer), {true, [&](auto outcome) {
                                                                            f.outcomes.push_back(outcome);
                                                                          }}));

  f.start();
  f.step();
  f.executor.finish(true);
  f.step();
  const auto preparations = f.executor.accepted;

  for (int index = 0; index < 12; ++index) {
    take(stream.producer.publish(f.image(static_cast<std::uint8_t>(index))));
    f.step();
  }

  check(f.executor.accepted == preparations, "offscreen publications initiated repeated preparation");
  take(stream.producer.finish());
  f.step();
  check(f.snapshot(view).outcome->status == FramePresentationStatus::SKIPPED_NOT_VISIBLE, "offscreen EOF did not skip");
  f.app.reset();
  check(f.resources.usage().resident_bytes == 0, "retirement retained source/worker image resources");
}

void foreignDomainAttachRollsBackNode() {
  Fixture f;
  auto other = take(RasterContext::create());
  auto stream = take(other.makeFrameStream());
  const auto before = take(f.app->tree().inspect(f.app->root())).children.size();
  auto rejected = f.app->canvasView(f.app->root(), std::move(stream.consumer));

  check(!rejected && std::holds_alternative<RasterError>(rejected.error()), "foreign domain attachment was accepted");
  check(take(f.app->tree().inspect(f.app->root())).children.size() == before, "rejected attachment leaked widget");
  check(stream.consumer.snapshot().consumer_alive && !stream.consumer.snapshot().attached,
        "foreign-domain rejection consumed the consumer");
}

void terminalCallbackCanReplaceView() {
  Fixture f(1);
  auto first = take(f.resources.makeFrameStream());
  auto second = take(f.resources.makeFrameStream());
  Node<CanvasView> oldView, newView;
  int callbacks{};

  oldView = take(f.app->canvasView(f.host, std::move(first.consumer),
                                   {true, [&](auto) {
                                      ++callbacks;
                                      take(f.app->tree().remove(oldView));
                                      newView = take(f.app->canvasView(f.host, std::move(second.consumer)));
                                    }}));
  take(first.producer.finish());
  f.start();
  f.step();
  check(callbacks == 1 && f.snapshot(newView).attached, "terminal callback could not safely replace its own view");
  f.step();
  check(callbacks == 1, "retired terminal callback was repeated");
}

void hostMetadataAdmission() {
  for (bool overflow : {false, true}) {
    Fixture f(overflow ? SIZE_MAX : 4, overflow ? 64 * 1024 : 1);
    auto stream = take(f.resources.makeFrameStream());
    const auto before = f.resources.usage().metadata_bytes;
    auto rejected = f.app->canvasView(f.host, std::move(stream.consumer));

    check(!rejected && std::get<RasterError>(rejected.error()).kind == RasterErrorKind::RESOURCE_LIMIT,
          "host metadata growth was not rejected before allocation");
    check(f.resources.usage().metadata_bytes == before && stream.consumer.snapshot().consumer_alive &&
            !stream.consumer.snapshot().attached,
          "host quota rejection leaked admission or consumed consumer");
  }
}

void rejectedHostedStartRetiresAdmission() {
  Fixture f(4, 64 * 1024, false);
  auto stream = take(f.resources.makeFrameStream());

  f.attach(stream.consumer);
  auto started = f.app->start(f.scene, f.terminal);

  check(!started && started.error().background == BackgroundError::UNAVAILABLE,
        "hosted stream started without its required borrowed executor");
  check(!stream.producer.publish(f.image()) && f.outcomes.empty(),
        "failed start retained source admission or called a retired observer");
}

void transportEofWaitsForSourceWithoutSpinning() {
  Fixture f(4, 64 * 1024, false, true);
  auto stream = take(f.resources.makeFrameStream());

  f.attach(stream.consumer);

  class EofTerminal final : public ApplicationTerminal {
  public:
    Terminal &target;

    explicit EofTerminal(Terminal &capture) : target(capture) {
    }

    TerminalRead read(TerminalDeadline, std::stop_token) override {
      TerminalRead result;

      result.status = TerminalStatus::END_OF_INPUT;

      return result;
    }

    std::expected<CellSize, TerminalError> size() const override {
      return target.size();
    }

    std::expected<void, TerminalError> submit(std::string bytes) override {
      return target.submit(std::move(bytes));
    }

    TerminalWrite flush(TerminalDeadline, std::stop_token stop) override {
      return target.flushReady(stop);
    }

    std::expected<void, TerminalError> close() noexcept override {
      return target.close();
    }
  } terminal(f.terminal);

  std::jthread source([producer = std::move(stream.producer)]() mutable {
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    take(producer.finish());
  });
  auto stats = take(f.app->run(f.scene, terminal));

  source.join();
  check(stats.iterations < 200 && f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::DRAINED &&
          f.terminal.closed,
        "transport EOF either cut off source drain or busy-spun awaiting source EOF");
}

void transportEofWaitsForProgressWithoutSpinning() {
  Fixture f(4, 64 * 1024, false, true, true);
  auto stream = take(f.resources.makeFrameStream());

  f.attach(stream.consumer);

  struct Gate {
    std::mutex mutex;
    std::condition_variable condition;
    bool submitted{}, released{};
  } gate;

  class EofProgressTerminal final : public ApplicationTerminal {
  public:
    Terminal &target;
    Gate &gate;

    EofProgressTerminal(Terminal &capture, Gate &progress) : target(capture), gate(progress) {
    }

    TerminalRead read(TerminalDeadline, std::stop_token) override {
      TerminalRead result;

      result.status = TerminalStatus::END_OF_INPUT;

      return result;
    }

    std::expected<CellSize, TerminalError> size() const override {
      return target.size();
    }

    std::expected<void, TerminalError> submit(std::string bytes) override {
      auto result = target.submit(std::move(bytes));
      std::lock_guard lock(gate.mutex);

      gate.submitted = true;
      gate.condition.notify_all();

      return result;
    }

    std::optional<TerminalWrite> progressOutput(TerminalDeadline, std::stop_token stop) override {
      std::lock_guard lock(gate.mutex);

      if (!gate.released) {
        return TerminalWrite{TerminalStatus::PENDING, 0, target.pending.size(), {}};
      }

      return target.flushReady(stop);
    }

    TerminalWrite flush(TerminalDeadline, std::stop_token) override {
      check(false, "supported progress unexpectedly called blocking fallback");

      return {};
    }

    std::expected<void, TerminalError> close() noexcept override {
      return target.close();
    }
  } terminal(f.terminal, gate);

  take(stream.producer.publish(f.image()));
  take(stream.producer.finish());

  std::jthread drain([&] {
    std::unique_lock lock(gate.mutex);

    if (!gate.condition.wait_for(lock, std::chrono::seconds(1), [&] {
          return gate.submitted;
        })) {
      return;
    }

    lock.unlock();
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    lock.lock();
    gate.released = true;
  });
  const auto stats = take(f.app->run(f.scene, terminal));

  drain.join();
  check(stats.iterations < 200 && f.outcomes.size() == 1 &&
          f.outcomes.front().status == FramePresentationStatus::DRAINED && f.terminal.closed,
        "transport EOF busy-spun while an owning output operation was pending");
}

void resizeDiscardsReadyPreparation() {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  take(stream.producer.publish(f.image()));
  f.start();
  f.step();
  f.executor.finish(true);
  f.terminal.resize = CellSize{2, 4};
  f.step();
  check(f.terminal.output.empty() && f.executor.accepted == 2, "viewport change submitted stale prepared geometry");
  f.executor.finish();
  f.step();
  take(stream.producer.finish());
  f.step();
  check(f.snapshot(view).committed_sequence == 1 && f.outcomes.size() == 1 &&
          f.outcomes[0].status == FramePresentationStatus::DRAINED,
        "resized source frame did not commit and drain");
}

void hiddenEofDoesNotClaimDrain() {
  for (const bool committed : {false, true}) {
    Fixture f;
    auto stream = take(f.resources.makeFrameStream());
    auto view = f.attach(stream.consumer);

    f.start();

    if (committed) {
      take(stream.producer.publish(f.image()));
      f.step();
      f.executor.finish();
      f.step();
      check(f.snapshot(view).committed_sequence == 1, "visible source was not committed before hide");
    }

    take(f.app->tree().setVisible(view, false));
    take(stream.producer.finish());
    f.step();
    check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::SKIPPED_NOT_VISIBLE,
          "hidden zero/final-committed EOF incorrectly claimed visible drain");
    f.step();
    check(f.outcomes.size() == 1, "hidden EOF delivered a second terminal result");
  }
}

void zeroEofWaitsForArrangedVisibility() {
  for (const bool previouslyArranged : {false, true}) {
    for (const bool offscreen : {false, true}) {
      Fixture f;
      auto stream = take(f.resources.makeFrameStream());
      Node<Offscreen> offscreenParent;

      if (offscreen) {
        offscreenParent = take(f.app->tree().emplace<Offscreen>(f.host));
      }
      const Node<Widget> parent = offscreen ? offscreenParent : f.host;
      auto view = take(f.app->canvasView(parent, std::move(stream.consumer), {true, [&](auto outcome) {
                                                                                f.outcomes.push_back(outcome);
                                                                              }}));

      if (!previouslyArranged) {
        take(stream.producer.finish());
      } else if (offscreen) {
        take(f.app->tree().edit(offscreenParent, [](auto &widget) {
          widget.outside = false;
        }));
      }

      f.start();

      if (previouslyArranged) {
        f.step();
        f.executor.finish();
        f.step();

        if (offscreen) {
          take(f.app->tree().edit(offscreenParent, [](auto &widget) {
            widget.outside = true;
          }));
        }
        take(f.app->tree().invalidate(parent, Invalidation::LAYOUT));
        take(stream.producer.finish());
      }

      f.complete();

      const auto expected = offscreen ? FramePresentationStatus::SKIPPED_NOT_VISIBLE : FramePresentationStatus::DRAINED;

      check(f.outcomes.size() == 1 && f.outcomes[0].status == expected,
            "zero-frame EOF guessed visibility before the first arranged clip");
      check(f.snapshot(view).last_sequence == 0, "zero-frame EOF created a publication");
    }
  }
}

void transportFailure(Terminal::OutputFailure failure, bool partial = false) {
  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  take(stream.producer.publish(f.image()));
  take(stream.producer.finish());
  f.start();
  f.step();
  f.executor.finish();

  if (partial) {
    f.terminal.chunk = 1;
    f.step();
    check(!f.terminal.pending.empty() && f.snapshot(view).committed_sequence == 0,
          "partial failure fixture did not retain an uncommitted suffix");
  }

  f.terminal.failure = failure;
  const auto result = f.app->step();
  check(!result && f.terminal.closed, "transport failure did not close the failed session");
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::FAILED &&
          f.outcomes[0].source == FrameSourceCause::EOF_REACHED && f.outcomes[0].presentation_error &&
          f.outcomes[0].presentation_error->phase == RasterErrorPhase::FLUSH,
        "transport failure lost its single FAILED presentation observation and phase");
  check(f.snapshot(view).committed_sequence == 0, "failed output acknowledged the final sequence");
  (void)f.app->step();
  check(f.outcomes.size() == 1, "transport failure notified the observer twice");
}

void transportFailures() {
  for (const auto failure : {Terminal::OutputFailure::SUBMIT_ERROR, Terminal::OutputFailure::SUBMIT_THROW,
                             Terminal::OutputFailure::FLUSH_ERROR, Terminal::OutputFailure::FLUSH_THROW,
                             Terminal::OutputFailure::FLUSH_STATUS}) {
    transportFailure(failure);
  }
  transportFailure(Terminal::OutputFailure::FLUSH_ERROR, true);
  transportFailure(Terminal::OutputFailure::FLUSH_THROW, true);
}

void throwingPreparation(bool allocation) {
  class ThrowingScene final : public ApplicationScene {
  public:
    bool allocation{};

    std::expected<void, TreeError> prepare(Application &, CellSize) override {
      if (allocation) {
        throw std::bad_alloc{};
      }
      throw std::runtime_error("scene preparation failed");
    }
  } scene;

  Fixture f;
  auto stream = take(f.resources.makeFrameStream());
  auto view = f.attach(stream.consumer);

  scene.allocation = allocation;
  take(stream.producer.publish(f.image()));
  take(stream.producer.finish());
  take(f.app->start(scene, f.terminal));
  const auto result = f.app->step();

  check(!result && f.terminal.closed, "throwing preparation did not close the failed session");
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::FAILED &&
          f.outcomes[0].presentation_error && f.outcomes[0].presentation_error->phase == RasterErrorPhase::PREPARE,
        "throwing preparation was silently changed to cancellation");
  check(!allocation || f.outcomes[0].presentation_error->kind == RasterErrorKind::ALLOCATION_FAILURE,
        "allocation failure lost its concrete raster classification");
  check(f.snapshot(view).committed_sequence == 0, "failed preparation acknowledged output");
}

void throwingFailureObserverPreservesSiblingFailure(bool preparation) {
  Fixture f;
  auto first = take(f.resources.makeFrameStream());
  auto second = take(f.resources.makeFrameStream());
  auto row = take(f.app->tree().emplace<Row>(f.host));
  std::size_t firstCalls{}, secondCalls{};
  auto firstView =
    take(f.app->canvasView(row, std::move(first.consumer), {true, [&](auto) {
                                                              ++firstCalls;
                                                              throw std::runtime_error("failure observer threw");
                                                            }}));
  auto secondView = take(f.app->canvasView(row, std::move(second.consumer), {true, [&](auto) {
                                                                               ++secondCalls;
                                                                             }}));

  take(first.producer.publish(f.image(1)));
  take(second.producer.publish(f.image(2)));
  take(first.producer.finish());
  take(second.producer.finish());
  f.renderer->reject = preparation;
  f.start();
  f.step();
  f.executor.finish();
  f.terminal.failure = Terminal::OutputFailure::FLUSH_ERROR;
  const auto result = f.app->step();

  check(!result && f.terminal.closed, "failed presentation did not close its session");
  const auto *application = std::get_if<ApplicationFailure>(&result.error().cause);
  check(!application || *application != ApplicationFailure::CALLBACK_FAILED,
        "secondary observer exception replaced the original presentation failure");
  check(firstCalls == 1 && secondCalls == 1, "throwing error observer prevented sibling notification");
  check(f.snapshot(firstView).outcome->status == FramePresentationStatus::FAILED &&
          f.snapshot(secondView).outcome->status == FramePresentationStatus::FAILED,
        "throwing error observer rewrote a sibling failure as cancellation");
}

void fullyOccludedSourceWaitsForStructuralChange() {
  Fixture f;
  auto lower = take(f.resources.makeFrameStream());
  auto upper = take(f.resources.makeFrameStream());
  auto lowerView = f.attach(lower.consumer);
  auto upperView = f.attach(upper.consumer);

  take(lower.producer.publish(f.image(1)));
  take(upper.producer.publish(f.image(2)));
  f.start();
  f.step();
  f.executor.finish();
  f.step();

  const auto admitted = f.executor.accepted;

  for (int frame = 0; frame < 10; ++frame) {
    take(lower.producer.publish(f.image(static_cast<std::uint8_t>(frame + 3))));
    f.step();

    if (f.executor.job) {
      f.executor.finish();
      f.step();
    }
  }

  check(f.executor.accepted == admitted, "fully occluded publications kept preparing unchanged output");
  take(lower.producer.finish());
  f.complete();
  check(f.outcomes.size() == 1 && f.outcomes[0].status == FramePresentationStatus::SKIPPED_NOT_VISIBLE,
        "fully occluded EOF waited for a future visible frame");
  check(f.executor.accepted == admitted, "fully occluded EOF started unnecessary preparation");
  take(f.app->tree().setVisible(upperView, false));
  f.step();

  if (f.executor.job) {
    f.executor.finish();
  }

  f.step();
  check(f.snapshot(lowerView).committed_sequence == 11, "revealed view failed to repaint its retained final image");
  check(f.outcomes.size() == 1, "reveal changed the already stored terminal outcome");
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 2) {
    const std::string_view scenario{argv[1]};

    if (scenario == "--hidden-eof") {
      hiddenEofDoesNotClaimDrain();
    } else if (scenario == "--occluded-publications") {
      fullyOccludedSourceWaitsForStructuralChange();
    } else if (scenario == "--unarranged-eof") {
      zeroEofWaitsForArrangedVisibility();
    } else if (scenario == "--submit-throw") {
      transportFailure(Terminal::OutputFailure::SUBMIT_THROW);
    } else if (scenario == "--flush-throw") {
      transportFailure(Terminal::OutputFailure::FLUSH_THROW, true);
    } else if (scenario == "--prepare-throw") {
      throwingPreparation(false);
    } else if (scenario == "--prepare-allocation") {
      throwingPreparation(true);
    } else if (scenario == "--throwing-error-observer") {
      throwingFailureObserverPreservesSiblingFailure(false);
      throwingFailureObserverPreservesSiblingFailure(true);
    } else {
      return 2;
    }

    return 0;
  }

  boundedImageFit();
  latestAndDrain();
  zeroEofAndLateAttach();
  partialPending();
  hiddenAndRemoval();
  rejectedAttachAndBusyRetry();
  sourceFailureAndCancellation();
  completedJobRetainedAndStructuralInvalidation();
  pendingBThenReadyC();
  streamDeadlineUsesSubmission();
  progressiveOutputDeadlineAndFallback();
  unsupportedOutputKeepsLegacyDeadlines();
  progressiveOutputCannotRenewExpiredBudget();
  sharedImageOcclusion();
  runningCancellationKeepsAdmission();
  preparationFailurePreservesPhase();
  offscreenSourceAndResourceCleanup();
  foreignDomainAttachRollsBackNode();
  terminalCallbackCanReplaceView();
  hostMetadataAdmission();
  rejectedHostedStartRetiresAdmission();
  transportEofWaitsForSourceWithoutSpinning();
  transportEofWaitsForProgressWithoutSpinning();
  resizeDiscardsReadyPreparation();
  hiddenEofDoesNotClaimDrain();
  fullyOccludedSourceWaitsForStructuralChange();
  zeroEofWaitsForArrangedVisibility();
  transportFailures();
  throwingPreparation(false);
  throwingPreparation(true);
  throwingFailureObserverPreservesSiblingFailure(false);
  throwingFailureObserverPreservesSiblingFailure(true);
  std::cout << "canvas stream regressions passed\n";
}
