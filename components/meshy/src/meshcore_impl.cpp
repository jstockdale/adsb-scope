// SPDX-License-Identifier: BSD-3-Clause
//
// src/meshcore_impl.cpp
//
// The sole translation unit that asks <meshy/meshcore/meshcore.h> to emit
// the implementation bodies of inline-defined-but-not-quite-header-only
// functions (the `#ifdef MESHY_MESHCORE_IMPLEMENTATION` blocks) and the
// backend-selected `default_backend()`.  See meshcore.h for the
// full stb-style pattern.
//
// Which backend is chosen is decided by the build system: the desktop
// CMakeLists.txt and the ESP-IDF component manifest each pass exactly
// one MESHY_MESHCORE_CRYPTO_USE_* macro on the compile command line.

#define MESHY_MESHCORE_IMPLEMENTATION
#include "meshy/meshcore/meshcore.h"
