/// Path helpers shared by the memory safety check files.
///
/// @file PlnSaSafetyInternal.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <string>
#include <vector>
#include <set>
#include <map>
#include <algorithm>
#include <nlohmann/json.hpp>
#include "PlnSaSafety.h"

using namespace std;
using json = nlohmann::json;

// In a set of the warnings silenced, `#unsafe`: every error and warning of the checks.
const string UnsafeMark = "*";
inline bool silencesAll(const set<string>& allowed) { return allowed.count(UnsafeMark) > 0; }

inline const set<string>& allowedOf(const PlnSaSafety::GivenUse& u) { return u.allowed; }
inline const set<string>& allowedOf(const PlnSaSafety::GivenLoop::BorrowUse& b) { return b.use.allowed; }
// A loop's first use of a path is checked again at its end, but one in `#unsafe`
// gives way to a later one outside it.
template<class U> void exposeUse(map<string, U>& uses, const string& path, U use)
{
	auto at = uses.find(path);
	if (at == uses.end()) uses.emplace(path, move(use));
	else if (silencesAll(allowedOf(at->second)) && !silencesAll(allowedOf(use))) at->second = move(use);
}

inline vector<string> givenSteps(const string& path)
{
	vector<string> steps;
	size_t at = 0;
	for (size_t sep; (sep = path.find(PlnSaSafety::GivenStepSep, at)) != string::npos; at = sep + 1)
		steps.push_back(path.substr(at, sep - at));
	steps.push_back(path.substr(at));
	return steps;
}

inline string joinGivenSteps(const vector<string>& steps)
{
	string path = steps[0];
	for (size_t i = 1; i < steps.size(); i++) path += PlnSaSafety::GivenStepSep + steps[i];
	return path;
}



inline bool isBelowPath(const string& path, const string& above)
{
	return path.size() > above.size() && path.compare(0, above.size(), above) == 0
	    && path[above.size()] == PlnSaSafety::GivenStepSep;
}

// A record through an index that may be any element says nothing for certain.
inline bool isUncertainPath(const string& path)
{
	for (auto& step : givenSteps(path))
		if (step == "[]") return true;
	return false;
}

template <class Paths>
void eraseBelow(Paths& paths, const string& above)
{
	for (auto it = paths.upper_bound(above); it != paths.end() && it->first.compare(0, above.size(), above) == 0;)
		it = isBelowPath(it->first, above) ? paths.erase(it) : next(it);
}

// Replaces the steps of a given path at `at` by "[]": what it records is no
// longer certain.
template <class Paths>
void makeUncertain(Paths& paths, const string& path, const vector<size_t>& at)
{
	vector<string> steps = givenSteps(path);
	for (size_t i : at) steps[i] = "[]";
	auto st = paths[path];
	paths.erase(path);
	auto& to = paths[joinGivenSteps(steps)];
	if (st.given && !to.given) to.shown = st.shown;
	to.guaranteed = (to.given && to.guaranteed) || (st.given && st.guaranteed);
	to.given = to.given || st.given;
}

// Elements at different constant indices are different; any other two indices
// may name the same element.
inline bool mayBeSameStep(const string& a, const string& b)
{
	if (a == b) return true;
	if (a[0] != '[' || b[0] != '[') return false;
	auto computed = [](const string& s) { return s == "[]" || s.compare(0, 2, "[=") == 0; };
	return computed(a) || computed(b);
}

// A path given away, with '&' or without as `guaranteed` says, that a use of
// `path` meets: one that may be it or above it, or with `whole`, one below it
// too. One without '&' is not met where the use is shown filled.
template <class Paths>
const typename Paths::mapped_type* metGiven(const Paths& paths, const string& path, bool whole, bool guaranteed)
{
	vector<string> used = givenSteps(path);
	for (auto it = paths.lower_bound(used[0]); it != paths.end() && it->first.compare(0, used[0].size(), used[0]) == 0; ++it) {
		if (!it->second.given || it->second.guaranteed != guaranteed) continue;
		vector<string> steps = givenSteps(it->first);
		if (steps[0] != used[0] || (steps.size() > used.size() && !whole)) continue;
		size_t common = min(steps.size(), used.size());
		if (!equal(steps.begin() + 1, steps.begin() + common, used.begin() + 1, mayBeSameStep)) continue;
		if (!guaranteed) {
			auto shown = paths.find(joinGivenSteps(vector<string>(used.begin(), used.begin() + common)));
			if (shown != paths.end() && shown->second.filled) continue;
		}
		return &it->second;
	}
	return nullptr;
}

// Whether the nearest record above a path without one says what is below it
// may be empty.
template <class Paths>
bool inheritsMaybe(const Paths& paths, const string& path)
{
	vector<string> steps = givenSteps(path);
	for (size_t n = steps.size() - 1; n > 0; n--) {
		auto st = paths.find(joinGivenSteps(vector<string>(steps.begin(), steps.begin() + n)));
		if (st != paths.end()) return st->second.maybeBelow;
	}
	return false;
}

// What a 'for' leaves for the check of a use repeated when it ends: an
// element its index named in an earlier iteration is not the one it names
// in the next.
template <class Flow>
Flow forgetEarlierIterations(Flow flow, const string& path, const string& index)
{
	if (index.empty()) return flow;
	json id = {{"expr-type","id"},{"name",index}}; // LCOV_EXCL_BR_LINE
	string bare = "[=" + id.dump() + "]";
	vector<string> used = givenSteps(path);
	for (auto it = flow.paths.begin(); it != flow.paths.end();) {
		vector<string> steps = givenSteps(it->first);
		bool other = false;
		for (size_t i = 1; i < min(steps.size(), used.size()); i++)
			other = other || (steps[i] == bare && used[i] == bare);
		it = other ? flow.paths.erase(it) : next(it);
	}
	return flow;
} // LCOV_EXCL_BR_LINE
