#pragma once
#include "VectorISA.h"

// Determine whether SSE4.1/SSE4.2 and SSSE3 are guaranteed by the compilation
// target. GCC/Clang/Clang-CL define __SSE4_1__/__SSE4_2__/__SSSE3__ when
// enabled; MSVC defines __AVX__ under /arch:AVX* and receives
// MULTIPAD4_SIMD_SSE4_2 from CMake when /arch:SSE4.2+ is verified.
// Never infer SSE4 support from _MSC_VER alone.
#if !NP2_TARGET_ARM && (defined(__SSE4_2__) || defined(__AVX__) || defined(MULTIPAD4_SIMD_SSE4_2))
#define MULTIPAD4_USE_SSE4_2 1
#define MULTIPAD4_USE_SSE4_1 1
#elif !NP2_TARGET_ARM && defined(__SSE4_1__)
#define MULTIPAD4_USE_SSE4_2 0
#define MULTIPAD4_USE_SSE4_1 1
#else
#define MULTIPAD4_USE_SSE4_2 0
#define MULTIPAD4_USE_SSE4_1 0
#endif

#if !NP2_TARGET_ARM && (defined(__SSSE3__) || MULTIPAD4_USE_SSE4_1)
#define MULTIPAD4_USE_SSSE3 1
#else
#define MULTIPAD4_USE_SSSE3 0
#endif
