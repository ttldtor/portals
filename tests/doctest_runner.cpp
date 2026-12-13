// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0

#define DOCTEST_CONFIG_USE_STD_HEADERS
#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include <doctest.h>

// Keep these checks after doctest implementation for Clang/libstdc++ constexpr instantiation.
// https://github.com/llvm/llvm-project/issues/73232
#include "support/text_value_compile_time.hpp"
