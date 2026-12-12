/// Inlining: calls replaced by copies of the callees' bodies, before the other
/// transforms (SpecAndDesign 3.5).
///
/// @file PlnVInline.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <functional>
#include "PlnVProg.h"

// The most virtual instructions a function may have to be expanded at every call.
constexpr int InlineMaxSize = 20;

// The instructions counted against InlineMaxSize: those that emit code.
int inlineSize(const VFunc& func);

// Another module's VProg, its own calls already expanded; null when its body is
// not at hand.
using InlineSource = std::function<const VProg*(const string& module)>;

void inlineCalls(VProg& prog, const InlineSource& source = {}, int maxSize = InlineMaxSize);
