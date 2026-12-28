/// What borrows may point into (SpecAndDesign 3.4, 3.13).
///
/// @file PlnSaSafetyOrigins.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <algorithm>
#include <functional>
#include "PlnSaSafety.h"
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"
#include "PlnSaSafetyInternal.h"
// The paths of the local storage the origins name, up to a dictionary's values.
vector<string> PlnSaSafety::storagePaths(const set<Origin>& storages)
{
	using K = Origin::Kind;
	vector<string> paths;
	for (auto& o : storages) {
		if (o.kind != K::Own && o.kind != K::Param) continue; // LCOV_EXCL_BR_LINE
		vector<string> steps = givenSteps(o.path);
		paths.push_back(joinGivenSteps(vector<string>(steps.begin(), find(steps.begin(), steps.end(), ValuesStep))));
	}
	return paths;
} // LCOV_EXCL_LINE

// A borrow from a call whose type one of these reaches takes that argument's
// origins, and those of the borrows it holds, as candidates.
vector<PlnSaSafety::BorrowSource> PlnSaSafety::borrowSources(
                                                             const vector<CallArgOrigins::Pointing>& pointing) const
{
	vector<BorrowSource> sources;
	for (auto& p : pointing) {
		BorrowSource s;
		set<string> seen;
		reachableTypes(p.pointee, s.reach, seen);
		for (auto& o : p.storages) s.candidates.insert({o.kind, o.path, true, true});
		for (auto& path : p.paths)
			for (auto& o : originsIn(given_.flow, path, true)) s.candidates.insert({o.kind, o.path, true, true});
		sources.push_back(move(s));
	}
	return sources;
} // LCOV_EXCL_BR_LINE

bool PlnSaSafety::reachesPointee(const BorrowSource& source, const json& pointee)
{
	const json* t = &pointee;
	while (t->contains("base-type")) t = &(*t)["base-type"];
	string key = t->value("type-kind", "") + " " + t->value("type-name", "");
	// C's untyped pointer holds a borrow of anything, and what is not shown may be anything.
	return key == "prim void" ? !source.reach.empty() : source.reach.count(key) > 0 || source.reach.count(UnshownReach) > 0;
}

// A call may store a borrow it is given wherever it can write one: below an
// argument it is lent writable, or in a global.
void PlnSaSafety::noteCallStoresBorrows(const vector<CallArgOrigins::Pointing>& pointing)
{
	if (pointing.empty() || !given_.flow.reachable) return;
	vector<BorrowSource> sources = borrowSources(pointing);
	auto store = [&](const string& path, const json& vt, bool elements, size_t self) {
		vector<pair<string, json>> slots;
		set<string> open;
		borrowSlots(vt, elements ? string(1, GivenStepSep) + "[]" : "", slots, open); // LCOV_EXCL_BR_LINE
		for (auto& [at, pointee] : slots) {
			set<Origin> add;
			for (size_t j = 0; j < sources.size(); j++)
				if (j != self && reachesPointee(sources[j], pointee)) // LCOV_EXCL_BR_LINE
					add.insert(sources[j].candidates.begin(), sources[j].candidates.end());
			if (!add.empty()) addOrigins(path + at, add);
		}
	};
	for (size_t i = 0; i < pointing.size(); i++) {
		if (!pointing[i].writable) continue;
		for (auto& path : pointing[i].paths)
			store(path, pointing[i].pointee, pointing[i].elements, i);
	}
	for (auto& name : given_.globals) {
		const json* vt = q_.globalType(name);
		if (vt) store(name, *vt, false, pointing.size());
	}
} // LCOV_EXCL_BR_LINE

// What 'push' adds is an element at an index known only at run time, stored
// as by '->'.
void PlnSaSafety::notePushedOrigins(const json& args, const json& saArgs, const json& elemType,
                                    const vector<json>& places)
{
	if (!mayHoldBorrow(elemType) || !given_.flow.reachable) return;
	// A copy given is analyzed as the code making it, which names no origins.
	bool copied = isOwnedBlock(elemType);
	set<Origin> origins = originsOf(args[1], copied ? nullptr : &saArgs[1], copied, placeOrNull(places.at(1)));
	if (origins.empty()) return;
	const json& receiver = args[0];
	const json& loc = receiver.value("expr-type", "") == "addr-of" ? receiver["object"] : receiver;
	for (auto& path : storagePaths(storageOriginsAt(loc, placeOrNull(places.at(0)))))
		setOrigins(path + GivenStepSep + "[]", origins);
}

// The borrows a value of the type holds in its own storage, by the steps
// below it (none for the value itself) and the type each points to.
void PlnSaSafety::borrowSlots(const json& vt, const string& at, vector<pair<string, json>>& out,
                              set<string>& open) const
{
	string tk = vt.value("type-kind", "");
	const string elem = string(1, GivenStepSep) + "[]";
	if (tk == "pntr") {
		const json& base = vt.value("base-type", json::object());
		if (vt.contains("mutable")) {
			out.push_back({at, base});
			return;
		}
		borrowSlots(base, vt.contains("arr-size") || vt.contains("unsized") || vt.contains("run-size") ? at + elem : at, out, open); // LCOV_EXCL_BR_LINE
		return;
	}
	if (vt.contains("base-type")) {
		borrowSlots(vt["base-type"], at + elem, out, open);
		return;
	}
	if (tk != "struct") return;
	const string& name = vt["type-name"].get_ref<const string&>();
	const StructDef* def = q_.findStructDef(name);
	if (!def || !open.insert(name).second) return; // LCOV_EXCL_BR_LINE
	// What is not shown may be a 'void *', which holds a borrow of anything.
	if (def->unshown())
		out.push_back({at + GivenStepSep + UnshownStep, {{"type-kind","prim"},{"type-name","void"}}}); // LCOV_EXCL_BR_LINE
	for (auto& f : def->fields) {
		if (!f.unsupported.empty() || f.typeKind == "prim") continue;
		string below = at + GivenStepSep + "." + f.name;
		if (f.typeKind == "raw-ptr") out.push_back({below, f.type.value("base-type", json::object())});
		else borrowSlots(fieldValueType(f), below, out, open);
	}
	open.erase(name);
} // LCOV_EXCL_BR_LINE

// The types a value of the type reaches: itself, what it owns, and where the
// borrows it holds point. A primitive is named without its 'const'.
void PlnSaSafety::reachableTypes(const json& vt, set<string>& out, set<string>& seen) const
{
	string tk = vt.value("type-kind", "");
	if (tk == "prim") {
		out.insert("prim " + vt.value("type-name", ""));
		return;
	}
	if (vt.contains("base-type")) {
		reachableTypes(vt["base-type"], out, seen);
		return;
	}
	if (tk != "struct") return;
	const string& name = vt["type-name"].get_ref<const string&>();
	if (!seen.empty()) return structReachable(name, out, seen);
	// The first struct met reaches all a value of it does, kept as for mayHoldBorrow.
	syncStructCache();
	auto c = structReach_.find(name);
	if (c == structReach_.end()) {
		set<string> reach;
		structReachable(name, reach, seen);
		c = structReach_.emplace(name, move(reach)).first;
	}
	out.insert(c->second.begin(), c->second.end());
}

void PlnSaSafety::structReachable(const string& name, set<string>& out, set<string>& seen) const
{
	out.insert("struct " + name);
	const StructDef* def = q_.findStructDef(name);
	if (!seen.insert(name).second || !def) return; // LCOV_EXCL_BR_LINE
	if (def->unshown()) out.insert(UnshownReach);
	for (auto& f : def->fields)
		if (f.unsupported.empty()) reachableTypes(fieldValueType(f), out, seen);
}

// The type written for a local location, with its '&' marks; an empty object
// for any other, or for a part of a type not declared in Palan.
json PlnSaSafety::writtenTypeAt(const json& location, const json* place) const
{
	auto unwrap = [](json t) {
		while (t.value("type-kind", "") == "pntr" || t.value("type-kind", "") == "embed") t = t["base-type"]; // LCOV_EXCL_BR_LINE
		return t;
	};
	// A range of elements is an array of the type its array is.
	if (location.value("expr-type", "") == "arr-range") {
		json above = arrayPlace(location, place);
		return writtenTypeAt(location["array"], placeOrNull(above));
	}
	if (place && place->size() == partDepth(location) + 1) {
		const json& root = (*place)[0];
		auto w = root.contains("name") ? given_.written.find(root["name"].get<string>()) : given_.written.end();
		if (w == given_.written.end()) return json::object();
		json t = w->second;
		for (size_t i = 1; i < place->size(); i++) {
			const string& step = (*place)[i]["step"].get_ref<const string&>();
			json above = unwrap(move(t));
			if (step[0] == '.') {
				const StructDef* def = q_.findStructDef(above.value("type-name", ""));
				if (above.value("type-kind", "") != "prim" || !def) return json::object(); // LCOV_EXCL_BR_LINE
				auto f = find_if(def->fields.begin(), def->fields.end(), [&](auto& f) { return f.name == step.substr(1); });
				BOOST_ASSERT(f != def->fields.end());
				if (!f->written.is_object()) return json::object();
				t = f->written;
			} else {
				string tk = above.value("type-kind", "");
				if (tk != "arr" && tk != "dict") return json::object();
				t = above["base-type"];
			}
		}
		return t;
	}
	string et = location.value("expr-type", "");
	if (et == "id") {
		auto w = given_.written.find(location["name"].get<string>());
		return w == given_.written.end() ? json::object() : w->second;
	}
	if (et == "field-access") {
		json t = unwrap(writtenTypeAt(location["object"]));
		const StructDef* def = q_.findStructDef(t.value("type-name", ""));
		if (t.value("type-kind", "") != "prim" || !def) return json::object(); // LCOV_EXCL_BR_LINE
		auto f = find_if(def->fields.begin(), def->fields.end(), [&](auto& f) { return f.name == location["field"].get<string>(); });
		BOOST_ASSERT(f != def->fields.end());
		return f->written.is_object() ? f->written : json::object();
	}
	if (et == "arr-index") {
		json t = unwrap(writtenTypeAt(location["array"]));
		string tk = t.value("type-kind", "");
		return tk == "arr" || tk == "dict" ? t["base-type"] : json::object();
	}
	return json::object();
}

// A location (`a`, `a.f[i]`) read, or what is below it reached through it.
void PlnSaSafety::checkPathNotGiven(const json& location, const json* place)
{
	checkPathNotGiven(locate(location, place));
}

void PlnSaSafety::checkPathNotGiven(const Located& at)
{
	if ((at.written ? at.written->key : "") == notUsePath_) return;
	if (at.path) checkNotGiven(at.path->key, at.location, &at);
}

void PlnSaSafety::checkLocation(const json& location, const json* place, bool filled, const json* freedType, bool whole)
{
	Located at = locate(location, place);
	checkPathNotGiven(at);
	if (filled) checkHolderFilled(at);
	if (freedType) checkNotFreed(at, *freedType, whole);
}

// givenPath's two paths of a location, and the storage below a borrow that
// tells the second.
PlnSaSafety::Located PlnSaSafety::locate(const json& location, const json* place)
{
	Located at{location, place};
	at.written = givenPath(location, true, place);
	if (!at.written) return at;
	at.path = at.written;
	if (isPartExpr(location)) {
		at.storages = storageOriginsAt(location, place);
		if (optional<string> storage = exactStorage(at.storages)) at.path->key = *storage;
	}
	return at;
}

// A location's path as written, which names the location however it is
// reached; empty for one not in a local variable.
string PlnSaSafety::writtenPath(const json& location, const json* place)
{
	optional<GivenPath> p = location.is_object() ? givenPath(location, true, place) : nullopt;
	return p ? p->key : "";
}

optional<PlnSaSafety::GivenPath> PlnSaSafety::placePath(const json& place, size_t levels)
{
	const json& root = place[0];
	auto n = root.find("name");
	if (n == root.end()) return nullopt;
	const string& name = n->get_ref<const string&>();
	if (!given_.globals.count(name) && (!q_.findVar(name) || q_.isGlobalName(name))) return nullopt; // LCOV_EXCL_BR_LINE
	GivenPath at{name, place[levels - 1]["shown"].get<string>()};
	for (size_t i = 1; i < levels; i++) at.key += GivenStepSep + place[i]["step"].get_ref<const string&>();
	return at;
}

// The path of a location in a local variable; none for any other. Reached
// through a borrow pointing into one storage, it is that storage's path, so
// the storage has one state however it is reached. `asStorage`: the path as
// written, as an origin's path, which names where a borrow is kept.
optional<PlnSaSafety::GivenPath> PlnSaSafety::givenPath(const json& location, bool asStorage, const json* place)
{
	if (place && place->size() == partDepth(location) + 1) {
		optional<GivenPath> at = placePath(*place, place->size());
		if (!at) return nullopt;
		if (!asStorage && place->size() > 1)
			if (optional<string> storage = exactStorage(storageOriginsAt(location, place))) at->key = *storage;
		return at;
	}
	string et = location.value("expr-type", "");
	if (et == "id") {
		const string& name = location["name"].get_ref<const string&>();
		if (!given_.globals.count(name) && (!q_.findVar(name) || q_.isGlobalName(name))) return nullopt; // LCOV_EXCL_BR_LINE
		return GivenPath{name, location.value("shown", name)}; // LCOV_EXCL_BR_LINE
	}
	bool field = et == "field-access";
	if (!field && et != "arr-index" && et != "arr-range") return nullopt;
	optional<GivenPath> p = givenPath(location[field ? "object" : "array"], true);
	if (!p) return nullopt;
	GivenPath at;
	if (field) {
		const string& name = location["field"].get_ref<const string&>();
		at = {p->key + GivenStepSep + "." + name, p->shown + "." + name}; // LCOV_EXCL_BR_LINE
	} else if (et == "arr-range") {
		at = {p->key + GivenStepSep + "[]", p->shown + "[" + rangeShown(location) + "]"}; // LCOV_EXCL_BR_LINE
	} else {
		string shown;
		string step = givenIndexStep(location["index"], shown);
		at = {p->key + GivenStepSep + step, p->shown + "[" + shown + "]"}; // LCOV_EXCL_BR_LINE
	} // LCOV_EXCL_BR_LINE
	if (location.contains("shown")) at.shown = location["shown"].get<string>();
	if (!asStorage)
		if (optional<string> storage = exactStorage(storageOriginsAt(location, place))) at.key = *storage;
	return at;
} // LCOV_EXCL_BR_LINE

// The one storage the origins name for certain; none for candidates, for what
// is not the function's or the caller's, or for an array's values as a whole.
optional<string> PlnSaSafety::exactStorage(const set<Origin>& origins)
{
	if (origins.size() != 1) return nullopt;
	const Origin& o = *origins.begin();
	if ((o.kind != Origin::Kind::Own && o.kind != Origin::Kind::Param) || o.maybe || o.within) return nullopt; // LCOV_EXCL_BR_LINE
	vector<string> steps = givenSteps(o.path);
	if (find(steps.begin(), steps.end(), ValuesStep) != steps.end()) return nullopt; // LCOV_EXCL_BR_LINE
	return o.path;
}

// What is written through a borrow happens in the storage it points into, or,
// when that is not known, may happen in any of the candidates.
void PlnSaSafety::noteGivenThrough(GivenEvent::Kind kind, const set<Origin>& origins, const string& shown)
{
	if (optional<string> storage = exactStorage(origins)) {
		given_.pending.push_back({kind, *storage, shown});
		return;
	}
	for (auto& o : origins) {
		if (o.kind != Origin::Kind::Own && o.kind != Origin::Kind::Param) continue; // LCOV_EXCL_BR_LINE
		vector<string> steps = givenSteps(o.path);
		auto values = find(steps.begin(), steps.end(), ValuesStep);
		GivenEvent ev{GivenEvent::Kind::Lend, joinGivenSteps(vector<string>(steps.begin(), values)), shown}; // LCOV_EXCL_BR_LINE
		ev.maybe = true;
		given_.pending.push_back(move(ev));
	}
}

// Whether a value of the type may hold a borrow: is one, or owns a struct or
// array that may.
void PlnSaSafety::syncStructCache() const
{
	if (structCacheVersion_ == q_.structDefsVersion()) return;
	structHolds_.clear();
	structReach_.clear();
	structCacheVersion_ = q_.structDefsVersion();
}

bool PlnSaSafety::mayHoldBorrow(const json& vt) const
{
	syncStructCache();
	set<string> seen;
	return mayHoldBorrowIn(vt, seen);
}

bool PlnSaSafety::mayHoldBorrowIn(const json& t, set<string>& seen) const
{
	auto base = t.find("base-type");
	// A dictionary's level is not a pointer but holds its values below.
	if (!isKind(t, "pntr")) return base != t.end() && mayHoldBorrowIn(*base, seen);
	if (t.contains("mutable")) return true;
	BOOST_ASSERT(base != t.end());
	if (isKind(*base, "struct")) return structMayHoldBorrow((*base)["type-name"].get_ref<const string&>(), seen);
	return mayHoldBorrowIn(*base, seen);
}

// A struct met again below itself adds nothing, so only the answer for one
// met first is whole, and kept.
bool PlnSaSafety::structMayHoldBorrow(const string& name, set<string>& seen) const
{
	if (auto c = structHolds_.find(name); c != structHolds_.end()) return c->second;
	const StructDef* def = q_.findStructDef(name);
	BOOST_ASSERT(def);
	if (!seen.insert(name).second) return false;
	bool first = seen.size() == 1;
	bool holds = def->unshown();
	for (auto& f : def->fields)
		if (f.unsupported.empty() && f.typeKind != "prim" && mayHoldBorrowIn(fieldValueType(f), seen)) {
			holds = true;
			break;
		}
	if (first) structHolds_[name] = holds;
	return holds;
}

// What the borrows a call's result holds may point into, or that it is a
// temporary itself; `copied` into storage of its own, only what it holds.
// Empty for anything else.
set<PlnSaSafety::Origin> PlnSaSafety::resultOrigins(const json& sa, bool copied)
{
	using K = Origin::Kind;
	// A temp holding a call (a chained call's return values) may hold the temps it was given.
	auto givesStruct = [&](const json& call) { return copied && call.contains("value-types"); };
	if (sa.value("expr-type", "") == "temp" && sa["value"].value("expr-type", "") == "call" // LCOV_EXCL_BR_LINE
	    && (returnsBorrow(sa["value"]) || givesStruct(sa["value"]))) { // LCOV_EXCL_BR_LINE
		set<Origin> held = keptOrigins(sa["value"]);
		held.insert({K::Temp, "", true});
		return held;
	}
	// A returned part is received in the temp, from the call its body makes.
	if (sa.value("expr-type", "") == "temp" && isSliceType(sa.value("value-type", json())) // LCOV_EXCL_BR_LINE
	    && !sa["body"].empty() && sa["body"].back().value("stmt-type", "") == "tapple-decl") // LCOV_EXCL_BR_LINE
		return resultOrigins(sa["body"].back()["value"], copied);
	if (returnsBorrow(sa))
		if (set<Origin> kept = keptOrigins(sa); !kept.empty()) return kept;
	// One of several values, copied into storage of its own.
	if (givesStruct(sa)) return keptOrigins(sa);
	if (isExpiringOwned(sa)) return copied ? keptOrigins(sa) : set<Origin>{{K::Temp}}; // LCOV_EXCL_BR_LINE
	string et = sa.value("expr-type", "");
	if (et == "call" && sa.value("func-type", "") == "c") return {{K::C}};
	if (et == "call" || et == "call-ptr" || et == "temp") return {{K::Unknown}}; // LCOV_EXCL_BR_LINE
	return {};
} // LCOV_EXCL_BR_LINE

// The origins keepResultOrigins kept on a call.
set<PlnSaSafety::Origin> PlnSaSafety::keptOrigins(const json& call)
{
	set<Origin> origins;
	for (auto& o : call.value("_origins", json::array()))
		origins.insert({static_cast<Origin::Kind>(o[0].get<int>()), o[1].get<string>(), o[2].get<bool>(), o[3].get<bool>()});
	return origins;
} // LCOV_EXCL_BR_LINE

// A temporary given to a call is one its result may point into.
set<PlnSaSafety::Origin> PlnSaSafety::argOriginsOf(const json& argAst, const json& saArg, const json* place)
{
	// A part's temp holds only its bounds or its count, and releases nothing.
	if (saArg.value("expr-type", "") != "temp" || (isSliceType(saArg["value-type"]) && saArg["release"].empty())) // LCOV_EXCL_BR_LINE
		return originsOf(argAst, &saArg, false, place);
	set<Origin> origins = keptOrigins(saArg["value"]);
	origins.insert({Origin::Kind::Temp});
	return origins;
} // LCOV_EXCL_BR_LINE

// The storage an argument points into, by its path; a borrow given by name
// whose storage is not known is recorded below the borrow itself, as a store
// through it ('@x -> b.p') is.
vector<string> PlnSaSafety::pointedPaths(const json& argAst, const set<Origin>& storages, const json* place)
{
	vector<string> paths = storagePaths(storages);
	if (!paths.empty() || argAst.value("expr-type", "") == "addr-of") return paths;
	if (optional<GivenPath> at = givenPath(argAst, true, place)) paths.push_back(at->key);
	return paths;
} // LCOV_EXCL_LINE

// The origins of a call's result are known only where its arguments are bound
// to the parameters, so they are kept on the call while it is analyzed (analysis
// strips them from sa.json): those of the argument a `-> a` function returns,
// or else any of those it is given as borrows, as for a borrow the call stores.
void PlnSaSafety::keepResultOrigins(json& call, const json& params, const string& retParam,
                                    const CallArgOrigins& argOrigins) const
{
	vector<const json*> results;
	if (call.contains("value-type")) results.push_back(&call["value-type"]);
	if (call.contains("value-types"))
		for (auto& t : call["value-types"]) results.push_back(&t);
	if (none_of(results.begin(), results.end(), [&](const json* t) { return mayHoldBorrow(*t); })) return;
	set<Origin> origins;
	for (size_t i = 0; i < argOrigins.byArg.size(); i++) {
		bool returned = !retParam.empty() && i < params.size() && params[i].value("name", "") == retParam; // LCOV_EXCL_BR_LINE
		if (!retParam.empty() && !returned) continue;
		for (Origin o : argOrigins.byArg[i]) {
			o.maybe = o.maybe || !returned;
			o.within = o.within || !returned;
			origins.insert(o);
		}
	}
	if (retParam.empty() && given_.flow.reachable) {
		vector<BorrowSource> sources = borrowSources(argOrigins.pointing);
		for (const json* t : results) {
			vector<pair<string, json>> slots;
			set<string> open;
			borrowSlots(*t, "", slots, open);
			for (auto& slot : slots)
				for (auto& s : sources)
					if (reachesPointee(s, slot.second)) origins.insert(s.candidates.begin(), s.candidates.end());
		}
	}
	if (origins.empty()) return;
	json kept = json::array();
	for (auto& o : origins) kept.push_back({static_cast<int>(o.kind), o.path, o.maybe, o.within}); // LCOV_EXCL_BR_LINE
	call["_origins"] = move(kept);
} // LCOV_EXCL_BR_LINE

// Whether what a writable borrow of the type reaches may move when changed
// through it: a `[+]T`, a `[""]T` or a union, or what owns one.
bool PlnSaSafety::storageMayMove(const json& vt) const
{
	string tk = vt.value("type-kind", "");
	return vt.value("mutable", false) && (tk == "pntr" || tk == "arr") && holdsMovable(vt["base-type"]); // LCOV_EXCL_BR_LINE
}

// Whether the type is, or owns, storage that may move when changed.
bool PlnSaSafety::holdsMovable(const json& vt) const
{
	set<string> seen;
	function<bool(const json&)> moves = [&](const json& t) {
		string tk = t.value("type-kind", "");
		if (tk == "varr" || tk == "strdict") return true;
		if ((tk == "pntr" && !t.contains("mutable")) || tk == "arr") return moves(t["base-type"]); // LCOV_EXCL_BR_LINE
		if (tk != "struct") return false;
		const string& name = t["type-name"].get_ref<const string&>();
		const StructDef* def = q_.findStructDef(name);
		BOOST_ASSERT(def);
		if (!seen.insert(name).second) return false;
		if (def->isTagged) return true;
		for (auto& f : def->fields)
			if (f.unsupported.empty() && f.typeKind != "prim" && f.typeKind != "raw-ptr" && moves(fieldValueType(f)))
				return true;
		return false;
	};
	return moves(vt);
}

// A call given `@!v`, whose storage may move, and a borrow into what is below
// v: the callee may move what the second points into.
void PlnSaSafety::checkAliasedArgs(const json& locNode, const vector<json>& argAsts, const json& saArgs,
                                   const vector<set<Origin>>& argOrigins)
{
	auto shown = [&](size_t i) {
		const json& a = argAsts[i];
		auto p = givenPath(a.value("expr-type", "") == "addr-of" ? a["object"] : a, true);
		return p ? (a.value("expr-type", "") == "addr-of" ? (a["mutable"].get<bool>() ? "@!" : "@") : "") + p->shown // LCOV_EXCL_BR_LINE
		         : "argument " + to_string(i + 1); // LCOV_EXCL_BR_LINE
	};
	for (size_t i = 0; i < argOrigins.size(); i++) {
		if (!storageMayMove(saArgs[i].value("value-type", json::object()))) continue;
		for (auto& lent : argOrigins[i]) {
			if (lent.path.empty()) continue;
			string below = lent.path + GivenStepSep;
			for (size_t j = 0; j < argOrigins.size(); j++) {
				bool inside = j != i && any_of(argOrigins[j].begin(), argOrigins[j].end(), [&](const Origin& o) {
					return o.kind == lent.kind && o.path.starts_with(below);
				});
				if (inside) {
					warn("aliased_arg", locNode, PlnSaMessage::getMessage(W_AliasedArg, shown(i), shown(j)));
					return;
				}
			}
		}
	}
}

const json* PlnSaSafety::litItemPlace(const json& item) const
{
	auto p = litItemPlaces_.find(&item);
	return p == litItemPlaces_.end() || p->second.is_null() ? nullptr : &p->second;
}

// What the borrows a value holds may point into. `copied`: the value is
// copied into storage of its own, which holds only what it holds.
set<PlnSaSafety::Origin> PlnSaSafety::originsOf(const json& ast, const json* sa, bool copied, const json* place)
{
	using K = Origin::Kind;
	string et = ast.value("expr-type", "");
	const json& located = et == "addr-of" ? ast["object"] : ast;
	// The analysis keeps the place of what '@' borrows.
	if (!place && sa && sa->contains(placeKey(ast))) place = &(*sa)[placeKey(ast)];
	// An array given as its elements (`[]T`) points below it.
	if (sa && isValuesData(*sa) && isLocationExpr(located))
		return originsBelow(place ? containerOrigins(located, place->back()["type"], *place) : containerOrigins(located), ValuesStep);
	// A dictionary's value is reached by a call, which is not what is borrowed.
	if (et == "addr-of" && isLocationExpr(located)) return storageOriginsAt(located, place);
	if (sa)
		if (set<Origin> result = resultOrigins(*sa, copied); !result.empty()) return result;
	if (et == "cast") return originsOf(ast["src"], sa && sa->contains("src") ? &(*sa)["src"] : nullptr, copied, place); // LCOV_EXCL_BR_LINE
	if (et == "pinned") return ast["sa"].value("expr-type", "") == "id" ? valueOrigins(ast["sa"], copied) : set<Origin>{}; // LCOV_EXCL_BR_LINE
	if (et == "addr-of") return storageOrigins(ast["object"]); // LCOV_EXCL_BR_LINE
	if (isPartExpr(ast) && place) return valueOrigins(ast, copied, *place);
	if (et == "id" || et == "field-access" || et == "arr-index") return valueOrigins(ast, copied);
	if (et == "arr-fill") return originsOf(ast["value"], nullptr, true, litItemPlace(ast["value"]));
	// A literal holds what its elements, or its struct's fields, point into.
	if (et == "arr-lit" || et == "dict-lit") {
		set<Origin> joined;
		for (auto& item : ast["items"]) {
			const json& value = et == "dict-lit" ? item["value"] : item;
			set<Origin> o = originsOf(value, nullptr, true, litItemPlace(value));
			joined.insert(o.begin(), o.end());
		}
		return joined;
	}
	if (hasCall(ast)) return {{K::Unknown}}; // LCOV_EXCL_BR_LINE
	return {};
} // LCOV_EXCL_BR_LINE

// The storage a location names: the function's own unless it is reached
// through a borrow, whose origins it then has.
set<PlnSaSafety::Origin> PlnSaSafety::storageOrigins(const json& location)
{
	return storageOriginsAt(location, nullptr);
}

set<PlnSaSafety::Origin> PlnSaSafety::storageOriginsAt(const json& location, const json* place)
{
	if (!isPartExpr(location)) return storageOrigins(location, json::array());
	if (place) return storageOrigins(location, *place);
	return storageOrigins(location, placeOf(partOwner(location)));
}

set<PlnSaSafety::Origin> PlnSaSafety::storageOrigins(const json& location, const json& place)
{
	using K = Origin::Kind;
	// Below a borrow, the steps after it go below where it points, so a
	// borrow of an element is told from one of the whole. `p[0]` of a borrow
	// of a struct or a primitive is what it points to.
	size_t depth = partDepth(location);
	BOOST_ASSERT(place.size() >= depth);
	bool ownPlace = place.size() == depth + 1;
	auto throughBorrow = [&](const json& borrow, size_t level) {
		set<Origin> origins = valueOrigins(borrow, false, place);
		optional<GivenPath> to = ownPlace ? placePath(place, place.size()) : givenPath(location, true);
		optional<GivenPath> from = placePath(place, level + 1);
		if (!to || !from || !isBelowPath(to->key, from->key)) return origins;
		string steps = to->key.substr(from->key.size());
		string pointee = place[level]["type"].value("base-type", json::object()).value("type-kind", "");
		if ((pointee == "struct" || pointee == "prim") && steps.compare(1, 1, "[") == 0) {
			size_t next = steps.find(GivenStepSep, 1);
			steps = next == string::npos ? "" : steps.substr(next);
		}
		set<Origin> below;
		for (Origin o : origins) {
			if (o.kind == K::Own || o.kind == K::Param) o.path += steps;
			below.insert(move(o));
		}
		return below;
	};
	const json* at = &location;
	for (size_t level = depth; at->value("expr-type", "") != "id";) {
		if (!isPartExpr(*at)) return originsOf(*at, nullptr);
		at = &partOwner(*at);
		if (at->value("expr-type", "") == "id" && !q_.findVar((*at)["name"])) return {{K::Global}}; // LCOV_EXCL_BR_LINE
		const json& vt = place[--level]["type"];
		if (!isOwnedBlock(vt) || vt.contains("mutable")) return throughBorrow(*at, level);
	}
	const string& name = (*at)["name"].get_ref<const string&>();
	const json* vt = q_.findVar(name);
	if (!vt || q_.isGlobalName(name)) return {{K::Global}}; // LCOV_EXCL_BR_LINE
	// isLocalVar leaves out the parameters; an owned one is the function's too.
	if (!q_.isLocalVar(name) && !isOwnedBlock(*vt)) return {{K::Param, paramStorage(name)}}; // LCOV_EXCL_BR_LINE
	optional<GivenPath> p = ownPlace ? placePath(place, place.size()) : givenPath(location, true);
	return {{K::Own, p ? p->key : name}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// The origins of the borrows a location holds, as recorded where it is. One
// reached through a borrow is not followed; a stack array is a borrow of
// itself.
set<PlnSaSafety::Origin> PlnSaSafety::valueOrigins(const json& location, bool copied)
{
	BOOST_ASSERT(!isPartExpr(location));
	return valueOrigins(location, copied, json::array());
}

set<PlnSaSafety::Origin> PlnSaSafety::valueOrigins(const json& location, bool copied, const json& place)
{
	auto record = recordOf(location, copied, place);
	if (auto* path = get_if<string>(&record)) return originsAt(*path);
	return get<set<Origin>>(record);
}

variant<string, set<PlnSaSafety::Origin>> PlnSaSafety::recordOf(const json& location, bool copied, const json& place)
{
	using K = Origin::Kind;
	if (location.value("expr-type", "") == "id") {
		const string& name = location["name"].get_ref<const string&>();
		const json* vt = q_.findVar(name);
		if (!vt || q_.isGlobalName(name)) return set<Origin>{{K::Global}}; // LCOV_EXCL_BR_LINE
		if (!copied && q_.isFrameVar(name) && isArrLevel(*vt)) return set<Origin>{{K::Own, name}}; // LCOV_EXCL_BR_LINE
	}
	const json* at = &location;
	size_t depth = partDepth(location);
	BOOST_ASSERT(place.size() >= depth);
	for (size_t level = depth; at->value("expr-type", "") != "id";) {
		if (!isPartExpr(*at)) return originsOf(*at, nullptr);
		at = &partOwner(*at);
		if (at->value("expr-type", "") == "id" && (!q_.findVar((*at)["name"]) || q_.isGlobalName((*at)["name"]))) // LCOV_EXCL_BR_LINE
			return set<Origin>{{K::Global}}; // LCOV_EXCL_BR_LINE
		const json& vt = place[--level]["type"];
		if (!isOwnedBlock(vt) || vt.contains("mutable")) return set<Origin>{{K::Unknown}}; // LCOV_EXCL_BR_LINE
	}
	optional<GivenPath> p = place.size() == depth + 1 ? placePath(place, place.size()) : givenPath(location, true);
	if (!p) return set<Origin>{{K::Unknown}}; // LCOV_EXCL_BR_LINE
	return p->key;
} // LCOV_EXCL_BR_LINE

// What holds for the path: its record and those above and below it.
set<PlnSaSafety::Origin> PlnSaSafety::originsAt(const string& path) const
{
	return originsIn(given_.flow, path, true);
}

// The records holding for the path: its own, those above it, and with `below`,
// those below it, each visited once; then, as candidates, those of an element
// an index known only at run time may also name (`b[0]` for `b[i]`).
template <class Records, class Visit>
static void visitOriginRecords(const Records& records, const string& path, bool below, Visit visit)
{
	vector<string> steps = givenSteps(path);
	for (size_t n = 1; n <= steps.size(); n++) {
		auto r = records.find(joinGivenSteps(vector<string>(steps.begin(), steps.begin() + n)));
		if (r != records.end()) visit(*r, false);
	}
	if (below)
		for (auto r = records.upper_bound(path); r != records.end() && r->first.compare(0, path.size(), path) == 0; ++r)
			if (isBelowPath(r->first, path)) visit(*r, false);
	for (auto r = records.lower_bound(steps[0]); r != records.end() && r->first.compare(0, steps[0].size(), steps[0]) == 0; ++r) {
		vector<string> at = givenSteps(r->first);
		if (at[0] != steps[0] || (at.size() > steps.size() && !below)) continue;
		size_t common = min(at.size(), steps.size());
		if (equal(at.begin() + 1, at.begin() + common, steps.begin() + 1)) continue;
		if (equal(at.begin() + 1, at.begin() + common, steps.begin() + 1, mayBeSameStep)) visit(*r, true);
	}
}

vector<set<PlnSaSafety::Origin>> PlnSaSafety::stepOrigins(const GivenFlow& flow, const string& path)
{
	vector<set<Origin>> found;
	string prefix;
	for (auto& step : givenSteps(path)) {
		prefix += (prefix.empty() ? "" : string(1, GivenStepSep)) + step; // LCOV_EXCL_BR_LINE
		found.push_back(originsIn(flow, prefix, false));
	}
	return found;
}

set<PlnSaSafety::Origin> PlnSaSafety::originsIn(const GivenFlow& flow, const string& path, bool below)
{
	set<Origin> found;
	visitOriginRecords(flow.origins, path, below, [&](auto& r, bool candidate) {
		if (candidate) {
			for (Origin o : r.second) {
				o.maybe = true;
				found.insert(move(o));
			}
		} else if (isBelowPath(r.first, path)) {
			found.insert(r.second.begin(), r.second.end());
		} else {
			found = r.second;
		}
	});
	return found;
}

// The latest loop entry count at which what holds for the path was set; 0 for
// none.
int PlnSaSafety::originsSetAt(const GivenFlow& flow, const string& path, bool below)
{
	int since = 0;
	visitOriginRecords(flow.originsSince, path, below, [&](auto& r, bool) { since = max(since, r.second); });
	return since;
}

// The path up to an index known only at run time, which stands for any element.
static string certainPrefix(const string& path, bool& cut)
{
	vector<string> steps = givenSteps(path);
	size_t n = 1;
	for (; n < steps.size(); n++)
		if (steps[n] == "[]" || steps[n].compare(0, 2, "[=") == 0) break;
	cut = n < steps.size();
	return joinGivenSteps(vector<string>(steps.begin(), steps.begin() + n));
}

// A store replaces what the target held; one into an element at an index
// known only at run time adds to its array's, as candidates for any element.
void PlnSaSafety::setOrigins(const string& path, set<Origin> origins)
{
	auto& records = given_.flow.origins;
	bool cut;
	string at = certainPrefix(path, cut);
	if (cut) {
		set<Origin> may;
		for (Origin o : origins) {
			o.maybe = true;
			may.insert(o);
		}
		addOrigins(at, may);
		return;
	}
	eraseBelow(records, at);
	eraseBelow(given_.flow.originsSince, at);
	given_.flow.originsSince[at] = given_.seq;
	// An empty record still replaces those above it.
	vector<string> steps = givenSteps(at);
	bool above = false;
	for (size_t n = 1; n < steps.size() && !above; n++)
		above = records.count(joinGivenSteps(vector<string>(steps.begin(), steps.begin() + n))) > 0;
	if (origins.empty() && !above) records.erase(at);
	else records[at] = move(origins);
}

set<PlnSaSafety::Origin> PlnSaSafety::HeldOrigins::all() const
{
	set<Origin> joined = whole;
	for (auto& [path, origins] : below) joined.insert(origins.begin(), origins.end());
	return joined;
}

PlnSaSafety::HeldOrigins PlnSaSafety::heldBy(const json& ast, const json* sa, bool copied, const json* place)
{
	HeldOrigins held{originsOf(ast, sa, copied, place), {}};
	const json& from = ast.value("expr-type", "") == "pinned" ? ast["sa"] : ast; // LCOV_EXCL_BR_LINE
	if (!copied || !isLocationExpr(from) || (sa && !resultOrigins(*sa, copied).empty())) return held;
	if (!place && sa && sa->contains(placeKey(ast))) place = &(*sa)[placeKey(ast)];
	if (isPartExpr(from) && !place) return held;
	json at = place && isPartExpr(from) ? *place : json::array();
	auto record = recordOf(from, copied, at);
	const string* path = get_if<string>(&record);
	if (!path) return held;
	// What a borrow points to has no records of its own below the borrow.
	const json& vt = isPartExpr(from) ? at.back()["type"] : *q_.findVar(from["name"]);
	bool cut;
	certainPrefix(*path, cut);
	if (cut || !isOwnedBlock(vt) || vt.contains("mutable")) return held;
	held.whole = originsIn(given_.flow, *path, false);
	auto& records = given_.flow.origins;
	for (auto r = records.upper_bound(*path); r != records.end() && r->first.compare(0, path->size(), *path) == 0; ++r)
		if (isBelowPath(r->first, *path)) held.below[r->first.substr(path->size())] = r->second;
	return held;
}

void PlnSaSafety::setHeld(const string& path, const HeldOrigins& held)
{
	bool cut;
	certainPrefix(path, cut);
	setOrigins(path, cut ? held.all() : held.whole);
	if (cut) return;
	for (auto& [steps, origins] : held.below) setOrigins(path + steps, origins);
}

// What a literal writes holds what its borrows point into: a struct's
// fields each their own, an array's or a dictionary's elements all of theirs.
void PlnSaSafety::noteLitOrigins(const string& path, const json& lit, const json& vt)
{
	if (!mayHoldBorrow(vt)) return;
	if (!isStructStorage(vt) || lit.value("expr-type", "") != "dict-lit") { // LCOV_EXCL_BR_LINE
		setOrigins(path, originsOf(lit, nullptr, true));
		return;
	}
	setOrigins(path, {});
	const StructDef& def = *q_.findStructDef(vt["base-type"]["type-name"].get<string>());
	for (auto& item : lit["items"])
		for (auto& f : def.fields)
			if (f.name == item["name"].get<string>()) {
				string at = path + GivenStepSep + "." + f.name;
				json ft = fieldValueType(f);
				string et = item["value"].value("expr-type", "");
				if (et == "arr-lit" || et == "dict-lit") noteLitOrigins(at, item["value"], ft);
				else if (mayHoldBorrow(ft))
					setOrigins(at, originsOf(item["value"], nullptr, isOwnedBlock(ft), litItemPlace(item["value"])));
			}
}

// Candidates a call may have stored, beside what the path held.
void PlnSaSafety::addOrigins(const string& path, const set<Origin>& origins)
{
	bool cut;
	string at = certainPrefix(path, cut);
	auto& records = given_.flow.origins;
	// What the path held stays a candidate, as do the records below it.
	if (!records.count(at)) records[at] = originsIn(given_.flow, at, false);
	for (auto r = records.find(at); r != records.end() && r->first.compare(0, at.size(), at) == 0; ++r)
		if (r->first == at || isBelowPath(r->first, at)) r->second.insert(origins.begin(), origins.end());
	given_.flow.originsSince[at] = given_.seq;
}

void PlnSaSafety::noteOrigins(const json& target, const json& valueAst, const json* saValue, const json& dstType,
                              const json* targetPlace, const json* valuePlace)
{
	if (!mayHoldBorrow(dstType)) return;
	if (optional<GivenPath> p = givenPath(target, true, targetPlace))
		storeOrigins(target, p->key, heldBy(valueAst, saValue, isOwnedBlock(dstType), valuePlace), targetPlace);
}

// A store through a borrow happens in the storage it points into, or may
// happen in any of the candidates, beside what each held.
void PlnSaSafety::storeOrigins(const json& target, const string& key, const HeldOrigins& held, const json* place)
{
	vector<pair<string, bool>> through = storagePathsOf(target, key, place);
	if (through.empty()) return setHeld(key, held);
	for (auto& [path, maybe] : through) {
		if (!maybe) {
			setHeld(path, held);
			continue;
		}
		set<Origin> may;
		for (Origin o : held.all()) {
			o.maybe = true;
			may.insert(o);
		}
		addOrigins(path, may);
	}
}

// A call's result holding a borrow that may point into a temporary it was given.
void PlnSaSafety::checkTempNotKept(const json& sa, const json& locNode)
{
	if (holdsTempBorrow(sa)) fail(locNode, PlnSaMessage::getMessage(E_BorrowOfTempEscapes));
}

bool PlnSaSafety::holdsTempBorrow(const json& sa)
{
	if (isExpiringOwned(sa)) return false;
	set<Origin> origins = resultOrigins(sa);
	return any_of(origins.begin(), origins.end(), [](const Origin& o) { return o.kind == Origin::Kind::Temp; });
}

// Using a borrow reads where it points. `whole`: the value is read as a whole,
// so the borrows it holds are seen too; reaching an element through it is not.
void PlnSaSafety::checkNotFreed(const json& location, const json& vt, bool whole, const json* place)
{
	if (!given_.flow.reachable) return;
	if (!isBorrowValue(vt) && !(whole && mayHoldBorrow(vt))) return;
	checkNotFreed(locate(location, place), vt, whole);
}

void PlnSaSafety::checkNotFreed(const Located& at, const json& vt, bool whole)
{
	if (!given_.flow.reachable) return;
	bool borrow = isBorrowValue(vt);
	if (!borrow && !(whole && mayHoldBorrow(vt))) return;
	const json& location = at.location;
	const optional<GivenPath>& p = at.written;
	if (!p || p->key == notUsePath_) return;
	whole = whole && p->key != throughPath_;
	if (!borrow && !whole) return;
	set<string> allowed = allowedWarnings();
	vector<pair<string, bool>> through = storagePathsIn(at.storages, p->key);
	set<Origin> origins = originsThrough(given_.flow, p->key, through, whole);
	judgeFreed(origins, p->shown, location, allowed);
	int since = originsSetAt(given_.flow, p->key, whole);
	for (auto& [path, maybe] : through) since = max(since, originsSetAt(given_.flow, path, whole));
	for (auto& loop : given_.loops) {
		if (loop.entry <= since) continue;
		set<Origin> atEntry = originsThrough(loop.entry_flow, p->key, through, whole), fromIteration;
		for (auto& o : origins)
			if (!atEntry.count(o)) fromIteration.insert(o);
		GivenLoop::BorrowUse use{{location, allowed}, p->shown, move(fromIteration), whole}; // LCOV_EXCL_BR_LINE
		use.through = through;
		exposeUse(loop.exposedBorrow, p->key, move(use));
	}
}

// The storage a location below a borrow is in, other than its own path: the
// one the borrow points into, or else each candidate, marked as maybe.
vector<pair<string, bool>> PlnSaSafety::storagePathsOf(const json& location, const string& key, const json* place)
{
	if (location.value("expr-type", "") == "id") return {};
	return storagePathsIn(storageOriginsAt(location, place), key);
}

vector<pair<string, bool>> PlnSaSafety::storagePathsIn(const set<Origin>& storages, const string& key)
{
	vector<pair<string, bool>> paths;
	bool exact = exactStorage(storages).has_value();
	for (auto& o : storages)
		if ((o.kind == Origin::Kind::Own || o.kind == Origin::Kind::Param) && o.path != key) // LCOV_EXCL_BR_LINE
			paths.push_back({o.path, !exact || o.maybe}); // LCOV_EXCL_BR_LINE
	return paths;
}

// What holds for the path, or, below a borrow, what holds for the storage it
// reaches, all of which only may be there when the borrow is not known to point
// into it. The records above the path are then those of the borrow, not of it.
set<PlnSaSafety::Origin> PlnSaSafety::originsThrough(const GivenFlow& flow, const string& path,
                                                     const vector<pair<string, bool>>& through, bool below)
{
	if (through.empty()) return originsIn(flow, path, below);
	set<Origin> found;
	for (auto& [at, maybe] : through)
		for (Origin o : originsIn(flow, at, below)) {
			o.maybe = o.maybe || maybe;
			found.insert(o);
		}
	return found;
}

// A call lent storage may read the borrows it holds, as a copy of it does;
// one lent writable may also put others there first.
void PlnSaSafety::checkLentHolds(const CallArgOrigins::Pointing& p)
{
	const json& argAst = p.arg;
	const set<Origin>& storages = p.storages;
	bool writable = p.writable;
	json lent = p.borrowType;
	lent.erase("mutable");
	if (!given_.flow.reachable || !mayHoldBorrow(lent)) return;
	const json& loc = argAst.value("expr-type", "") == "addr-of" ? argAst["object"] : argAst;
	optional<GivenPath> at = givenPath(loc, true);
	if (!at) return;
	bool exact = exactStorage(storages).has_value();
	set<Origin> origins;
	for (auto& path : p.paths)
		for (Origin o : originsIn(given_.flow, path, true)) {
			o.maybe = o.maybe || !exact || writable;
			origins.insert(o);
		}
	judgeFreed(origins, at->shown, argAst, allowedWarnings());
}

// Every storage the borrow may point into freed is an error; some of them, or
// one it is only a candidate for, is a warning.
void PlnSaSafety::judgeFreed(const set<Origin>& origins, const string& shown, const json& locNode,
                             const set<string>& allowed, bool range)
{
	using K = Origin::Kind;
	auto ended = [](const Origin& o) { return o.kind == K::Freed || o.kind == K::Changed; };
	auto first = find_if(origins.begin(), origins.end(), ended);
	if (first == origins.end()) return;
	string var = first->path.empty() ? "" : pathVar(first->path); // LCOV_EXCL_BR_LINE
	bool changed = first->kind == K::Changed;
	if (all_of(origins.begin(), origins.end(), [&](const Origin& o) { return ended(o) && !o.maybe; })) {
		fail(locNode, PlnSaMessage::getMessage(range ? E_ForRangeChanged : changed ? E_UseAfterChanged : E_UseAfterFreed,
		                                       shown, var), &allowed);
		return;
	}
	warn("maybe_freed", locNode, PlnSaMessage::getMessage(range ? W_MaybeForRangeChanged : changed ? W_MaybeChanged
	                                                      : W_MaybeFreed, shown, var), &allowed);
}

// The storage of the variables of a scope being left is freed.
void PlnSaSafety::endScopeOrigins(const map<string, json>& vars)
{
	endOrigins([&](const Origin& o) { return o.kind == Origin::Kind::Own && vars.count(givenSteps(o.path)[0]); });
}

// The origins `ends` names are freed, along the flow and the flows a 'break'
// or 'continue' carries out of the scopes being left.
void PlnSaSafety::endOrigins(const function<bool(const Origin&)>& ends)
{
	auto end = [&](GivenFlow& flow) {
		for (auto& [path, origins] : flow.origins) {
			set<Origin> now;
			for (auto& o : origins) now.insert(ends(o) ? Origin{Origin::Kind::Freed, o.path, o.maybe, o.within} : o); // LCOV_EXCL_BR_LINE
			origins = move(now);
		}
	};
	end(given_.flow);
	for (auto& loop : given_.loops) {
		end(loop.back);
		end(loop.exit);
	}
}


// A change of the storages `changed` may move or free what is below them:
// with `exact` it does, unless an index makes it uncertain which. A borrow of a
// storage itself (`@!v`) stays, but a call's result `within` it may point
// below. Flows a 'break' or 'continue' carried out earlier did not see it.
void PlnSaSafety::endChanged(const set<Origin>& changed, bool exact, bool itself)
{
	using K = Origin::Kind;
	auto reached = [&](const Origin& o) -> optional<bool> {
		optional<bool> certain;
		if (o.kind != K::Own && o.kind != K::Param) return certain;
		vector<string> steps = givenSteps(o.path);
		for (auto& c : changed) {
			if (c.kind != o.kind) continue;
			vector<string> cs = givenSteps(c.path);
			size_t common = min(cs.size(), steps.size());
			if (cs[0] != steps[0] || !equal(cs.begin() + 1, cs.begin() + common, steps.begin() + 1, mayBeSameStep))
				continue;
			bool below = steps.size() > cs.size();
			if (!below && !o.within && !(itself && steps.size() == cs.size())) continue;
			bool sure = (below || itself) && exact && !c.maybe && !o.within
			         && none_of(cs.begin() + 1, cs.end(), [](const string& st) { return st == "[]"; })
			         && equal(cs.begin() + 1, cs.end(), steps.begin() + 1);
			certain = certain.value_or(false) || sure;
		}
		return certain;
	};
	for (auto& [path, origins] : given_.flow.origins) {
		set<Origin> now;
		for (auto& o : origins) {
			optional<bool> certain = reached(o);
			now.insert(certain ? Origin{K::Changed, o.path, o.maybe || !*certain} : o); // LCOV_EXCL_BR_LINE
		}
		origins = move(now);
	}
}

// A parameter taking a writable borrow of storage that may move may change
// what it is given: a builtin's (push, remove and the like) does.
void PlnSaSafety::endChangedByCall(const json& params, const vector<set<Origin>>& argOrigins, bool exact)
{
	for (size_t i = 0; i < argOrigins.size() && i < params.size(); i++)
		if (storageMayMove(params[i].value("var-type", json::object())))
			endChanged(argOrigins[i], exact);
}

// Storage given away keeps its place under its new owner.
void PlnSaSafety::moveOrigins(const Origin& from, const Origin& to)
{
	for (auto& [path, origins] : given_.flow.origins) {
		set<Origin> now;
		for (Origin o : origins) {
			if (o.kind == from.kind && (o.path == from.path || isBelowPath(o.path, from.path))) {
				o.kind = to.kind;
				o.path = to.path + o.path.substr(from.path.size());
			}
			now.insert(move(o));
		}
		origins = move(now);
	}
}

// The storages a location of a container names: where it points for a borrow.
set<PlnSaSafety::Origin> PlnSaSafety::containerOrigins(const json& location, const json* place)
{
	if (place) return containerOrigins(location, place->back()["type"], *place);
	json own = placeOf(location);
	return containerOrigins(location, own.back()["type"], own);
}

set<PlnSaSafety::Origin> PlnSaSafety::containerOrigins(const json& location, const json& vt, const json& place)
{
	return !isOwnedBlock(vt) || vt.contains("mutable") ? valueOrigins(location, false, place)
	                                                    : storageOrigins(location, place);
}

// A variable's place is its declared type. A part comes with its own from the
// analysis, but for one directly in a variable, whose place is the variable's.
json PlnSaSafety::placeOf(const json& location)
{
	BOOST_ASSERT(location.value("expr-type", "") == "id");
	// A name not declared (a C global) is followed by no check, which takes it
	// as a global before its type.
	const string& name = location["name"].get_ref<const string&>();
	const json* vt = q_.findVar(name);
	return json::array({{{"type", vt ? *vt : json::object()}, {"name", name}, {"shown", location.value("shown", name)}}});
}

// A borrow of a variant's contents points below the union, so changing the
// variant ends it.
set<PlnSaSafety::Origin> PlnSaSafety::variantOrigins(const json& location, const string& variant, const json* place)
{
	return originsBelow(containerOrigins(location, place), "." + variant);
}

// The origins one step below those given, where that step can be followed.
set<PlnSaSafety::Origin> PlnSaSafety::originsBelow(const set<Origin>& origins, const string& step)
{
	set<Origin> below;
	for (Origin o : origins) {
		if (o.kind == Origin::Kind::Own || o.kind == Origin::Kind::Param)
			o.path += string(1, GivenStepSep) + step;
		below.insert(move(o));
	}
	return below;
}

// A store replaces what was below its target, and changing a union's variant
// what was below the union; a key a dictionary may gain may move its values.
// What the store was given keeps its place under the target.
void PlnSaSafety::endChangedByStore(const json& stmt, const json& target, const json* targetPlace)
{
	using K = Origin::Kind;
	if (!given_.flow.reachable) return;
	string t = stmt["stmt-type"];
	bool transfer = stmt.value("ownership-transfer", false);
	const json* named = t == "assign" ? q_.findVar(stmt["name"].get<string>()) : nullptr; // LCOV_EXCL_BR_LINE
	json place = named ? json::array({{{"type", *named}}}) : t == "assign" ? json::array({{{"type", json::object()}}}) // LCOV_EXCL_BR_LINE
	           : targetPlace ? *targetPlace : placeOf(target);
	if (t != "assign") {
		const json& owner = partOwner(target);
		const json& ownerType = place[place.size() - 2]["type"];
		const json& base = ownerType.value("type-kind", "") == "pntr" ? ownerType["base-type"] : ownerType; // LCOV_EXCL_BR_LINE
		if (isDictPntr(ownerType)) endChanged(containerOrigins(owner, ownerType, place), false);
		if (base.value("type-kind", "") == "struct" && q_.findStructDef(base["type-name"].get<string>()) // LCOV_EXCL_BR_LINE
		    && q_.findStructDef(base["type-name"].get<string>())->isTagged) // LCOV_EXCL_BR_LINE
			endChanged(containerOrigins(owner, ownerType, place), true);
	}
	// '->>' frees the storage the target held; a copy may move what it holds.
	const json& vt = place.back()["type"];
	bool owned = !vt.contains("mutable") && isOwnedBlock(vt);
	set<Origin> to = !owned ? set<Origin>{} : named ? storageOrigins(target) : storageOrigins(target, place);
	if (owned && (transfer || holdsMovable(vt))) endChanged(to, true, transfer);
	if (!transfer) return;
	bool kept = to.size() == 1 && !to.begin()->maybe && (to.begin()->kind == K::Own || to.begin()->kind == K::Param);
	for (auto& given : givenSources_)
		for (auto& from : given) {
			bool tracked = !from.maybe && (from.kind == K::Own || from.kind == K::Param);
			if (kept && tracked) moveOrigins(from, *to.begin());
			else endChanged({from}, false, true);
		}
	givenSources_.clear();
} // LCOV_EXCL_BR_LINE

// What was given away to anything but a store's target may be freed.
void PlnSaSafety::endGivenSources()
{
	for (auto& given : givenSources_) endChanged(given, false, true);
	givenSources_.clear();
}

// A borrow the function returns, or a struct holding one, cannot point into
// what ends with the function or before it. An owned block returned is a copy
// (copyReturnBlock) unless it holds borrows.
void PlnSaSafety::checkReturnedOrigins(const json& stmt, const json& valueAst, const json* saValue,
                                       const json& retType)
{
	bool copied = isOwnedBlock(retType);
	if (copied ? !mayHoldBorrow(retType) : retType.value("type-kind", "") != "pntr") return; // LCOV_EXCL_BR_LINE
	optional<GivenPath> p = givenPath(valueAst, true);
	judgeOutlived(originsOf(valueAst, saValue, copied), p ? p->shown : "the returned value", stmt,
	              [&](const string& var) {
		if (valueAst.value("expr-type", "") == "id" && q_.isFrameVar(valueAst["name"])) // LCOV_EXCL_BR_LINE
			return PlnSaMessage::getMessage(E_ReturnFrameArr, valueAst["name"].get<string>());
		return PlnSaMessage::getMessage(E_ReturnOwnBorrow, var);
	});
}

// What a borrow the caller sees after the function returns may point into: the
// function's own storage, a temporary, or what is freed. All of it is an error,
// some of it a warning; whether either is found. Without `maybeChanged`, storage
// that may have changed only (given away, to a call too) is taken as still there.
bool PlnSaSafety::judgeOutlived(const set<Origin>& origins, const string& shown, const json& locNode,
                                const function<string(const string&)>& ownMessage, bool maybeChanged)
{
	using K = Origin::Kind;
	auto ends = [&](const Origin& o) {
		return o.kind == K::Own || o.kind == K::Temp || o.kind == K::Freed
		    || (o.kind == K::Changed && (maybeChanged || !o.maybe));
	};
	auto ended = find_if(origins.begin(), origins.end(), ends);
	if (ended == origins.end()) return false;
	string var = ended->path.empty() ? "" : pathVar(ended->path); // LCOV_EXCL_BR_LINE
	if (all_of(origins.begin(), origins.end(), [&](const Origin& o) { return ends(o) && !o.maybe; })) {
		fail(locNode, ended->kind == K::Own ? ownMessage(var) // LCOV_EXCL_BR_LINE
		         : ended->kind == K::Temp ? PlnSaMessage::getMessage(E_BorrowOfTempEscapes) // LCOV_EXCL_BR_LINE
		         : ended->kind == K::Changed ? PlnSaMessage::getMessage(E_UseAfterChanged, shown, var) // LCOV_EXCL_BR_LINE
		         : PlnSaMessage::getMessage(E_UseAfterFreed, shown, var)); // LCOV_EXCL_BR_LINE
		return true;
	}
	bool changed = any_of(origins.begin(), origins.end(), [&](const Origin& o) { return ends(o) && o.kind == K::Changed; });
	warn("maybe_freed", locNode, PlnSaMessage::getMessage(changed ? W_MaybeChanged : W_MaybeFreed, shown, var)); // LCOV_EXCL_BR_LINE
	return true;
}

// A borrow stored where the caller finds it, in a global or below a borrow
// parameter, outlives the function as a returned one does. One is told of
// each global or parameter, as a call storing in it gives each of its fields.
// Storage that may have changed is not judged here: given to a C call with
// '@!h', it is taken as kept below h, as C keeps a handle it is given (libuv).
void PlnSaSafety::checkKeptOrigins(const json& locNode)
{
	for (auto& at : given_.keptAtExit)
		for (auto& [path, origins] : given_.flow.origins) {
			if (path != at && !isBelowPath(path, at)) continue;
			vector<string> steps = givenSteps(path);
			string shown = pathVar(path);
			for (size_t i = 1; i < steps.size(); i++) {
				if (steps[i] == "[]") shown += "[...]";
				else if (steps[i] != UnshownStep) shown += steps[i];
			}
			if (judgeOutlived(origins, shown, locNode, [&](const string& var) {
				return PlnSaMessage::getMessage(E_KeptOwnBorrow, shown, var);
			}, false)) break;
		}
}

// Named return values are seen by the caller as they are when the function returns.
void PlnSaSafety::noteExit(const json& locNode, const json& rets)
{
	checkFilledAtExit(locNode);
	if (!given_.flow.reachable) return;
	checkKeptOrigins(locNode);
	for (auto& r : rets) {
		const string& name = r["name"].get_ref<const string&>();
		const json* vt = q_.findVar(name);
		BOOST_ASSERT(vt);
		checkReturnedOrigins(locNode, {{"expr-type", "id"}, {"name", name}}, nullptr, *vt); // LCOV_EXCL_BR_LINE
	}
}

// A borrow viewed as the owner `b` takes over (`T b <<= p as T`) points into
// b from then on.
void PlnSaSafety::noteTakenOver(const json& init, const string& name, const json* place)
{
	const json* src = &init;
	while (src->value("expr-type", "") == "cast") src = &(*src)["src"];
	optional<GivenPath> p = givenPath(*src, true, place);
	if (!p) return;
	if (isBorrowValue(place ? place->back()["type"] : placeOf(*src).back()["type"])) setOrigins(p->key, {{Origin::Kind::Own, name}}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

void PlnSaSafety::noteCall(json& call, const json& locNode, const json& params, const CallArgOrigins& args,
                           const CallKind& kind)
{
	if (!kind.builtin && !kind.syscall) {
		noteCallOnGlobals(locNode);
		noteCallStoresBorrows(args.pointing);
	}
	if (!kind.builtin && !kind.subscript)
		for (auto& p : args.pointing) checkLentHolds(p);
	keepResultOrigins(call, params, kind.retParam, args);
	if (kind.pushArgs) notePushedOrigins(*kind.pushArgs, call["args"], kind.pushElemType, args.places);
	endChangedByCall(params, args.byArg, kind.builtin);
	if (!kind.cFrees.empty()) checkFreedByC(kind.cFrees, locNode, args);
}

// C's `free` and `realloc` free what their first argument points to: storage
// Palan owns would be freed again at its end, or is a frame's. Only in
// `#strict` is a pointer warned of that may not be one C allocated, as freeing
// what a parameter or a Palan call gives is ordinary in a module wrapping C.
// What is freed or changed is told where the argument is read.
void PlnSaSafety::checkFreedByC(const string& func, const json& locNode, const CallArgOrigins& args)
{
	using K = Origin::Kind;
	auto first = find_if(args.pointing.begin(), args.pointing.end(), [](auto& p) { return p.index == 0; });
	if (first == args.pointing.end()) return;
	bool addrOf = first->arg.value("expr-type", "") == "addr-of";
	optional<GivenPath> p = givenPath(addrOf ? first->arg["object"] : first->arg, true,
	                                  args.places.empty() ? nullptr : placeOrNull(args.places[0])); // LCOV_EXCL_BR_LINE
	string shown = p ? "'" + string(!addrOf ? "" : first->arg.value("mutable", false) ? "@!" : "@") + p->shown + "'" // LCOV_EXCL_BR_LINE
	                : "a pointer";
	// An owner reached through a parameter is the caller's, which may free it here
	// as the generated allocators do with what they are given.
	const set<Origin>& origins = first->storages;
	auto palans = [](const Origin& o) { return (o.kind == K::Own || o.kind == K::Temp) && !o.maybe; };
	if (!origins.empty() && all_of(origins.begin(), origins.end(), palans)) {
		const Origin& o = *origins.begin();
		fail(locNode, !isBorrowValue(first->borrowType) ? PlnSaMessage::getMessage(E_CFreesOwner, func, shown)
		         : PlnSaMessage::getMessage(E_CFreesPalanStorage, func, shown,
		                                    o.kind == K::Temp || o.path.empty() ? "" : pathVar(o.path))); // LCOV_EXCL_BR_LINE
		return;
	}
	if (strict_ && any_of(origins.begin(), origins.end(), [](const Origin& o) {
		return o.kind != K::C && o.kind != K::Freed && o.kind != K::Changed;
	}))
		warn("maybe_not_c", locNode, PlnSaMessage::getMessage(W_MaybeNotC, func, shown));
}
