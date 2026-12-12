/// Inlining: calls to the module's own functions replaced by copies of their
/// bodies, before the other transforms (SpecAndDesign 3.5).
///
/// @file PlnVInline.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include "PlnVProg.h"

// The most virtual instructions a function may have to be expanded at every call.
constexpr int InlineMaxSize = 20;

// The instructions counted against InlineMaxSize: those that emit code.
int inlineSize(const VFunc& func);

void inlineCalls(VProg& prog, int maxSize = InlineMaxSize);
