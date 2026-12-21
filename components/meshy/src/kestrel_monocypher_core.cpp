// SPDX-License-Identifier: BSD-3-Clause
//
// src/kestrel_monocypher_core.cpp
//
// Compiles Monocypher's core (src/monocypher/monocypher.c, vendored
// unchanged) as C++ in namespace `meshy_kestrel_monocypher` for the
// meshy::kestrel Monocypher crypto backend.

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wold-style-cast"
  #pragma GCC diagnostic ignored "-Wconversion"
  #pragma GCC diagnostic ignored "-Wsign-conversion"
  #pragma GCC diagnostic ignored "-Wshadow"
  #pragma GCC diagnostic ignored "-Wcast-align"
  #pragma GCC diagnostic ignored "-Wpedantic"
  #pragma GCC diagnostic ignored "-Wunused-function"
#endif

#define MONOCYPHER_CPP_NAMESPACE meshy_kestrel_monocypher
#include "monocypher/monocypher.c"

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif
