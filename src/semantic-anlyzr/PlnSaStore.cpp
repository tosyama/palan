/// Palan Semantic Analyzer — stores with '->', and what they pin
///
/// @file PlnSaStore.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <algorithm>
#include <functional>
#include <cstdint>
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"

// The key of the location a store writes to; none for a plain variable.
static const char* storeTargetKey(const json& stmt)
{
	string t = stmt["stmt-type"];
	if (t == "arr-assign") return "target";
	if (t == "field-assign") return "object";
	return nullptr;
}

// A store needs a scope for temps when its value is a store whose target is
// read back, when its target has a call (the value is evaluated before it, and
// a '->>' target is freed and stored to through one evaluation), or when '->>'
// resets the location it read.
static bool storePins(const json& stmt)
{
	const json& v = stmt["value"];
	if (chainsFromStore(v))
		return true;
	const char* target = storeTargetKey(stmt);
	if (target && hasCall(stmt[target]))
		return true;
	return stmt.value("ownership-transfer", false) && hasCall(v) && isLocationExpr(v);
}

// Whether stmts declare a temp at their own level, so they need a block.
static bool declaresTemp(const json& stmts)
{
	for (auto& st : stmts) {
		string t = st.value("stmt-type", "");
		if (t == "var-decl" || (t == "pending-alias" && declaresTemp(st["unaliased"])))
			return true;
	}
	return false;
}

// Stores run left to right, each evaluating every call in it once. A
// statement whose value chains from a store runs that store first, and one
// that evaluates a call into a temp holds the temp in a block of its own.
json PlnSemanticAnalyzer::sa_store_scope(const json& stmt)
{
	string t = stmt["stmt-type"];
	if (isStoreStmt(stmt) && !storePins(stmt))
		return sa_store_stmt(stmt);
	return inTempScope([&](json& body) {
		if (t == "expr") {
			json s = stmt;
			hoistStores(s["body"], body);
			body.push_back(sa_expression_stmt(s));
		} else if (t == "tapple-assign") {
			json s = stmt;
			hoistStores(s["value"], body);
			body.push_back(sa_tapple_assign(s));
		} else {
			sa_store_steps(stmt, body, false);
		}
	});
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_step_stmt(const json& stmt)
{
	return inTempScope([&](json& body) {
		const json target = pinLocation(stmt["target"], body);
		string et = target["expr-type"];
		// LCOV_EXCL_BR_START
		json store = et == "id" ? json{{"stmt-type", "assign"}, {"name", target["name"]}}
		           : et == "arr-index" ? json{{"stmt-type", "arr-assign"}, {"target", target}}
		           : json{{"stmt-type", "field-assign"}, {"object", target["object"]}, {"field", target["field"]}};
		store["loc"] = stmt["loc"];
		store["value"] = {{"expr-type", stmt["op"]}, {"left", target}, {"loc", stmt["loc"]},
		                  {"right", {{"expr-type", "lit-int"}, {"value", "1"}, {"loc", stmt["loc"]}}}};
		// LCOV_EXCL_BR_STOP
		const json* var = et == "id" ? lookupVar(target["name"], target) : nullptr;
		if (et == "id" && !var) undefinedNameError(target, target, E_UndefinedVariable);
		json type = var ? *var : storeTargetType(store);
		if (type.value("type-kind", "") != "prim" || type.contains("enum") || type["type-name"] == "bool") { // LCOV_EXCL_BR_LINE
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_StepNotNumber, stmt["op"] == "add" ? "++" : "--",
				typeDisplayName(type)) << endl;
			exit(1);
		}
		for (auto& s : sa_store_stmt(store)) body.push_back(move(s));
	}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// What emit adds to its list, in a block when it declares a temp or leaves one to release.
json PlnSemanticAnalyzer::inTempScope(const function<void(json&)>& emit)
{
	enterScope();
	json body = json::array();
	emit(body);
	size_t idx = arrayScopeVars_.size() - 1;
	json frees = collectFreeStmts(idx, idx + 1);
	leaveScope();
	if (!declaresTemp(body) && frees.empty())
		return body;
	for (auto& f : frees)
		body.push_back(move(f));
	return json::array({{{"stmt-type", "block"}, {"body", move(body)}}}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_store_stmt(const json& stmt, json* litAddr, json* targetPlace)
{
	string t = stmt["stmt-type"];
	// LCOV_EXCL_BR_START
	json target = t == "assign" ? json{{"expr-type", "id"}, {"name", stmt["name"]}}
	            : t == "arr-assign" ? stmt["target"]
	            : json{{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", stmt["field"]}};
	// LCOV_EXCL_BR_STOP
	checkRangeChange(stmt, target, stmt.value("ownership-transfer", false) ? RangeChange::Transfer : RangeChange::Copy);
	if (stmt.contains("owner-view-type"))
		return sa_transfer_to_owner_view(stmt, target);
	json place;
	json result = storeInto(stmt, target, litAddr, &place);
	safety_.endChangedByStore(stmt, target, placeOrNull(place));
	if (targetPlace) *targetPlace = move(place);
	return result;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::storeInto(const json& stmt, const json& target, json* litAddr, json* targetPlace)
{
	string t = stmt["stmt-type"];
	if (const json* var = t == "assign" ? findVar(stmt["name"]) : nullptr; var && isPackType(*var) && !isBytePackType(*var))
		return sa_pack_assign(stmt, *var);
	// A whole union written from its own parts: the generated store releases
	// another variant's contents before copying.
	string root = astRoot(target);
	if (!isAggregateLit(stmt["value"]) && !root.empty() && astMentions(stmt["value"], root)) {
		const json* vt = t == "assign" ? lookupVar(stmt["name"].get<string>(), stmt) : nullptr;
		json toType = vt ? *vt : t == "assign" ? json() : storeTargetType(stmt);
		if (isStructPntr(toType) && structDefs_.count(toType["base-type"]["type-name"].get<string>())
		    && structDefs_.at(toType["base-type"]["type-name"].get<string>()).isTagged) {
			// LCOV_EXCL_BR_START
			json s = stmt, body = json::array(), post = json::array();
			takeValueFirst(s, toType, false, body, post);
			for (auto& st : sa_store_stmt(s, litAddr, targetPlace)) body.push_back(move(st));
			for (auto& p : post) body.push_back(move(p));
			return body;
			// LCOV_EXCL_BR_STOP
		}
	}
	if (t == "assign")
		return sa_assign_stmt(stmt);
	if (t == "arr-assign")
		return sa_arr_assign_stmt(stmt, litAddr, targetPlace);
	return sa_field_assign(stmt, litAddr, targetPlace);
} // LCOV_EXCL_BR_LINE

// Runs the store `value` is, or the store a chained call's value starts from,
// and replaces it with the target it stored, read back.
void PlnSemanticAnalyzer::hoistStores(json& value, json& body)
{
	if (isStoreStmt(value))
		value = sa_store_steps(value, body, true);
	else if (value.value("expr-type", "") == "chain-call")
		hoistStores(value["value"], body);
}

// Appends the statements of one store to body and returns its target as an
// expression. The value is evaluated before the calls in the target, and a
// target read back, or one '->>' frees before storing to, has its calls
// evaluated into temps first so every use is of the same location.
json PlnSemanticAnalyzer::sa_store_steps(const json& stmt, json& body, bool readBack)
{
	json s = stmt;
	hoistStores(s["value"], body);
	json& value = s["value"];
	const char* target = storeTargetKey(s);
	bool targetCall = target && hasCall(s[target]);
	bool transfer = s.value("ownership-transfer", false);
	// '->>' reads the location it gives away again to reset it.
	if (hasCall(value) && isLocationExpr(value) && (targetCall || transfer))
		value = pinLocation(move(value), body);
	bool litReadBack = readBack && targetCall && isAggregateLit(value);
	json targetPins = json::array();
	if (targetCall && !litReadBack && (readBack || transfer))
		s[target] = pinLocation(move(s[target]), targetPins);

	json sFirst = s;
	json pre = json::array(), post = json::array();
	set<string> roots;
	bool first = targetCall && !isAggregateLit(value) && valueFirst(sFirst, pre, post, roots);

	json litAddr;
	json plain = targetPins;
	if (!first || !roots.empty())
		for (auto& r : sa_store_stmt(s, litReadBack ? &litAddr : nullptr))
			plain.push_back(move(r));
	if (!first) {
		for (auto& p : plain)
			body.push_back(move(p));
	} else {
		// LCOV_EXCL_BR_START
		json aliased = pre;
		for (auto& p : targetPins)
			aliased.push_back(p);
		for (auto& r : sa_store_stmt(sFirst))
			aliased.push_back(move(r));
		for (auto& f : post)
			aliased.push_back(move(f));
		// Only pins read back must outlive the store.
		if (!readBack)
			aliased = json::array({{{"stmt-type", "block"}, {"body", move(aliased)}}});
		if (roots.empty()) {
			for (auto& a : aliased)
				body.push_back(move(a));
		} else {
			pendingAliases_++;
			body.push_back({{"stmt-type", "pending-alias"}, {"vars", roots},
			                {"aliased", move(aliased)}, {"unaliased", move(plain)}});
		}
		// LCOV_EXCL_BR_STOP
	}

	if (litReadBack)
		return litAddr;
	string t = s["stmt-type"];
	json readExpr;
	if (t == "assign")
		readExpr = {{"expr-type", "id"}, {"name", s["name"]}}; // LCOV_EXCL_BR_LINE
	else if (t == "arr-assign")
		return s["target"];
	else
		readExpr = {{"expr-type", "field-access"}, {"object", s["object"]}, {"field", s["field"]}}; // LCOV_EXCL_BR_LINE
	if (s.contains("loc")) readExpr["loc"] = s["loc"];
	return readExpr;
} // LCOV_EXCL_BR_LINE

// Rewrites s so its value is evaluated into pre, ahead of the target's calls,
// with post releasing what pre holds; false when there is nothing to evaluate
// ahead. When all the value reads is the storage of local variables, roots
// gets them: the value can change only if one of them has given a pointer to
// its storage away, which the end of the function tells.
bool PlnSemanticAnalyzer::valueFirst(json& s, json& pre, json& post, set<string>& roots)
{
	json& value = s["value"];
	json toType = storeTargetType(s);
	auto settle = [&](bool known) {
		if (!known) roots.clear();
	};
	if (s.value("ownership-transfer", false)) {
		// A variable's own slot can't be reached through a pointer.
		if (value.value("expr-type", "") == "id")
			return false;
		bool cast = value.value("expr-type", "") == "cast";
		if (!isLocationExpr(value) && !cast) {
			if (!hasCall(value))
				return false;
			value = pinValue(sa_expression_for(value, toType), value, pre);
			return true;
		}
		// What it gives away moves out now: the pointer is read and the
		// location reset before the target's calls.
		json saSrc = sa_move_source(value);
		settle(storageRoots(saSrc, roots, false));
		json src = s;
		value = pinValue(saSrc, value, pre);
		appendTransferSourceReset(pre, src, saSrc);
		value["sa"]["category"] = "expiring";
		return true;
	}
	if (isCopiedByValue(toType)) {
		json saSrc = sa_expression(value);
		if (isExpiringOwned(saSrc)) {
			value = pinValue(move(saSrc), value, pre);
			return true;
		}
		settle(storageRoots(saSrc, roots, true));
		value = snapshotCopy(saSrc, value, pre, post);
		return true;
	}
	json saValue = sa_expression_for(value, toType);
	if (!hasCall(value)) {
		bool known = storageRoots(saValue, roots, false);
		if (known && roots.empty())
			return false;
		settle(known);
	}
	value = pinValue(move(saValue), value, pre);
	return true;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::storeTargetType(const json& stmt)
{
	if (stmt["stmt-type"] == "arr-assign")
		return sa_expr_arr_index(stmt["target"], /*forWrite=*/true)["value-type"];
	FieldChain chain = resolveObjectChain(stmt["object"], /*forWrite=*/true);
	return fieldValueType(findFieldOrExit(chain.structName, stmt["field"].get<string>(), stmt, true));
} // LCOV_EXCL_BR_LINE

// A copy of what saSrc holds, made into pre and released by post, standing in
// for the value as a `pinned` node; the value itself when its type can't be
// declared, which the store then rejects as a copy.
json PlnSemanticAnalyzer::snapshotCopy(const json& saSrc, const json& locNode, json& pre, json& post)
{
	// LCOV_EXCL_BR_START
	const json& vt = saSrc["value-type"];
	bool isStruct = isStructPntr(vt);
	json declType = isStruct ? json{{"type-kind", "prim"}, {"type-name", vt["base-type"]["type-name"]}}
	              : isVarrPntr(vt) || isDictPntr(vt) || vt.contains("arr-size") ? astTypeOf(vt) : json();
	if (declType.is_null())
		return locNode;
	string name = "__snap_" + to_string(tempVarCounter_++);
	json decl = {{"stmt-type", "var-decl"}, {"loc", locNode.value("loc", json::array())},
	             {"vars", json::array({{{"name", name}, {"var-type", declType}}})}};
	for (auto& st : isStruct ? sa_struct_var_decl(decl, VarStorage::Heap) : sa_resolved_var_decl(decl))
		pre.push_back(st);
	post.push_back(takeScopeRelease(name));
	const json type = *findVar(name);
	json dst = {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}};
	pre.push_back(makeCopyStmt(locNode, dst, saSrc, CopyInto::New));
	json pinned = {{"expr-type", "pinned"}, {"sa", move(dst)}};
	if (locNode.contains("loc")) pinned["loc"] = locNode["loc"];
	return pinned;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The release of a variable of the current scope, which its caller now runs
// instead of the scope's end.
json PlnSemanticAnalyzer::takeScopeRelease(const string& name)
{
	auto& scope = arrayScopeVars_.back();
	auto it = find_if(scope.begin(), scope.end(), [&](const ScopeVar& v){ return v.name == name; });
	json release = move(it->release);
	scope.erase(it);
	return release;
}

const json& PlnSemanticAnalyzer::scopeRelease(const string& name) const
{
	for (auto scope = arrayScopeVars_.rbegin(); scope != arrayScopeVars_.rend(); ++scope)
		for (auto& v : *scope)
			if (v.name == name) return v.release;
	static const json none;
	return none; // LCOV_EXCL_LINE -- callers check isOwnedVar first
}

// The variable whose storage a pointer value points into, if one does.
static string pointeeVar(const json& v)
{
	string et = v.value("expr-type", "");
	if (et == "id" || et == "addr-of")
		return v["name"];
	if (et == "convert")
		return pointeeVar(v["src"]);
	if (et == "field-access")
		return v.contains("var") ? v["var"].get<string>() : pointeeVar(v["ptr-expr"]);
	if (et == "arr-index")
		return pointeeVar(v["array"]);
	return "";
}

void PlnSemanticAnalyzer::noteEscape(const json& saValue)
{
	if (!saValue.contains("value-type") || saValue["value-type"].value("type-kind", "") != "pntr")
		return;
	string name = pointeeVar(saValue);
	if (!name.empty())
		escapedVars_.insert(name);
}

// Collects into roots the local variables whose storage v reads -- with
// contents, also all that v points to, as a copy of it reads. False when v
// reads memory reached through a pointer, which a call may reach too.
bool PlnSemanticAnalyzer::storageRoots(const json& v, set<string>& roots, bool contents)
{
	string et = v.value("expr-type", "");
	auto ownStorage = [&](const string& name) { return isOwnedVar(name) || isFrameVar(name); };
	if (et == "id") {
		string name = v["name"];
		const json* vt = findVar(name);
		if (vt == nullptr || (contents && vt->value("type-kind", "") == "pntr" && !ownStorage(name)))
			return false;
		roots.insert(name);
		return true;
	}
	// The struct a field is read from, or the array an element is: storage
	// reached only through an owner, never through a borrow or raw pointer.
	auto ownedBase = [&](const json& base) {
		return !base["value-type"].contains("mutable") && storageRoots(base, roots, true);
	};
	if (et == "field-access") {
		if (!v.contains("var"))
			return ownedBase(v["ptr-expr"]);
		string name = v["var"];
		if (!ownStorage(name))
			return false;
		roots.insert(name);
		return true;
	}
	if (et == "arr-index")
		return ownedBase(v["array"]) && storageRoots(v["index"], roots, false);
	if (et == "call" || et == "call-ptr" || et == "temp")
		return false;
	for (auto& [k, child] : v.items())
		if (child.is_object() && child.contains("expr-type") && !storageRoots(child, roots, false))
			return false;
	return true;
} // LCOV_EXCL_BR_LINE

// Replaces each `pending-alias` with the statements for whether one of its
// variables gave a pointer to its storage away.
void PlnSemanticAnalyzer::resolvePending(json& stmts)
{
	if (stmts.is_object()) {
		for (auto& [k, v] : stmts.items())
			resolvePending(v);
		return;
	}
	if (!stmts.is_array())
		return;
	json out = json::array();
	for (auto& st : stmts) {
		if (!st.is_object() || st.value("stmt-type", "") != "pending-alias") {
			resolvePending(st);
			out.push_back(move(st));
			continue;
		}
		bool aliased = false;
		for (auto& name : st["vars"])
			aliased = aliased || escapedVars_.count(name.get<string>());
		json& pick = st[aliased ? "aliased" : "unaliased"];
		resolvePending(pick);
		for (auto& p : pick)
			out.push_back(move(p));
	}
	stmts = move(out);
} // LCOV_EXCL_BR_LINE

// The calls along a location -- its indices and the expression it starts
// from -- each evaluated once into a temp, leaving the same location.
json PlnSemanticAnalyzer::pinLocation(json loc, json& body)
{
	string et = loc.value("expr-type", "");
	if (et == "arr-index") {
		loc["array"] = pinLocation(move(loc["array"]), body);
		if (hasCall(loc["index"]))
			loc["index"] = pinValue(sa_expression(loc["index"]), loc["index"], body);
	} else if (et == "field-access") {
		loc["object"] = pinLocation(move(loc["object"]), body);
	} else if (et != "id" && hasCall(loc)) {
		loc = pinValue(sa_expression(loc), loc, body);
	}
	return loc;
} // LCOV_EXCL_BR_LINE

// saValue evaluated into a temp `__pin_N` declared in body; empty when it is
// left where it is.
string PlnSemanticAnalyzer::pinTemp(json saValue, const json& locNode, json& body)
{
	// The temps the value was given are released once it is evaluated, before
	// the rest of the statement uses it.
	safety_.checkTempNotKept(saValue, locNode);
	// LCOV_EXCL_BR_START
	const json& type = saValue["value-type"];
	optional<set<Origin>> origins;
	if (safety_.mayHoldBorrow(type)) origins = safety_.originsOf(locNode, &saValue, isOwnedBlock(type));
	string name = declareTemp(move(saValue), body);
	if (origins) safety_.setOrigins(name, *origins);
	return name;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The pointer an access reads twice, evaluated once. No expression of the
// source stands for the temp, so what it points into is not recorded.
json PlnSemanticAnalyzer::reachOnce(const json& ptr, json& body)
{
	safety_.checkTempNotKept(ptr, ptr);
	const json& type = ptr["value-type"];
	return {{"expr-type","id"},{"name",declareTemp(ptr, body)},{"var-type",type},{"value-type",type}}; // LCOV_EXCL_BR_LINE
}

string PlnSemanticAnalyzer::declareTemp(json saValue, json& body)
{
	// LCOV_EXCL_BR_START
	string name = "__pin_" + to_string(tempVarCounter_++);
	const json type = saValue["value-type"];
	declareVar(name, type);
	// The pinned struct is a heap block like any other returned one.
	if (isStructRetCall(saValue)) {
		for (auto& s : declareStructRet(name, type, move(saValue), VarStorage::Heap)) body.push_back(move(s));
		return name;
	}
	body.push_back({{"stmt-type", "var-decl"},
	                {"vars", json::array({{{"name", name}, {"var-type", type}, {"init", move(saValue)}}})}});
	return name;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// saValue evaluated into a temp, standing in for the expression it was
// analyzed from: a `pinned` node, which sa_expression gives back as the temp
// with saValue's type and category, so a store treats it as the value itself.
json PlnSemanticAnalyzer::pinValue(json saValue, const json& astValue, json& body)
{
	// LCOV_EXCL_BR_START
	const json type = saValue["value-type"];
	json category = saValue.value("category", json());
	bool resized = saValue.value("resized", false);
	// The temp keeps no lengths of its own: they stay those of what it holds.
	json lens = hasRunSize(type) ? valueLens(saValue) : json();
	string name = pinTemp(move(saValue), astValue, body);
	if (name.empty())
		return astValue;
	json temp = {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}};
	if (!category.is_null()) temp["category"] = move(category);
	if (resized) temp["resized"] = true;
	if (!lens.is_null()) temp["lens"] = move(lens);
	json pinned = {{"expr-type", "pinned"}, {"sa", move(temp)}};
	if (astValue.contains("loc")) pinned["loc"] = astValue["loc"];
	return pinned;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// `x -> d[k]` adds k if it is not there, which may move the values, so x is
// evaluated first (`len(@d) -> d["n"]` counts without "n", `d[k] -> d[k]` finds
// no k) and stored at the address the adding returns.
json PlnSemanticAnalyzer::sa_dict_store_stmt(const json& stmt, json saDict, json* litAddr, json* targetPlace,
                                             json* valuePlace)
{
	checkRangeChange(stmt, stmt["target"]["array"], RangeChange::Borrow);
	if (!isWritablePath(saDict)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_WriteThroughReadOnlyPtr) << endl;
		exit(1);
	}
	const json& value = stmt["value"];
	const json elem = saDict["value-type"]["base-type"]["base-type"];
	json litStmt = withStrLitBytes(stmt, stmt["target"]["array"], elem);
	if (isAggregateLit(litStmt["value"]) && !isUnionPntr(elem) && (isStructPntr(elem) || isCopiedByValue(elem) || elem["type-kind"] == "struct")) {
		if (targetPlace) {
			*targetPlace = saDict["_place"];
			extendPlace(*targetPlace, stmt["target"], elem);
		}
		return sa_lit_assign_via_temp(litStmt, elem, litAddr);
	}
	// LCOV_EXCL_BR_START
	const json& target = stmt["target"];
	json body = json::array(), post = json::array();
	json store = stmt;
	json valueAt;
	bool transfer = stmt.value("ownership-transfer", false);
	// Values kept in the dictionary itself move as it grows.
	bool embedded = saDict["value-type"]["base-type"].value("embedded", false);
	json saValue = transfer ? sa_move_source(value) : embedded ? sa_expression(value)
	             : sa_expression_for(literalConversion(value, elem), elem);
	// Reading a dictionary is a call only once analyzed; so is a literal's
	// conversion, which alone reads none.
	bool first = hasCall(value) || (hasCall(saValue) && (!isAggregateLit(value) || hasIndex(value)));
	if (first) {
		valueAt = partPlace(value, saValue);
		if (transfer && !isExpiringOwned(saValue) && !(hasCall(value) && !isLocationExpr(value)))
			takeValueFirst(store, elem, false, body, post);
		else if (embedded && !isExpiringOwned(saValue))
			store["value"] = snapshotCopy(saValue, value, body, post);
		else
			store["value"] = pinValue(move(saValue), value, body);
	}
	json dictPlace = saDict["_place"];
	extendPlace(dictPlace, target, json());
	json addr = dictValueAddr(move(saDict), target["array"], target["index"], "put", stmt);
	store["target"] = {{"expr-type","arr-index"},{"array",pinValue(move(addr), target, body)},
	                   {"index",{{"expr-type","lit-int"},{"value","0"}}},{"loc",target.value("loc", json::array())}};
	json storedAt;
	for (auto& s : sa_arr_assign_stmt(store, nullptr, &storedAt, first ? nullptr : &valueAt)) body.push_back(move(s));
	for (auto& p : post) body.push_back(move(p));
	// The store above writes through the address, which names no key.
	if (!transfer)
		safety_.noteBorrowRebound(target, value, stmt, &dictPlace, placeOrNull(valueAt));
	safety_.noteOrigins(target, value, nullptr, elem, &dictPlace, placeOrNull(valueAt));
	if (valuePlace) *valuePlace = valueAt;
	if (targetPlace && !storedAt.is_null()) {
		dictPlace.back()["type"] = storedAt.back()["type"];
		*targetPlace = move(dictPlace);
	}
	return body;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_arr_assign_stmt(const json& stmt, json* litAddr, json* targetPlace, json* valuePlace)
{
	json sa_base = sa_index_base(stmt["target"]["array"], /*forWrite=*/true);
	// The element's type is found once the store has analyzed it.
	json targetAt = sa_base["_place"];
	extendPlace(targetAt, stmt["target"], json());
	safety_.noteStoreTarget(stmt, stmt["target"], &targetAt);
	bool transfer = stmt.value("ownership-transfer", false);
	if (isDictPntr(sa_base["value-type"])) {
		json stored, result = sa_dict_store_stmt(stmt, move(sa_base), litAddr, targetPlace, &stored);
		if (transfer) safety_.noteTransferredValue(stmt, stmt["target"], &targetAt, placeOrNull(stored));
		return result;
	}
	if (isStructPntr(sa_base["value-type"])) {
		vector<Callee> puts = subscriptCallees("->[]", sa_base["value-type"]);
		if (!puts.empty()) {
			// The element the store changes is the one a read names.
			json stored, readType;
			json put = sa_subscript_put_stmt(stmt, move(sa_base), puts, targetPlace ? &readType : nullptr, &stored);
			if (transfer) safety_.noteTransferredValue(stmt, stmt["target"], &targetAt, placeOrNull(stored));
			if (targetPlace) {
				targetAt.back()["type"] = move(readType);
				*targetPlace = move(targetAt);
			}
			return json::array({move(put)});
		}
	}
	json sa_target = sa_expr_arr_index(stmt["target"], /*forWrite=*/true, move(sa_base));
	json place = takePlace(sa_target, stmt["target"]);
	if (targetPlace) *targetPlace = place;
	if (!isWritablePath(sa_target["array"])) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_WriteThroughReadOnlyPtr) << endl;
		exit(1);
	}
	json litStmt = withStrLitBytes(stmt, stmt["target"], sa_target["value-type"]);
	json analyzed;
	if (json fillStmt = arrFillStmt(litStmt, sa_target["value-type"], analyzed); !fillStmt.is_null()) {
		json lit = sa_aggregate_lit_assign(fillStmt, stmt["target"], sa_target["value-type"], litAddr, &place);
		return litAddr ? lit : json::array({move(lit)}); // LCOV_EXCL_BR_LINE
	}
	bool lit = isAggregateLit(litStmt["value"]) && !isUnionPntr(sa_target["value-type"]);
	if (lit && (isVarrStorage(sa_target["value-type"]) || isDictStorage(sa_target["value-type"]) // LCOV_EXCL_BR_LINE
	    || assignsByFunc(withoutArrPermission(sa_target["value-type"])))) // LCOV_EXCL_BR_LINE
		return sa_lit_assign_via_temp(litStmt, sa_target["value-type"], litAddr);
	if (lit && (isStructPntr(sa_target["value-type"]) || isRow(sa_target["value-type"]))) {
		json lit = sa_aggregate_lit_assign(litStmt, stmt["target"], sa_target["value-type"], litAddr, &place);
		return litAddr ? lit : json::array({move(lit)}); // LCOV_EXCL_BR_LINE
	}
	if (!transfer && isCopiedByValue(sa_target["value-type"])) {
		json value = analyzed.is_null() ? sa_expression(literalConversion(stmt["value"], sa_target["value-type"])) : move(analyzed); // LCOV_EXCL_BR_LINE
		json valueAt = partPlace(stmt["value"], value);
		safety_.noteOrigins(stmt["target"], stmt["value"], &value, sa_target["value-type"], &place, placeOrNull(valueAt));
		return json::array({makeCopyStmt(stmt, sa_target, move(value), CopyInto::Existing)}); // LCOV_EXCL_BR_LINE
	}
	if (sa_target.value("addr-only", false)) {
		// The element itself is an address computation (e.g. a struct array
		// element), not a storage slot to overwrite -- assign to its fields instead.
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_AssignToWholeStructElem) << endl;
		exit(1);
	}
	const json& targetType = sa_target["value-type"];
	// A borrowed slot never owns what it points to, so it cannot be given anything.
	if (transfer && isBorrowValue(targetType)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferToBorrowSlot) << endl;
		exit(1);
	}
	const PlnType* toType = registry_.fromJson(targetType);
	json sa_value = transfer ? sa_move_source(stmt["value"], toType)
	                         : !analyzed.is_null() ? typedNull(move(analyzed), targetType)
	                         : typedNull(sa_expression_for(literalConversion(stmt["value"], targetType), targetType), targetType); // LCOV_EXCL_BR_LINE
	json storedPlace = partPlace(stmt["value"], sa_value);
	if (transfer) safety_.noteTransferredValue(stmt, stmt["target"], &place, placeOrNull(storedPlace));
	if (valuePlace) *valuePlace = storedPlace;
	if (isBorrowValue(targetType) && targetType.contains("arr-size")) checkArrBorrowBinding(stmt, stmt["value"], sa_value, targetType);
	sa_value = convertForBinding(stmt, sa_value, toType, registry_.toJson(toType));
	checkElemShape(stmt, sa_value, targetType);
	checkBorrowSource(stmt, sa_value, targetType);
	checkPtrPermission(stmt, sa_value["value-type"], targetType);
	checkRangeBorrowBinding(stmt, stmt["value"], targetType);
	if (!transfer) safety_.noteBorrowRebound(stmt["target"], stmt["value"], stmt, &place, placeOrNull(storedPlace));
	safety_.noteOrigins(stmt["target"], stmt["value"], &sa_value, targetType, &place, placeOrNull(storedPlace));

	json arr_assign = {{"stmt-type", "arr-assign"}, {"target", sa_target}, {"value", sa_value}}; // LCOV_EXCL_BR_LINE
	if (!transfer)
		return json::array({arr_assign}); // LCOV_EXCL_BR_LINE

	arr_assign["ownership-transfer"] = true;
	json result = transferStmts(stmt, makeOwnedValueFreeStmt(sa_target), move(arr_assign), sa_value);
	// The row's owner frees it by the row's lengths, which the new row must have.
	if (isArrLevel(targetType)) checkMoveShape(stmt, sa_value, targetType, /*inherits=*/false);
	return result;
} // LCOV_EXCL_BR_LINE
