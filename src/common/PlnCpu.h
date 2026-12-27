/// The levels of x86-64 processors code is compiled for.
///
/// @file PlnCpu.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once

#include <string>

// Named as gcc's -march and the x86-64 ABI name them: what every x86-64 has
// (SSE2), and up to SSE4.2.
#define PALAN_CPU_BASE "x86-64"
#define PALAN_CPU_V2 "x86-64-v2"

inline bool isCpuLevel(const std::string& cpu)
{
	return cpu == PALAN_CPU_BASE || cpu == PALAN_CPU_V2;
}

// The newest of the levels this machine runs.
inline std::string nativeCpuLevel()
{
	return __builtin_cpu_supports("x86-64-v2") ? PALAN_CPU_V2 : PALAN_CPU_BASE; // LCOV_EXCL_BR_LINE -- the machine's
}
