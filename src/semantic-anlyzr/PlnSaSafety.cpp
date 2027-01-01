/// Memory safety checks of palan-sa (SpecAndDesign 3.4, 3.13).
///
/// @file PlnSaSafety.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <algorithm>
#include <functional>
#include "PlnSaSafety.h"
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"
#include "PlnSaSafetyInternal.h"
// The path of the caller's storage a borrow parameter points into, apart
// from the parameter's own, as a local borrow's is apart from the storage it
// points into; no name starts with the mark.
string PlnSaSafety::paramStorage(const string& name)
{
	return "*" + name;
}

// The variable a path is in, as shown.
string PlnSaSafety::pathVar(const string& path)
{
	string var = givenSteps(path)[0];
	return var.starts_with('*') ? var.substr(1) : var;
}


// A warning names its kind, which `#allow(<kind>)` before the statement
// silences. The same statement may be analyzed twice (pending-alias), so a
// warning is given once.
void PlnSaSafety::warn(const string& kind, const json& locNode, const string& message,
                       const set<string>* allowed)
{
	set<string> now = allowed ? *allowed : allowedWarnings();
	if (now.count(kind) || silencesAll(now)) return;
	string text = q_.locPrefix(locNode, "warning") + message + " [" + kind + "]";
	if (warned_.insert(text).second) cerr << text << endl;
}

void PlnSaSafety::fail(const json& locNode, const string& message, const set<string>* allowed)
{
	if (silencesAll(allowed ? *allowed : allowedWarnings())) return;
	cerr << q_.locPrefix(locNode) << message << endl;
	exit(1);
}

set<string> PlnSaSafety::allowedWarnings() const
{
	set<string> all;
	for (auto& s : allowStack_) all.insert(s.begin(), s.end());
	return all;
}

void PlnSaSafety::pushAllow(const json& stmt)
{
	static const set<string> kinds = {"maybe_empty", "maybe_freed", "aliased_arg", "left_empty", "maybe_not_c"}; // LCOV_EXCL_BR_LINE
	set<string> allowed;
	for (auto& k : stmt.value("allow", json::array())) {
		string kind = k.get<string>();
		if (!kinds.count(kind)) {
			cerr << q_.locPrefix(stmt) << PlnSaMessage::getMessage(E_UnknownWarningKind, kind) << endl;
			exit(1);
		}
		allowed.insert(kind);
	}
	if (stmt.value("unsafe", false)) allowed.insert(UnsafeMark);
	allowStack_.push_back(move(allowed));
}

// A variable or a part of one that has given its value away holds NULL, so
// any use of it, or of what is below it, is an error until '->>' fills it
// again. A use a loop's head reaches is checked again when the loop ends,
// against what its iterations leave.
void PlnSaSafety::checkNotGiven(const string& path, const json& locNode, const Located* at)
{
	if (!given_.flow.reachable || path == notUsePath_) return;
	int since = 0;
	vector<string> steps = givenSteps(path);
	string prefix;
	for (size_t i = 0; i < steps.size(); i++) {
		prefix += (i ? string(1, GivenStepSep) : "") + steps[i]; // LCOV_EXCL_BR_LINE
		auto st = given_.flow.paths.find(prefix);
		if (st == given_.flow.paths.end()) continue;
		if (st->second.given && !isUncertainPath(prefix)) {
			fail(locNode, PlnSaMessage::getMessage(st->second.unfilled ? E_UseUnfilled : E_UseAfterGiven, st->second.shown));
			break;
		}
		since = max(since, st->second.since);
	}
	if (auto st = metGiven(given_.flow.paths, path, false, true))
		fail(locNode, PlnSaMessage::getMessage(E_GuaranteedMaybeGiven, st->shown));
	else if (auto st = metGiven(given_.flow.paths, path, false, false))
		warn("maybe_empty", locNode, PlnSaMessage::getMessage(W_MaybeGivenElem, st->shown));
	if (given_.loops.empty()) return;
	GivenUse use{locNode, allowedWarnings()};
	if (at && at->written && at->written->key != path) {
		use.written = at->written->key;
		use.pointees = stepOrigins(given_.flow, use.written);
	}
	for (auto& loop : given_.loops)
		if (loop.entry > since) exposeUse(loop.exposed, path, use);
}

// The latest loop entry count at which the path, what is above it or what is
// below it was declared or filled.
int PlnSaSafety::givenSince(const string& path) const
{
	int since = 0;
	vector<string> steps = givenSteps(path);
	string prefix;
	for (size_t i = 0; i < steps.size(); i++) {
		prefix += (i ? string(1, GivenStepSep) : "") + steps[i]; // LCOV_EXCL_BR_LINE
		auto st = given_.flow.paths.find(prefix);
		if (st != given_.flow.paths.end()) since = max(since, st->second.since);
	}
	for (auto it = given_.flow.paths.upper_bound(path); it != given_.flow.paths.end() && it->first.compare(0, path.size(), path) == 0; ++it)
		if (isBelowPath(it->first, path)) since = max(since, it->second.since);
	return since;
}

// A '&' value must be filled wherever it can be seen from outside, and what
// holds it is seen once it is used as a whole: given to a call (a borrow of
// it too), stored, returned or copied. Merely reaching an element through it
// is not such a use.
void PlnSaSafety::checkHolderFilled(const json& location, const json* place)
{
	checkHolderFilled(locate(location, place));
}

void PlnSaSafety::checkHolderFilled(const Located& at)
{
	if (!at.written) return;
	const string& written = at.written->key;
	if (written.empty() || written == notUsePath_ || written == throughPath_) return;
	checkSeenFilled(at.path->key, at.location);
}

void PlnSaSafety::checkSeenFilled(const string& path, const json& locNode)
{
	if (!given_.flow.reachable) return;
	if (auto st = metGiven(given_.flow.paths, path, true, true)) {
		fail(locNode, PlnSaMessage::getMessage(E_GuaranteedLeftEmpty, st->shown));
		return;
	}
	for (auto& [p, st] : given_.flow.paths)
		if (st.maybeGuaranteed && (p == path || isBelowPath(p, path))) {
			warn("maybe_empty", locNode, PlnSaMessage::getMessage(W_MaybeEmptyLent, st.shown));
			break;
		}
	int since = givenSince(path);
	for (auto& loop : given_.loops)
		if (loop.entry > since) exposeUse(loop.exposedWhole, path, GivenUse{locNode, allowedWarnings()});
}

// The caller sees what it lent the function, and the named return values.
void PlnSaSafety::checkFilledAtExit(const json& locNode, PlnSaMessageCode leftEmpty)
{
	for (auto& name : given_.seenAtExit) checkSeenFilled(name, locNode);
	if (!given_.flow.reachable) return;
	for (auto& name : given_.lentAtExit)
		if (const GivenState* st = givenAtOrBelow(name))
			warn("left_empty", locNode, PlnSaMessage::getMessage(leftEmpty, st->shown));
}

// `path`, or a path below it, given away without '&', if one is.
const PlnSaSafety::GivenState* PlnSaSafety::givenAtOrBelow(const string& path) const
{
	for (auto& [p, st] : given_.flow.paths)
		if (st.given && !st.guaranteed && (p == path || isBelowPath(p, path))) return &st;
	return nullptr;
}

// A call may read a global the function sees, through a Palan function it
// reaches, or one a C function calls back; it leaves it filled, though a
// pointer without '&' may have been changed to an empty one.
void PlnSaSafety::noteCallOnGlobals(const json& locNode)
{
	for (auto& name : given_.globals) {
		if (!given_.flow.reachable) break;
		checkSeenFilled(name, locNode);
		if (const GivenState* st = givenAtOrBelow(name))
			warn("left_empty", locNode, PlnSaMessage::getMessage(W_LeftEmptyAtCall, st->shown));
		given_.pending.push_back({GivenEvent::Kind::Lend, name, name});
		if (given_.changedByCalls.count(name)) {
			given_.pending.push_back({GivenEvent::Kind::Fill, name, name});
			given_.pending.back().maybe = true;
		}
	}
} // LCOV_EXCL_BR_LINE

// `s:e` of a range of elements as written, each bound as an index is shown.
string PlnSaSafety::rangeShown(const json& range)
{
	string text;
	auto bound = [&](const char* key) {
		if (!range.contains(key)) return;
		string shown;
		givenIndexStep(range[key], shown);
		text += shown;
	};
	bound("start");
	text += ":";
	bound("end");
	return text;
} // LCOV_EXCL_LINE -- only exception cleanup is attributed here

// An index as a step of a path: a constant, a computation of local variables
// and constants (the same element while none of them is written), or "[]".
string PlnSaSafety::givenIndexStep(const json& index, string& shown)
{
	const FoldedExpr keyFolded = q_.foldConstExpr(index);
	const json& key = *keyFolded;
	if (key.value("expr-type", "") == "lit-str") {
		shown = "\"" + key["value"].get<string>() + "\"";
		return "[" + shown + "]";
	}
	if (optional<ConstVal> c = q_.evalConst(index); c && c->kind != ConstVal::Kind::Flo) {
		shown = c->kind == ConstVal::Kind::Int ? to_string(c->i) : to_string(c->u);
		return "[" + shown + "]";
	}
	function<bool(const json&, string&)> computed = [&](const json& e, string& text) {
		string et = e.value("expr-type", "");
		if (et == "id") {
			const string& name = e["name"].get_ref<const string&>();
			text = name;
			return q_.findVar(name) && !q_.isGlobalName(name) && !q_.isEscaped(name);
		}
		if (et == "lit-int" || et == "lit-uint") {
			text = e["value"].get<string>();
			return true;
		}
		static const map<string, string> ops = {{"add","+"}, {"sub","-"}, {"mul","*"}, {"div","/"}, {"mod","%"}}; // LCOV_EXCL_BR_LINE
		auto op = ops.find(et);
		string l, r;
		if (op == ops.end() || !computed(e["left"], l) || !computed(e["right"], r)) return false;
		text = l + " " + op->second + " " + r;
		return true;
	}; // LCOV_EXCL_BR_LINE
	if (!computed(key, shown)) {
		shown = "...";
		return string("[]");
	}
	function<json(json)> withoutLoc = [&](json e) {
		if (e.is_object()) e.erase("loc");
		if (e.is_structured()) for (auto& child : e) child = withoutLoc(move(child));
		return e;
	};
	return "[=" + withoutLoc(key).dump() + "]";
}

void PlnSaSafety::noteGiven(GivenEvent::Kind kind, const json& location, const json* place)
{
	if (kind == GivenEvent::Kind::Give && location.value("expr-type", "") == "id" && q_.isRetParam(location["name"])) { // LCOV_EXCL_BR_LINE
		fail(location, PlnSaMessage::getMessage(E_RetParamGiven, location["name"].get<string>()));
	}
	if (isPartExpr(location) && !place) {
		json above = placeOf(partOwner(location));
		return noteGiven(kind, location, &above);
	}
	optional<GivenPath> p = givenPath(location, false, place);
	if (!p) return;
	given_.pending.push_back({kind, p->key, p->shown,
	                          kind == GivenEvent::Kind::Give && writtenTypeAt(location, place).value("guaranteed", false)}); // LCOV_EXCL_BR_LINE
	if (location.value("expr-type", "") != "id")
		if (set<Origin> origins = storageOriginsAt(location, place); !exactStorage(origins))
			noteGivenThrough(kind, origins, p->shown);
} // LCOV_EXCL_BR_LINE

// Whether a location in a local variable may hold no value, as far as the
// flow shows: '&' always holds one where it is not given away, and a borrow
// without it is NULL unless the flow shows what it was given.
bool PlnSaSafety::mayBeEmpty(const json& location, const json* place)
{
	json written = writtenTypeAt(location, place);
	if (written.value("guaranteed", false)) return false;
	optional<GivenPath> p = givenPath(location, false, place);
	if (!p) return false;
	auto& paths = given_.flow.paths;
	auto exact = paths.find(p->key);
	if (exact != paths.end()) return exact->second.given || exact->second.maybe;
	return written.value("type-kind", "") == "pntr" || inheritsMaybe(paths, p->key); // LCOV_EXCL_BR_LINE
}

// A value given where '&' is required: a location as the flow shows it, the
// result of a call by the '&' its declaration writes, and any other as made.
// `place`: that of the location it reads, below a cast or a transfer.
bool PlnSaSafety::valueMayBeEmpty(const json& value, const json* place)
{
	string et = value.value("expr-type", "");
	if (et == "transfer") return valueMayBeEmpty(value["value"], place);
	if (et == "id" || et == "field-access" || et == "arr-index") return mayBeEmpty(value, place);
	if (isNullPtrLit(*q_.foldConstExpr(value))) return true;
	if (et == "cast") {
		const json& target = value["target-type"];
		if (target.value("type-kind", "") != "pntr") return false;
		return !target.value("guaranteed", false) && valueMayBeEmpty(value["src"], place);
	}
	if (et == "call") {
		return !q_.returnsGuaranteed(value["name"].get<string>());
	}
	return et == "member-call" || et == "chain-call" || et == "call-ptr";
}

void PlnSaSafety::checkGuaranteedGiven(const json& written, const json& value, const json& locNode, const json* place)
{
	if (!written.is_object() || !written.value("guaranteed", false) || !given_.flow.reachable) return; // LCOV_EXCL_BR_LINE
	if (written.value("type-kind", "") == "pntr" && isNullPtrLit(*q_.foldConstExpr(value))) { // LCOV_EXCL_BR_LINE
		cerr << q_.locPrefix(value.contains("loc") ? value : locNode) // LCOV_EXCL_BR_LINE
		     << PlnSaMessage::getMessage(E_NullToGuaranteedBorrow, q_.typeDisplayName(written)) << endl;
		exit(1);
	}
	if (valueMayBeEmpty(value, place))
		warn("maybe_empty", value.contains("loc") ? value : locNode, PlnSaMessage::getMessage(W_MaybeEmptyGuarantee, // LCOV_EXCL_BR_LINE
			q_.typeDisplayName(written)));
}

// The element of an array or dictionary as written: what is below its levels,
// and below a borrow of them.
json PlnSaSafety::writtenLeafOf(json written)
{
	auto level = [](const json& t) { string tk = t.value("type-kind", ""); return tk == "arr" || tk == "dict"; };
	while (written.is_object()
	       && (level(written) || (written.value("type-kind", "") == "pntr" && level(written["base-type"])))) // LCOV_EXCL_BR_LINE
		written = json(written["base-type"]);
	return written;
}

// A borrow bound with '->' holds what it is given; '@&' is checked first.
void PlnSaSafety::noteBorrowRebound(const json& target, const json& value, const json& locNode,
                                    const json* targetPlace, const json* valuePlace)
{
	BOOST_ASSERT(!isPartExpr(target) || targetPlace);
	json written = writtenTypeAt(target, targetPlace);
	if (written.value("type-kind", "") != "pntr") return;
	checkGuaranteedGiven(written, value, locNode, valuePlace);
	optional<GivenPath> p = givenPath(target, false, targetPlace);
	if (!p || !given_.flow.reachable) return; // LCOV_EXCL_BR_LINE
	eraseBelow(given_.flow.paths, p->key);
	GivenState& st = given_.flow.paths[p->key];
	st.maybe = !written.value("guaranteed", false) && valueMayBeEmpty(value, valuePlace);
	st.filled = !st.maybe;
}

// A writable borrow typed `to` of a location typed `from` may empty the
// elements `from` marks '&' when `to` does not mark them.
bool PlnSaSafety::weakensGuarantee(const json& from, const json& to) const
{
	auto unwrap = [](const json* t) {
		while (t->value("type-kind", "") == "pntr" || t->value("type-kind", "") == "embed") t = &(*t)["base-type"]; // LCOV_EXCL_BR_LINE
		return t;
	};
	const json* f = unwrap(&from);
	const json* t = unwrap(&to);
	auto level = [](const json* x) { string tk = x->value("type-kind", ""); return tk == "arr" || tk == "dict"; };
	while (level(f) && level(t)) {
		f = &(*f)["base-type"];
		t = &(*t)["base-type"];
		if (f->value("guaranteed", false) && !t->value("guaranteed", false)) return true;
	}
	return false;
}

// An index computed from `name` names another element once `name` is
// written, and what was below `name` is replaced.
void PlnSaSafety::noteVarWritten(GivenFlow& flow, const string& name)
{
	eraseBelow(flow.paths, name);
	string reads = "\"name\":\"" + name + "\"";
	vector<pair<string, vector<size_t>>> changed;
	for (auto& [path, st] : flow.paths) {
		vector<string> steps = givenSteps(path);
		vector<size_t> at;
		for (size_t i = 1; i < steps.size(); i++)
			if (steps[i].compare(0, 2, "[=") == 0 && steps[i].find(reads) != string::npos) at.push_back(i);
		if (!at.empty()) changed.push_back({path, move(at)});
	}
	for (auto& [path, at] : changed) makeUncertain(flow.paths, path, at);
}

// '->>' fills the target (noteTransferredValue tells with what); '->' writes
// into what it holds, which must be there, and may fill what is below it.
void PlnSaSafety::noteStoreTarget(const json& stmt, const json& target, const json* place)
{
	bool transfer = stmt.value("ownership-transfer", false);
	optional<GivenPath> p = givenPath(target, false, place);
	if (p && !transfer) checkNotGiven(p->key, target.contains("loc") ? target : stmt);
	noteGiven(transfer ? GivenEvent::Kind::Fill : GivenEvent::Kind::Lend, target, place);
}

// The value '->>' fills the target with, once analyzed: the fill noteStoreTarget
// noted may leave the target empty.
void PlnSaSafety::noteTransferredValue(const json& stmt, const json& target, const json* targetPlace,
                                       const json* valuePlace)
{
	const json& value = stmt["value"];
	bool maybe = valueMayBeEmpty(value, valuePlace);
	checkGuaranteedGiven(writtenTypeAt(target, targetPlace), value, stmt, valuePlace);
	optional<GivenPath> p = maybe ? givenPath(target, false, targetPlace) : nullopt;
	if (!p) return;
	auto e = find_if(given_.pending.rbegin(), given_.pending.rend(), [&](const GivenEvent& ev) {
		return ev.kind == GivenEvent::Kind::Fill && ev.path == p->key;
	});
	BOOST_ASSERT(e != given_.pending.rend());
	e->maybe = true;
}

void PlnSaSafety::forgetGivenPaths(const string& name)
{
	eraseBelow(given_.flow.paths, name);
	given_.flow.paths.erase(name);
	eraseBelow(given_.flow.origins, name);
	given_.flow.origins.erase(name);
	eraseBelow(given_.flow.originsSince, name);
	given_.flow.originsSince.erase(name);
}

// Where `cond` is `whenTrue`, what it compares with NULL is shown filled.
void PlnSaSafety::noteNonNull(const json& cond, bool whenTrue)
{
	string et = cond.value("expr-type", "");
	if ((et == "logical-and" && whenTrue) || (et == "logical-or" && !whenTrue)) {
		noteNonNull(cond["left"], whenTrue);
		noteNonNull(cond["right"], whenTrue);
		return;
	}
	if (et == "logical-not") return noteNonNull(cond["operand"], !whenTrue);
	if (et != "cmp" || cond["op"] != (whenTrue ? "!=" : "==")) return;
	const FoldedExpr left = q_.foldConstExpr(cond["left"]), right = q_.foldConstExpr(cond["right"]);
	const json& tested = isNullPtrLit(*left) ? cond["right"] : isNullPtrLit(*right) ? cond["left"] : json(); // LCOV_EXCL_BR_LINE
	optional<GivenPath> p = tested.is_null() ? nullopt : givenPath(tested);
	if (!p) return;
	GivenState& st = given_.flow.paths[p->key];
	st.given = st.maybe = false;
	st.filled = true;
}

void PlnSaSafety::applyPendingGiven()
{
	litItemPlaces_.clear();
	if (given_.flow.reachable) {
		auto& paths = given_.flow.paths;
		// A statement stores after it gives what its value takes, and a call it
		// lends a borrow to may fill what was given.
		stable_sort(given_.pending.begin(), given_.pending.end(),
		            [](const GivenEvent& a, const GivenEvent& b) { return a.kind < b.kind; });
		for (auto& ev : given_.pending) {
			eraseBelow(paths, ev.path);
			if (ev.kind != GivenEvent::Kind::Give) {
				// What may be the same element is no longer certainly empty.
				vector<string> filled = givenSteps(ev.path);
				vector<pair<string, vector<size_t>>> changed;
				for (auto& [path, st] : paths) {
					if (!st.given || path == ev.path || isUncertainPath(path)) continue;
					vector<string> steps = givenSteps(path);
					if (steps.size() < filled.size() || steps[0] != filled[0]) continue;
					vector<size_t> at;
					bool may = true;
					for (size_t i = 1; i < filled.size() && may; i++) {
						may = mayBeSameStep(filled[i], steps[i]);
						if (may && filled[i] != steps[i]) at.push_back(i);
					}
					if (may && !at.empty()) changed.push_back({path, move(at)}); // LCOV_EXCL_BR_LINE
				}
				for (auto& [path, at] : changed) makeUncertain(paths, path, at);
			}
			if (ev.kind == GivenEvent::Kind::Lend) {
				if (ev.maybe) paths[ev.path].maybeBelow = true;
				continue;
			}
			GivenState& st = paths[ev.path];
			st.given = ev.kind == GivenEvent::Kind::Give;
			st.guaranteed = ev.guaranteed;
			st.maybe = st.maybeBelow = ev.maybe;
			st.maybeGuaranteed = false;
			st.filled = !st.given;
			st.unfilled = false;
			if (st.given) st.shown = ev.shown;
			else st.since = given_.seq;
		}
	}
	given_.pending.clear();
}

// Given on any path is given; a use is checked against the oldest fill.
void PlnSaSafety::mergeGivenFlow(GivenFlow& into, const GivenFlow& from)
{
	if (!from.reachable) return;
	if (!into.reachable) {
		into = from;
		return;
	}
	for (auto& [path, st] : into.paths) {
		auto f = from.paths.find(path);
		GivenState other = f == from.paths.end() ? GivenState{} : f->second; // LCOV_EXCL_BR_LINE
		if (!st.given && other.given) st.shown = other.shown;
		if (!st.maybeGuaranteed && other.maybeGuaranteed && !st.given) st.shown = other.shown;
		st.guaranteed = (st.given && st.guaranteed) || (other.given && other.guaranteed);
		st.unfilled = st.given ? st.unfilled && (!other.given || other.unfilled) : other.unfilled;
		st.given = st.given || other.given;
		st.since = min(st.since, other.since);
		st.maybe = st.maybe || other.maybe || (f == from.paths.end() && inheritsMaybe(from.paths, path));
		st.maybeBelow = st.maybeBelow || other.maybeBelow || (f == from.paths.end() && inheritsMaybe(from.paths, path));
		st.maybeGuaranteed = st.maybeGuaranteed || other.maybeGuaranteed;
		st.filled = st.filled && f != from.paths.end() && other.filled;
	}
	for (auto& [path, st] : from.paths)
		if (!into.paths.count(path)) {
			GivenState merged = st;
			bool inherited = inheritsMaybe(into.paths, path);
			merged.since = 0;
			merged.filled = false;
			merged.maybe = merged.maybe || inherited;
			merged.maybeBelow = merged.maybeBelow || inherited;
			into.paths[path] = merged;
		}
	// A record one side lacks stands there for what that side sees from above.
	map<string, set<Origin>> merged = into.origins;
	for (auto& [path, origins] : from.origins)
		if (!into.origins.count(path)) merged[path] = originsIn(into, path, false);
	for (auto& [path, origins] : into.origins)
		if (!from.origins.count(path)) {
			set<Origin> seen = originsIn(from, path, false);
			merged[path].insert(seen.begin(), seen.end());
		}
	for (auto& [path, origins] : from.origins)
		merged[path].insert(origins.begin(), origins.end());
	into.origins = move(merged);
	// A record one side has not set since may be older than either shows.
	for (auto& [path, since] : into.originsSince)
		if (!from.originsSince.count(path)) since = 0;
	for (auto& [path, since] : from.originsSince) {
		auto i = into.originsSince.find(path);
		into.originsSince[path] = i == into.originsSince.end() ? 0 : min(i->second, since);
	}
}

PlnSaSafety::Allowing PlnSaSafety::allowing(const json& stmt)
{
	pushAllow(stmt);
	return Allowing(allowStack_);
}

PlnSaSafety::Saved PlnSaSafety::enterFunction(const json& funcDef)
{
	Saved saved{move(given_), move(allowStack_)};
	given_ = {};
	allowStack_.clear();
	pushAllow(funcDef);
	return saved;
}

void PlnSaSafety::leaveFunction(Saved saved)
{
	given_ = move(saved.given);
	allowStack_ = move(saved.allow);
}

void PlnSaSafety::noteParam(const string& name, const json& written, const json& vt)
{
	if (!isOwnedBlock(vt)) {
		for (string seen : {name, paramStorage(name)}) { // LCOV_EXCL_BR_LINE
			given_.seenAtExit.push_back(seen);
			given_.lentAtExit.push_back(seen);
		} // LCOV_EXCL_BR_LINE
		// Lent read-only, it holds nothing the function stored, though a
		// result taken as possibly pointing into it may say otherwise.
		if (vt.value("mutable", false)) given_.keptAtExit.push_back(paramStorage(name));
	}
	bool marked = written.value("guaranteed", false);
	bool borrow = written.value("type-kind", "") == "pntr";
	noteDeclaring(name, written, (isOwnedBlock(vt) || borrow) && !marked, true);
}

void PlnSaSafety::noteParamDeclared(const string& name, const json& vt)
{
	bool holds = mayHoldBorrow(vt), owned = isOwnedBlock(vt);
	string storage = paramStorage(name);
	// What the caller's storage holds is the caller's, filled or not.
	if (holds) setOrigins(name, {{Origin::Kind::Param, storage}}); // LCOV_EXCL_BR_LINE
	if (holds && !owned) setOrigins(storage, {{Origin::Kind::Param, storage}}); // LCOV_EXCL_BR_LINE
	if (given_.written[name].value("type-kind", "") == "pntr") {
		GivenState& st = given_.flow.paths[storage] = {false, given_.seq};
		st.maybeBelow = st.filled = true;
	}
}

void PlnSaSafety::noteNamedRet(const json& ret, const json& locNode)
{
	const string& name = ret["name"].get_ref<const string&>();
	const json& written = ret["var-type"];
	given_.seenAtExit.push_back(name);
	given_.written[name] = written;
	if (ret.contains("init")) checkGuaranteedGiven(written, ret["init"], locNode);
	if (written.value("type-kind", "") == "pntr" && !written.value("guaranteed", false)) // LCOV_EXCL_BR_LINE
		given_.declaredMaybe[name] = {!ret.contains("init") || valueMayBeEmpty(ret["init"]), true}; // LCOV_EXCL_BR_LINE
}

void PlnSaSafety::noteDeclaring(const string& name, const json& written, bool maybe, bool maybeBelow)
{
	given_.written[name] = written;
	given_.declaredMaybe[name] = {maybe, maybeBelow};
}

void PlnSaSafety::noteDeclared(const string& name)
{
	forgetGivenPaths(name);
	GivenState& st = given_.flow.paths[name] = {false, given_.seq};
	auto declared = given_.declaredMaybe.find(name);
	if (declared != given_.declaredMaybe.end()) {
		st.maybe = declared->second.first;
		st.maybeBelow = declared->second.second;
		given_.declaredMaybe.erase(declared);
	}
	st.filled = !st.maybe;
}

void PlnSaSafety::noteStartsNull(const vector<string>& steps)
{
	string key = steps[0], shown = steps[0];
	for (size_t i = 1; i < steps.size(); i++) {
		key += string(1, GivenStepSep) + "." + steps[i];
		shown += "." + steps[i];
	}
	GivenState& st = given_.flow.paths[key];
	st = {true, given_.seq, shown};
	st.unfilled = true;
}

bool PlnSaSafety::declaredMaybeEmpty(const string& name) const
{
	// Called just after the declaration, which noted the variable.
	auto p = given_.flow.paths.find(name);
	BOOST_ASSERT(p != given_.flow.paths.end());
	return p->second.maybe;
}

void PlnSaSafety::noteVarInit(const json& written, const json& init, const json& locNode, const json* place)
{
	checkGuaranteedGiven(written, init, locNode, place);
	if (written.value("type-kind", "") == "pntr" && written.value("mutable", false) && init.value("expr-type", "") == "addr-of" // LCOV_EXCL_BR_LINE
	    && weakensGuarantee(writtenTypeAt(init["object"], place), written)) // LCOV_EXCL_BR_LINE
		if (auto p = givenPath(init["object"], false, place)) { // LCOV_EXCL_BR_LINE
			const json* root = &init["object"];
			while (root->contains("object") || root->contains("array"))
				root = &(*root)[root->contains("object") ? "object" : "array"];
			GivenState& st = given_.flow.paths[(*root)["name"].get<string>()];
			st.maybeGuaranteed = true;
			st.shown = p->shown;
		}
}

void PlnSaSafety::noteScopeEnd(const map<string, json>& vars)
{
	endScopeOrigins(vars);
	for (auto& [name, type] : vars) {
		forgetGivenPaths(name);
		given_.written.erase(name);
	}
}

void PlnSaSafety::followGlobal(const string& name, const json& written, bool maybe, bool maybeBelow)
{
	noteDeclaring(name, written, maybe && !written.value("guaranteed", false), maybeBelow);
	if (given_.globals.insert(name).second) {
		given_.lentAtExit.push_back(name);
		given_.keptAtExit.push_back(name);
	}
	if (written.value("type-kind", "") == "pntr" && !written.value("guaranteed", false))
		given_.changedByCalls.insert(name);
}

// C may change a pointer it holds at any call, which only `#strict` warns of.
void PlnSaSafety::followCGlobal(const string& name, const json& type)
{
	if (given_.globals.count(name)) return;
	followGlobal(name, type, strict_ && type.value("type-kind", "") == "pntr", strict_);
	if (!strict_) given_.changedByCalls.erase(name);
	noteDeclared(name);
}

void PlnSaSafety::noteBreak()
{
	// A 'break' outside a loop of its own function is rejected before this.
	BOOST_ASSERT(!given_.loops.empty());
	mergeGivenFlow(given_.loops.back().exit, given_.flow);
	given_.flow.reachable = false;
}

void PlnSaSafety::noteContinue()
{
	BOOST_ASSERT(!given_.loops.empty());
	mergeGivenFlow(given_.loops.back().back, given_.flow);
	given_.flow.reachable = false;
}

// The loop reads the range's elements at the head of each iteration, so a
// change through another borrow ends what it reads.
void PlnSaSafety::enterRangeLoop(const vector<HeldRange>& ranges, vector<string> steps, const string& forIndex, const json& locNode)
{
	for (auto& [held, rangeLoc, place] : ranges) {
		set<Origin> origins;
		if (rangeLoc.value("expr-type", "") == "arr-range") {
			json at = arrayPlace(rangeLoc, place);
			if (isLocationExpr(rangeLoc["array"])) origins = originsBelow(containerOrigins(rangeLoc["array"], placeOrNull(at)), ValuesStep);
		} else if (isLocationExpr(rangeLoc)) {
			origins = originsBelow(containerOrigins(rangeLoc, place), ValuesStep);
		}
		setOrigins(held, move(origins));
	}
	enterLoop(move(steps), forIndex);
	for (auto& [held, rangeLoc, place] : ranges) {
		optional<GivenPath> shownRange = isLocationExpr(rangeLoc) ? givenPath(rangeLoc, true, place) : nullopt;
		given_.loops.back().exposedBorrow.emplace(held, GivenLoop::BorrowUse{{locNode, allowedWarnings()},
			shownRange ? shownRange->shown : "", {}, false, true});
	}
}

void PlnSaSafety::leaveRangeLoop(const vector<HeldRange>& ranges)
{
	leaveLoop();
	for (auto& r : ranges) {
		given_.flow.origins.erase(r.held);
		given_.flow.originsSince.erase(r.held);
	}
}

void PlnSaSafety::noteFilled(const string& name, const json* src, const json* locNode, const json* srcPlace)
{
	if (src) checkGuaranteedGiven(given_.written.count(name) ? given_.written[name] : json::object(), *src, *locNode, srcPlace);
	given_.pending.push_back({GivenEvent::Kind::Fill, name, name});
	if (src) given_.pending.back().maybe = valueMayBeEmpty(*src, srcPlace);
}

void PlnSaSafety::noteLent(const json& lent, bool through, const json* place)
{
	size_t before = given_.pending.size();
	noteGiven(GivenEvent::Kind::Lend, lent, place);
	if (through && given_.pending.size() > before)
		noteGivenThrough(GivenEvent::Kind::Lend, place ? valueOrigins(lent, false, *place) : valueOrigins(lent),
		                 given_.pending.back().shown);
}

void PlnSaSafety::enterLoop(vector<string> steps, string forIndex)
{
	GivenLoop loop{++given_.seq, {}, {}, given_.flow};
	loop.steps = move(steps);
	loop.forIndex = move(forIndex);
	given_.loops.push_back(move(loop));
} // LCOV_EXCL_BR_LINE

// The loop's head is reached from before it and from the end of each
// iteration (or a 'continue'); it is left from its head or by a 'break'.
void PlnSaSafety::leaveLoop(bool endless)
{
	GivenLoop loop = move(given_.loops.back());
	given_.loops.pop_back();
	mergeGivenFlow(loop.back, given_.flow);
	GivenFlow lastBack = loop.back;
	for (auto& name : loop.steps) noteVarWritten(loop.back, name);
	// Only a path naming the 'for' index forgets anything, so the others share one flow.
	string bareIndex = loop.forIndex.empty() ? ""
	                 : "[=" + json{{"expr-type","id"},{"name",loop.forIndex}}.dump() + "]"; // LCOV_EXCL_BR_LINE
	optional<GivenFlow> forgotten;
	auto backFor = [&](const string& path) -> const GivenFlow& {
		if (bareIndex.empty() || path.find(bareIndex) == string::npos) return loop.back;
		forgotten = forgetEarlierIterations(lastBack, path, loop.forIndex);
		for (auto& name : loop.steps) noteVarWritten(*forgotten, name);
		return *forgotten;
	};
	// A body usually lets what holds an emptied value be seen before it gives
	// that value again, so the earlier error is reported.
	for (auto& [path, use] : loop.exposedWhole) {
		if (!loop.back.reachable) break;
		const GivenFlow& back = backFor(path);
		if (auto st = metGiven(back.paths, path, true, true))
			fail(use.loc, PlnSaMessage::getMessage(E_GuaranteedLeftEmpty, st->shown), &use.allowed);
	}
	for (auto& [path, use] : loop.exposed) {
		if (!loop.back.reachable) break;
		if (!use.written.empty() && stepOrigins(loop.back, use.written) != use.pointees) continue; // LCOV_EXCL_BR_LINE
		const json& locNode = use.loc;
		vector<string> steps = givenSteps(path);
		string prefix;
		for (size_t i = 0; i < steps.size(); i++) {
			prefix += (i ? string(1, GivenStepSep) : "") + steps[i]; // LCOV_EXCL_BR_LINE
			auto st = loop.back.paths.find(prefix);
			if (st != loop.back.paths.end() && st->second.given && !isUncertainPath(prefix)) {
				fail(locNode, PlnSaMessage::getMessage(st->second.unfilled ? E_UseUnfilled : E_UseAfterGiven, st->second.shown),
				     &use.allowed);
				break;
			}
		}
		const GivenFlow& back = backFor(path);
		if (auto st = metGiven(back.paths, path, false, true))
			fail(locNode, PlnSaMessage::getMessage(E_GuaranteedMaybeGiven, st->shown), &use.allowed);
		else if (auto st = metGiven(back.paths, path, false, false))
			warn("maybe_empty", locNode, PlnSaMessage::getMessage(W_MaybeGivenElem, st->shown), &use.allowed);
	}
	// A later iteration reaches the use with what the body left, and with
	// what it sets before the use.
	for (auto& [path, b] : loop.exposedBorrow) {
		if (!loop.back.reachable) break;
		set<Origin> origins = originsThrough(loop.back, path, b.through, b.whole);
		origins.insert(b.fromIteration.begin(), b.fromIteration.end());
		judgeFreed(origins, b.shown, b.use.loc, b.use.allowed, b.range);
	}
	if (endless) {
		given_.flow = move(loop.exit);
		return;
	}
	given_.flow = move(loop.entry_flow);
	mergeGivenFlow(given_.flow, loop.back);
	mergeGivenFlow(given_.flow, loop.exit);
}

static json withoutLoc(const json& e)
{
	if (e.is_object()) {
		json out = json::object();
		for (auto& [k, v] : e.items())
			if (k != "loc") out[k] = withoutLoc(v);
		return out;
	}
	if (e.is_array()) {
		json out = json::array();
		for (auto& v : e) out.push_back(withoutLoc(v));
		return out;
	}
	return e;
}

// The steps of a location path from its variable: "v:name", ".field",
// "[index]"; empty for anything but a path. A range of elements reaches what
// its array does.
static vector<string> pathKeys(const json& e)
{
	string et = e.value("expr-type", "");
	vector<string> keys;
	if (et == "id") {
		keys.push_back("v:" + e["name"].get<string>());
	} else if (et == "arr-range") {
		return pathKeys(e["array"]);
	} else if (et == "field-access" || et == "arr-index") {
		bool field = et == "field-access";
		keys = pathKeys(e[field ? "object" : "array"]);
		if (!keys.empty())
			keys.push_back(field ? "." + e["field"].get<string>() : "[" + withoutLoc(e["index"]).dump() + "]");
	}
	return keys;
}

static bool isPrefixOf(const vector<string>& a, const vector<string>& b)
{
	return a.size() <= b.size() && equal(a.begin(), a.end(), b.begin());
}

// Each path read in e, and each of their own prefixes.
static void collectPaths(const json& e, set<vector<string>>& paths, set<string>& vars)
{
	if (e.is_array()) {
		for (auto& v : e) collectPaths(v, paths, vars);
		return;
	}
	if (!e.is_object()) return;
	vector<string> keys = pathKeys(e);
	if (!keys.empty()) {
		paths.insert(keys);
		vars.insert(keys[0].substr(2));
	}
	for (auto& [k, v] : e.items()) collectPaths(v, paths, vars);
}

// What a later argument must not change while the owner given away by
// `given` waits to be reset: the containers of the path (not the path itself,
// whose borrow only reaches what it owns), and every path its indices read.
struct GivenOwner {
	string                 text;
	vector<string>         path;
	set<vector<string>>    changeable;
	set<string>            vars;
};

static GivenOwner givenOwnerOf(const json& given)
{
	GivenOwner g;
	g.path = pathKeys(given["value"]);
	for (size_t n = 1; n < g.path.size(); n++)
		g.changeable.insert(vector<string>(g.path.begin(), g.path.begin() + n));
	if (g.path.empty()) return g;
	g.vars.insert(g.path[0].substr(2));
	for (auto& k : g.path)
		g.text += k[0] == 'v' ? k.substr(2) : k[0] == '.' ? k : "[..]";
	for (const json* e = &given["value"]; e->value("expr-type", "") != "id"; ) {
		bool field = (*e)["expr-type"] == "field-access";
		if (!field) collectPaths((*e)["index"], g.changeable, g.vars);
		e = &(*e)[field ? "object" : "array"];
	}
	return g;
} // LCOV_EXCL_LINE

// The node in e that may change the owner g waits to reset, if any.
static const json* changesGiven(const json& e, const GivenOwner& g)
{
	if (e.is_array()) {
		for (auto& v : e)
			if (const json* c = changesGiven(v, g)) return c;
		return nullptr;
	}
	if (!e.is_object()) return nullptr;
	string et = e.value("expr-type", "");
	if (et == "transfer") {
		vector<string> p = pathKeys(e["value"]);
		if (!p.empty() && (isPrefixOf(p, g.path) || isPrefixOf(g.path, p))) return &e;
	} // LCOV_EXCL_BR_LINE
	if (et == "addr-of" && e.value("mutable", false) && g.changeable.count(pathKeys(e["object"])))
		return &e;
	// A method-form receiver is borrowed with '@!'.
	if (et == "member-call" && g.changeable.count(pathKeys(e["object"])))
		return &e;
	for (auto& [k, v] : e.items())
		if (const json* c = changesGiven(v, g)) return c;
	return nullptr;
}

// An owner given away with '>>' is reset only after all of the call's
// arguments, so none after it may change it in between.
void PlnSaSafety::checkGivenOwners(const json& locNode, const vector<json>& argAsts, const json& saArgs)
{
	for (size_t i = 0; i < argAsts.size(); i++) {
		if (argAsts[i].value("expr-type", "") != "transfer" || !saArgs[i].contains("reset")) continue;
		GivenOwner g = givenOwnerOf(argAsts[i]);
		if (g.path.empty()) continue;
		bool global = any_of(g.vars.begin(), g.vars.end(), [&](const string& v) { return q_.isGlobalName(v); });
		for (size_t j = i + 1; j < argAsts.size(); j++) {
			const json* c = changesGiven(argAsts[j], g);
			// A function a global permits may write it.
			if (!c && global && hasCall(saArgs[j])) c = &argAsts[j];
			if (!c) continue;
			fail(c->contains("loc") ? *c : locNode, PlnSaMessage::getMessage(E_GivenChangedByLaterArg, g.text));
			return;
		}
	}
}
