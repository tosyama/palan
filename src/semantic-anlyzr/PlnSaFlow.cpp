/// Palan Semantic Analyzer — control flow: if, if-is, while, for, break and continue
///
/// @file PlnSaFlow.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <algorithm>
#include <functional>
#include <cstdint>
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"

// Each use of `name` in a body becomes `elem` (a variable, a field or an
// element), keeping its loc; an assignment to it becomes one to `elem`. A
// nested function can't see the body's variables, so its body is left alone.
static void aliasName(json& node, const string& name, const json& elem)
{
	if (node.is_array()) {
		for (auto& n : node) aliasName(n, name, elem);
		return;
	}
	if (!node.is_object()) return;
	if (node.value("expr-type", "") == "id" && node["name"] == name) {
		json e = elem;
		// A hidden variable it reads through is reported as the name written.
		string et = e.value("expr-type", "");
		if (et == "field-access" || et == "arr-index") {
			json& hidden = e[et == "field-access" ? "object" : "array"];
			if (hidden.value("expr-type", "") == "id") { // LCOV_EXCL_BR_LINE
				hidden["shown"] = name;
				if (node.contains("loc")) hidden["loc"] = node["loc"]; // LCOV_EXCL_BR_LINE
			}
		}
		if (node.contains("loc")) e["loc"] = node["loc"];
		node = move(e);
		return;
	}
	if (node.value("stmt-type", "") == "assign" && node["name"] == name) {
		string et = elem["expr-type"];
		if (et == "id") {
			node["name"] = elem["name"];
		} else if (et == "field-access") {
			node["stmt-type"] = "field-assign";
			node["object"] = elem["object"];
			node["field"] = elem["field"];
			node.erase("name");
		} else {
			node["stmt-type"] = "arr-assign";
			node["target"] = elem;
			if (node.contains("loc")) node["target"]["loc"] = node["loc"];
			node.erase("name");
		}
	}
	for (auto& [k, v] : node.items())
		if (k != "functions") aliasName(v, name, elem);
}

// Whether markIsBindings changes `cond`: only then are the condition and the
// body copied to be rewritten.
static bool condBinds(const json& cond)
{
	string et = cond.value("expr-type", "");
	if (et == "logical-and") return condBinds(cond["left"]) || condBinds(cond["right"]);
	return et == "is" && cond.contains("bind");
}

// Gives each `is` that may bind in `cond` (the whole condition, or an operand
// of `&&` in it) the names of its hidden variables, and makes each name bound
// on the left of a `&&` read what it binds on its right. `aliases` gets what
// each name bound becomes in the body.
void PlnSemanticAnalyzer::markIsBindings(json& cond, vector<pair<string, json>>& aliases)
{
	// LCOV_EXCL_BR_START
	string et = cond.value("expr-type", "");
	if (et == "logical-and") {
		markIsBindings(cond["left"], aliases);
		for (auto& [name, alias] : aliases) aliasName(cond["right"], name, alias);
		markIsBindings(cond["right"], aliases);
		return;
	}
	if (et != "is" || !cond.contains("bind")) return;
	string ptr = "__is_" + to_string(tempVarCounter_++);
	cond["ptr-var"] = ptr;
	json alias;
	if (cond["bind"]["borrow"]) {
		alias = {{"expr-type","field-access"},{"object",{{"expr-type","id"},{"name",ptr}}},{"field",cond["variants"][0]}};
	} else {
		string copy = "__is_c_" + to_string(tempVarCounter_++);
		cond["copy-var"] = copy;
		alias = {{"expr-type","id"},{"name",copy}};
	}
	aliases.push_back({cond["bind"]["name"], move(alias)});
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The names bound, declared in a scope of their own around the body, so the
// body cannot declare them again and what follows it does not see them.
void PlnSemanticAnalyzer::declareIsBound(const IsScope& scope)
{
	for (auto& b : scope.bound) declareVar(b.name, b.type, &b.loc);
}

// The statement, after the hidden variables its `is` bindings declared, in a
// block that releases them.
json PlnSemanticAnalyzer::closeIsScope(IsScope& scope, IsScope* outer, json stmt)
{
	// LCOV_EXCL_BR_START
	isScope_ = outer;
	json body = move(scope.prefix);
	body.push_back(move(stmt));
	size_t idx = arrayScopeVars_.size() - 1;
	for (auto& s : collectFreeStmts(idx, idx + 1)) body.push_back(move(s));
	leaveScope();
	return {{"stmt-type","block"},{"body",move(body)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_if_stmt(const json& stmt)
{
	json boundCond, boundThen;
	vector<pair<string, json>> aliases;
	if (condBinds(stmt["cond"])) {
		boundCond = stmt["cond"];
		boundThen = stmt["then"];
		markIsBindings(boundCond, aliases);
		for (auto& [name, alias] : aliases) aliasName(boundThen, name, alias);
	}
	const json& cond = aliases.empty() ? stmt["cond"] : boundCond;
	const json& then = aliases.empty() ? stmt["then"] : boundThen;
	IsScope scope;
	IsScope* outer = isScope_;
	bool binds = !aliases.empty();
	if (binds) {
		enterScope();
		isScope_ = &scope;
	}
	size_t pins = pinnedRanges_.size();

	json result;
	result["stmt-type"] = "if";
	result["cond"] = sa_expression(cond);
	safety_.applyPendingGiven();
	GivenFlow before = safety_.flow();
	safety_.noteNonNull(cond, true);
	if (binds) {
		enterScope();
		declareIsBound(scope);
	}
	result["then"] = sa_block(then);
	if (binds) leaveScope();
	pinnedRanges_.erase(pinnedRanges_.begin() + pins, pinnedRanges_.end());
	GivenFlow afterThen = safety_.takeFlow();
	safety_.setFlow(move(before));
	safety_.noteNonNull(cond, false);
	if (stmt.contains("else")) {
		const json& els = stmt["else"];
		if (els["stmt-type"] == "if")
			result["else"] = sa_if_stmt(els);
		else
			result["else"] = sa_block(els);
	}
	safety_.joinFlow(afterThen);
	if (stmt.contains("loc"))
		result["loc"] = stmt["loc"];
	if (binds) return closeIsScope(scope, outer, move(result));
	return result;
}

// `if x is { ... }`: x is evaluated once, kept in a hidden pointer, and one
// arm runs by its tag. The last arm takes what the others did not (an `else`,
// or the last variant listed), so that no path skips every arm. An arm binding
// the contents reads them through a pointer of its own, which knows the variant.
json PlnSemanticAnalyzer::sa_if_is_stmt(const json& stmt)
{
	const json& arms = stmt["arms"];
	const json& x = stmt["value"];
	bool writes = false;
	for (auto& a : arms)
		if (a.contains("bind") && a["bind"]["borrow"] && a["bind"]["mutable"]) writes = true;
	json saX;
	const StructDef& def = testedUnion(x, writes, saX);
	json xPlace = isLocationExpr(x) ? partPlace(x, saX) : rootPlace(x, saX["value-type"]);

	set<string> handled;
	for (auto& a : arms) {
		for (auto& v : a["variants"]) {
			requireVariant(def, v, a);
			if (!handled.insert(v.get<string>()).second) {
				cerr << locPrefix(a) << PlnSaMessage::getMessage(E_IsArmRepeated, v.get<string>()) << endl;
				exit(1);
			}
		}
		if (a.contains("bind")) {
			boundContents(def, a["variants"][0], a["bind"]);
			if (a["bind"]["borrow"] && a["bind"]["mutable"] && !isWritablePath(saX)) {
				cerr << locPrefix(a["bind"]) << PlnSaMessage::getMessage(E_PtrMutabilityUpgrade) << endl;
				exit(1);
			}
		}
	}
	string missing;
	for (auto& v : def.variants)
		if (!handled.count(v)) missing += (missing.empty() ? "'" : ", '") + v + "'";
	string unionName = PlnSaMessage::writtenTypeName(def.name);
	if (!stmt.contains("else") && !missing.empty()) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_IsArmMissing, missing, unionName) << endl;
		exit(1);
	}
	if (stmt.contains("else") && missing.empty()) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_IsElseUnreachable, unionName) << endl;
		exit(1);
	}
	if (writes) checkRangeChange(stmt, x, RangeChange::Borrow);

	// LCOV_EXCL_BR_START
	enterScope();
	json block = json::array();
	saX = holdTestedUnion(move(saX), x, block, block);
	safety_.applyPendingGiven();
	auto ptrDecl = [&](const string& name, bool mut, json init) {
		json type = {{"type-kind","pntr"},{"mutable",mut},{"base-type",saX["value-type"]["base-type"]}};
		declareVar(name, type);
		block.push_back({{"stmt-type","var-decl"},{"vars",json::array({{{"name",name},{"var-type",type},{"init",move(init)}}})}});
		return json{{"expr-type","id"},{"name",name},{"var-type",type},{"value-type",type}};
	};
	set<Origin> unionOrigins = safety_.containerOrigins(x, placeOrNull(xPlace));
	json base = ptrDecl("__is_" + to_string(tempVarCounter_++), writes, saX);
	safety_.setOrigins(base["name"], unionOrigins);

	GivenFlow before = safety_.flow();
	GivenFlow after = PlnSaSafety::unreachableFlow();
	vector<pair<json, json>> branches;  // the test (null for the last) and the arm
	auto analyzeArm = [&](const json& astBlock) {
		safety_.setFlow(before);
		json out = sa_block(astBlock);
		PlnSaSafety::mergeGivenFlow(after, safety_.takeFlow());
		return out;
	};
	for (size_t i = 0; i < arms.size(); i++) {
		const json& arm = arms[i];
		json test;
		for (auto& v : arm["variants"]) {
			json t = variantTest(def, v, base);
			json type = t["value-type"];
			test = test.is_null() ? move(t) : json{{"expr-type","logical-or"},{"left",move(test)},{"right",move(t)},
			                                      {"value-type",move(type)}};
		}
		json astBlock = {{"stmt-type","block"},{"body",arm["body"]}};
		if (!arm.contains("bind")) {
			branches.push_back({move(test), analyzeArm(astBlock)});
			continue;
		}
		const json& bind = arm["bind"];
		const string& variant = arm["variants"][0].get_ref<const string&>();
		bool borrow = bind["borrow"];
		bool mut = borrow && bind["mutable"];
		string ptr = "__is_" + to_string(tempVarCounter_++);
		ptrDecl(ptr, mut, base);
		safety_.setOrigins(ptr, borrow ? safety_.variantOrigins(x, variant, placeOrNull(xPlace)) : unionOrigins);
		knownVariants_.insert(ptr);
		json contents = {{"expr-type","field-access"},{"object",{{"expr-type","id"},{"name",ptr}}},{"field",variant}};
		size_t pins = pinnedRanges_.size();
		json armOut;
		if (borrow) {
			aliasName(astBlock["body"], bind["name"], contents);
			pinBoundVariant(x, ptr, variant, bind["name"]);
			enterScope();
			declareVar(bind["name"], {{"type-kind","pntr"},{"mutable",mut},
				{"base-type",fieldValueType(boundContents(def, variant, bind))}}, &bind);
			armOut = analyzeArm(astBlock);
			leaveScope();
		} else {
			json decl = {{"stmt-type","var-decl"},{"loc",bind["loc"]},{"vars",json::array({{{"name",bind["name"]},
				{"var-type",astTypeOf(fieldValueType(boundContents(def, variant, bind)))},{"init",contents}}})}};
			astBlock["body"].insert(astBlock["body"].begin(), move(decl));
			armOut = analyzeArm(astBlock);
		}
		pinnedRanges_.erase(pinnedRanges_.begin() + pins, pinnedRanges_.end());
		branches.push_back({move(test), move(armOut)});
	}
	if (stmt.contains("else"))
		branches.push_back({json(), analyzeArm(stmt["else"])});
	safety_.setFlow(move(after));

	json chain = move(branches.back().second);
	for (size_t i = branches.size() - 1; i > 0; i--) {
		json st = {{"stmt-type","if"},{"cond",move(branches[i-1].first)},{"then",move(branches[i-1].second)},{"else",move(chain)}};
		if (stmt.contains("loc")) st["loc"] = stmt["loc"];
		chain = move(st);
	}
	block.push_back(move(chain));
	size_t idx = arrayScopeVars_.size() - 1;
	for (auto& s : collectFreeStmts(idx, idx + 1)) block.push_back(move(s));
	leaveScope();
	return {{"stmt-type","block"},{"body",move(block)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_while_stmt(const json& stmt)
{
	json boundCond, boundBody;
	vector<pair<string, json>> aliases;
	if (condBinds(stmt["cond"])) {
		boundCond = stmt["cond"];
		boundBody = stmt["body"];
		markIsBindings(boundCond, aliases);
		for (auto& [name, alias] : aliases) aliasName(boundBody, name, alias);
	}
	const json& cond = aliases.empty() ? stmt["cond"] : boundCond;
	const json& body = aliases.empty() ? stmt["body"] : boundBody;
	IsScope scope;
	IsScope* outer = isScope_;
	bool binds = !aliases.empty();
	if (binds) {
		enterScope();
		isScope_ = &scope;
	}
	size_t pins = pinnedRanges_.size();

	json result;
	result["stmt-type"] = "while";
	safety_.enterLoop();
	result["cond"] = sa_expression(cond);
	safety_.applyPendingGiven();
	safety_.noteNonNull(cond, true);
	if (binds) {
		enterScope();
		declareIsBound(scope);
	}
	result["body"] = sa_loop_body(body, json::array(), json::array());
	if (binds) leaveScope();
	pinnedRanges_.erase(pinnedRanges_.begin() + pins, pinnedRanges_.end());
	const json& saCond = result["cond"];
	safety_.leaveLoop(saCond["expr-type"] == "lit-int" && saCond["value"].get_ref<const string&>().find_first_not_of('0') != string::npos);
	if (stmt.contains("loc"))
		result["loc"] = stmt["loc"];
	if (binds) return closeIsScope(scope, outer, move(result));
	return result;
}

// heads: statements ahead of the body in the loop's scope, their types
// already resolved.
json PlnSemanticAnalyzer::sa_loop_body(const json& astBody, const json& heads, json step)
{
	enterScope();
	whileScopeStack_.push_back(arrayScopeVars_.size() - 1);
	loopSteps_.push_back(step);
	loopDepth_++;
	enterBlockDecls(astBody);

	json body = json::array();
	for (auto& head : heads) {
		string t = head["stmt-type"];
		json out = t == "var-decl" ? sa_resolved_var_decl(head, {})
		         : t == "pack-count" ? sa_pack_count(head)
		         : t == "pack-decl" ? sa_pack_decl(head)
		         : t == "position-decl" ? sa_position_decl(head)
		         : t == "tapple-decl" ? sa_resolved_tapple_decl(head, vector<VarStorage>(head["vars"].size(), VarStorage::Heap)) // LCOV_EXCL_BR_LINE
		         : sa_statements(json::array({head})); // LCOV_EXCL_BR_LINE
		for (auto& s : out) body.push_back(move(s));
	}
	for (auto& s : sa_statements(astBody)) body.push_back(move(s));

	// Append free() for array vars in while body scope (reverse declaration order)
	size_t idx = arrayScopeVars_.size() - 1;
	json frees = collectFreeStmts(idx, idx + 1);
	for (auto& s : frees) body.push_back(s);
	for (auto& s : step) body.push_back(move(s));

	leaveBlockDecls();
	loopDepth_--;
	loopSteps_.pop_back();
	whileScopeStack_.pop_back();
	leaveScope();
	return body;
}


// The path checkRangeChange compares: a variable, then "." + field, or
// "[<n>]" for an element at a constant index and "[]" for one at any other.
bool PlnSemanticAnalyzer::locationPath(const json& e, vector<string>& path)
{
	string et = e.value("expr-type", "");
	if (et == "id") {
		path.push_back(e["name"]);
		return true;
	}
	if (et == "field-access" && locationPath(e["object"], path)) {
		path.push_back("." + e["field"].get<string>());
		return true;
	}
	if (et == "arr-index" && locationPath(e["array"], path)) {
		// A dictionary's values at different constant keys are different too.
		const FoldedExpr keyFolded = foldConstExpr(e["index"]);
		const json& key = *keyFolded;
		optional<ConstVal> idx = evalConst(e["index"]);
		if (key.value("expr-type", "") == "lit-str")
			path.push_back("[\"" + key["value"].get<string>() + "\"]");
		else if (idx && idx->kind == ConstVal::Kind::Int)
			path.push_back("[" + to_string(idx->i) + "]");
		else if (idx && idx->kind == ConstVal::Kind::Uint)
			path.push_back("[" + to_string(idx->u) + "]");
		else
			path.push_back("[]");
		return true;
	}
	if (et == "arr-range" && locationPath(e["array"], path)) {
		path.push_back("[]");
		return true;
	}
	return false;
}

// Elements at different constant indices are different arrays; an index
// known only at run time may be either.
static bool samePathStep(const string& a, const string& b)
{
	return a == b || (a == "[]" && b[0] == '[') || (b == "[]" && a[0] == '[');
}

// A 'for' holds the storage and the length of what it iterates over until it
// ends, so nothing in its body may free or replace that array or change its
// length, through it or through what contains it. A copy into a fixed-length
// array or a borrow of one changes neither, nor does rebinding a borrow.
void PlnSemanticAnalyzer::checkRangeChange(const json& locNode, const json& locAst, RangeChange change)
{
	vector<string> path;
	if (pinnedRanges_.empty() || !locationPath(locAst, path))
		return;
	for (auto& r : pinnedRanges_) {
		bool isUnion = !r.variant.empty();
		size_t common = min(path.size(), r.path.size());
		if (path.size() > r.path.size() + (isUnion ? 1 : 0)
		    || !equal(path.begin(), path.begin() + common, r.path.begin(), samePathStep))
			continue;
		if (isUnion && path.size() > r.path.size()) {
			// Giving the contents away leaves the first variant; storing
			// another variant's makes that one.
			bool bound = path.back() == "." + r.variant;
			if (bound ? change != RangeChange::Give : change == RangeChange::Borrow) continue;
		} else if (!isUnion && path.size() == r.path.size()) {
			if (r.borrow && change != RangeChange::Borrow) continue;
			if (!r.resizable && change != RangeChange::Transfer && change != RangeChange::Give) continue;
		}
		string name = r.shown;
		if (name.empty())
			for (auto& p : r.path) name += p;
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(isUnion ? E_ChangeTestedUnion : E_ChangeForRange, name) << endl;
		exit(1);
	}
}

// A writable borrow passed on as it is, e.g. `p` for a `@![+]T` p.
void PlnSemanticAnalyzer::checkRangeBorrowBinding(const json& locNode, const json& srcAst, const json& dstType)
{
	if (dstType.value("mutable", false))
		checkRangeChange(locNode, srcAst, RangeChange::Borrow);
}


// `for a, i in arr { }` becomes a while over i, in a block of its own that
// holds arr, evaluated once, and its length. Over a dictionary `for a, k in d`,
// i runs over the values' positions that std/rt finds live, and k is the key
// at i.
//
// A 'pack for' goes over other arrays too: `others` are the analyzed ranges of
// stmt's "others", held as the first is and indexed by the same i.
json PlnSemanticAnalyzer::sa_for_array(const json& stmt, json range, vector<json> others)
{
	// LCOV_EXCL_BR_START
	const json& loc = stmt["loc"];
	const json& elem = stmt["elem"];
	auto id = [&](const string& name) { return json{{"expr-type","id"},{"name",name},{"loc",loc}}; };
	auto varDecl = [&](const string& name, const json& type, json init, const json& loc) {
		return json{{"stmt-type","var-decl"},{"loc",loc},
		            {"vars",json::array({{{"name",name},{"var-type",type},{"init",move(init)}}})}};
	};
	const json i64 = {{"type-kind","prim"},{"type-name","int64"}};
	auto readOnly = [](json t) {
		if (isArrLevel(t)) return withArrPermission(move(t), false);
		t["mutable"] = false;
		return t;
	};
	enterScope();
	json block = json::array();

	bool isDict = isDictPntr(range["value-type"]);
	bool typedIdx = stmt.contains("index-type");
	if (isDict && typedIdx) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ForDictKeyTyped) << endl;
		exit(1);
	}
	struct Held { const json& ast; const json& elem; json place; bool borrow; string arr; json type; };
	auto hold = [&](const json& rangeAst, const json& elem, json range) {
		json rangePlace = partPlace(rangeAst, range);
		json arrType = range["value-type"];
		bool rangeBorrow = arrType.contains("mutable");
		string arr = "__for_" + to_string(tempVarCounter_++);
		// The range is moved into `arr` below; a length known only at run time is
		// kept by the location it names, which the copy's rows then index by.
		json runLens = json::array();
		if (isSliceType(arrType)) {
			// A part a call returns keeps its count in the temp receiving it.
			const json u64 = {{"type-kind","prim"},{"type-name","uint64"}};
			string count = "__" + arr + "_d0";
			declareVar(count, u64);
			runLens.push_back(varDecl(count, u64, wrapConvert(sliceLen(range), u64), loc));
		} else {
			runLens = bindRunLens(arr, range);
		}
		if (isExpiringOwned(range)) {
			holdCallTemps(range);
			declareVar(arr, arrType);
			addOwnedScopeVar(arr, makeOwnedFreeStmt(arr, arrType));
		} else {
			safety_.checkTempNotKept(range, rangeAst);
			// Through a read-only '@a', the range is only read.
			if (isWritablePath(range) && !(elem["borrow"] && !elem["mutable"])) arrType["mutable"] = true;
			else arrType = readOnly(move(arrType));
			declareVar(arr, arrType);
			// `arr` points into the range, or where the range points.
			safety_.setOrigins(arr, rangeBorrow || rangeAst.value("expr-type", "") == "addr-of"
			                ? safety_.originsOf(rangeAst, &range, false, placeOrNull(rangePlace))
			                : safety_.storageOriginsAt(rangeAst, placeOrNull(rangePlace)));
		}
		block.push_back({{"stmt-type","var-decl"},
		                 {"vars",json::array({{{"name",arr},{"var-type",arrType},{"init",move(range)}}})}});
		for (auto& s : runLens) block.push_back(s);
		return Held{rangeAst, elem, move(rangePlace), rangeBorrow, arr, move(arrType)};
	};
	vector<Held> held;
	held.push_back(hold(stmt["range"], elem, move(range)));
	for (size_t k = 0; k < others.size(); k++)
		held.push_back(hold(stmt["others"][k]["range"], stmt["others"][k]["elem"], move(others[k])));
	string arr = held[0].arr;
	json arrType = held[0].type;

	// A typed index is a conversion of a hidden int64 counter, so an index type
	// too narrow for a run-time length wraps like `int32(i)` instead of
	// looping forever, and the elements are still reached through the counter.
	string idx = typedIdx || isDict || !stmt.contains("index") ? "__for_i_" + to_string(tempVarCounter_++) : stmt["index"].get<string>();
	json saArr = {{"expr-type","id"},{"name",arr},{"var-type",arrType},{"value-type",arrType}};
	bool isPack = stmt.value("pack", false);
	// The elements a pack has: its bytes', of the element's type.
	int64_t packLen = 1;
	if (isPack) packLen = PackBytes / packElemSize(loopElemType(arrType)["type-name"]);
	json nextIdx = {{"expr-type","add"},{"left",id(idx)},{"loc",loc},
	                {"right",{{"expr-type","lit-int"},{"value",to_string(packLen)},{"loc",loc}}}};
	auto rtCall = [&](const string& name, json pos, json ret) {
		return json{{"expr-type","call"},{"name",name},{"func-type","c"},
		            {"args",json::array({saArr, move(pos)})},{"value-type",move(ret)}};
	};
	json step = json::array();
	if (isDict) {
		declareVar(idx, i64);
		block.push_back({{"stmt-type","var-decl"},
		                 {"vars",json::array({{{"name",idx},{"var-type",i64},{"init",rtCall("__pln_dict_next", lenLit(0), i64)}}})}});
		step.push_back({{"stmt-type","assign"},{"name",idx},{"value",rtCall("__pln_dict_next", sa_expression(nextIdx), i64)}});
		if (stmt.contains("index")) {
			const string& key = stmt["index"];
			json keyType = {{"type-kind","pntr"},{"mutable",false},{"base-type",{{"type-kind","prim"},{"type-name","uint8"}}}};
			declareVar(key, keyType);
			block.push_back({{"stmt-type","var-decl"},
			                 {"vars",json::array({{{"name",key},{"var-type",keyType},{"init",rtCall("__pln_dict_key", id(idx), keyType)}}})}});
			step.push_back({{"stmt-type","assign"},{"name",key},{"value",rtCall("__pln_dict_key", sa_expression(id(idx)), keyType)}});
		}
	} else {
		for (auto& s : sa_var_decl(varDecl(idx, i64, {{"expr-type","lit-int"},{"value","0"},{"loc",loc}}, loc)))
			block.push_back(move(s));
		step.push_back({{"stmt-type","assign"},{"name",idx},{"value",sa_expression(nextIdx)}});
	}
	string len = "__for_len_" + to_string(tempVarCounter_++);
	json lenVal = isDict ? json{{"expr-type","field-access"},{"ptr-expr",saArr},{"offset",DictUsedOffset},{"value-type",i64}}
	                     : arrLenOf(saArr, stmt["range"]);
	declareVar(len, i64);
	block.push_back({{"stmt-type","var-decl"},
	                 {"vars",json::array({{{"name",len},{"var-type",i64},{"init",lenVal}}})}});
	for (size_t k = 1; k < held.size(); k++) {
		const Held& h = held[k];
		json other = arrLenOf({{"expr-type","id"},{"name",h.arr},{"var-type",h.type},{"value-type",h.type}}, h.ast);
		int64_t a = constArrSize(lenVal), b = constArrSize(other);
		if (a >= 0 && b >= 0 && a != b) {
			cerr << locPrefix(h.elem) << PlnSaMessage::getMessage(E_PackForLengths, to_string(a), to_string(b)) << endl;
			exit(1);
		}
		if (!checks_ || (a >= 0 && b >= 0)) continue;
		json fail = {{"stmt-type","expr"},{"body",{{"expr-type","call"},{"name","__pln_pack_lengths"},
		             {"func-type","c"},{"args",json::array()}}}};
		block.push_back({{"stmt-type","if"},
		                 {"cond",{{"expr-type","cmp"},{"op","!="},{"left",sa_expression(id(len))},{"right",move(other)},
		                          {"value-type",{{"type-kind","prim"},{"type-name","bool"}}}}},
		                 {"then",{{"stmt-type","block"},{"body",json::array({move(fail)})}}}});
	}

	json cond = sa_expression({{"expr-type","cmp"},{"op","<"},{"left",id(idx)},{"right",id(len)},{"loc",loc}});

	// The values do not move, as the body cannot add a key; they are indexed as
	// an array is.
	if (isDict) {
		set<Origin> dictOrigins = arrType.contains("mutable") ? safety_.originsAt(arr) : set<Origin>{{Origin::Kind::Own, arr}};
		arr = "__for_vals_" + to_string(tempVarCounter_++);
		json data = varrData(saArr);
		arrType = data["value-type"];
		arrType["mutable"] = isWritableThrough(arrType);
		declareVar(arr, arrType);
		safety_.setOrigins(arr, move(dictOrigins));
		block.push_back({{"stmt-type","var-decl"},
		                 {"vars",json::array({{{"name",arr},{"var-type",arrType},{"init",move(data)}}})}});
		saArr = {{"expr-type","id"},{"name",arr},{"var-type",arrType},{"value-type",arrType}};
	}

	const json& elemType = loopElemType(arrType);
	json declType = astElemTypeOf(elemType);
	if (declType.is_null()) declType = elemType;
	json heads = json::array();
	if (typedIdx) heads.push_back(forIndexHead(stmt, idx, &arrType));
	json astBody = stmt["body"];
	if (isPack) {
		heads.push_back({{"stmt-type","pack-count"},{"name",elem["name"]},{"index",id(idx)},{"len",id(len)},
		                 {"whole",packLen},{"loc",elem["loc"]}});
		for (auto& h : held) {
			bool mut = h.elem["borrow"];
			if (mut && !isWritableThrough(h.type)) {
				cerr << locPrefix(h.elem) << PlnSaMessage::getMessage(E_PtrMutabilityUpgrade) << endl;
				exit(1);
			}
			json at = {{"expr-type","id"},{"name",h.arr},{"var-type",h.type},{"value-type",h.type}};
			heads.push_back({{"stmt-type","pack-decl"},{"name",h.elem["name"]},{"loc",h.elem["loc"]},{"index",id(idx)},
			                 {"data",isVarrPntr(h.type) ? varrData(at) : at},{"elem",loopElemType(h.type)["type-name"]},
			                 {"writes",mut},{"read",!mut || astMentions(astBody, h.elem["name"])}});
		}
	} else if (elem["borrow"]) {
		// `@a`/`@!a` is the element itself, so the body reads and writes it as
		// it would `arr[i]`. An owned range is writable, so a read-only `@a`
		// reads it through a read-only view.
		bool mut = elem["mutable"];
		if (mut && !isWritableThrough(arrType)) {
			cerr << locPrefix(elem) << PlnSaMessage::getMessage(E_PtrMutabilityUpgrade) << endl;
			exit(1);
		}
		string view = arr;
		if (!mut && isWritableThrough(arrType)) {
			view = "__for_ro_" + to_string(tempVarCounter_++);
			json roType = readOnly(arrType);
			set<Origin> viewOrigins = safety_.originsAt(arr);
			declareVar(view, roType);
			safety_.setOrigins(view, move(viewOrigins));
			block.push_back({{"stmt-type","var-decl"},
			                 {"vars",json::array({{{"name",view},{"var-type",roType},{"init",saArr}}})}});
			for (auto& s : bindRunLens(view, saArr)) block.push_back(move(s));
		}
		// The name stays declared so the body can't declare it again.
		declareVar(elem["name"], {{"type-kind","pntr"},{"mutable",mut},{"base-type",move(declType)}});
		aliasName(astBody, elem["name"], {{"expr-type","arr-index"},{"array",id(view)},{"index",id(idx)},
		                                  {"shown",elem["name"]}});
	} else {
		json init = {{"expr-type","arr-index"},{"array",id(arr)},{"index",id(idx)},{"loc",elem["loc"]},
		             {"shown",elem["name"]}};
		heads.push_back(varDecl(elem["name"], declType, move(init), elem["loc"]));
	}

	size_t pins = pinnedRanges_.size();
	vector<PlnSaSafety::HeldRange> ranges;
	for (auto& h : held) {
		bool viaAddrOf = h.ast.value("expr-type", "") == "addr-of";
		vector<string> path;
		const json& rangeLoc = viaAddrOf ? h.ast["object"] : h.ast;
		bool resizable = isDict || isVarrPntr(h.type), holdsBorrow = !viaAddrOf && h.borrow;
		// Going over a part holds the storage of the array it is of.
		bool isPart = rangeLoc.value("expr-type", "") == "arr-range";
		if (isPart) {
			const json& whole = h.place[h.place.size() - 2]["type"];
			resizable = isVarrPntr(whole);
			holdsBorrow = whole.contains("mutable");
		}
		if (locationPath(isPart ? rangeLoc["array"] : rangeLoc, path))
			pinnedRanges_.push_back({move(path), resizable, holdsBorrow});
		ranges.push_back({"__for_held_" + to_string(tempVarCounter_++), rangeLoc, placeOrNull(h.place)});
	}
	string idxName = stmt.value("index", idx);
	forIndexVars_.insert(idxName);
	safety_.enterRangeLoop(ranges, {idx, idxName}, idxName, stmt);
	json body = sa_loop_body(astBody, heads, move(step));
	safety_.leaveRangeLoop(ranges);
	forIndexVars_.erase(idxName);
	pinnedRanges_.erase(pinnedRanges_.begin() + pins, pinnedRanges_.end());
	block.push_back({{"stmt-type","while"},{"cond",move(cond)},{"body",move(body)},{"loc",loc}});

	size_t scope = arrayScopeVars_.size() - 1;
	for (auto& s : collectFreeStmts(scope, scope + 1)) block.push_back(move(s));
	leaveScope();
	return {{"stmt-type","block"},{"body",move(block)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The temps the calls in `node` were given are released with the current scope
// rather than after the expression, since a value a call returns may hold a
// borrow of one. Those a condition or a '&&'/'||' operand ends stay there.
void PlnSemanticAnalyzer::holdCallTemps(json& node)
{
	// LCOV_EXCL_BR_START
	if (node.is_array()) {
		for (auto& n : node) holdCallTemps(n);
		return;
	}
	if (!node.is_object()) return;
	string et = node.value("expr-type", "");
	if (et == "logical-and" || et == "logical-or") return;
	string st = node.value("stmt-type", "");
	if (st == "if" || st == "while" || st == "block") return;
	if (et != "temp") {
		for (auto& [key, child] : node.items())
			if (child.is_structured()) holdCallTemps(child);
		return;
	}
	holdCallTemps(node["body"]);
	holdCallTemps(node["value"]);
	// Scope releases run last first.
	json& release = node["release"];
	for (auto r = release.rbegin(); r != release.rend(); ++r)
		arrayScopeVars_.back().push_back({"__held_" + to_string(tempVarCounter_++), move(*r), false});
	release = json::array();
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// `for n in allPos(m) { }` becomes a while over the bits of m, one for each
// element, of which an iteration takes the lowest and clears it.
json PlnSemanticAnalyzer::sa_for_positions(const json& stmt)
{
	// LCOV_EXCL_BR_START
	const json& loc = stmt["loc"];
	string typeName = maskTypeOf(stmt["range"]);
	if (typeName.empty()) {
		cerr << locPrefix(stmt["range"]) << PlnSaMessage::getMessage(E_AllPosNotMask) << endl;
		exit(1);
	}
	const json u32 = {{"type-kind","prim"},{"type-name","uint32"}};
	json value = {{"expr-type","mask-bits"},{"mask",sa_expr_maybe_void(stmt["range"])},{"count",packCount(stmt)},{"value-type",u32}};
	enterScope();
	string bits = "__pos_" + to_string(tempVarCounter_++);
	declareVar(bits, u32);
	json block = json::array({{{"stmt-type","var-decl"},
	                           {"vars",json::array({{{"name",bits},{"var-type",u32},{"init",move(value)}}})}}});
	json zero = {{"expr-type","lit-int"},{"value","0"},{"loc",loc}};
	json cond = sa_expression({{"expr-type","cmp"},{"op","!="},{"left",{{"expr-type","id"},{"name",bits},{"loc",loc}}},
	                           {"right",move(zero)},{"loc",loc}});

	const string& var = stmt["index"].get_ref<const string&>();
	json heads = json::array({{{"stmt-type","position-decl"},{"name",var},{"bits",bits},{"loc",loc}}});
	forIndexVars_.insert(var);
	safety_.enterLoop({var}, var);
	json body = sa_loop_body(stmt["body"], heads, json::array());
	safety_.leaveLoop();
	forIndexVars_.erase(var);
	block.push_back({{"stmt-type","while"},{"cond",move(cond)},{"body",move(body)},{"loc",loc}});
	leaveScope();
	return {{"stmt-type","block"},{"body",move(block)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The bit is cleared before the body, so a 'continue' finds it done.
json PlnSemanticAnalyzer::sa_position_decl(const json& head)
{
	// LCOV_EXCL_BR_START
	const json& loc = head["loc"];
	const json i64 = {{"type-kind","prim"},{"type-name","int64"}};
	json bits = {{"expr-type","id"},{"name",head["bits"]},{"loc",loc}};
	json lowest = {{"expr-type","lowest-bit"},{"operand",sa_expression(bits)},{"value-type",i64}};
	json less = {{"expr-type","sub"},{"left",bits},{"right",{{"expr-type","lit-int"},{"value","1"},{"loc",loc}}},{"loc",loc}};
	json cleared = {{"expr-type","bitand"},{"left",bits},{"right",move(less)},{"loc",loc}};
	declareVar(head["name"], i64, &head);
	return json::array({
		{{"stmt-type","var-decl"},{"vars",json::array({{{"name",head["name"]},{"var-type",i64},{"init",move(lowest)}}})}},
		{{"stmt-type","assign"},{"name",head["bits"]},{"value",sa_expression(cleared)}}
	});
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The array a loop goes over, as a value; `writes` says its elements are written.
json PlnSemanticAnalyzer::sa_for_range(const json& range, bool writes)
{
	string kind = range.value("expr-type", "");
	return writes && kind == "field-access" ? sa_expr_field_access(range, true)
	     : writes && kind == "arr-index"    ? sa_expr_arr_index(range, true)
	     : sa_expression(range);
}

// `pack for copy s, i in a { }`: as over a's elements, with i stepping by the
// pack's size and s the elements from i on.
json PlnSemanticAnalyzer::sa_pack_for(const json& stmt)
{
	if (!packVar_.empty()) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_PackForNested) << endl;
		exit(1);
	}
	int size = 0;
	auto range = [&](const json& ast, const json& var) {
		if (var["borrow"] && !var["mutable"]) {
			cerr << locPrefix(var) << PlnSaMessage::getMessage(E_PackForReadBorrow, // LCOV_EXCL_BR_LINE
				var["name"].get<string>()) << endl; // LCOV_EXCL_BR_LINE
			exit(1);
		}
		json range = sa_for_range(ast, var["borrow"]);
		const json& vt = range["value-type"];
		const json elem = isVarrPntr(vt) || isArrLevel(vt) ? loopElemType(vt) : json();
		if (!elem.is_object() || elem.value("type-kind", "") != "prim" || !packElemSize(elem["type-name"])) { // LCOV_EXCL_BR_LINE
			cerr << locPrefix(ast) << PlnSaMessage::getMessage(E_PackForRange, typeDisplayName(vt)) << endl; // LCOV_EXCL_BR_LINE
			exit(1);
		}
		int given = packElemSize(elem["type-name"]);
		if (size && given != size) {
			cerr << locPrefix(var) << PlnSaMessage::getMessage(E_PackForWidths, to_string(size), to_string(given)) << endl;
			exit(1);
		}
		size = given;
		return range;
	};
	// Over a dictionary's keys alone, which are no array.
	const json keys = {{"borrow", false}}; // LCOV_EXCL_BR_LINE
	json first = range(stmt["range"], stmt.contains("elem") ? stmt["elem"] : keys);
	vector<json> others;
	if (stmt.contains("others"))
		for (auto& o : stmt["others"]) others.push_back(range(o["range"], o["elem"]));
	packVar_ = stmt["elem"]["name"].get<string>();
	auto outerTargets = exchange(packTargets_, {});
	json out = sa_for_array(stmt, move(first), move(others));
	packTargets_ = move(outerTargets);
	packVar_.clear();
	return out;
} // LCOV_EXCL_BR_LINE

// The count of an iteration's packs, the elements left when fewer than a whole
// pack.
json PlnSemanticAnalyzer::sa_pack_count(const json& head)
{
	// LCOV_EXCL_BR_START
	const json& loc = head["loc"];
	const json i64 = {{"type-kind","prim"},{"type-name","int64"}};
	const json whole = {{"expr-type","lit-int"},{"value",to_string(head["whole"].get<int>())},{"loc",loc}};
	json count = {{"expr-type","id"},{"name","__" + head["name"].get<string>() + "_d0"},{"loc",loc}};
	json left = {{"expr-type","sub"},{"left",head["len"]},{"right",head["index"]},{"loc",loc}};
	return sa_statements(json::array({
		{{"stmt-type","var-decl"},{"loc",loc},
		 {"vars",json::array({{{"name",count["name"]},{"var-type",i64},{"init",move(left)}}})}},
		{{"stmt-type","if"},{"loc",loc},
		 {"cond",{{"expr-type","cmp"},{"op",">"},{"left",count},{"right",whole},{"loc",loc}}},
		 {"then",{{"stmt-type","block"},{"loc",loc},
		          {"body",json::array({{{"stmt-type","assign"},{"name",count["name"]},{"value",whole},{"loc",loc}}})}}}}
	}));
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The pack of an iteration, loaded only if the body reads it.
json PlnSemanticAnalyzer::sa_pack_decl(const json& head)
{
	// LCOV_EXCL_BR_START
	const string& name = head["name"].get_ref<const string&>();
	json type = packType(head["elem"]);
	json at = {{"array",head["data"]},{"index",sa_expression(head["index"])},{"count",packCount(head)}};
	json out = json::array();
	if (head["read"]) {
		json load = at;
		load["expr-type"] = "pack-load";
		load["value-type"] = type;
		out.push_back({{"stmt-type","var-decl"},
		               {"vars",json::array({{{"name",name},{"var-type",type},{"init",move(load)}}})}});
	}
	if (head["writes"]) {
		type["mutable"] = true;
		at["read"] = head["read"];
		packTargets_[name] = move(at);
	}
	declareVar(name, move(type), &head);
	return out;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// `for a, i in x { }`: over an array, or over a struct by its type's `iter`
// and `next`.
json PlnSemanticAnalyzer::sa_for_stmt(const json& stmt)
{
	if (stmt.value("pack", false)) return sa_pack_for(stmt);
	if (stmt.value("positions", false)) return sa_for_positions(stmt);
	const json& range = stmt["range"];
	// Over the keys alone, the values are reached by a hidden borrow nothing reads.
	if (!stmt.contains("elem")) {
		json rangeSa = sa_expression(range);
		if (!isDictPntr(rangeSa["value-type"])) {
			cerr << locPrefix(range) << PlnSaMessage::getMessage(E_ForKeysNotDict, // LCOV_EXCL_BR_LINE
				typeDisplayName(rangeSa["value-type"])) << endl; // LCOV_EXCL_BR_LINE
			exit(1);
		}
		json keyed = stmt;
		keyed["elem"] = {{"name", "__for_v_" + to_string(tempVarCounter_++)}, // LCOV_EXCL_BR_LINE
		                 {"borrow", true}, {"mutable", false}, {"loc", stmt["loc"]}}; // LCOV_EXCL_BR_LINE
		return sa_for_array(keyed, move(rangeSa));
	}
	// A location is borrowed by `iter` as it is written, so a struct field
	// held inline is not read as a value.
	if (isLocationExpr(range)) {
		json vt = operandValueType(range);
		if (isStructPntr(vt)) return sa_for_struct(stmt, vt, nullptr);
	}
	const json& elem = stmt["elem"];
	json rangeSa = sa_for_range(range, elem.value("borrow", false) && elem.value("mutable", false));
	const json& vt = rangeSa["value-type"];
	if (isStructPntr(vt)) {
		json t = vt;
		return sa_for_struct(stmt, t, &rangeSa);
	}
	if (!isVarrPntr(vt) && !isArrLevel(vt) && !isDictPntr(vt)) {
		cerr << locPrefix(range) << PlnSaMessage::getMessage(E_ForRangeNotArray) << endl;
		exit(1);
	}
	return sa_for_array(stmt, move(rangeSa));
} // LCOV_EXCL_BR_LINE

// `for T i = s <op> b { }` becomes, in a block of its own,
//   T i = s; T __for_end = b;
//   if i <op> __for_end { T last = ...; i -/+ 1 -> i;
//       while(entered at its body) i != last { i +/- 1 -> i; ... } }
// so i never steps past its last value, and a 'continue' finds the step done.
json PlnSemanticAnalyzer::sa_for_count(const json& stmt)
{
	// LCOV_EXCL_BR_START
	const json& loc = stmt["loc"];
	auto id = [&](const string& name) { return json{{"expr-type","id"},{"name",name},{"loc",loc}}; };
	auto one = [&]() { return json{{"expr-type","lit-int"},{"value","1"},{"loc",loc}}; };
	const string& var = stmt["var"];
	const string& op = stmt["op"];
	bool up = op[0] == '<';
	json startAst = stmt.contains("start") ? stmt["start"] : json{{"expr-type","lit-int"},{"value","0"},{"loc",loc}};
	const json& boundAst = stmt["bound"];

	// Without a written type, i takes the comparison's common type, a literal
	// taking the other side's.
	json startInit = startAst, boundInit = boundAst;
	json varType;
	if (stmt.contains("var-type")) {
		varType = resolveKnownType(stmt, stmt["var-type"]);
	} else {
		bool startLit = isUntypedIntLit(*foldConstExpr(startAst));
		bool boundLit = isUntypedIntLit(*foldConstExpr(boundAst));
		json startSa, boundSa;
		if (!startLit) startSa = sa_expression(startAst);
		if (!boundLit) boundSa = sa_expression(boundAst);
		if (startLit && boundLit) varType = {{"type-kind","prim"},{"type-name","int64"}};
		else if (startLit) varType = boundSa["value-type"];
		else if (boundLit) varType = startSa["value-type"];
		else {
			const PlnType* common = usualArithConv(registry_.fromJson(startSa["value-type"]),
			                                       registry_.fromJson(boundSa["value-type"]));
			varType = common ? registry_.toJson(common) : startSa["value-type"];
		}
		if (!startLit) startInit = {{"expr-type","pinned"},{"sa",move(startSa)},{"loc",startAst.value("loc", loc)}};
		if (!boundLit) boundInit = {{"expr-type","pinned"},{"sa",move(boundSa)},{"loc",boundAst.value("loc", loc)}};
	}
	const PlnType* t = registry_.fromJson(varType);
	if (!isIntegerPrim(t) || isBoolPrim(t)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ForCountNotInteger, typeDisplayName(varType)) << endl;
		exit(1);
	}
	auto decl = [&](const string& name, json init, const json& at) {
		return json{{"stmt-type","var-decl"},{"loc",at},
		            {"vars",json::array({{{"name",name},{"var-type",varType},{"init",move(init)}}})}};
	};

	// A constant bound is compared as a literal, as a while loop would compare
	// it: a variable holding it would take a register through the loop.
	json boundLit, lastLit;
	auto text = [](__int128 v) {
		string digits = v == 0 ? "0" : "";
		for (__int128 a = v < 0 ? -v : v; a > 0; a /= 10) digits.insert(digits.begin(), char('0' + int(a % 10)));
		return v < 0 ? "-" + digits : digits;
	};
	optional<ConstVal> bc = evalConst(boundAst);
	if (bc && bc->kind != ConstVal::Kind::Flo && !bc->hex) {
		__int128 b = bc->kind == ConstVal::Kind::Int ? (__int128)bc->i : (__int128)bc->u;
		__int128 l = op == "<" ? b - 1 : op == ">" ? b + 1 : b;
		auto lit = [&](__int128 v) {
			return json{{"expr-type", v > INT64_MAX ? "lit-uint" : "lit-int"},{"value",text(v)},{"loc",loc}};
		};
		PrimType::Name pn = static_cast<const PrimType*>(t)->name;
		if (intLiteralFits(text(b), pn) && intLiteralFits(text(l), pn)) {
			boundLit = lit(b);
			lastLit = lit(l);
		}
	}

	enterScope();
	json block = json::array();
	for (auto& s : sa_var_decl(decl(var, move(startInit), loc))) block.push_back(move(s));
	string end;
	if (boundLit.is_null()) {
		end = "__for_end_" + to_string(tempVarCounter_++);
		for (auto& s : sa_var_decl(decl(end, move(boundInit), boundAst.value("loc", loc)))) block.push_back(move(s));
	}
	auto endExpr = [&]() { return boundLit.is_null() ? id(end) : boundLit; };
	json test = sa_expression({{"expr-type","cmp"},{"op",op},{"left",id(var)},{"right",endExpr()},{"loc",loc}});

	// The last value is computed only once the test held, so it cannot overflow.
	json then = json::array();
	json lastExpr = boundLit.is_null() ? id(end) : lastLit;
	if (op.size() == 1 && boundLit.is_null()) {
		string last = "__for_last_" + to_string(tempVarCounter_++);
		json lastVal = {{"expr-type",up ? "sub" : "add"},{"left",id(end)},{"right",one()},{"loc",loc}};
		for (auto& s : sa_var_decl(decl(last, move(lastVal), loc))) then.push_back(move(s));
		lastExpr = id(last);
	}
	auto stepped = [&](bool forward) {
		json v = {{"expr-type",forward == up ? "add" : "sub"},{"left",id(var)},{"right",one()},{"loc",loc}};
		return json{{"stmt-type","assign"},{"name",var},{"value",sa_expression(v)}};
	};
	then.push_back(stepped(false));

	// What the step in the body gives i, both ends included: from the start
	// to the last value, or the end of T's range on their side where either
	// is not a constant. The loop's != test does not show that i cannot wrap.
	PrimType::Name pn = static_cast<const PrimType*>(t)->name;
	int bits = intTypeBits(pn);
	__int128 tmin = isSignedInt(pn) ? -((__int128)1 << (bits - 1)) : 0;
	__int128 tmax = isSignedInt(pn) ? ((__int128)1 << (bits - 1)) - 1 : ((__int128)1 << bits) - 1;
	auto constIn = [&](const json& e) -> optional<__int128> {
		optional<ConstVal> c = evalConst(e);
		if (!c || c->kind == ConstVal::Kind::Flo || c->hex) return nullopt;
		__int128 v = c->kind == ConstVal::Kind::Int ? (__int128)c->i : (__int128)c->u;
		if (v < tmin || v > tmax) return nullopt;
		return v;
	};
	optional<__int128> startC = constIn(startAst), boundC = constIn(boundAst);
	__int128 first = startC ? *startC : up ? tmin : tmax;
	__int128 lastV = boundC ? (op == "<" ? *boundC - 1 : op == ">" ? *boundC + 1 : *boundC)
	               : op == "<" ? tmax - 1 : op == "<=" ? tmax : op == ">" ? tmin + 1 : tmin;
	__int128 lo = up ? first : lastV, hi = up ? lastV : first;
	json range;
	if (tmin <= lo && lo <= hi && hi <= tmax) range = {{"min", text(lo)}, {"max", text(hi)}};
	json cond = sa_expression({{"expr-type","cmp"},{"op","!="},{"left",id(var)},{"right",move(lastExpr)},{"loc",loc}});

	forIndexVars_.insert(var);
	safety_.enterLoop({var}, var);
	json body = sa_loop_body(stmt["body"], json::array(), json::array());
	safety_.leaveLoop();
	forIndexVars_.erase(var);
	json step = stepped(true);
	if (!range.is_null()) step["range"] = move(range);
	body.insert(body.begin(), move(step));
	then.push_back({{"stmt-type","while"},{"cond",move(cond)},{"body",move(body)},{"enter-at-body",true},{"loc",loc}});
	block.push_back({{"stmt-type","if"},{"cond",move(test)},{"then",{{"stmt-type","block"},{"body",move(then)}}},{"loc",loc}});

	size_t scope = arrayScopeVars_.size() - 1;
	for (auto& s : collectFreeStmts(scope, scope + 1)) block.push_back(move(s));
	leaveScope();
	return {{"stmt-type","block"},{"body",move(block)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// A typed index `T i` declared from the hidden int64 counter `idx`. Every
// index of an array of constant size must fit in T; any other length is known
// only at run time.
json PlnSemanticAnalyzer::forIndexHead(const json& stmt, const string& idx, const json* arrType)
{
	// LCOV_EXCL_BR_START
	const json& loc = stmt["loc"];
	json idxType = resolveKnownType(stmt, stmt["index-type"]);
	const PlnType* t = registry_.fromJson(idxType);
	if (!isIntegerPrim(t) || isBoolPrim(t)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ForIndexNotInteger, typeDisplayName(idxType)) << endl;
		exit(1);
	}
	if (arrType && !isVarrPntr(*arrType) && !arrType->value("run-size", false)) {
		int64_t n = constArrSizeOrExit(*arrType, stmt["range"]);
		if (n > 0 && !intLiteralFits(to_string(n - 1), static_cast<const PrimType*>(t)->name)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ForIndexTooNarrow,
				typeDisplayName(idxType), to_string(n)) << endl;
			exit(1);
		}
	}
	json conv = {{"expr-type","cast"},{"target-type",idxType},{"src",{{"expr-type","id"},{"name",idx},{"loc",loc}}},{"loc",loc}};
	return {{"stmt-type","var-decl"},{"loc",loc},
	        {"vars",json::array({{{"name",stmt["index"]},{"var-type",idxType},{"init",move(conv)}}})}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// `for c, i in s { }` over a struct becomes, in a block of its own,
//   I __for_it = iter(@s);   (or @!s)
//   while true { (bool ok, E e) = next(@!__for_it); if !ok { break } ... }
// The iterator may borrow s, so a struct a call returns is held in the block
// until the loop ends. rangeSa is s analyzed, or null for a location.
json PlnSemanticAnalyzer::sa_for_struct(const json& stmt, const json& rangeVT, json* rangeSa)
{
	// LCOV_EXCL_BR_START
	const json& loc = stmt["loc"];
	const json& elem = stmt["elem"];
	const json& rangeAst = stmt["range"];
	auto id = [&](const string& name) { return json{{"expr-type","id"},{"name",name},{"loc",loc}}; };
	auto borrowOf = [&](json obj, bool mut) {
		return json{{"expr-type","addr-of"},{"mutable",mut},{"object",move(obj)},{"loc",loc}};
	};
	json storageVT = rangeVT;
	storageVT.erase("mutable");
	string typeName = typeDisplayName(storageVT);

	vector<Callee> iters = forProtocolCallees("iter", storageVT);
	if (iters.empty()) {
		cerr << locPrefix(rangeAst) << PlnSaMessage::getMessage(E_ForIterShape, typeName) << endl;
		exit(1);
	}
	if (iters.size() > 1) {
		cerr << locPrefix(rangeAst) << PlnSaMessage::getMessage(E_ForIterAmbiguous, typeName) << endl;
		exit(1);
	}
	const json& iterDef = *iters[0].def;
	bool iterMut = iterDef["parameters"][0]["var-type"]["mutable"];
	const json& itType = iterDef["ret-type"];
	vector<Callee> nexts = forProtocolCallees("next", itType);
	if (nexts.empty()) {
		cerr << locPrefix(rangeAst) << PlnSaMessage::getMessage(E_ForNextShape, typeDisplayName(itType)) << endl;
		exit(1);
	}
	json eType = (*nexts[0].def)["rets"][1]["var-type"];
	bool eBorrow = eType.contains("mutable");
	if ((elem["borrow"] && !eBorrow) || (elem.value("mutable", false) && !eType.value("mutable", false))) {
		string written = string(elem.value("mutable", false) ? "@!" : "@") + elem["name"].get<string>();
		cerr << locPrefix(elem) << PlnSaMessage::getMessage(E_ForElemForm, written, typeDisplayName(eType)) << endl;
		exit(1);
	}

	enterScope();
	json block = json::array();
	json rangeArg;
	if (rangeSa) {
		holdCallTemps(*rangeSa);
		// Receiving the struct would put a temp's body in a block of its own.
		if (rangeSa->value("expr-type", "") == "temp") {
			for (auto& b : (*rangeSa)["body"]) block.push_back(move(b));
			json value = move((*rangeSa)["value"]);
			*rangeSa = move(value);
		}
		bool owned = isExpiringOwned(*rangeSa);
		string held = pinTemp(move(*rangeSa), rangeAst, block);
		if (owned) addOwnedScopeVar(held, makeOwnedFreeStmt(held, storageVT));
		rangeArg = isPtrBorrow(rangeVT) ? id(held) : borrowOf(id(held), iterMut);
	} else {
		rangeArg = isPtrBorrow(rangeVT) ? rangeAst : borrowOf(rangeAst, iterMut);
	}
	json iterCall = {{"expr-type","call"},{"name","iter"},{"args",json::array({move(rangeArg)})},
	                 {"iterates",storageVT},{"loc",loc}};
	string it = pinTemp(sa_expression(iterCall), stmt, block);
	addOwnedScopeVar(it, makeOwnedFreeStmt(it, itType));

	const json i64 = {{"type-kind","prim"},{"type-name","int64"}};
	bool typedIdx = stmt.contains("index-type");
	string idx = typedIdx || !stmt.contains("index") ? "__for_i_" + to_string(tempVarCounter_++) : stmt["index"].get<string>();
	for (auto& s : sa_var_decl({{"stmt-type","var-decl"},{"loc",loc},
	                            {"vars",json::array({{{"name",idx},{"var-type",i64},
	                             {"init",{{"expr-type","lit-int"},{"value","0"},{"loc",loc}}}}})}}))
		block.push_back(move(s));
	json step = json::array({{{"stmt-type","assign"},{"name",idx},
		{"value",sa_expression({{"expr-type","add"},{"left",id(idx)},{"loc",loc},
		                        {"right",{{"expr-type","lit-int"},{"value","1"},{"loc",loc}}}})}}});
	json heads = json::array();
	if (typedIdx) heads.push_back(forIndexHead(stmt, idx, nullptr));

	// The element is received into the loop variable itself only when it is a
	// copy already; a borrow is received into a hidden one the variable reads
	// through, read-only for `@c`.
	bool direct = !elem["borrow"] && !eBorrow;
	string e = direct ? elem["name"].get<string>() : "__for_e_" + to_string(tempVarCounter_++);
	json recvType = eType;
	if (eBorrow && !elem.value("mutable", false)) {
		if (isArrLevel(recvType)) recvType = withArrPermission(move(recvType), false);
		else recvType["mutable"] = false;
	}
	string ok = "__for_ok_" + to_string(tempVarCounter_++);
	heads.push_back({{"stmt-type","tapple-decl"},{"loc",loc},
		{"vars",json::array({{{"var-name",ok},{"var-type",{{"type-kind","prim"},{"type-name","bool"}}}},
		                     {{"var-name",e},{"var-type",astTypeOf(recvType)}}})},
		{"value",{{"expr-type","call"},{"name","next"},{"args",json::array({borrowOf(id(it), true)})},
		          {"iterates",itType},{"loc",loc}}}});
	heads.push_back({{"stmt-type","if"},{"loc",loc},
		{"cond",{{"expr-type","logical-not"},{"operand",id(ok)},{"loc",loc}}},
		{"then",{{"stmt-type","block"},{"body",json::array({{{"stmt-type","break"},{"loc",loc}}})}}}});
	// A borrowed array is the element as it is; any other borrow is read
	// and written through `[0]`.
	json through = isArrLevel(eType) ? id(e)
	             : json{{"expr-type","arr-index"},{"array",id(e)},{"index",{{"expr-type","lit-int"},{"value","0"},{"loc",loc}}},
	                    {"shown",elem["name"]}};
	json astBody = stmt["body"];
	if (elem["borrow"]) {
		declareVar(elem["name"], recvType);
		aliasName(astBody, elem["name"], through);
	} else if (!direct) {
		json copyType = eType;
		copyType.erase("mutable");
		through["loc"] = elem["loc"];
		heads.push_back({{"stmt-type","var-decl"},{"loc",elem["loc"]},
			{"vars",json::array({{{"name",elem["name"]},{"var-type",astTypeOf(isArrLevel(eType) ? copyType : eType["base-type"])},
			                      {"init",move(through)}}})}});
	}

	vector<string> path;
	bool pinned = !rangeSa && locationPath(rangeAst, path);
	if (pinned) pinnedRanges_.push_back({move(path), true, false});
	string idxName = stmt.value("index", idx);
	forIndexVars_.insert(idxName);
	safety_.enterLoop({idx, idxName}, idxName);
	json body = sa_loop_body(astBody, heads, move(step));
	safety_.leaveLoop();
	forIndexVars_.erase(idxName);
	if (pinned) pinnedRanges_.pop_back();
	json cond = sa_expression({{"expr-type","lit-int"},{"value","1"},{"loc",loc},
	                           {"value-type",{{"type-kind","prim"},{"type-name","bool"}}}});
	block.push_back({{"stmt-type","while"},{"cond",move(cond)},{"body",move(body)},{"loc",loc}});

	size_t scope = arrayScopeVars_.size() - 1;
	for (auto& s : collectFreeStmts(scope, scope + 1)) block.push_back(move(s));
	leaveScope();
	return {{"stmt-type","block"},{"body",move(block)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// `name`, another name for the array at `location`, keeps the lengths that
// location keeps for its levels sized at run time, as a declaration would.
json PlnSemanticAnalyzer::bindRunLens(const string& name, const json& location)
{
	json decls = json::array();
	const json& at = location["expr-type"] == "addr-of" ? location["object"] : location;
	const json u64 = {{"type-kind","prim"},{"type-name","uint64"}}; // LCOV_EXCL_BR_LINE
	size_t k = 0;
	for (const json* t = arrTop(at["value-type"]); t; t = rowBelow(*t), k++) {
		if (!t->value("run-size", false)) continue;
		auto [root, depth] = arrRoot(at);
		string lenName = "__" + name + "_d" + to_string(k);
		declareVar(lenName, u64);
		decls.push_back({{"stmt-type","var-decl"}, // LCOV_EXCL_BR_LINE
		                 {"vars",json::array({{{"name",lenName},{"var-type",u64},{"init",runtimeLen(*root, depth + k)}}})}}); // LCOV_EXCL_BR_LINE
	}
	return decls;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_break_stmt(const json& stmt)
{
	if (loopDepth_ == 0) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_BreakOutsideLoop) << endl;
		exit(1);
	}
	return {{"stmt-type", "break"}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_continue_stmt(const json& stmt)
{
	if (loopDepth_ == 0) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ContinueOutsideLoop) << endl;
		exit(1);
	}
	return {{"stmt-type", "continue"}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE
