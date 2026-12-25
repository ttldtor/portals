// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0

#include "posix_io.hpp"
#include <portals/application.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <charconv>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#ifdef __APPLE__
#  include <pthread.h>
#endif
#include <fstream>
#include <iostream>
#include <new>
#include <stdexcept>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/wait.h>
#include <termios.h>
#include <thread>
#include <unistd.h>
#include <utility>

thread_local bool fail_native_allocation{};

void *operator new(std::size_t size) {
  if (std::exchange(fail_native_allocation, false)) {
    throw std::bad_alloc();
  }
  if (auto *memory = std::malloc(size ? size : 1)) {
    return memory;
  }

  throw std::bad_alloc();
}

void *operator new[](std::size_t size) {
  return ::operator new(size);
}

void operator delete(void *memory) noexcept {
  std::free(memory);
}

void operator delete[](void *memory) noexcept {
  std::free(memory);
}

void operator delete(void *memory, std::size_t) noexcept {
  std::free(memory);
}

void operator delete[](void *memory, std::size_t) noexcept {
  std::free(memory);
}

#ifdef PORTALS_TEST_WRAP_TERMIOS
int screen_write_failure = 0;
thread_local int motion_write_failure{};
thread_local int precision_write_stage{};
thread_local std::size_t native_write_calls{};
thread_local std::string_view precision_failure_prefix;
thread_local int precision_failure_cut{-1};
thread_local bool precision_failure_tail{};
thread_local bool fail_motion_allocation_after_save{};
// Linker --wrap entry points must retain their externally required names.
extern "C" ssize_t __real_write(int, const void *, std::size_t); // NOLINT(readability-identifier-naming)

extern "C" ssize_t __wrap_write(int fd, const void *bytes, std::size_t count) { // NOLINT(readability-identifier-naming)
  ++native_write_calls;
  const std::string_view output(static_cast<const char *>(bytes), count);

  if (precision_failure_tail) {
    precision_failure_tail = false;
    errno = EIO;

    return -1;
  }

  if (precision_failure_cut >= 0 && output.starts_with(precision_failure_prefix)) {
    const auto prefix = static_cast<std::size_t>(std::exchange(precision_failure_cut, -1));

    if (prefix == 0) {
      errno = EIO;

      return -1;
    }

    precision_failure_tail = true;

    return __real_write(fd, bytes, std::min(prefix, count - 1));
  }

  if (precision_write_stage == 1 && output.starts_with("\x1b[?9;1000;1001;1002;1003l")) {
    precision_write_stage = 2;

    return __real_write(fd, bytes, 1);
  }

  if (precision_write_stage == 2) {
    errno = EAGAIN;

    return -1;
  }
  if (fail_motion_allocation_after_save && output == "\x1b[?9;1000;1001;1002;1003s") {
    fail_motion_allocation_after_save = false;
    fail_native_allocation = true;
  }
  if (motion_write_failure == 1 && output == "\x1b[?1005;1015;1016l\x1b[?1002;1006h") {
    motion_write_failure = 2;

    return __real_write(fd, bytes, count - 1);
  }
  if (motion_write_failure == 2) {
    motion_write_failure = 0;
    errno = EIO;

    return -1;
  }
  if (screen_write_failure == 1 &&
      std::string_view(static_cast<const char *>(bytes), count).starts_with("\x1b[?1049h")) {
    screen_write_failure = 2;

    return __real_write(fd, bytes, count - 1);
  }

  if (screen_write_failure == 3 && std::string_view(static_cast<const char *>(bytes), count)
                                     .ends_with("\x1b"
                                                "7")) {
    screen_write_failure = 4;

    return __real_write(fd, bytes, count - 1);
  }

  if (screen_write_failure == 2 || screen_write_failure == 4) {
    screen_write_failure = 0;
    errno = EIO;

    return -1;
  }

  return __real_write(fd, bytes, count);
}

int termios_calls = 0;
int fail_termios_call = 0;
int second_fail_termios_call = 0;
// Linker --wrap entry points must retain their externally required names.
extern "C" int __real_tcsetattr(int, int, const termios *); // NOLINT(readability-identifier-naming)

extern "C" int __wrap_tcsetattr(int fd, int action, const termios *modes) { // NOLINT(readability-identifier-naming)
  ++termios_calls;

  if (termios_calls == fail_termios_call || termios_calls == second_fail_termios_call) {
    errno = EIO;

    return -1;
  }

  return __real_tcsetattr(fd, action, modes);
}
#endif

namespace {
using namespace portals;
using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
int failures = 0;

void check(bool condition, const char *message) {
  if (!condition) {
    ++failures;
    std::cerr << "FAIL: " << message << '\n';
  }
}

class Descriptor {
public:
  explicit Descriptor(int value = -1) : value_(value) {
  }

  ~Descriptor() {
    reset();
  }

  Descriptor(const Descriptor &) = delete;
  Descriptor &operator=(const Descriptor &) = delete;

  int get() const {
    return value_;
  }

  void reset() {
    if (value_ >= 0) {
      ::close(value_);
      value_ = -1;
    }
  }

private:
  int value_;
};

class Pty {
public:
  Pty() : master(posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK)), slave(openSlave()) {
    if (slave.get() < 0 || tcgetattr(slave.get(), &before) != 0) {
      throw std::runtime_error("PTY allocation/snapshot");
    }

    flags = fcntl(slave.get(), F_GETFL);
#ifdef __APPLE__
    no_sigpipe = fcntl(slave.get(), F_GETNOSIGPIPE);
#endif

    winsize initial{25, 80, 0, 0};

    if (ioctl(slave.get(), TIOCSWINSZ, &initial) != 0) {
      throw std::runtime_error("PTY initial size");
    }
  }

  NativeTerminalHandles handles() const {
    return {slave.get(), slave.get()};
  }

  bool restored() const {
    termios after{};

    if (tcgetattr(slave.get(), &after) != 0) {
      return false;
    }

    return before.c_iflag == after.c_iflag && before.c_oflag == after.c_oflag && before.c_cflag == after.c_cflag &&
           before.c_lflag == after.c_lflag && cfgetispeed(&before) == cfgetispeed(&after) &&
           cfgetospeed(&before) == cfgetospeed(&after) &&
           std::equal(std::begin(before.c_cc), std::end(before.c_cc), std::begin(after.c_cc)) &&
           flags == fcntl(slave.get(), F_GETFL)
#ifdef __APPLE__
           && no_sigpipe == fcntl(slave.get(), F_GETNOSIGPIPE)
#endif
      ;
  }

  Descriptor master;
  Descriptor slave;
  termios before{};
  int flags{};
#ifdef __APPLE__
  int no_sigpipe{};
#endif

private:
  int openSlave() {
    if (master.get() < 0 || grantpt(master.get()) != 0 || unlockpt(master.get()) != 0) {
      return -1;
    }

    const char *name = ptsname(master.get());

    return name ? ::open(name, O_RDWR | O_NOCTTY) : -1;
  }
};

std::string drainOutput(Pty &pty) {
  std::string bytes;
  char buffer[512];

  for (;;) {
    const auto count = ::read(pty.master.get(), buffer, sizeof(buffer));

    if (count <= 0) {
      return bytes;
    }

    bytes.append(buffer, static_cast<std::size_t>(count));
  }
}

constexpr std::string_view ENCODING_REPLIES = "\x1b[?1005;2$y\x1b[?1006;1$y\x1b[?1015;2$y\x1b[?1016;2$y";
// The responder writes this receipt; its jthread joins before the caller observes it.
std::string observedNativeQueries;

std::expected<std::unique_ptr<ApplicationTerminal>, TerminalError>
openMouseTestTerminal(Pty &pty, TerminalOptions options = {}, std::chrono::milliseconds timeout = 100ms,
                      std::string replies = std::string(ENCODING_REPLIES), bool buttonMotion = false,
                      int motionStatus = 2, bool hoverMotion = false,
                      NativeScreenMode screen = NativeScreenMode::MAIN_SCREEN) {
  observedNativeQueries.clear();
  if ((buttonMotion || hoverMotion) && motionStatus >= 0) {
    replies += std::string(hoverMotion ? "\x1b[?1003;" : "\x1b[?1002;") + std::to_string(motionStatus) + "$y";
  }
  std::jthread responder([&] {
    std::string received;
    const auto deadline = Clock::now() + timeout;

    while (Clock::now() < deadline) {
      received += drainOutput(pty);

      if (received.find(hoverMotion    ? "\x1b[?1003$p"
                        : buttonMotion ? "\x1b[?1002$p"
                                       : "\x1b[?1016$p") != std::string::npos) {
        observedNativeQueries = received;
        // Deliberately split replies across native reads; preserve ordinary input.
        for (const char byte : replies) {
          if (::write(pty.master.get(), &byte, 1) != 1) {
            break;
          }

          std::this_thread::yield();
        }

        return;
      }

      std::this_thread::yield();
    }
  });

  if (hoverMotion) {
    return openNativeApplicationTerminal(pty.handles(), options, timeout, true, screen, buttonMotion,
                                         NativePointerOptions{NativePointerPolicy::OFF}, true);
  }

  return buttonMotion ? openNativeApplicationTerminal(pty.handles(), options, timeout, true, screen, true)
                      : openNativeApplicationTerminal(pty.handles(), options, timeout, true, screen);
}

struct PrecisionHost {
  Pty &pty;
  bool resizeSupported, zeroPixels;
  std::string prefix, output;
  std::atomic<bool> ignoreRuntime{}, unknownResize{}, ignoreAllBarriers{}, loseMetricsAtBoundary{};
  std::atomic<bool> permanentTracking{}, permanentSgr{}, missingFreshTracking{}, initialPixels{};
  std::atomic<unsigned> barriers{};
  std::uint32_t oldNonce{};
  std::jthread responder;

  PrecisionHost(Pty &terminal, bool resize = true, bool zero = false, std::string old = {})
      : pty(terminal), resizeSupported(resize), zeroPixels(zero), prefix(std::move(old)),
        responder([this](std::stop_token stop) {
          serve(stop);
        }) {
  }

  void stop() {
    responder.request_stop();
    responder.join();
  }

  void send(std::string_view bytes) {
    for (const char byte : bytes) {
      if (::write(pty.master.get(), &byte, 1) != 1) {
        return;
      }
    }
  }

  void serve(std::stop_token stop) {
    std::string pending;
    bool injected{}, pixels{}, encodingInitialized{};

    while (!stop.stop_requested()) {
      auto bytes = drainOutput(pty);

      output += bytes;
      pending += bytes;

      for (;;) {
        const auto begin = pending.find("\x1b[");

        if (begin == std::string::npos) {
          if (pending.size() > 1) {
            pending.erase(0, pending.size() - 1);
          }

          break;
        }

        std::size_t end = begin + 2;

        while (end < pending.size() && (pending[end] < '@' || pending[end] > '~')) {
          ++end;
        }

        if (end == pending.size()) {
          break;
        }

        const auto command = pending.substr(begin, end - begin + 1);

        pending.erase(0, end + 1);

        if (command.ends_with("$p") && command.starts_with("\x1b[?")) {
          std::uint32_t mode{};
          const auto number = std::string_view(command).substr(3, command.size() - 5);
          const auto [last, error] = std::from_chars(number.data(), number.data() + number.size(), mode);

          if (error != std::errc{} || last != number.data() + number.size()) {
            continue;
          }

          if (!injected) {
            send(prefix);
            injected = true;
          }

          if (mode == 2048 && !resizeSupported) {
            continue;
          }

          if (mode >= 1000000000U) {
            const auto ordinal = ++barriers;

            if (ignoreAllBarriers.load()) {
              continue;
            }

            if (missingFreshTracking.load() && ordinal % 2 == 1) {
              send("\x1b[?1002;2$y");
            }

            if (oldNonce) {
              send("\x1b[?" + std::to_string(oldNonce) + ";0$y");
            } else {
              oldNonce = mode;
            }

            if (ordinal >= 3 && ignoreRuntime.load()) {
              continue;
            }

            if (ordinal == 2 && loseMetricsAtBoundary.load()) {
              send("\x1b[48;25;80;0;0t");
            }

            send("\x1b[?" + std::to_string(mode) + ";0$y");
          } else {
            if (mode == 1002 && missingFreshTracking.load() && barriers.load() >= 1) {
              continue;
            }

            const bool pixelEncoding = pixels || (initialPixels.load() && !encodingInitialized);
            const auto state = mode == 2048 && unknownResize.load()       ? ";0$y"
                               : mode == 1002 && permanentTracking.load() ? ";3$y"
                               : mode == 1006 && permanentSgr.load()      ? ";3$y"
                               : mode == 1006                             ? (pixelEncoding ? ";2$y" : ";1$y")
                               : mode == 1016                             ? (pixelEncoding ? ";1$y" : ";2$y")
                                                                          : ";2$y";

            send("\x1b[?" + std::to_string(mode) + state);
          }
        } else if (command == "\x1b[?2048h") {
          send(zeroPixels ? "\x1b[48;25;80;0;0t" : "\x1b[48;25;80;500;800t");
        } else if (command == "\x1b[?1016h") {
          pixels = true;
          send("\x1b[<0;106;51M");
        } else if (command == "\x1b[?1005;1015;1016l" || command == "\x1b[?1016l") {
          pixels = false;
          encodingInitialized = true;
        }
      }

      std::this_thread::yield();
    }

    output += drainOutput(pty);
  }
};

void managedPrecision() {
  for (const int scenario : {0, 1, 2, 3, 4, 5, 6, 7, 8, 9}) {
    Pty pty;
    PrecisionHost host(pty, scenario != 1, scenario == 2);

    host.unknownResize = scenario == 3;
    host.ignoreAllBarriers = scenario == 4;
    host.loseMetricsAtBoundary = scenario == 5;
    host.permanentTracking = scenario == 6;
    host.missingFreshTracking = scenario == 7;
    host.permanentSgr = scenario == 8;
    NativePointerOptions pointer;

    pointer.ordering = NativeInputOrder::FIFO;
    TerminalOptions limits;

    if (scenario == 9) {
      limits.max_output_bytes = 72;
    }

    auto opened =
      openNativeApplicationTerminal(pty.handles(), limits, 300ms, true, NativeScreenMode::MAIN_SCREEN, true, pointer);

    check(opened.has_value(), "optional precision absence never breaks established ordinary cell setup");

    if (opened) {
      check((*opened)->close().has_value() && pty.restored(), "optional precision setup restores owned native state");
    }

    host.stop();
    check((host.output.find("\x1b[?1016h") != std::string::npos) == (scenario == 0),
          "missing or zero pixel metrics select ordinary cell reporting");
    check(host.output.find("\x1b[?1002;1006h") != std::string::npos,
          "legacy setup remains usable before optional probes");
    if (scenario == 0) {
      check(host.barriers == 2 && host.output.find("\x1b[?2048l") != std::string::npos,
            "startup uses distinct correlated barriers and restores changed resize mode");
    }
  }

  {
    Pty pty;
    PrecisionHost host(pty);
    auto opened = openNativeApplicationTerminal(pty.handles(), {}, 300ms, true, NativeScreenMode::MAIN_SCREEN, true,
                                                NativePointerOptions{});

    check(opened.has_value() && (*opened)->close().has_value(),
          "AUTO with undeclared FIFO remains a successful cell session");
    host.stop();
    check(host.barriers == 0 && host.output.find("\x1b[?2048$p") == std::string::npos &&
            host.output.find("\x1b[?1016h") == std::string::npos,
          "AUTO does not infer host ordering from mode replies or environment");
  }

  for (const int failure : {0, 1, 2}) {
    const bool timeout = failure == 1;
    Pty pty;
    const std::string old = "q\x1b[<0;2;3M\x1b[200~\x1b[?1006;0$y\x1b[?2048;2$y\x1b[201~\xc3\xa9";
    PrecisionHost host(pty, true, false, old);
    NativePointerOptions pointer;

    pointer.ordering = NativeInputOrder::FIFO;
    auto opened =
      openNativeApplicationTerminal(pty.handles(), {}, 100ms, true, NativeScreenMode::MAIN_SCREEN, true, pointer);

    check(opened.has_value(), "paste-aware precision setup accepts real replies following query-shaped paste data");

    if (!opened) {
      host.stop();
      continue;
    }

    auto &terminal = **opened;
    const auto prefix = terminal.read(Clock::now() + 30ms, {});
    const auto boundary = terminal.read(Clock::now() + 30ms, {});
    std::string pixel;
    const auto pixelDeadline = Clock::now() + 30ms;

    while (pixel.size() < std::string_view("\x1b[<0;106;51M").size() && Clock::now() < pixelDeadline) {
      pixel += terminal.read(pixelDeadline, {}).bytes;
    }

    check(prefix.bytes.starts_with(old) && !prefix.coordinate_mode &&
            boundary.coordinate_mode == InputCoordinateMode::PIXEL && pixel == "\x1b[<0;106;51M",
          "retained old mouse/paste/UTF8 precede the explicit new-unit boundary and fresh pixel bytes");
    check(prefix.bytes.find("\x1b[?1006;0$y") != std::string::npos,
          "startup filter never consumes query-shaped bytes inside paste");
    host.ignoreRuntime = timeout;
    host.missingFreshTracking = failure == 2;
#ifdef PORTALS_TEST_WRAP_TERMIOS
    const auto before = native_write_calls;
#endif
    check(terminal.pointerMetrics(false).has_value(), "metric loss requests bounded downgrade");
#ifdef PORTALS_TEST_WRAP_TERMIOS
    check(native_write_calls == before, "metric callback performs no transport writes");
    precision_write_stage = 1;
#endif
    check(terminal.submit("frame").has_value() && !terminal.submit("second"),
          "one owning frame can be deferred behind protocol work");
    std::stop_source stopped;

    stopped.request_stop();
    const auto preStopped = terminal.flush(Clock::now() + 20ms, stopped.get_token());

    check(preStopped.status == TerminalStatus::STOPPED && preStopped.completed == 0 && preStopped.pending == 5,
          "pre-stopped protocol work preserves the owning frame and stop reason");
    const auto partial = terminal.flush(Clock::now() + 2ms, {});

    check(!partial.error && partial.completed == 0 && partial.pending == 5,
          "partial protocol writes never count as completed frame bytes");
#ifdef PORTALS_TEST_WRAP_TERMIOS
    precision_write_stage = 0;
#endif
    const auto waiting = terminal.flush(Clock::now() + 20ms, {});

    check(!waiting.error && waiting.completed == 0 && waiting.pending == 5,
          "frame remains deferred until the correlated barrier completes");
    InputOptions input;

    input.terminal_reports = true;
    auto decoder = *InputDecoder::create(input);
    std::optional<TerminalError> failed;
    bool restored{};
    const auto deadline = Clock::now() + 250ms;

    while (Clock::now() < deadline && !failed && !restored) {
      const auto batch = terminal.read(Clock::now() + 20ms, {});

      if (batch.error) {
        failed = batch.error;
        break;
      }

      std::size_t offset{};

      while (offset < batch.bytes.size()) {
        const auto step = decoder.next(std::string_view(batch.bytes).substr(offset), 0);

        check(step.has_value(), "downgrade decoder accepts owning report stream");
        if (!step) {
          break;
        }
        offset += step->consumed;

        if (step->protocol) {
#ifdef PORTALS_TEST_WRAP_TERMIOS
          const auto writes = native_write_calls;
#endif
          const auto accepted = terminal.protocol(*step->protocol);

          if (!accepted) {
            failed = accepted.error();
          }

          check(accepted.has_value() || failure == 2, "only missing fresh tracking rejects the correlated report");
#ifdef PORTALS_TEST_WRAP_TERMIOS
          check(native_write_calls == writes, "protocol callback performs no blocking output");
#endif
        }
      }

      const auto progress = terminal.flush(Clock::now() + 20ms, {});

      if (progress.error) {
        failed = progress.error;
      } else if (progress.completed) {
        check(progress.completed == 5 && progress.pending == 0, "frame accounting excludes every control byte");
      }

      restored = batch.coordinate_mode == InputCoordinateMode::CELL;
    }

    if (failure != 0) {
      check(failed && failed->kind == TerminalErrorKind::INPUT_PROTOCOL && !restored,
            "stale nonce or stale tracking state cannot satisfy a fresh runtime proof; failure stays typed");
    } else {
      check(restored && !failed, "valid correlated downgrade publishes cell units before fresh input");
    }

    (void)terminal.close();
    check(pty.restored(), "successful and failed downgrade both restore original OS modes");
    host.stop();
    if (failure == 0) {
      check(host.output.find("frame") > host.output.rfind("\x1b[?1002;1006h"),
            "serialized cell restoration precedes the deferred frame");
    }
  }
}

void managedInitialPixels() {
  constexpr std::string_view ENCODING_QUERIES = "\x1b[?1005$p\x1b[?1006$p\x1b[?1015$p\x1b[?1016$p";
  constexpr std::string_view OLD_INPUT = "q\x1b[<0;106;51M\x1b[200~paste\x1b[201~";

  const auto rejected = [&](Pty &pty, PrecisionHost &host, const auto &opened, bool motion) {
    check(!opened && opened.error().kind == TerminalErrorKind::INPUT_PROTOCOL &&
            opened.error().protocol_issue == TerminalProtocolIssue::INITIAL_PIXEL_CONTEXT_UNKNOWN &&
            opened.error().restoration_code == 0 && pty.restored(),
          "known active initial pixels reject every mouse startup with the typed context error and OS cleanup");
    host.stop();

    const auto queries = std::string(ENCODING_QUERIES) + (motion ? "\x1b[?1002$p" : "");

    check(host.output == queries && host.barriers == 0,
          "initial pixel rejection emits only mandatory queries before any encoding/tracking/screen mutation");
  };

  {
    Pty pty;
    PrecisionHost host(pty, true, false, std::string(OLD_INPUT));

    host.initialPixels = true;

    auto opened = openNativeApplicationTerminal(pty.handles(), {}, 200ms, true);

    rejected(pty, host, opened, false);
  }

  for (const auto screen : {NativeScreenMode::MAIN_SCREEN, NativeScreenMode::ALTERNATE_SCREEN}) {
    for (const bool motion : {false, true}) {
      Pty pty;
      PrecisionHost host(pty, true, false, std::string(OLD_INPUT));

      host.initialPixels = true;

      auto opened = motion ? openNativeApplicationTerminal(pty.handles(), {}, 200ms, true, screen, true)
                           : openNativeApplicationTerminal(pty.handles(), {}, 200ms, true, screen);

      rejected(pty, host, opened, motion);

      for (const auto policy : {NativePointerPolicy::OFF, NativePointerPolicy::AUTO}) {
        for (const auto ordering : {NativeInputOrder::UNCONFIRMED, NativeInputOrder::FIFO}) {
          Pty advancedPty;
          PrecisionHost advancedHost(advancedPty, true, false, std::string(OLD_INPUT));

          advancedHost.initialPixels = true;

          NativePointerOptions pointer;

          pointer.policy = policy;
          pointer.ordering = ordering;

          auto advanced =
            openNativeApplicationTerminal(advancedPty.handles(), {}, 200ms, true, screen, motion, pointer);

          rejected(advancedPty, advancedHost, advanced, motion);
        }
      }
    }
  }

  for (const bool motion : {false, true}) {
    Pty pty;
    PrecisionHost host(pty, true, false, std::string(OLD_INPUT));

    host.initialPixels = true;

    NativePointerOptions pointer;

    pointer.ordering = NativeInputOrder::FIFO;

    auto opened =
      openNativeApplicationTerminal(pty.handles(), {}, 200ms, false, NativeScreenMode::MAIN_SCREEN, motion, pointer);

    check(opened.has_value() && !(*opened)->pointerCaptureCapabilities().motion && (*opened)->close().has_value() &&
            pty.restored(),
          "mouse opt-out bypasses initial pixel probing and owns no pointer capability");
    host.stop();
    check(host.output.empty(), "mouse opt-out sends no query, encoding or tracking bytes");
  }

  for (const auto replies : {"\x1b[?1005;3$y\x1b[?1006;2$y\x1b[?1015;2$y\x1b[?1016;1$y",
                             "\x1b[?1005;2$y\x1b[?1006;0$y\x1b[?1015;2$y\x1b[?1016;1$y",
                             "\x1b[?1005;2$y\x1b[?1006;2$y\x1b[?1015;3$y\x1b[?1016;1$y",
                             "\x1b[?1005;2$y\x1b[?1006;2$y\x1b[?1015;2$y\x1b[?1016;3$y"}) {
    Pty pty;
    auto opened = openMouseTestTerminal(pty, {}, 200ms, replies);

    check(!opened && opened.error().kind == TerminalErrorKind::UNSUPPORTED && pty.restored(),
          "mandatory unsupported/permanent encoding errors retain precedence over initial pixel classification");
    check(observedNativeQueries == ENCODING_QUERIES && drainOutput(pty).empty(),
          "unsupported initial modes retain the mandatory query profile without mutation");
  }
}

void precisionWriteFailures() {
#ifdef PORTALS_TEST_WRAP_TERMIOS
  // Every admitted byte prefix of each new mode mutation must retain complete
  // cleanup. No source or unrelated process is modified by these PTY fixtures.
  for (const std::string_view prefix :
       {std::string_view("\x1b[?2048h"), std::string_view("\x1b[?9;1000;1001;1002;1003l"),
        std::string_view("\x1b[?1005;1006;1015l\x1b[?1016h\x1b[?1002h")}) {
    for (std::size_t cut = 0; cut < prefix.size(); ++cut) {
      Pty pty;
      PrecisionHost host(pty);
      NativePointerOptions pointer;

      pointer.ordering = NativeInputOrder::FIFO;
      precision_failure_prefix = prefix;
      precision_failure_cut = static_cast<int>(cut);
      auto opened =
        openNativeApplicationTerminal(pty.handles(), {}, 200ms, true, NativeScreenMode::MAIN_SCREEN, true, pointer);

      check(!opened && opened.error().native_code == EIO && precision_failure_cut == -1,
            "each changed-mode write prefix returns its original failure");
      precision_failure_cut = -1;
      precision_failure_tail = false;
      host.stop();
      check(pty.restored() && host.output.find("\x18\x1b[?2048l") != std::string::npos &&
              host.output.find("\x1b[?9;1000;1001;1002;1003r") != std::string::npos,
            "partial precision startup restores resize, encoding, tracking and OS state");
    }
  }
#endif
}

void managedMouse() {
  Pty pty;
  auto opened = openMouseTestTerminal(pty);

  check(opened.has_value(), "managed terminal opens");

  if (!opened) {
    return;
  }

  const auto startup = drainOutput(pty);

  check(startup.find("\x1b[?1000;1006h") != std::string::npos, "native transport enables SGR button tracking");
  check(startup.find("\x1b[?1002;1006h") == std::string::npos && !(*opened)->pointerCaptureCapabilities().motion,
        "original native overload preserves button-only bytes and default capability");
  check(observedNativeQueries.find("\x1b[?1002$p") == std::string::npos,
        "default native startup retains exactly its original four-mode query profile");
  check(startup.find("s") < startup.find("h"), "mouse modes saved before mutation");
  check((*opened)->submit("pending-frame").has_value(), "managed transport accepts pending frame");
  check((*opened)->close().has_value(), "managed transport closes");

  const auto shutdown = drainOutput(pty);

  check(shutdown.starts_with("pending-frame"), "managed close drains retryable output before restoration");
  check(shutdown.ends_with("r"), "managed close restores saved private modes");
  check(pty.restored(), "managed close restores native OS modes");
  check((*opened)->close().has_value() && drainOutput(pty).empty(), "managed close is idempotent");

  auto invalid = openNativeApplicationTerminal(pty.handles(), {}, 0ms);

  check(!invalid && invalid.error().kind == TerminalErrorKind::INVALID_OPTIONS && pty.restored(),
        "invalid mouse timeout leaves terminal unchanged");

  auto excessive = openNativeApplicationTerminal(pty.handles(), {}, std::chrono::milliseconds::max());

  check(!excessive && excessive.error().kind == TerminalErrorKind::INVALID_OPTIONS && pty.restored(),
        "unrepresentable mouse timeout is rejected before native mutation");

  TerminalOptions small;

  small.max_output_bytes = 1;

  auto rejected = openMouseTestTerminal(pty, small);

  check(!rejected && rejected.error().kind == TerminalErrorKind::OUTPUT_LIMIT && pty.restored(),
        "startup output rejection rolls back OS state");
  check(drainOutput(pty).empty(), "rejected startup emits no incomplete mode sequence");
  Pty restoreLimitPty;
  TerminalOptions limitedCleanup;

  // Queries fit in 40 bytes, but restoring the original modes needs a larger batch.
  limitedCleanup.max_output_bytes = 40;

  auto restoreRejected = openMouseTestTerminal(restoreLimitPty, limitedCleanup);

  check(!restoreRejected && restoreRejected.error().kind == TerminalErrorKind::OUTPUT_LIMIT &&
          restoreLimitPty.restored(),
        "cleanup output limit is rejected before enabling mouse reporting");
  check(drainOutput(restoreLimitPty).empty(), "cleanup preflight emits neither mode save nor mutation");

  {
    auto scoped = openMouseTestTerminal(pty);

    check(scoped.has_value(), "managed scope opens");
    (void)drainOutput(pty);
  }

  check(drainOutput(pty).ends_with("r") && pty.restored(), "managed destructor restores without explicit close");
}

struct HoverCapture {
  std::unique_ptr<Scheduler> scheduler = Scheduler::create().value();
  std::unique_ptr<WidgetTree> tree = WidgetTree::create(*scheduler).value();
  Node<Widget> root = tree->root().value();
  Node<Widget> owner = tree->emplace<Widget>(root).value();
  std::unique_ptr<EventRouter> router = EventRouter::create(*tree).value();
  PointerCapture capture;
  int releases{};
  ActionBinding binding;

  explicit HoverCapture(PointerCaptureCapabilities capabilities) {
    router->setPointerCaptureCapabilities(capabilities).value();

    const auto bounds = CellRect::from({}, {80, 25}).value();
    tree->arrange(root, bounds, bounds).value();
    tree->arrange(owner, CellRect::from({}, {4, 2}).value(), bounds).value();
    binding = router
                ->bind(
                  owner,
                  [&](Widget &, const RoutedEvent &event) {
                    if (const auto *mouse = std::get_if<MouseInputEvent>(&event)) {
                      if (mouse->action == MouseAction::PRESS) {
                        capture = router->capturePointer(owner).value();
                      } else if (mouse->action == MouseAction::RELEASE) {
                        ++releases;
                      }
                    }
                    return EventReply::HANDLED;
                  },
                  false)
                .value();
  }
};

std::optional<MouseInputEvent> readHoverMouse(Pty &pty, ApplicationTerminal &terminal, InputDecoder &decoder,
                                              std::string_view bytes) {
  check(::write(pty.master.get(), bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()),
        "peer injects one physical SGR button transition");
  const auto deadline = Clock::now() + 200ms;

  while (Clock::now() < deadline) {
    auto batch = terminal.read(Clock::now() + 20ms, {});
    check(!batch.coordinate_mode, "tracking-only request emits no coordinate notice");

    if (batch.error) {
      check(false, "tracking-only native read succeeds");
      return {};
    }

    std::size_t offset{};

    while (offset < batch.bytes.size()) {
      auto step = decoder.next(std::string_view(batch.bytes).substr(offset), 0);

      if (!step || !step->consumed) {
        return {};
      }

      offset += step->consumed;

      if (step->event) {
        if (const auto *mouse = std::get_if<MouseInputEvent>(&*step->event)) {
          return *mouse;
        }
      }
    }
  }

  return {};
}

void lateHoverTransitions() {
  for (const bool pixels : {false, true}) {
    Pty pty;
    PrecisionHost host(pty);
    NativePointerOptions pointer;

    pointer.policy = pixels ? NativePointerPolicy::AUTO : NativePointerPolicy::OFF;
    pointer.ordering = NativeInputOrder::FIFO;
    auto opened =
      openNativeApplicationTerminal(pty.handles(), {}, 300ms, true, NativeScreenMode::MAIN_SCREEN, true, pointer);
    check(opened.has_value(), "late-hover fixture opens in its initial encoding");

    if (!opened) {
      host.stop();
      continue;
    }

    auto &terminal = **opened;
    check(terminal.terminalReports() == pixels, "fixture negotiated the requested initial cell or pixel encoding");
    for (int batch = 0; batch < 8; ++batch) {
      if (terminal.read(Clock::now() + 1ms, {}).status == TerminalStatus::DEADLINE) {
        break;
      }
    }

    InputOptions limits;
    limits.max_digits = 4;
    limits.max_parameters = 3;
    limits.max_sequence_bytes = 16;
    auto decoder = InputDecoder::create(limits).value();

    if (pixels) {
      decoder.setPointerContext({InputCoordinateMode::PIXEL, 80, 25, 800, 500, 1});
    }

    HoverCapture held(terminal.pointerCaptureCapabilities());
    auto press = readHoverMouse(pty, terminal, decoder, "\x1b[<0;1;1M");
    check(press.has_value(), "native held-button press survives narrow decoder limits");

    if (press) {
      held.router->dispatch(*press).value();
    }

    check(held.router->pointerCapture().value() == held.owner, "press owns capture before late hover");
    terminal.submit("before-hover").value();
    check(terminal.flush(Clock::now() + 100ms, {}).completed == std::string_view("before-hover").size(),
          "old frame is complete before tracking control");
#ifdef PORTALS_TEST_WRAP_TERMIOS
    const auto writes = native_write_calls;
#endif
    auto accepted = terminal.enableHoverMotion();
    check(accepted && *accepted, "late hover accepts one ordered tracking-only request");
#ifdef PORTALS_TEST_WRAP_TERMIOS
    check(native_write_calls == writes, "late hover request performs no synchronous output");
#endif
    terminal.submit("after-hover").value();
    auto release = readHoverMouse(pty, terminal, decoder, "\x1b[<0;99;99m");

    if (release) {
      held.router->dispatch(*release).value();
    }

    check(release && held.releases == 1 && held.router->pointerCapture().value() == Node<Widget>{},
          "physical release still reaches and ends held capture outside its owner");
    auto flushed = terminal.flush(Clock::now() + 100ms, {});
    check(!flushed.error && flushed.completed == std::string_view("after-hover").size() && flushed.pending == 0,
          "control bytes stay outside deferred frame accounting");
    check(terminal.close().has_value() && pty.restored(), "late hover restores original native session");
    host.stop();

    const auto begin = host.output.find("before-hover");
    const auto after = host.output.find("after-hover", begin);
    const auto control = begin == std::string::npos || after == std::string::npos
                           ? std::string_view{}
                           : std::string_view(host.output)
                               .substr(begin + std::string_view("before-hover").size(),
                                       after - begin - std::string_view("before-hover").size());
    check(control == "\x1b[?1003h", "late hover changes only tracking, without queries or encoding reset");
    check(host.output.find("\x1b[?9;1000;1001;1002;1003r") != std::string::npos,
          "late hover restores the initially saved tracking batch");
  }
}

void managedHoverMotion() {
  Pty pty;
  auto opened = openMouseTestTerminal(pty, {}, 100ms, std::string(ENCODING_REPLIES), false, 2, true);

  check(opened.has_value(), "hover native transport opens");

  if (!opened) {
    return;
  }

  const auto startup = drainOutput(pty);

  check(observedNativeQueries.find("\x1b[?1003$p") != std::string::npos &&
          observedNativeQueries.find("\x1b[?1002$p") == std::string::npos,
        "hover queries its selected tracking mode");
  check(startup.find("\x1b[?1003;1006h") != std::string::npos && startup.find("\x1b[?1002;1006h") == std::string::npos,
        "hover enables unbuttoned SGR motion");
  check((*opened)->close().has_value(), "hover closes");
  check(drainOutput(pty).find("\x1b[?9;1000;1001;1002;1003r") != std::string::npos && pty.restored(),
        "hover restores all tracking and native modes");

  auto disabled = openNativeApplicationTerminal(pty.handles(), {}, 100ms, false, NativeScreenMode::MAIN_SCREEN, false,
                                                NativePointerOptions{NativePointerPolicy::OFF}, true);

  check(disabled.has_value() && drainOutput(pty).empty(), "mouse opt-out overrides hover without protocol changes");

  if (disabled) {
    check((*disabled)->close().has_value() && pty.restored(), "hover opt-out restores native modes");
  }
}

void managedHoverPrecision() {
  Pty pty;
  PrecisionHost host(pty);
  NativePointerOptions pointer;

  pointer.ordering = NativeInputOrder::FIFO;

  auto opened =
    openNativeApplicationTerminal(pty.handles(), {}, 300ms, true, NativeScreenMode::MAIN_SCREEN, false, pointer, true);

  check(opened.has_value(), "hover supports optional precise coordinates");

  if (opened) {
    check((*opened)->close().has_value() && pty.restored(), "precise hover restores native state");
  }

  host.stop();

  check(host.output.find("\x1b[?1003;1006h") != std::string::npos &&
          host.output.find("\x1b[?1016h\x1b[?1003h") != std::string::npos,
        "cell and precise hover keep all-motion tracking");
  check(host.output.find("\x1b[?9;1000;1001;1002;1003r") != std::string::npos,
        "precise hover restores saved tracking modes");
}

void managedButtonMotion() {
  Pty pty;
  auto opened = openMouseTestTerminal(pty, {}, 100ms, std::string(ENCODING_REPLIES), true);

  check(opened.has_value(), "button-motion native transport opens");
  if (!opened) {
    return;
  }
  const auto startup = drainOutput(pty);
  const auto capabilities = (*opened)->pointerCaptureCapabilities();

  check(startup.find("\x1b[?1002;1006h") != std::string::npos && startup.find("\x1b[?1000;1006h") == std::string::npos,
        "opt-in session enables SGR button motion instead of the old tracking profile");
  check(capabilities.motion && capabilities.release && capabilities.motionButtonIdentity,
        "successful setup admits reliable drag motion and release");
  check((*opened)->close().has_value(), "button-motion session closes");

  const auto shutdown = drainOutput(pty);

  check(shutdown.find("\x1b[?9;1000;1001;1002;1003r") != std::string::npos && pty.restored(),
        "button-motion session restores tracking and native modes");
  check(!(*opened)->pointerCaptureCapabilities().motion && (*opened)->close().has_value() && drainOutput(pty).empty(),
        "close revokes drag capability and remains idempotent");

  auto disabled = openNativeApplicationTerminal(pty.handles(), {}, 100ms, false, NativeScreenMode::MAIN_SCREEN, true);

  check(disabled.has_value() && !(*disabled)->pointerCaptureCapabilities().motion && drainOutput(pty).empty(),
        "explicit mouse opt-out overrides the button-motion requirement without protocol bytes");
  if (disabled) {
    check((*disabled)->close().has_value() && pty.restored(), "mouse opt-out restores native modes");
  }

  auto failed = openMouseTestTerminal(pty, {}, 100ms, "\x1b[?1005;2$y\x1b[?1006;0$y\x1b[?1015;2$y\x1b[?1016;2$y", true);

  check(!failed && failed.error().kind == TerminalErrorKind::UNSUPPORTED && pty.restored(),
        "unsupported motion setup retains typed failure and restores native modes");
  check(drainOutput(pty).find("\x1b[?1002;1006h") == std::string::npos,
        "failed setup never enables the motion profile");
}

void confirmedButtonMotion() {
  for (const int status : {1, 2, 3}) {
    Pty pty;
    TerminalOptions options;
    options.max_input_bytes = 2;

    auto opened = openMouseTestTerminal(pty, options, 100ms, "q" + std::string(ENCODING_REPLIES) + "r", true, status);

    check(opened.has_value(), "confirmed supported motion states admit startup");
    if (!opened) {
      continue;
    }
    const auto input = (*opened)->read(Clock::now() + 100ms, {});

    check(input.bytes == "qr", "fragmented opt-in reply is consumed while ordinary startup input is preserved");
    check((*opened)->pointerCaptureCapabilities().motion && (*opened)->close().has_value() && pty.restored(),
          "confirmed motion session restores native state");
  }
  for (const int status : {0, 4, -1, 5}) {
    Pty pty;

    auto denied = openMouseTestTerminal(pty, {}, 100ms, std::string(ENCODING_REPLIES), true, status);
    const auto unsupported = status == 0 || status == 4;

    check(!denied && denied.error().kind == (unsupported ? TerminalErrorKind::UNSUPPORTED : TerminalErrorKind::SYSTEM),
          "unsupported or missing/malformed motion confirmation remains a typed startup failure");
    check(unsupported || (!denied && denied.error().native_code == ETIMEDOUT),
          "missing/malformed motion reply consumes only the existing startup deadline");

    const auto bytes = drainOutput(pty);

    check(observedNativeQueries.find("\x1b[?1002$p") != std::string::npos,
          "opt-in setup actually queries motion support before admitting a capability");
    check(bytes.find("\x1b[?1002;1006h") == std::string::npos,
          "unconfirmed motion cannot enable button-motion tracking");
    check(pty.restored(), "unconfirmed motion startup releases native mode ownership");
  }
#ifdef PORTALS_TEST_WRAP_TERMIOS
  {
    Pty pty;
    motion_write_failure = 1;

    const auto denied = openMouseTestTerminal(pty, {}, 100ms, std::string(ENCODING_REPLIES), true);

    check(!denied && denied.error().native_code == EIO && motion_write_failure == 0 && pty.restored(),
          "partial motion-mode setup preserves I/O failure and restores OS modes");
    check(drainOutput(pty).find("\x18\x1b[?1005l") != std::string::npos,
          "partial motion setup is cancelled before the encoding/tracking restoration batch");
  }
  {
    Pty pty;
    bool caught{};
    fail_motion_allocation_after_save = true;
    try {
      (void)openMouseTestTerminal(pty, {}, 100ms, std::string(ENCODING_REPLIES), true);
    } catch (const std::bad_alloc &) {
      caught = true;
    }
    fail_motion_allocation_after_save = false;
    fail_native_allocation = false;
    check(caught && pty.restored(), "motion setup allocation failure unwinds native session ownership");
    check(drainOutput(pty).find("\x1b[?9;1000;1001;1002;1003r") != std::string::npos,
          "allocation failure after tracking save runs the prebuilt restoration batch");
  }
#endif
}

void managedMouseQueries() {
  Pty pty;
  TerminalOptions options;

  options.max_input_bytes = 32;

  const std::string mixed = "before\x1b[?1005;2$ybetween\x1b[?1006;1$y\x1b[?777;2$y\x1b[?1015;2$y\x1b[?1016;2$yafter";
  auto opened = openMouseTestTerminal(pty, options, 100ms, mixed);

  check(opened.has_value(), "small read cap permits mixed chunked replies and input");

  if (opened) {
    std::string retained;

    for (int attempt = 0; attempt < 3 && retained.size() < 29; ++attempt) {
      retained += (*opened)->read(Clock::now() + 50ms, {}).bytes;
    }

    check(retained == "beforebetween\x1b[?777;2$yafter",
          "startup preserves non-query input and unknown replies in order");
    check((*opened)->close().has_value() && pty.restored(), "mixed startup fixture restores");
  }

  (void)drainOutput(pty);

  Pty overflowPty;
  auto overflow =
    openMouseTestTerminal(overflowPty, options, 100ms, std::string(33, 'x') + std::string(ENCODING_REPLIES));

  check(!overflow && overflow.error().kind == TerminalErrorKind::INPUT_LIMIT && overflowPty.restored(),
        "startup retained input limit fails before mode mutation");

  Pty unsupportedPty;
  auto unsupported =
    openMouseTestTerminal(unsupportedPty, {}, 100ms, "\x1b[?1005;2$y\x1b[?1006;0$y\x1b[?1015;0$y\x1b[?1016;0$y");

  check(!unsupported && unsupported.error().kind == TerminalErrorKind::UNSUPPORTED && unsupportedPty.restored(),
        "unrecognized SGR query fails without assuming mouse modes disabled");

  Pty missingPty;
  auto missing = openNativeApplicationTerminal(missingPty.handles(), {}, 15ms);

  check(!missing && missing.error().native_code == ETIMEDOUT && missingPty.restored(),
        "missing query replies have a deadline");

  Pty optedOutPty;
  auto optedOut = openNativeApplicationTerminal(optedOutPty.handles(), {}, 15ms, false, NativeScreenMode::MAIN_SCREEN);

  check(optedOut.has_value() && drainOutput(optedOutPty).empty(), "mouse opt-out requires no query or setup I/O");

  if (optedOut) {
    check((*optedOut)->close().has_value() && drainOutput(optedOutPty).empty() && optedOutPty.restored(),
          "mouse opt-out performs native OS cleanup only");
  }
}

void managedMouseFailures() {
  Pty pty;
  auto opened = openMouseTestTerminal(pty, {}, 100ms);

  check(opened.has_value(), "managed deadline fixture opens");

  if (!opened) {
    return;
  }

  (void)drainOutput(pty);

  std::string pressure(1024 * 1024, 'x');

  check((*opened)->submit(std::move(pressure)).has_value(), "managed fixture retains output pressure");

  const auto partial = (*opened)->flush(Clock::now() + 5ms, {});

  check(partial.status == TerminalStatus::DEADLINE && partial.completed > 0 && partial.pending > 0,
        "managed fixture observes actual partial native writes");

  const auto begin = Clock::now();
  const auto closed = (*opened)->close();

  check(!closed && closed.error().native_code == ETIMEDOUT, "blocked shutdown reports restoration deadline");
  check(Clock::now() - begin < 500ms && pty.restored(), "blocked shutdown stays bounded and still restores OS state");
  check((*opened)->close().has_value(), "failed managed close still releases ownership");
  (void)drainOutput(pty);

  auto failed = openMouseTestTerminal(pty, {}, 100ms);

  check(failed.has_value(), "managed I/O failure fixture opens");

  if (failed) {
    pty.master.reset();

    const auto error = (*failed)->close();

    check(!error && error.error().kind == TerminalErrorKind::SYSTEM, "broken terminal restoration remains an error");
    check(!(*failed)->size() && (*failed)->size().error().kind == TerminalErrorKind::CLOSED,
          "managed I/O failure still closes native session");
  }
}

void managedScreen() {
  Pty pty;
  auto terminal = openNativeApplicationTerminal(pty.handles(), {}, 100ms, false);

  check(terminal.has_value(), "screen transport opens without mouse queries");

  if (!terminal) {
    return;
  }

  const auto startup = drainOutput(pty);

  check(startup.find("\x1b[?1049h") != std::string::npos && startup.find("\x1b[?25s") < startup.find("1049h"),
        "alternate screen is entered after confirmed cursor visibility save");
  check((*terminal)->submit("pending-screen-frame").has_value(), "screen frame accepted before close");
  check((*terminal)->close().has_value() && pty.restored(), "screen close restores original OS state");

  const auto shutdown = drainOutput(pty);

  check(shutdown.starts_with("pending-screen-frame") && shutdown.find("\x1b[?1049l") != std::string::npos &&
          shutdown.ends_with("\x1b[?1049l\x1b[?25r"),
        "close drains frame then restores screen/cursor/rendition/visibility");
  check((*terminal)->close().has_value() && drainOutput(pty).empty(), "screen close is idempotent");

  {
    auto scoped = openNativeApplicationTerminal(pty.handles(), {}, 100ms, false);

    check(scoped.has_value(), "screen destructor fixture opens");
    (void)drainOutput(pty);
  }

  check(drainOutput(pty).find("\x1b[?1049l") != std::string::npos && pty.restored(),
        "screen destructor restores without explicit close");

  auto direct = openNativeApplicationTerminal(pty.handles(), {}, 100ms, false, NativeScreenMode::MAIN_SCREEN);

  check(direct.has_value() && drainOutput(pty).empty(), "MAIN opt-out emits no screen setup");
  check((*direct)->close().has_value() && drainOutput(pty).empty() && pty.restored(),
        "MAIN opt-out emits no screen cleanup");

  TerminalOptions small;

  small.max_output_bytes = 1;

  auto rejected = openNativeApplicationTerminal(pty.handles(), small, 100ms, false);

  check(!rejected && rejected.error().kind == TerminalErrorKind::OUTPUT_LIMIT && pty.restored() &&
          drainOutput(pty).empty(),
        "screen cleanup capacity rejected before native mutation");

#ifdef PORTALS_TEST_WRAP_TERMIOS
  screen_write_failure = 1;

  auto partial = openNativeApplicationTerminal(pty.handles(), {}, 100ms, false);

  check(!partial && partial.error().kind == TerminalErrorKind::SYSTEM && partial.error().native_code == EIO,
        "partial alternate-screen entry remains a startup error");

  const auto rollback = drainOutput(pty);

  check(rollback.find("\x1b[?1049\x18") != std::string::npos && rollback.find("\x1b[?1049l") != std::string::npos &&
          pty.restored(),
        "partial entry aborts the incomplete sequence and attempts screen rollback");
#endif

  auto broken = openNativeApplicationTerminal(pty.handles(), {}, 100ms, false);

  check(broken.has_value(), "broken screen cleanup fixture opens");
  pty.master.reset();

  const auto failed = (*broken)->close();

  check(!failed && !(*broken)->size() && (*broken)->close().has_value(),
        "failed screen restoration is reported and closes the session");
}

void managedSynchronizedCleanup() {
  constexpr std::string_view BEGIN = "\x1b[?2026h";
  constexpr std::string_view RESET = "\x18\x1b[?2026l";

  for (const auto screen : {NativeScreenMode::MAIN_SCREEN, NativeScreenMode::ALTERNATE_SCREEN}) {
    Pty pty;
    TerminalOptions options;

    options.own_synchronized_output = true;

    auto terminal = openNativeApplicationTerminal(pty.handles(), options, 100ms, false, screen);

    check(terminal.has_value(), "synchronized cleanup fixture opens without mouse ownership");

    if (!terminal) {
      continue;
    }

    (void)drainOutput(pty);
    check((*terminal)->submit(std::string(BEGIN) + "\x1bPpartial").has_value(),
          "synchronized partial protocol batch admitted before close");
    check((*terminal)->close().has_value() && pty.restored(), "synchronized close restores OS state");

    const auto shutdown = drainOutput(pty);
    const auto reset = shutdown.find(RESET);

    check(shutdown.starts_with(BEGIN) && reset != std::string::npos &&
            shutdown.find(RESET, reset + RESET.size()) == std::string::npos,
          "synchronized close drains then cancels and resets exactly once");
    check(screen != NativeScreenMode::ALTERNATE_SCREEN || reset < shutdown.find("\x1b[?1049l"),
          "synchronized close did not reset the update before screen restoration");
    check((*terminal)->close().has_value() && drainOutput(pty).empty(), "synchronized native close is idempotent");

    auto mouse = openMouseTestTerminal(pty, options, 100ms, std::string(ENCODING_REPLIES), false, 2, false, screen);

    check(mouse.has_value(), "synchronized mouse cleanup fixture opens");

    if (mouse) {
      (void)drainOutput(pty);
      check((*mouse)->close().has_value() && pty.restored(), "synchronized mouse cleanup restores OS state");

      const auto mouse_cleanup = drainOutput(pty);
      const auto tracking_reset = mouse_cleanup.find("\x1b[?9;1000;1001;1002;1003r");

      check(mouse_cleanup.starts_with(RESET) && mouse_cleanup.find(RESET, RESET.size()) == std::string::npos &&
              tracking_reset != std::string::npos && tracking_reset >= RESET.size(),
            "synchronized mouse/screen cleanup did not compose exactly one leading reset");
    }
  }

  Pty pty;
  TerminalOptions small;

  small.own_synchronized_output = true;
  small.max_output_bytes = RESET.size() - 1;

  const auto rejected =
    openNativeApplicationTerminal(pty.handles(), small, 100ms, false, NativeScreenMode::MAIN_SCREEN);

  check(!rejected && rejected.error().kind == TerminalErrorKind::OUTPUT_LIMIT && pty.restored() &&
          drainOutput(pty).empty(),
        "synchronized cleanup capacity is rejected before native mutation");

  if (rejected) {
    (void)(*rejected)->close();
  }

#ifdef PORTALS_TEST_WRAP_TERMIOS
  TerminalOptions options;

  options.own_synchronized_output = true;

  auto pending = openNativeApplicationTerminal(pty.handles(), options, 100ms, false, NativeScreenMode::MAIN_SCREEN);

  check(pending.has_value(), "synchronized failed-drain fixture opens");

  if (pending) {
    precision_failure_prefix = BEGIN;
    precision_failure_cut = static_cast<int>(BEGIN.size() + 2);

    check((*pending)->submit(std::string(BEGIN) + "\x1bPdiscarded-suffix").has_value(),
          "synchronized failed-drain batch admitted");

    const auto closed = (*pending)->close();
    const auto cleanup = drainOutput(pty);

    check(!closed && closed.error().native_code == EIO && cleanup.ends_with(RESET) &&
            cleanup.find("discarded-suffix") == std::string::npos && pty.restored(),
          "synchronized failed drain did not preserve error and replace its suffix with reset");
    check((*pending)->close().has_value(), "failed synchronized close released native ownership");
  }

  precision_failure_cut = -1;
  precision_failure_tail = false;

  screen_write_failure = 1;

  const auto partial = openNativeApplicationTerminal(pty.handles(), options, 100ms, false);

  check(!partial && partial.error().kind == TerminalErrorKind::SYSTEM && partial.error().native_code == EIO,
        "synchronized partial screen entry retains startup error");

  const auto rollback = drainOutput(pty);

  check(rollback.find(RESET) != std::string::npos && rollback.find(RESET) < rollback.find("\x1b[?1049l") &&
          pty.restored(),
        "synchronized partial startup attempts reset before screen rollback");
#endif
}

void sessions() {
  Pty pty;
  TerminalOptions options;

  options.max_input_bytes = 2;
  options.max_output_bytes = 8;
  options.wait_cadence = 2ms;
  {
    auto opened = TerminalSession::open(pty.handles(), options);

    check(opened.has_value(), "open shared input/output descriptor");

    if (!opened) {
      return;
    }

    auto session = std::move(*opened);

    check(!opened->size() && opened->read(Clock::now()).error->kind == TerminalErrorKind::CLOSED,
          "moved-from session closed");

    termios raw{};

    tcgetattr(pty.slave.get(), &raw);
    check((raw.c_lflag & (ICANON | ECHO | ISIG | IEXTEN)) == 0 && (raw.c_oflag & OPOST) == 0 &&
            (fcntl(pty.slave.get(), F_GETFL) & O_NONBLOCK) != 0,
          "raw and nonblocking modes");
    check(session.size().has_value() && *session.size() == CellSize{80, 25}, "initial cell size");
    check(::write(pty.master.get(), "abc", 3) == 3, "inject raw bytes");

    auto first = session.read(Clock::now() + 1s);
    auto second = session.read(Clock::now() + 1s);

    check(first.bytes == "ab" && second.bytes == "c" && first.events.empty(), "bounded owning raw input");

    winsize resized{31, 91, 0, 0};

    check(ioctl(pty.master.get(), TIOCSWINSZ, &resized) == 0, "resize PTY");

    auto resize = session.read(Clock::now() + 1s);

    check(resize.resized == CellSize{91, 31} && resize.status == TerminalStatus::PROGRESS, "owner resize event");

    const auto start = Clock::now();

    check(session.read(start + 5ms).status == TerminalStatus::DEADLINE, "read deadline");
    check(Clock::now() - start < 500ms, "bounded empty-input wait");

    std::stop_source stopped;

    stopped.request_stop();
    check(session.read(Clock::now() + 1s, stopped.get_token()).status == TerminalStatus::STOPPED, "read cancellation");
    check(!session.submit("123456789") && session.pendingBytes() == 0, "bounded output rejection");
    check(session.submit("hello\n").has_value(), "submit owned output");
    check(!session.submit("x") && session.pendingBytes() == 6, "one pending batch only");

    auto timeout = session.flush(Clock::now());

    check(timeout.status == TerminalStatus::DEADLINE && timeout.completed == 0 && timeout.pending == 6,
          "deadline preserves output");

    auto stop = session.flush(Clock::now() + 1s, stopped.get_token());

    check(stop.status == TerminalStatus::STOPPED && stop.pending == 6, "stop preserves output");

    auto written = session.flush(Clock::now() + 1s);

    check(written.status == TerminalStatus::PROGRESS && written.completed == 6 && written.pending == 0,
          "honest completed-byte count");

    char output[16]{};

    check(::read(pty.master.get(), output, sizeof(output)) == 6 && std::string_view(output, 6) == "hello\n",
          "no output postprocessing");
    check(session.submit("discard").has_value(), "pending output before close");
    check(session.close().has_value() && session.close().has_value(), "explicit close idempotent");
    check(::read(pty.master.get(), output, sizeof(output)) == -1 && errno == EAGAIN,
          "close discards pending output without flushing");
    check(!session.submit("x") && !session.size(), "closed calls rejected");
    check(first.bytes == "ab", "earlier owning input survives close");
  }

  check(pty.restored(), "all original modes/flags restored after shared-fd close");

  try {
    auto session = TerminalSession::open(pty.handles());

    if (!session) {
      throw std::runtime_error("open");
    }

    throw std::runtime_error("caught application error");
  } catch (const std::runtime_error &) {
  }

  check(pty.restored(), "RAII restores after caught exception");

  Pty other;

  {
    auto first = TerminalSession::open(pty.handles());
    auto second = TerminalSession::open(other.handles());

    check(first.has_value() && second.has_value(), "two independent terminals");

    if (first && second) {
      *first = std::move(*second);
      check(pty.restored(), "move assignment restores old owner");
    }
  }

  check(other.restored(), "move assignment owns replacement");

  TerminalOptions invalid;

  invalid.wait_cadence = 0ms;
  check(!TerminalSession::open(pty.handles(), invalid), "invalid cadence rejected before mutation");
  check(pty.restored(), "invalid open leaves modes alone");

#ifdef PORTALS_TEST_WRAP_TERMIOS
  termios_calls = 0;
  fail_termios_call = 2;

  auto failed = TerminalSession::open(pty.handles());

  fail_termios_call = 0;
  check(!failed && failed.error().native_code == EIO && failed.error().restoration_code == 0,
        "partial acquisition exposes original error");
  check(pty.restored() && termios_calls == 4, "partial acquisition restores both independent states");

  termios_calls = 0;
  fail_termios_call = 2;
  second_fail_termios_call = 3;
  failed = TerminalSession::open(pty.handles());
  fail_termios_call = 0;
  second_fail_termios_call = 0;
  check(!failed && failed.error().native_code == EIO && failed.error().restoration_code == EIO,
        "open distinguishes acquisition and rollback errors");
  check(pty.restored() && termios_calls == 4, "rollback failure still attempts the other shared state");

  auto session = TerminalSession::open({pty.slave.get(), other.slave.get()});

  termios_calls = 0;
  fail_termios_call = 1;

  auto closed = session->close();

  fail_termios_call = 0;
  check(!closed && closed.error().native_code == EIO, "explicit close reports restore error");
  check(termios_calls == 2 && other.restored() && fcntl(pty.slave.get(), F_GETFL) == pty.flags,
        "restore failure still restores other terminal and both descriptor flags");
  tcsetattr(pty.slave.get(), TCSANOW, &pty.before);
#endif
}

struct Script {
  TerminalDeadline current{};
  std::string written;
  int writes{};
  int polls{};
  int reads{};
  std::vector<int> timeouts;
} script;

TerminalDeadline scriptedNow() {
  return script.current;
}

int scriptedPoll(pollfd *, nfds_t, int timeout) {
  script.timeouts.push_back(timeout);
  ++script.polls;
  script.current += 3ms;
  errno = EINTR;

  return -1;
}

ssize_t scriptedWrite(int, const void *bytes, std::size_t count) {
  ++script.writes;

  if (script.writes == 1) {
    const auto size = std::min<std::size_t>(2, count);

    script.written.append(static_cast<const char *>(bytes), size);

    return static_cast<ssize_t>(size);
  }

  errno = script.writes == 2 ? EINTR : EAGAIN;

  return -1;
}

ssize_t successWrite(int, const void *bytes, std::size_t count) {
  script.written.append(static_cast<const char *>(bytes), count);

  return static_cast<ssize_t>(count);
}

ssize_t scriptedRead(int, void *bytes, std::size_t count) {
  if (++script.reads < 3) {
    script.current += 1ms;
    errno = EINTR;

    return -1;
  }

  if (count) {
    static_cast<char *>(bytes)[0] = 'x';
  }

  return count ? 1 : 0;
}

std::expected<NativeRasterTerminal, TerminalError> openRasterTestTerminal(Pty &pty, std::string replies,
                                                                          NativeRasterProbeOptions raster = {},
                                                                          TerminalOptions options = {},
                                                                          std::string *queries = nullptr) {
  std::jthread responder([&] {
    std::string received;
    const auto deadline = Clock::now() + 300ms;

    while (Clock::now() < deadline) {
      received += drainOutput(pty);

      if (received.find("\x1b[?80$p") != std::string::npos) {
        if (queries) {
          *queries = received;
        }

        for (const char byte : replies) {
          if (::write(pty.master.get(), &byte, 1) != 1) {
            break;
          }

          std::this_thread::yield();
        }

        return;
      }

      std::this_thread::yield();
    }
  });

  raster.query_timeout = 200ms;

  return openNativeRasterApplicationTerminal(pty.handles(), options, raster, 200ms, false,
                                             NativeScreenMode::MAIN_SCREEN);
}

void managedRasterGeometry() {
  constexpr std::string_view CELL_REPORT = "\x1b[6;20;10t";
  constexpr std::string_view DEVICE_REPORT = "\x1b[?62;1;4;6c";
  const std::string user = "before\x1b[Z\x1b[<0;3;2Mafter";

  for (const int mode : {1, 2, 3}) {
    Pty pty;
    std::string queries;
    const auto replies =
      user + std::string(CELL_REPORT) + std::string(DEVICE_REPORT) + "\x1b[?80;" + std::to_string(mode) + "$y";
    auto opened = openRasterTestTerminal(pty, replies, {}, {}, &queries);

    check(opened.has_value(), "raster startup accepts reported graphics metrics and usable DECSDM states");

    if (!opened) {
      continue;
    }

    check(queries == "\x1b[16t\x1b[c\x1b[?80$p", "raster queries are explicit and share one bounded output owner");
    check(opened->capabilities.status == TerminalStatus::PROGRESS && opened->capabilities.sixel &&
            opened->capabilities.screen_origin && !opened->capabilities.geometry_overridden &&
            opened->capabilities.units_per_cell == TerminalGraphicsCellSize{10, 20} &&
            opened->capabilities.viewport == CellSize{80, 25},
          "CSI 16 t reports the 10x20 graphics grid without consulting physical font metrics");

    const auto retained = opened->terminal->read(Clock::now() + 20ms, {});

    check(retained.bytes == user && opened->terminal->terminalReports(),
          "geometry/support/mode replies are removed while Shift-Tab and mouse bytes remain in order");
    check(opened->terminal->close().has_value() && pty.restored(), "raster close restores native terminal state");

    const auto output = drainOutput(pty);

    check(mode == 2 ? output == "\x1b[?80h\x18\x1b[?80l" : output.empty(),
          "only reset DECSDM is changed, and its exact original state is restored");
  }

  for (const int mode : {0, 4}) {
    Pty pty;
    auto opened = openRasterTestTerminal(pty, std::string(CELL_REPORT) + std::string(DEVICE_REPORT) + "\x1b[?80;" +
                                                std::to_string(mode) + "$y");

    check(!opened && opened.error().kind == TerminalErrorKind::UNSUPPORTED && pty.restored(),
          "unknown or permanently reset DECSDM cannot qualify screen-origin graphics");
    check(drainOutput(pty).empty(), "unsupported DECSDM is never set speculatively");
  }

  {
    Pty pty;
    auto opened = openRasterTestTerminal(pty, std::string(CELL_REPORT) + "\x1b[?62;1;6c\x1b[?80;0$y");

    check(opened && !opened->capabilities.sixel && !opened->capabilities.screen_origin,
          "unsupported SIXEL is an explicit complete capability observation");
    check(opened && opened->terminal->close().has_value(),
          "unsupported graphics can retain an ordinary cell transport");
  }

  {
    Pty pty;
    NativeRasterProbeOptions options;

    options.units_per_cell_override = TerminalGraphicsCellSize{8, 16};
    options.sixel_override = true;
    options.display_mode_override = true;

    auto opened =
      openNativeRasterApplicationTerminal(pty.handles(), {}, options, 100ms, false, NativeScreenMode::MAIN_SCREEN);

    check(opened && opened->capabilities.geometry_overridden && opened->capabilities.sixel_overridden &&
            opened->capabilities.units_per_cell == TerminalGraphicsCellSize{8, 16},
          "explicit graphics metrics and support are retained with their provenance");
    check(drainOutput(pty).empty(), "complete explicit declarations skip all optional query bytes");

    winsize changed{26, 81, 0, 0};

    check(ioctl(pty.slave.get(), TIOCSWINSZ, &changed) == 0, "raster fixture viewport changes");

    const auto submitted = opened->terminal->submit("must-not-write");

    check(!submitted && submitted.error().protocol_issue == TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED,
          "resized raster viewport fails before admitting more graphics output");
    check(opened->terminal->read(Clock::now() + 10ms, {}).error->protocol_issue ==
            TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED,
          "resized raster input also fails closed");
    check(opened->terminal->close().has_value() && pty.restored(), "geometry failure still restores native state");
    check(drainOutput(pty).empty(), "geometry rejection never emits the rejected payload");
  }

  {
    Pty pty;
    NativeRasterProbeOptions options;

    options.units_per_cell_override = TerminalGraphicsCellSize{10, 20};
    options.sixel_override = true;
    options.display_mode_override = true;

    auto opened =
      openNativeRasterApplicationTerminal(pty.handles(), {}, options, 100ms, false, NativeScreenMode::MAIN_SCREEN);
    const auto changed = opened->terminal->protocol(InputCellSizeReport{21, 10});

    check(!changed && changed.error().protocol_issue == TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED,
          "later conflicting cell-unit reports invalidate frozen graphics geometry");
    check(!opened->terminal->submit("must-not-write"), "conflicting geometry rejection remains sticky");
    check(opened->terminal->close().has_value(), "conflicting metric shutdown succeeds");
  }

  {
    Pty pty;
    NativeRasterProbeOptions options;

    options.query_timeout = 15ms;

    auto opened =
      openNativeRasterApplicationTerminal(pty.handles(), {}, options, 100ms, false, NativeScreenMode::MAIN_SCREEN);

    check(opened && opened->capabilities.status == TerminalStatus::DEADLINE && !opened->capabilities.units_per_cell &&
            !opened->capabilities.screen_origin,
          "missing geometry replies return a bounded incomplete result without qualification");
    check(drainOutput(pty) == "\x1b[16t\x1b[c\x1b[?80$p", "timeout does not repeat optional queries");

    const std::string late = std::string(CELL_REPORT) + std::string(DEVICE_REPORT) + "\x1b[Z";

    check(::write(pty.master.get(), late.data(), late.size()) == static_cast<ssize_t>(late.size()),
          "late raster replies enter the existing input owner");

    const auto read = opened->terminal->read(Clock::now() + 20ms, {});
    auto decoderOptions = InputOptions{};

    decoderOptions.terminal_reports = opened->terminal->terminalReports();

    auto decoder = *InputDecoder::create(decoderOptions);
    std::size_t offset{};
    std::size_t protocols{}, keys{};

    while (offset < read.bytes.size()) {
      const auto step = decoder.next(std::string_view(read.bytes).substr(offset), 0);

      check(step.has_value(), "late reply parser makes bounded progress");

      if (!step) {
        break;
      }

      offset += step->consumed;
      protocols += step->protocol.has_value();
      keys += step->event && std::holds_alternative<KeyEvent>(*step->event);
    }

    check(protocols == 2 && keys == 1, "late geometry/support remain protocol while following Shift-Tab remains a key");
    check(opened->terminal->close().has_value(), "timed-out probe transport can close normally");
  }

  {
    Pty pty;
    std::stop_source stopped;

    stopped.request_stop();

    auto opened =
      openNativeRasterApplicationTerminal(pty.handles(), {}, {}, 100ms, false, NativeScreenMode::MAIN_SCREEN, false,
                                          NativePointerOptions{NativePointerPolicy::OFF}, stopped.get_token());

    check(!opened && opened.error().native_code == ECANCELED && pty.restored() && drainOutput(pty).empty(),
          "pre-stopped raster acquisition performs no native mutation or output");
  }

  {
    Pty pty;
    std::stop_source stopped;
    std::jthread requester([&] {
      const auto deadline = Clock::now() + 200ms;
      std::string received;

      while (Clock::now() < deadline) {
        received += drainOutput(pty);

        if (received.find("\x1b[?80$p") != std::string::npos) {
          stopped.request_stop();

          return;
        }

        std::this_thread::yield();
      }
    });

    auto opened =
      openNativeRasterApplicationTerminal(pty.handles(), {}, {}, 100ms, false, NativeScreenMode::MAIN_SCREEN, false,
                                          NativePointerOptions{NativePointerPolicy::OFF}, stopped.get_token());

    check(opened && opened->capabilities.status == TerminalStatus::STOPPED && !opened->capabilities.screen_origin,
          "stop interrupts optional reads without publishing raster qualification");
    check(opened && opened->terminal->close().has_value() && pty.restored(),
          "stopped optional probe retains a closeable native owner");
  }

  {
    Pty pty;
    TerminalOptions bounds;

    bounds.max_input_bytes = 1;

    auto opened = openRasterTestTerminal(
      pty, "abcdef" + std::string(CELL_REPORT) + std::string(DEVICE_REPORT) + "\x1b[?80;2$y", {}, bounds);

    check(!opened && opened.error().kind == TerminalErrorKind::INPUT_LIMIT && pty.restored(),
          "raster startup cannot publish retained user input beyond the configured cap");
  }

  {
    Pty pty;
    const std::string malformed = "\x1b[6;0;10t";
    auto opened =
      openRasterTestTerminal(pty, malformed + std::string(CELL_REPORT) + std::string(DEVICE_REPORT) + "\x1b[?80;2$y");

    check(opened && opened->capabilities.units_per_cell == TerminalGraphicsCellSize{10, 20},
          "malformed graphics geometry does not replace a later valid observation");

    if (opened) {
      check(opened->terminal->read(Clock::now() + 20ms, {}).bytes == malformed,
            "malformed reply bytes remain available to the ordinary input decoder");
      check(opened->terminal->close().has_value(), "malformed optional observation cleanup succeeds");
    }
  }

#ifdef PORTALS_TEST_WRAP_TERMIOS
  {
    Pty pty;
    NativeRasterProbeOptions options;

    options.units_per_cell_override = TerminalGraphicsCellSize{10, 20};
    options.sixel_override = true;
    precision_failure_prefix = "\x1b[?80$p";
    precision_failure_cut = 1;

    auto opened =
      openNativeRasterApplicationTerminal(pty.handles(), {}, options, 100ms, false, NativeScreenMode::MAIN_SCREEN);

    check(!opened && opened.error().kind == TerminalErrorKind::SYSTEM && pty.restored(),
          "failed optional query restores native state");
    check(drainOutput(pty) == "\x1b\x18", "failed partial query is cancelled without replaying its suffix");
  }

  {
    Pty pty;

    precision_failure_prefix = "\x1b[?80h";
    precision_failure_cut = 3;

    auto opened = openRasterTestTerminal(pty, std::string(CELL_REPORT) + std::string(DEVICE_REPORT) + "\x1b[?80;2$y");

    check(!opened && opened.error().kind == TerminalErrorKind::SYSTEM && pty.restored(),
          "partial DECSDM set failure still restores the native owner");
    check(drainOutput(pty) == "\x1b[?\x18\x1b[?80l",
          "partial DECSDM set is cancelled and the actual initial reset state is restored");
  }
#endif
}

std::expected<NativeRasterTerminal, TerminalError> openColorTestTerminal(Pty &pty, NativeRasterProbeOptions raster,
                                                                         const std::string &first,
                                                                         const std::string &later = {},
                                                                         std::chrono::milliseconds delay = 0ms,
                                                                         TerminalOptions options = {}) {
  std::jthread responder([&] {
    std::string queries;
    const auto deadline = Clock::now() + 300ms;

    while (Clock::now() < deadline) {
      queries += drainOutput(pty);

      if (queries.find("\x1b[?80$p") != std::string::npos || queries.find("\x1b]11;?") != std::string::npos) {
        const auto send = [&](const std::string &bytes) {
          for (const char byte : bytes) {
            if (::write(pty.master.get(), &byte, 1) != 1) {
              break;
            }
          }
        };

        send(first);

        if (!later.empty()) {
          std::this_thread::sleep_for(delay);
          send(later);
        }

        return;
      }

      std::this_thread::yield();
    }
  });

  return openNativeRasterApplicationTerminal(pty.handles(), options, raster, 200ms, false,
                                             NativeScreenMode::MAIN_SCREEN);
}

void managedDefaultColors() {
  const std::string graphics = "\x1b[6;20;10t\x1b[?62;4c\x1b[?80;1$y";
  const std::string fg = "\x1b]10;rgb:ffff/0000/8888\x1b\\";
  const std::string bg = "\x1b]11;rgb:0000/1111/2222\x07";
  const std::string other_fg = "\x1b]10;rgb:0/0/0\x07";
  const std::string malformed = "\x1b]10;rgb:wrong\x1b\\";
  const TerminalDefaultColors colors{{255, 0, 136}, {0, 17, 34}};
  NativeRasterProbeOptions defaults;

  defaults.query_default_colors = true;
  defaults.default_color_timeout = 100ms;
  defaults.query_timeout = 200ms;

  struct Case {
    const char *name;
    std::string first, later, retained;
    std::chrono::milliseconds delay{};
    std::chrono::milliseconds color_timeout{100ms};
    std::chrono::milliseconds graphics_timeout{200ms};
    bool complete_pair{};
    bool overrides{};
  };

  const Case cases[] = {
    {"both colors", "before" + fg + graphics + bg + "after", {}, "before" + fg + bg + "after", 0ms, 100ms, 200ms, true},
    {"first valid component wins", fg + other_fg + bg + graphics, {}, fg + other_fg + bg, 0ms, 100ms, 200ms, true},
    {"one missing color", fg + graphics, {}, fg, 0ms, 20ms},
    {"no colors", graphics, {}, {}, 0ms, 20ms},
    {"malformed complete color", malformed + graphics, {}, malformed, 0ms, 20ms},
    {"graphics after color window", fg, graphics, fg, 80ms, 20ms},
    {"late complete color", graphics + fg, bg, fg + bg, 80ms, 20ms},
    {"partial color at deadline", graphics + "\x1b]11;rgb:0/", "0/0\x1b\\q", "\x1b]11;rgb:0/0/0\x1b\\q", 80ms, 20ms},
    {"longer color window must not expire DECSDM write",
     "\x1b[6;20;10t\x1b[?62;4c\x1b[?80;2$y",
     {},
     {},
     0ms,
     150ms,
     100ms},
    {"colors with explicit graphics overrides", fg + bg, {}, fg + bg, 0ms, 100ms, 200ms, true, true},
    {"color-only phase retains other raw protocol", graphics + fg, "\x1b\x1b[6;20;10ta" + bg,
     fg + "\x1b\x1b[6;20;10ta" + bg, 20ms, 150ms, 200ms, true},
    {"same explicit grid during color-only wait", fg, "\x1b[6;20;10t" + bg, fg + "\x1b[6;20;10t" + bg, 20ms, 100ms,
     200ms, true, true},
    {"Escape boundary beside OSC",
     std::string("\x1b") + fg + "a" + bg + graphics,
     {},
     std::string("\x1b") + fg + "a" + bg,
     0ms,
     100ms,
     200ms,
     true},
    {"UTF8 boundary beside OSC",
     std::string("\xc3") + fg + "\xa9" + bg + graphics,
     {},
     std::string("\xc3") + fg + "\xa9" + bg,
     0ms,
     100ms,
     200ms,
     true}};

  for (const auto &test : cases) {
    Pty pty;
    auto probe = defaults;

    probe.default_color_timeout = test.color_timeout;
    probe.query_timeout = test.graphics_timeout;

    if (test.overrides) {
      probe.units_per_cell_override = TerminalGraphicsCellSize{10, 20};
      probe.sixel_override = true;
      probe.display_mode_override = true;
    }

    auto opened = openColorTestTerminal(pty, probe, test.first, test.later, test.delay);

    check(opened.has_value(), test.name);

    if (!opened) {
      continue;
    }

    check(opened->capabilities.status == TerminalStatus::PROGRESS && opened->capabilities.screen_origin,
          "optional color deadline changed valid graphics qualification");
    check(opened->capabilities.default_colors ==
            (test.complete_pair ? std::optional<TerminalDefaultColors>{colors} : std::nullopt),
          test.name);

    const auto snapshot = opened->capabilities.default_colors;
    std::string retained;
    const auto deadline = Clock::now() + 100ms;

    while (retained.size() < test.retained.size() && Clock::now() < deadline) {
      const auto input = opened->terminal->read(deadline, {});

      check(!input.error, "deferred color reply read failed");
      retained += input.bytes;
    }

    check(retained == test.retained, "color probe changed raw lexical boundaries or exact deferred bytes");
    check(opened->capabilities.default_colors == snapshot, "late reports mutated the frozen startup color snapshot");
    check(opened->terminal->close().has_value() && pty.restored(), "default color probe closes its native owner");
  }

  for (const bool overridden : {false, true}) {
    for (const bool complete_colors : {false, true}) {
      Pty pty;
      auto probe = defaults;

      if (overridden) {
        probe.units_per_cell_override = TerminalGraphicsCellSize{10, 20};
        probe.sixel_override = probe.display_mode_override = true;
      }

      const auto first = (overridden ? std::string{} : graphics) + fg;
      const auto later = "\x1b[6;21;10t" + (complete_colors ? bg : std::string{});
      auto changed = openColorTestTerminal(pty, probe, first, later, 20ms);

      check(!changed && changed.error().kind == TerminalErrorKind::INPUT_PROTOCOL &&
              changed.error().protocol_issue == TerminalProtocolIssue::RASTER_GEOMETRY_CHANGED,
            "late cell-grid mismatch was hidden by optional color waiting");

      if (changed) {
        (void)changed->terminal->close();
      }

      check(pty.restored(), "late cell-grid mismatch did not restore native owner state");
    }
  }

  Pty pty;
  auto invalid = defaults;

  invalid.default_color_timeout = 0ms;

  const auto rejected =
    openNativeRasterApplicationTerminal(pty.handles(), {}, invalid, 100ms, false, NativeScreenMode::MAIN_SCREEN);

  check(!rejected && rejected.error().kind == TerminalErrorKind::INVALID_OPTIONS && pty.restored() &&
          drainOutput(pty).empty(),
        "enabled invalid color timeout was not rejected before I/O");

  if (rejected) {
    (void)rejected->terminal->close();
    (void)drainOutput(pty);
  }

  invalid.query_default_colors = false;
  invalid.units_per_cell_override = TerminalGraphicsCellSize{10, 20};
  invalid.sixel_override = invalid.display_mode_override = true;

  auto disabled =
    openNativeRasterApplicationTerminal(pty.handles(), {}, invalid, 100ms, false, NativeScreenMode::MAIN_SCREEN);

  check(disabled && !disabled->capabilities.default_colors && drainOutput(pty).empty(),
        "disabled color query changed legacy bytes or validated its unused timeout");

  if (disabled) {
    check(disabled->terminal->close().has_value(), "disabled color query closes");
  }
}

void interruptedIo() {
  script = {};

  detail::PosixIo io{scriptedPoll, scriptedRead, scriptedWrite, scriptedNow};
  std::string bytes = "abcdef";
  std::size_t offset = 0;
  auto result = detail::flushPosix(-1, bytes, offset, TerminalDeadline{} + 8ms, {}, 20ms, io);

  check(result.status == TerminalStatus::DEADLINE && result.completed == 2 && result.pending == 4 && offset == 2,
        "partial write/EINTR/EAGAIN preserves exact suffix");
  check(script.timeouts == std::vector<int>({8, 5, 2}), "EINTR recomputes absolute deadline");
  io.write = successWrite;

  auto resumed = detail::flushPosix(-1, bytes, offset, script.current + 1s, {}, 20ms, io);

  check(resumed.completed == 4 && resumed.pending == 0 && script.written == bytes,
        "resumed output contains no duplicated or missing bytes");
  script = {};

  auto input = detail::readPosix(-1, 8, TerminalDeadline{} + 8ms, {}, io);

  check(input.bytes == "x" && script.reads == 3, "read EINTR retries without discarding data");
  script = {};
  input = detail::readPosix(-1, 8, TerminalDeadline{} + 1ms, {}, io);
  check(input.status == TerminalStatus::DEADLINE && input.bytes.empty() && script.reads == 1,
        "read EINTR observes expired absolute deadline");
  check(detail::pollTimeout(TerminalDeadline::max(), 10ms, TerminalDeadline::min()) == 10,
        "extreme absolute deadline has no arithmetic overflow");
}

void readyOutputProgress() {
  script = {};

  const std::string bytes = "abcdef";
  detail::PosixIo io{scriptedPoll, scriptedRead, scriptedWrite, scriptedNow};
  std::size_t offset{};
  const auto deadline = TerminalDeadline{} + 1s;
  auto result = detail::flushPosix(-1, bytes, offset, deadline, {}, 20ms, io, true);

  check(result.status == TerminalStatus::PENDING && result.completed == 2 && result.pending == 4 && !result.error &&
          offset == 2 && script.writes == 1 && script.polls == 0,
        "ready-only output confirms one prefix without polling or writing its suffix");
  result = detail::flushPosix(-1, bytes, offset, deadline, {}, 20ms, io, true);
  check(result.status == TerminalStatus::PENDING && result.completed == 0 && result.pending == 4 && !result.error &&
          script.writes == 2 && script.polls == 0,
        "ready-only EINTR yields once without retry or poll");
  result = detail::flushPosix(-1, bytes, offset, deadline, {}, 20ms, io, true);
  check(result.status == TerminalStatus::PENDING && result.completed == 0 && result.pending == 4 && !result.error &&
          script.writes == 3 && script.polls == 0,
        "ready-only EAGAIN preserves suffix without poll");

  std::stop_source stopped;

  stopped.request_stop();
  result = detail::flushPosix(-1, bytes, offset, TerminalDeadline{}, stopped.get_token(), 20ms, io, true);
  check(result.status == TerminalStatus::STOPPED && !result.error && result.pending == 4 && script.writes == 3,
        "ready-only pre-stop precedes deadline and issues no output");
  result = detail::flushPosix(-1, bytes, offset, TerminalDeadline{}, {}, 20ms, io, true);
  check(result.status == TerminalStatus::DEADLINE && result.error &&
          result.error->kind == TerminalErrorKind::OUTPUT_TIMEOUT && result.pending == 4 && script.writes == 3,
        "ready-only actual overall deadline is typed and preserves suffix");
  io.write = successWrite;
  result = detail::flushPosix(-1, bytes, offset, deadline, {}, 20ms, io, true);
  check(result.status == TerminalStatus::PROGRESS && result.completed == 4 && result.pending == 0 &&
          script.written == bytes && script.polls == 0,
        "ready-only resumed suffix completes exactly once");

  Pty pty;
  auto opened = TerminalSession::open(pty.handles());

  check(opened.has_value(), "ready-only public session opens");

  if (!opened) {
    return;
  }

  auto session = std::move(*opened);

  check(opened->progressOutput(Clock::now() + 1s).status == TerminalStatus::FAILED,
        "ready-only moved-from session fails");
  check(session.progressOutput(Clock::now(), stopped.get_token()).status == TerminalStatus::PROGRESS,
        "ready-only empty batch completes without stop or deadline");
  check(session.submit(bytes).has_value(), "ready-only public submit");
  result = session.progressOutput(Clock::now(), stopped.get_token());
  check(result.status == TerminalStatus::STOPPED && !result.error && result.pending == bytes.size(),
        "ready-only public pre-stop retains owned batch");
  check(!session.submit("replacement"), "ready-only pending batch rejects replacement");
  result = session.progressOutput(Clock::now() + 1s);
  check(result.status == TerminalStatus::PROGRESS && result.completed == bytes.size() && result.pending == 0 &&
          drainOutput(pty) == bytes,
        "ready-only public output completes owned batch");
  check(session.close().has_value(), "ready-only public close");
  result = session.progressOutput(Clock::now() + 1s);
  check(result.status == TerminalStatus::FAILED && result.error && result.error->kind == TerminalErrorKind::CLOSED,
        "ready-only closed session fails explicitly");
}

void terminalEof() {
  Pty pty;
  auto session = TerminalSession::open(pty.handles());

  check(session.has_value(), "open for terminal hangup");

  if (!session) {
    return;
  }

  pty.master.reset();
  check(session->read(Clock::now() + 1s).status == TerminalStatus::END_OF_INPUT,
        "terminal hangup reports EOF even when winsize query fails");

  auto closed = session->close();

  check(!closed && closed.error().kind == TerminalErrorKind::SYSTEM,
        "disconnected terminal explicitly reports unavailable restoration");
}

#ifdef __APPLE__
enum class DarwinFaultPoint {
  NONE,
  SNAPSHOT_SIGNAL_FLAG,
  ENABLE_SIGNAL_FLAG,
  CONFIGURE_INPUT_MODES,
  QUERY_DIMENSIONS,
  RESTORE_SIGNAL_FLAG,
  RESTORE_OUTPUT_MODES,
};

enum class DarwinDescriptorArrangement {
  SAME_DESCRIPTOR,
  DUPLICATE_ALIAS,
  DISTINCT_TERMINAL,
};

struct DarwinFailureCase {
  DarwinFaultPoint point;
  int expected_native;
  int expected_restore;
};

struct DarwinFaults {
  DarwinFaultPoint point{DarwinFaultPoint::NONE};
  int mode_calls{};
  int enable_calls{};
  std::array<int, 2> duplicates{-1, -1};
  std::size_t duplicate_count{};
};

thread_local DarwinFaults *darwin_faults{};

int faultControl(int descriptor, int command, int value) {
  auto &faults = *darwin_faults;

  if (command == F_GETNOSIGPIPE && faults.point == DarwinFaultPoint::SNAPSHOT_SIGNAL_FLAG) {
    errno = EACCES;

    return -1;
  }

  const int result = fcntl(descriptor, command, value);

  if (command == F_DUPFD_CLOEXEC && result >= 0 && faults.duplicate_count < faults.duplicates.size()) {
    faults.duplicates[faults.duplicate_count++] = result;
  }

  if (command == F_SETNOSIGPIPE && value == 1) {
    ++faults.enable_calls;

    if (faults.point == DarwinFaultPoint::ENABLE_SIGNAL_FLAG) {
      errno = EPERM;

      return -1; // Simulate a syscall that mutated state before reporting failure.
    }
  }

  if (command == F_SETNOSIGPIPE && value == 0 && faults.point == DarwinFaultPoint::RESTORE_SIGNAL_FLAG) {
    errno = EROFS;

    return -1;
  }

  // Successful control calls may leave errno changed; the writer must isolate it.
  if (command == F_GETNOSIGPIPE && result > 0) {
    errno = EDOM;
  }

  return result;
}

int faultModes(int descriptor, int action, const termios *modes) {
  auto &faults = *darwin_faults;
  const int call = ++faults.mode_calls;

  constexpr int OUTPUT_CONFIGURATION_CALL = 1;
  constexpr int INPUT_CONFIGURATION_CALL = 2;
  constexpr int EARLY_OUTPUT_RESTORE_CALL = 2;
  const bool fail_input = faults.point == DarwinFaultPoint::CONFIGURE_INPUT_MODES && call == INPUT_CONFIGURATION_CALL;
  const bool fail_output = faults.point == DarwinFaultPoint::RESTORE_OUTPUT_MODES && call == OUTPUT_CONFIGURATION_CALL;

  if (fail_input || fail_output) {
    errno = EACCES;

    return -1;
  }

  const int result = tcsetattr(descriptor, action, modes);

  if (faults.point == DarwinFaultPoint::RESTORE_OUTPUT_MODES && call == EARLY_OUTPUT_RESTORE_CALL) {
    errno = EBUSY;

    return -1;
  }

  return result;
}

int faultSize(int descriptor, void *size) {
  if (darwin_faults->point == DarwinFaultPoint::QUERY_DIMENSIONS ||
      darwin_faults->point == DarwinFaultPoint::RESTORE_SIGNAL_FLAG) {
    errno = EIO;

    return -1;
  }

  return ioctl(descriptor, TIOCGWINSZ, size);
}

struct DarwinFaultScope {
  static inline const detail::DarwinSessionIo IO{faultControl, faultModes, faultSize};
  DarwinFaults *previous_faults{darwin_faults};
  const detail::DarwinSessionIo *previous_io{detail::darwinSessionIoOverride()};

  explicit DarwinFaultScope(DarwinFaults &faults) {
    darwin_faults = &faults;
    detail::darwinSessionIoOverride() = &IO;
  }

  ~DarwinFaultScope() {
    detail::darwinSessionIoOverride() = previous_io;
    darwin_faults = previous_faults;
  }
};

void darwinSessionSignals() {
  for (const int initial : {0, 1}) {
    for (const auto arrangement :
         {DarwinDescriptorArrangement::SAME_DESCRIPTOR, DarwinDescriptorArrangement::DUPLICATE_ALIAS,
          DarwinDescriptorArrangement::DISTINCT_TERMINAL}) {
      Pty input;
      Pty output;
      Pty &target = arrangement == DarwinDescriptorArrangement::DISTINCT_TERMINAL ? output : input;
      Descriptor alias(dup(target.slave.get()));

      check(fcntl(target.slave.get(), F_SETNOSIGPIPE, initial) == 0, "set initial Darwin flag");
      target.no_sigpipe = initial;

      const int output_fd =
        arrangement == DarwinDescriptorArrangement::DUPLICATE_ALIAS ? alias.get() : target.slave.get();
      auto session = TerminalSession::open({input.slave.get(), output_fd});

      check(session.has_value(), "Darwin session accepts TTY aliases and independent TTYs");

      if (session) {
        check(fcntl(output_fd, F_GETNOSIGPIPE) == 1, "active Darwin session suppresses output SIGPIPE");
        check(session->close().has_value(), "Darwin session closes normally");
      }

      check(input.restored() && output.restored(), "Darwin close restores complete original state");
      check(fcntl(alias.get(), F_GETFD) >= 0, "Darwin session leaves caller aliases open");

      {
        auto owner = TerminalSession::open({input.slave.get(), output_fd});

        check(owner.has_value(), "Darwin destructor fixture opens");

        if (owner) {
          auto moved = std::move(*owner);
        }
      }

      check(input.restored() && output.restored(), "Darwin move/destructor restores original flag");
    }
  }

  constexpr std::array CASES{
    DarwinFailureCase{DarwinFaultPoint::SNAPSHOT_SIGNAL_FLAG, EACCES, 0},
    DarwinFailureCase{DarwinFaultPoint::ENABLE_SIGNAL_FLAG, EPERM, 0},
    DarwinFailureCase{DarwinFaultPoint::CONFIGURE_INPUT_MODES, EACCES, 0},
    DarwinFailureCase{DarwinFaultPoint::QUERY_DIMENSIONS, EIO, 0},
    DarwinFailureCase{DarwinFaultPoint::RESTORE_SIGNAL_FLAG, EIO, EROFS},
    DarwinFailureCase{DarwinFaultPoint::RESTORE_OUTPUT_MODES, EACCES, EBUSY},
  };

  for (const auto &test : CASES) {
    Pty pty;

    check(fcntl(pty.slave.get(), F_SETNOSIGPIPE, 0) == 0, "clear Darwin failure fixture flag");
    pty.no_sigpipe = 0;

    DarwinFaults faults{test.point};
    DarwinFaultScope scope(faults);
    auto rejected = TerminalSession::open(pty.handles());

    check(!rejected && rejected.error().native_code == test.expected_native,
          "Darwin acquisition preserves original failure");
    check(!rejected && rejected.error().restoration_code == test.expected_restore,
          "Darwin acquisition reports first rollback failure separately");
    check(pty.restored(), "Darwin failed acquisition attempts every restoration");
    check(test.point != DarwinFaultPoint::SNAPSHOT_SIGNAL_FLAG || faults.enable_calls == 0,
          "failed Darwin snapshot performs no flag mutation");

    for (std::size_t index = 0; index < faults.duplicate_count; ++index) {
      check(fcntl(faults.duplicates[index], F_GETFD) == -1 && errno == EBADF,
            "Darwin acquisition closes all owned duplicates after failure");
    }
  }
}

volatile sig_atomic_t darwin_sigpipe_seen{};

void recordDarwinSigpipe(int) {
  darwin_sigpipe_seen = 1;
}

void darwinPipeSignals() {
  int pipe_fds[2];

  if (pipe(pipe_fds) != 0) {
    throw std::runtime_error("Darwin signal pipe");
  }

  Descriptor reader(pipe_fds[0]);
  Descriptor writer(pipe_fds[1]);

  check(detail::writeWithoutSigpipe(-1, "x", 1) == -1 && errno == EBADF, "Darwin GET preserves native failure");

  {
    DarwinFaults faults;
    DarwinFaultScope scope(faults);

    check(fcntl(writer.get(), F_SETNOSIGPIPE, 1) == 0, "prepare successful Darwin write");
    errno = ERANGE;
    check(detail::writeWithoutSigpipe(writer.get(), "x", 1) == 1 && errno == ERANGE,
          "successful Darwin write preserves incoming errno despite GET");
  }

  reader.reset();
  check(fcntl(writer.get(), F_SETNOSIGPIPE, 0) == 0, "unprepare borrowed Darwin writer");
  std::signal(SIGPIPE, SIG_DFL);
  check(detail::writeWithoutSigpipe(writer.get(), "x", 1) == -1 && errno == EOPNOTSUPP,
        "unprepared broken Darwin pipe fails closed without writing");
  check(fcntl(writer.get(), F_GETNOSIGPIPE) == 0, "private Darwin writer does not enable flags");
  check(fcntl(writer.get(), F_SETNOSIGPIPE, 1) == 0, "prepare owned Darwin writer");

  for (const auto handler : {SIG_DFL, SIG_IGN, recordDarwinSigpipe}) {
    std::signal(SIGPIPE, handler);
    darwin_sigpipe_seen = 0;

    sigset_t mask{}, after{};
    struct sigaction before_action{}, after_action{};

    pthread_sigmask(SIG_SETMASK, nullptr, &mask);
    sigaction(SIGPIPE, nullptr, &before_action);

    std::atomic<bool> ready{}, finish{};
    std::jthread observer([&] {
      sigset_t unblocked{};

      sigemptyset(&unblocked);
      sigaddset(&unblocked, SIGPIPE);
      pthread_sigmask(SIG_UNBLOCK, &unblocked, nullptr);
      ready.store(true);

      while (!finish.load()) {
        std::this_thread::yield();
      }
    });

    while (!ready.load()) {
      std::this_thread::yield();
    }

    const auto written = detail::writeWithoutSigpipe(writer.get(), "x", 1);
    const int error = errno;

    finish.store(true);
    observer.join();
    pthread_sigmask(SIG_SETMASK, nullptr, &after);
    sigaction(SIGPIPE, nullptr, &after_action);
    check(written == -1 && error == EPIPE && darwin_sigpipe_seen == 0,
          "prepared Darwin pipe suppresses process-directed SIGPIPE with another unblocked thread");
    check(sigismember(&mask, SIGPIPE) == sigismember(&after, SIGPIPE) &&
            before_action.sa_handler == after_action.sa_handler,
          "Darwin write leaves signal mask and disposition unchanged");
  }

  std::signal(SIGPIPE, SIG_DFL);

  sigset_t blocked{}, previous{}, pending{};

  sigemptyset(&blocked);
  sigaddset(&blocked, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &blocked, &previous);
  check(pthread_kill(pthread_self(), SIGPIPE) == 0, "queue thread-owned Darwin SIGPIPE");
  check(detail::writeWithoutSigpipe(writer.get(), "x", 1) == -1 && errno == EPIPE,
        "Darwin prepared writer accepts a preexisting pending signal");
  sigpending(&pending);
  check(sigismember(&pending, SIGPIPE) == 1, "Darwin writer leaves caller pending signal untouched");

  if (sigismember(&pending, SIGPIPE) == 1) {
    int signal{};

    check(sigwait(&blocked, &signal) == 0 && signal == SIGPIPE, "drain only the fixture-owned pending signal");
  }

  pthread_sigmask(SIG_SETMASK, &previous, nullptr);
}
#endif

void pipes() {
  int fds[2];

  if (pipe(fds) != 0) {
    throw std::runtime_error("pipe");
  }

  Descriptor reader(fds[0]);
  Descriptor writer(fds[1]);

  fcntl(reader.get(), F_SETFL, O_NONBLOCK);
  fcntl(writer.get(), F_SETFL, O_NONBLOCK);
#ifdef __APPLE__
  check(fcntl(writer.get(), F_SETNOSIGPIPE, 1) == 0, "prepare owned Darwin pipe");
#endif
  check(!TerminalSession::open({reader.get(), writer.get()}), "public session rejects redirected pipes");

  const auto &io = detail::nativePosixIo();
  std::string bytes(1024 * 1024, 'q');
  std::size_t offset = 0;
  auto partial = detail::flushPosix(writer.get(), bytes, offset, Clock::now() + 5ms, {}, 1ms, io);

  check(partial.status == TerminalStatus::DEADLINE && partial.completed > 0 && partial.pending > 0,
        "real nonblocking pipe short write and backpressure");

  std::string received;
  char buffer[8192];

  for (;;) {
    const auto count = ::read(reader.get(), buffer, sizeof(buffer));

    if (count <= 0) {
      break;
    }

    received.append(buffer, static_cast<std::size_t>(count));
  }

  check(received == bytes.substr(0, offset), "real completed prefix equals pipe bytes");
  check(::write(writer.get(), "tail", 4) == 4, "buffer before hangup");
  writer.reset();

  pollfd ready{reader.get(), POLLIN, 0};

  check(::poll(&ready, 1, 0) == 1 && (ready.revents & (POLLIN | POLLHUP)) == (POLLIN | POLLHUP),
        "fixture exposes simultaneous readable and hangup");

  auto tail = detail::readPosix(reader.get(), 16, Clock::now() + 1s, {}, io);
  auto eof = detail::readPosix(reader.get(), 16, Clock::now() + 1s, {}, io);

  check(tail.bytes == "tail" && eof.status == TerminalStatus::END_OF_INPUT, "drain bytes before EOF");

  int broken[2];

  if (pipe(broken) != 0) {
    throw std::runtime_error("broken pipe");
  }

  Descriptor broken_writer(broken[1]);

  ::close(broken[0]);
#ifdef __APPLE__
  check(fcntl(broken_writer.get(), F_SETNOSIGPIPE, 1) == 0, "prepare owned broken Darwin pipe");
#endif
  std::signal(SIGPIPE, SIG_DFL);

  sigset_t before{}, after{};

  pthread_sigmask(SIG_SETMASK, nullptr, &before);
  offset = 0;

  auto closed = detail::flushPosix(broken_writer.get(), "x", offset, Clock::now() + 1s, {}, 1ms, io);

  pthread_sigmask(SIG_SETMASK, nullptr, &after);
  check(closed.status == TerminalStatus::FAILED && closed.error->native_code == EPIPE && closed.completed == 0,
        "closed pipe returns EPIPE and child survives default SIGPIPE");
  check(sigismember(&before, SIGPIPE) == sigismember(&after, SIGPIPE), "writer restores thread mask");

  struct sigaction disposition{};

  sigaction(SIGPIPE, nullptr, &disposition);
  check(disposition.sa_handler == SIG_DFL, "writer leaves process SIGPIPE disposition unchanged");

  sigset_t blocked{};

  sigemptyset(&blocked);
  sigaddset(&blocked, SIGPIPE);
  pthread_sigmask(SIG_BLOCK, &blocked, &before);
  raise(SIGPIPE);
  check(detail::writeWithoutSigpipe(broken_writer.get(), "x", 1) == -1 && errno == EPIPE,
        "write with already pending SIGPIPE");
  sigpending(&after);
  check(sigismember(&after, SIGPIPE) == 1, "preexisting pending signal remains owned by caller");

#ifdef __APPLE__
  // This single-threaded fixture raised a blocked signal with default disposition.
  // Do not call a blocking wait unless its pending state was observed.
  if (sigismember(&after, SIGPIPE) == 1) {
    int signal{};

    sigwait(&blocked, &signal);
  }
#else
  timespec zero{};

  sigtimedwait(&blocked, nullptr, &zero);
#endif
  pthread_sigmask(SIG_SETMASK, &before, nullptr);
}

constexpr std::array MOUSE_MODES{9, 1000, 1001, 1002, 1003, 1005, 1006, 1015, 1016};

template <class Terminal> void sendControl(Terminal &terminal, std::string bytes) {
  const auto submitted = terminal.submit(std::move(bytes));

  if (!submitted) {
    throw std::runtime_error("native mode submission");
  }

  const auto written = terminal.flush(Clock::now() + 1s, {});

  if (written.error || written.status != TerminalStatus::PROGRESS || written.pending != 0) {
    throw std::runtime_error("native mode flush");
  }
}

template <class Terminal> std::array<int, MOUSE_MODES.size()> queryMouse(Terminal &terminal) {
  std::string requests;

  for (const int mode : MOUSE_MODES) {
    requests += "\x1b[?" + std::to_string(mode) + "$p";
  }

  sendControl(terminal, std::move(requests));

  const auto deadline = Clock::now() + 1s;
  std::string replies;
  std::array<int, MOUSE_MODES.size()> states;

  states.fill(-1);

  while (Clock::now() < deadline) {
    const auto input = terminal.read(deadline, {});

    replies += input.bytes;

    for (std::size_t index = 0; index < MOUSE_MODES.size(); ++index) {
      const auto prefix = "\x1b[?" + std::to_string(MOUSE_MODES[index]) + ";";
      const auto begin = replies.find(prefix);

      if (begin == std::string::npos) {
        continue;
      }

      const auto end = replies.find("$y", begin + prefix.size());

      if (end != std::string::npos) {
        const auto value = replies.data() + begin + prefix.size();
        const auto parsed = std::from_chars(value, replies.data() + end, states[index]);

        if (parsed.ec != std::errc{} || parsed.ptr != replies.data() + end) {
          throw std::runtime_error("invalid DECRQM response");
        }
      }
    }

    if (std::ranges::all_of(states, [](int state) {
          return state >= 0;
        })) {
      return states;
    }
  }

  throw std::runtime_error("DECRQM response deadline");
}

struct ScreenState {
  std::string screen;
  std::string visibility;
  std::string cursor;
  std::string rendition;
  bool operator==(const ScreenState &) const = default;
};

template <class Terminal> ScreenState queryScreen(Terminal &terminal) {
  sendControl(terminal, "\x1b[?1049$p\x1b[?25$p\x1b[6n\x1bP$qm\x1b\\");

  const auto deadline = Clock::now() + 1s;
  std::string bytes;

  while (Clock::now() < deadline) {
    bytes += terminal.read(deadline, {}).bytes;

    auto field = [&](std::string_view begin, std::string_view end) {
      const auto first = bytes.find(begin);

      if (first == std::string::npos) {
        return std::string{};
      }

      const auto start = first + begin.size();
      const auto last = bytes.find(end, start);

      return last == std::string::npos ? std::string{} : bytes.substr(start, last - start);
    };

    ScreenState state{field("\x1b[?1049;", "$y"), field("\x1b[?25;", "$y"), {}, field("\x1bP1$r", "m\x1b\\")};
    const auto end = bytes.find('R');

    if (end != std::string::npos) {
      const auto start = bytes.rfind("\x1b[", end);

      if (start != std::string::npos) {
        state.cursor = bytes.substr(start + 2, end - start - 2);
      }
    }

    if (!state.screen.empty() && !state.visibility.empty() && !state.cursor.empty() && !state.rendition.empty()) {
      return state;
    }
  }

  throw std::runtime_error("native screen state query deadline");
}

int nativeScreenRestore(const char *path) {
  std::ofstream log(path);
  auto outer = TerminalSession::open({0, 1});

  if (!log || !outer) {
    return 2;
  }

  auto stage = [&](std::string_view name) {
    log << "stage=" << name << '\n';
    log.flush();

    const auto deadline = Clock::now() + 5s;
    const auto ack = std::string(path) + "." + std::string(name) + ".ack";

    while (::access(ack.c_str(), F_OK) != 0) {
      if (Clock::now() >= deadline) {
        throw std::runtime_error("private native screen acknowledgement deadline");
      }

      std::this_thread::sleep_for(10ms);
    }
  };
  auto record = [&](std::string_view name, const ScreenState &state) {
    log << "state=" << name << " screen=" << state.screen << " visibility=" << state.visibility
        << " cursor=" << state.cursor << " rendition=" << state.rendition << '\n';
    log.flush();
  };
  auto seed = [&] {
    // Make an old DECSC cache differ from the actual caller state before opening the managed owner.
    sendControl(*outer, "\x1b[3;5H\x1b[32;45m\x1b"
                        "7\x1b[0m\x1b[2J\x1b[H"
                        "Previous shell output: abcXYZ\r\nprompt> before gallery\x1b[39;118H\x1b[34;42m\x1b[?25l");
  };
  constexpr std::string_view FRAME = "\x1b[0m\x1b[2J\x1b[1;1H\x1b[31;44mAlerts\r\nRun\r\nQuit\x1b[1;1H\x1b[?25h";

  try {
    seed();

    const auto before = queryScreen(*outer);

    record("before", before);
    stage("before");
    check(outer->close().has_value(), "screen probe releases low-level OS owner");

    auto terminal = openNativeApplicationTerminal({0, 1}, {}, 1s, false);

    if (!terminal) {
      throw std::runtime_error("native screen probe opens");
    }

    sendControl(**terminal, std::string(FRAME));

    const auto active = queryScreen(**terminal);

    record("active", active);
    check(active.screen == "1", "actual xterm enters the alternate screen");
    stage("active");
    check((*terminal)->close().has_value(), "actual xterm managed screen closes");
    outer = TerminalSession::open({0, 1});

    const auto after = queryScreen(*outer);

    record("after", after);
    stage("after");
    check(after == before, "actual xterm restores caller cursor/rendition/visibility on the main screen");

#ifdef PORTALS_TEST_WRAP_TERMIOS
    seed();

    const auto partialBefore = queryScreen(*outer);

    record("partial-before", partialBefore);
    stage("partial-before");
    check(outer->close().has_value(), "partial screen probe releases OS owner");
    screen_write_failure = 1;

    auto partial = openNativeApplicationTerminal({0, 1}, {}, 1s, false);

    check(!partial && partial.error().native_code == EIO && partial.error().restoration_code == 0,
          "actual partial screen entry retains EIO and successful cleanup");
    outer = TerminalSession::open({0, 1});

    const auto partialAfter = queryScreen(*outer);

    record("partial-after", partialAfter);
    stage("partial-after");
    check(partialAfter == partialBefore,
          "partial entry must preserve current caller state instead of stale DECSC cache");
    seed();

    const auto captureBefore = queryScreen(*outer);

    record("capture-before", captureBefore);
    stage("capture-before");
    check(outer->close().has_value(), "capture failure probe releases OS owner");
    screen_write_failure = 3;

    auto capture = openNativeApplicationTerminal({0, 1}, {}, 1s, false);

    check(!capture && capture.error().native_code == EIO && capture.error().restoration_code == 0,
          "partial cursor capture retains EIO and successful cleanup");
    outer = TerminalSession::open({0, 1});

    const auto captureAfter = queryScreen(*outer);

    record("capture-after", captureAfter);
    stage("capture-after");
    check(captureAfter == captureBefore, "unconfirmed cursor capture cleans up with CAN without stale restore");
#endif

    for (const auto target : {CellSize{40, 12}, CellSize{140, 44}}) {
      const std::string name = target.width == 40 ? "small" : "large";

      seed();
      sendControl(*outer, "\x1b[?1049h");
      sendControl(*outer, std::string(FRAME));
      stage("resize-" + name + "-control");
      check(outer->size() == target, "actual xterm control reaches resized viewport");
      sendControl(*outer, "\x1b[?1049l\x1b[?25l");

      const auto expected = queryScreen(*outer);

      record(name + "-control", expected);
      stage(name + "-control");
      stage("resize-reset-" + name + "-control");
      check(outer->size() == CellSize{120, 40}, "actual xterm baseline viewport reset between cases");
      seed();
      check(outer->close().has_value(), "resized probe releases low-level OS owner");
      auto resized = openNativeApplicationTerminal({0, 1}, {}, 1s, false);

      if (!resized) {
        throw std::runtime_error("actual resized screen opens");
      }

      sendControl(**resized, std::string(FRAME));
      stage("resize-" + name + "-managed");
      check((*resized)->size() == target, "actual managed xterm reaches new viewport");
      check((*resized)->close().has_value(), "actual resized screen closes");
      outer = TerminalSession::open({0, 1});

      const auto actual = queryScreen(*outer);

      record(name + "-managed", actual);
      stage(name + "-managed");
      check(outer->size() == target && actual == expected,
            "actual resized xterm returns host-restored primary state and retains new viewport");
      stage("resize-reset-" + name + "-managed");
    }
  } catch (const std::exception &error) {
    log << "exception=" << error.what() << '\n';
    ++failures;
  }

  if (outer) {
    check(outer->close().has_value(), "native screen probe closes final OS session");
  }

  log << "result=" << (failures == 0 ? 0 : 1) << " failures=" << failures << '\n';

  return failures == 0 ? 0 : 1;
}

int nativeMouseModes(const char *path) {
  std::ofstream log(path);
  auto outer = TerminalSession::open({0, 1});

  if (!log || !outer) {
    return 2;
  }

  const auto original = queryMouse(*outer);
  int result = 0;

  try {
    sendControl(*outer, "\x1b[?9;1000;1001;1002;1003;1005;1006;1015;1016l\x1b[?1002;1006h");

    const auto before = queryMouse(*outer);

    check(before[3] == 1 && before[6] == 1, "actual xterm pre-enables 1002 and 1006");
    check(outer->close().has_value(), "close baseline OS session before managed owner");

    auto managed = openNativeApplicationTerminal({0, 1});

    if (!managed) {
      throw std::runtime_error("native managed setup");
    }

    const auto active = queryMouse(**managed);

    check(active[1] == 1 && active[3] == 2 && active[6] == 1 && active[8] == 2,
          "actual xterm switches to SGR cell button tracking");
    check((*managed)->close().has_value(), "actual xterm managed close");

    outer = TerminalSession::open({0, 1});

    if (!outer) {
      throw std::runtime_error("native mode verification reopen");
    }

    const auto after = queryMouse(*outer);

    check(before == after, "actual xterm restores all pre-enabled mouse modes");

    for (std::size_t index = 0; index < MOUSE_MODES.size(); ++index) {
      log << "mode=" << MOUSE_MODES[index] << " before=" << before[index] << " active=" << active[index]
          << " after=" << after[index] << '\n';
    }

    result = failures == 0 ? 0 : 1;
  } catch (const std::exception &error) {
    log << "error=" << error.what() << '\n';
    result = 2;
  }

  // This optional real-emulator probe owns the baseline it changed and restores it.
  // Use explicit queried values because managed XTSAVE intentionally replaces its cache.
  if (!outer || !outer->size()) {
    outer = TerminalSession::open({0, 1});
  }

  if (outer) {
    std::string reset = "\x1b[?9;1000;1001;1002;1003;1005;1006;1015;1016l";

    for (std::size_t index = 0; index < MOUSE_MODES.size(); ++index) {
      if (original[index] == 1) {
        reset += "\x1b[?" + std::to_string(MOUSE_MODES[index]) + "h";
      }
    }

    sendControl(*outer, std::move(reset));
    check(queryMouse(*outer) == original, "native probe restores its original baseline");
    check(outer->close().has_value(), "native probe closes original OS state");
  } else {
    result = 2;
  }

  log << "result=" << result << " failures=" << failures << '\n';

  return failures == 0 ? result : 1;
}

int run() {
#ifdef __APPLE__
  darwinSessionSignals();
  darwinPipeSignals();
#endif
  sessions();
  managedScreen();
  managedSynchronizedCleanup();
  managedMouse();
  managedPrecision();
  managedInitialPixels();
  precisionWriteFailures();
  managedHoverMotion();
  lateHoverTransitions();
  managedHoverPrecision();
  managedButtonMotion();
  confirmedButtonMotion();
  managedMouseQueries();
  managedMouseFailures();
  managedRasterGeometry();
  managedDefaultColors();
  interruptedIo();
  readyOutputProgress();
  terminalEof();
  pipes();
  std::cout << "Terminal POSIX failures: " << failures << '\n';

  return failures == 0 ? 0 : 1;
}
} // namespace

int main(int argc, char **argv) {
  if (argc == 3 && std::string_view(argv[1]) == "--native-screen-restore") {
    alarm(40);

    return nativeScreenRestore(argv[2]);
  }

  if (argc == 3 && std::string_view(argv[1]) == "--native-mouse-modes") {
    alarm(8);
    return nativeMouseModes(argv[2]);
  }

  if (argc == 2 && std::string_view(argv[1]) == "--late-hover-only") {
    alarm(8);
    lateHoverTransitions();
    return failures == 0 ? 0 : 1;
  }

#ifdef __APPLE__
  const bool darwin_signals_only = argc == 2 && std::string_view(argv[1]) == "--darwin-signals-only";
#endif

  // Only the fixture child owns PTYs, signals and descriptors. Its watchdog also
  // bounds a broken test when run directly without CTest's outer timeout.
  const pid_t child = fork();

  if (child == 0) {
    alarm(10);

    int result = 2;

    try {
#ifdef __APPLE__
      if (darwin_signals_only) {
        darwinSessionSignals();
        darwinPipeSignals();
        result = failures == 0 ? 0 : 1;
      } else
#endif
      {
        result = run();
      }
    } catch (const std::exception &error) {
      std::cerr << error.what() << '\n';
    }

    std::cout.flush();
    std::cerr.flush();
    _exit(result);
  }

  if (child < 0) {
    return 2;
  }

  int status{};

  while (waitpid(child, &status, 0) < 0) {
    if (errno != EINTR) {
      return 2;
    }
  }

  if (!WIFEXITED(status)) {
    std::cerr << "Fixture child terminated by signal " << WTERMSIG(status) << '\n';

    return 2;
  }

  return WEXITSTATUS(status);
}
