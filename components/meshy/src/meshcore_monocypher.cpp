// SPDX-License-Identifier: BSD-3-Clause
//
// src/meshcore_monocypher.cpp
//
// Compiles Monocypher's core, src/monocypher/monocypher.c, for the MeshCore
// side's mbedTLS backend. That file is third-party code under its own
// licence, vendored unchanged; see src/monocypher/README.md.
//
// It is compiled here as C++ with MONOCYPHER_CPP_NAMESPACE set, a switch
// Monocypher provides, so every symbol it defines is in namespace
// meshy_meshcore_monocypher and cannot collide with a Monocypher the
// application links itself.
//
// Only the mbedTLS backend needs this file (and
// meshcore_ed25519_monocypher.cpp beside it). Compiling it into a build
// that uses OpenSSL is harmless: nothing refers to it.

// The warning set meshy's own code is held to is not Monocypher's.
#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic push
  #pragma GCC diagnostic ignored "-Wold-style-cast"
  #pragma GCC diagnostic ignored "-Wconversion"
  #pragma GCC diagnostic ignored "-Wsign-conversion"
  #pragma GCC diagnostic ignored "-Wshadow"
  #pragma GCC diagnostic ignored "-Wcast-align"
  #pragma GCC diagnostic ignored "-Wpedantic"
#endif

#define MONOCYPHER_CPP_NAMESPACE meshy_meshcore_monocypher
#include "monocypher/monocypher.c"

#if defined(__GNUC__) || defined(__clang__)
  #pragma GCC diagnostic pop
#endif
