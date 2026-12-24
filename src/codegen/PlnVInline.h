/// Inlining: calls replaced by copies of the callees' bodies, before the other
/// transforms (Optimization.md 3).
///
/// @file PlnVInline.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <functional>
#include <set>
#include "PlnVProg.h"

// The most virtual instructions a function may have to be expanded at every call.
constexpr int InlineMaxSize = 20;

// The instructions counted against InlineMaxSize: those that emit code once
// the transforms that follow have dropped what they make unneeded, copies
// aside.
int inlineSize(const VFunc& func);

// The functions of a VProg, its calls expanded, that another module may
// expand: exported, not recursive, of at most maxSize instructions, naming no
// function or static variable it keeps to itself.
std::set<string> inlineCandidates(const VProg& prog, int maxSize = InlineMaxSize);

// Another module's VProg, its own calls already expanded; null when its body is
// not at hand.
using InlineSource = std::function<const VProg*(const string& module)>;

void inlineCalls(VProg& prog, const InlineSource& source = {}, int maxSize = InlineMaxSize);
