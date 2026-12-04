// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
#include <portals/ui.hpp>

#include <chrono>
#include <cstdio>
#include <future>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>

namespace {
using namespace portals;
using Clock = std::chrono::steady_clock;
constexpr auto WATCHDOG = std::chrono::seconds(10);
constexpr auto POLL_INTERVAL = std::chrono::microseconds(50);
constexpr std::size_t MAX_TURNS = 100000;

void require(bool condition, const char *message) {
  if (!condition) {
    throw std::runtime_error(message);
  }
}

template <class T, class E> T checked(std::expected<T, E> result) {
  require(result.has_value(), "public API returned an error");

  if constexpr (!std::is_void_v<T>) {
    return std::move(*result);
  }
}

std::shared_ptr<EditableDocument> makeModel(const std::shared_ptr<SourceBudget> &budget, const char *text) {
  auto bytes = std::make_shared<const std::string>(text);
  auto provider = std::make_shared<MemoryDocumentProvider>(bytes);

  return checked(EditableDocument::create(provider, budget));
}

void verify(const std::shared_ptr<EditableDocument> &model, const std::string &expected) {
  auto worker = std::async(std::launch::async, [model, expected] {
    const auto state = checked(model->observe());

    require(state.byteExtent && *state.byteExtent == expected.size(), "unexpected model extent");
    std::string actual(expected.size(), '\0');
    std::size_t done{};
    bool finalEnd{};

    while (done < actual.size()) {
      const auto part = checked(
        model->read({state.version.revision, done}, std::as_writable_bytes(std::span(actual)).subspan(done), {}));

      require(part.bytesRead && part.bytesRead <= actual.size() - done, "invalid model read prefix");
      done += part.bytesRead;
      finalEnd = part.finalEnd;
      require(!finalEnd || done == actual.size(), "premature model EOF");
    }

    require(finalEnd && actual == expected, "unexpected model bytes");
  });

  worker.get();
}

class Host {
public:
  Host() {
    try {
      pool_ = checked(BackgroundPool::create());
      budget_ = checked(SourceBudget::create());
      first_ = makeModel(budget_, "tail");
      second_ = makeModel(budget_, "other");
      app_ = checked(Application::create({.backgroundExecutor = pool_.get()}));
      scene_ = checked(ManagedScene::create(*app_));
      ui::WindowedLineEditConfig config;

      config.result = [this](const WindowedLineEditResult &result) -> std::expected<void, TreeError> {
        if (result.outcome != WindowedLineEditOutcome::APPLIED) {
          commandFailed_ = true;
        }

        return {};
      };
      checked(ui::mount(*scene_, ui::windowedLineEdit(input_, first_, std::move(config))));
      checked(input_.focus());
    } catch (...) {
      shutdown();
      throw;
    }
  }

  ~Host() {
    shutdown();
  }

  bool shutdown() noexcept {
    bool closed = true;

    if (scene_) {
      closed = scene_->close().has_value();
      scene_.reset();
    }

    if (pool_) {
      pool_->requestStop();
      pool_->join();
    }

    app_.reset();
    pool_.reset();

    return closed;
  }

  void pump() {
    pool_->service();
    checked(app_->scheduler().dispatch());
    checked(scene_->afterDispatch(*app_));
    const CellSize size{32, 4};

    checked(scene_->prepare(*app_, size));
    const auto bounds = checked(CellRect::from({}, size));
    std::optional<LayoutSnapshot> layout;

    checked(app_->tree().frame([&] {
      checked(layoutTree(app_->tree(), app_->root(), bounds, bounds));
      layout.emplace(checked(LayoutSnapshot::capture(app_->tree(), app_->root(), LayoutSnapshotProfile::GEOMETRY)));
    }));
    checked(scene_->prepareViews(*app_, *layout));
    checked(scene_->completedLayout(*app_));
  }

  void settle() {
    const auto deadline = Clock::now() + WATCHDOG;

    for (std::size_t turn = 0; turn < MAX_TURNS && Clock::now() < deadline; ++turn) {
      pump();
      const auto current = checked(input_.status());

      require(!commandFailed_, "windowed editor command failed");
      if (!current.preparing && !current.pendingCommands) {
        return;
      }

      std::this_thread::sleep_for(POLL_INTERVAL);
    }

    throw std::runtime_error("windowed editor watchdog expired");
  }

  void event(const InputEvent &event) {
    if (!checked(scene_->input(*app_, event))) {
      require(checked(app_->router().dispatch(event)).status == DispatchStatus::HANDLED, "input was not handled");
    }
  }

  void exercise() {
    settle();
    const auto initial = checked(input_.status());

    require(initial.selection == EditableDocumentSelection{0, 0}, "unexpected initial selection");
    event(TextInputEvent{U'A', {}});
    event(KeyEvent{InputKey::LEFT, {}, {}, KeyAction::PRESS});
    event(TextInputEvent{U'B', {}});
    settle();
    require(checked(input_.status()).selection == EditableDocumentSelection{1, 1}, "typing selection mismatch");
    verify(first_, "BAtail");
    checked(input_.undo());
    settle();
    verify(first_, "Atail");
    checked(input_.redo());
    settle();
    verify(first_, "BAtail");

    const auto edited = checked(input_.status());

    checked(input_.setSelection(edited.version, {5, 3}));
    settle();
    checked(input_.setModel(second_));
    settle();
    require(checked(input_.status()).selection == EditableDocumentSelection{0, 0}, "second model selection mismatch");
    verify(second_, "other");
    checked(input_.setModel(first_));
    settle();
    require(checked(input_.status()).selection == EditableDocumentSelection{5, 3},
            "first model selection not restored");
    verify(first_, "BAtail");
    require(shutdown(), "managed scene close failed");
  }

private:
  std::unique_ptr<BackgroundPool> pool_;
  std::shared_ptr<SourceBudget> budget_;
  std::shared_ptr<EditableDocument> first_, second_;
  std::unique_ptr<Application> app_;
  std::unique_ptr<ManagedScene> scene_;
  ui::Ref<WindowedLineEdit> input_;
  bool commandFailed_{};
};
} // namespace

int main() {
  try {
    Host host;

    host.exercise();
    return 0;
  } catch (const std::exception &error) {
    std::fprintf(stderr, "windowed consumer: %s\n", error.what());
    return 1;
  }
}
