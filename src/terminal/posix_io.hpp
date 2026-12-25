// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0

#pragma once

#include <portals/terminal.hpp>

#include <poll.h>
#ifdef __APPLE__
#  include <termios.h>
#endif
#include <sys/types.h>

namespace portals::detail {

// Narrow syscall seam: tests script interruptions, short writes and elapsed time.
struct PosixIo {
  int (*poll)(pollfd *, nfds_t, int);
  ssize_t (*read)(int, void *, std::size_t);
  ssize_t (*write)(int, const void *, std::size_t);
  TerminalDeadline (*now)();
};

#ifdef __APPLE__
// Private Darwin acquisition seam. Overrides are thread-local, borrowed for the
// complete session lifetime, and installed only by scoped test fixtures. Tables
// must be complete, callbacks must not throw, and injected sessions must stay
// on this thread. Restore the previous override after every session is destroyed.
struct DarwinSessionIo {
  int (*control)(int, int, int);
  int (*setModes)(int, int, const termios *);
  int (*getSize)(int, void *);
};

const DarwinSessionIo *&darwinSessionIoOverride() noexcept;
const DarwinSessionIo &darwinSessionIo() noexcept;
#endif

const PosixIo &nativePosixIo() noexcept;
int pollTimeout(TerminalDeadline deadline, std::chrono::milliseconds cadence, TerminalDeadline now) noexcept;
// Darwin requires a stable descriptor with F_GETNOSIGPIPE enabled. An
// unprepared descriptor fails closed; only the session owner changes flags.
ssize_t writeWithoutSigpipe(int descriptor, const void *bytes, std::size_t count) noexcept;
TerminalRead readPosix(int descriptor, std::size_t limit, TerminalDeadline deadline, std::stop_token stop,
                       const PosixIo &io);
TerminalWrite flushPosix(int descriptor, const std::string &bytes, std::size_t &offset, TerminalDeadline deadline,
                         std::stop_token stop, std::chrono::milliseconds cadence, const PosixIo &io,
                         bool readyOnly = false);

} // namespace portals::detail
