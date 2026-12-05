/// Palan Semantic Analyzer — statement, control flow, and function analysis
///
/// @file PlnSaStmt.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <algorithm>
#include <functional>
#include <cstdint>
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"

json PlnSemanticAnalyzer::sa_statements(const json& stmts)
{
	json result = json::array();
	for (auto& rawStmt : stmts) {
		// A type declaration is tracked by its address (prescannedDecls_).
		json resolved = qualifiedGlobals_ && !isTypeDecl(rawStmt["stmt-type"])
		              ? resolveQualifiedGlobals(rawStmt) : json();
		const json& stmt = resolved.is_null() ? rawStmt : resolved;
		pushAllow(stmt);
		struct PopAllow { vector<set<string>>& s; ~PopAllow() { s.pop_back(); } } popAllow{allowStack_};
		string t = stmt["stmt-type"];
		if      (t == "import")   sa_import(stmt);
		else if (t == "cinclude") sa_cinclude(stmt);
		else if (t == "expr" && chainsFromStore(stmt["body"])) { for (auto& s : sa_store_scope(stmt)) result.push_back(s); }
		else if (t == "expr")     result.push_back(sa_expression_stmt(stmt));
		else if (t == "var-decl" && stmt.value("global", false)) sa_global_decl(stmt);
		else if (t == "var-decl") { for (auto& s : sa_var_decl(stmt)) result.push_back(s); }
		else if (t == "global-permit") sa_global_permit(stmt);
		else if (isStoreStmt(stmt)) { for (auto& s : sa_store_scope(stmt)) result.push_back(s); }
		else if (prescannedDecls_.count(&rawStmt)) continue;
		else if (t == "struct-def")   sa_struct_def(stmt);
		else if (t == "union-def")    sa_union_def(stmt);
		else if (t == "opaque-def")   sa_opaque_def(stmt);
		else if (t == "type-alias")   sa_type_alias(stmt);
		else if (t == "const-decl")   sa_const_decl(stmt);
		else if (t == "enum-def")     sa_enum_def(stmt);
		else if (t == "return") {
			if (funcBodyScopeIdx_ > 0) {
				json retStmt = stmt;
				if (string retParam = currentFuncDef_ ? currentFuncDef_->value("ret-param", "") : ""; !retParam.empty()) {
					if (stmt.contains("values")) {
						cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_RetParamBareReturn, retParam) << endl;
						exit(1);
					}
					json id = {{"expr-type", "id"}, {"name", retParam}}; // LCOV_EXCL_BR_LINE
					if (stmt.contains("loc")) id["loc"] = stmt["loc"]; // LCOV_EXCL_BR_LINE
					retStmt["values"] = json::array({move(id)}); // LCOV_EXCL_BR_LINE
				}
				for (auto& s : bindReturnLit(retStmt)) result.push_back(s);
				if (retStmt.contains("values") && retStmt["values"].size() == 1
						&& retStmt["values"][0].value("expr-type","") == "id" && currentFunc_->contains("ret-type")) // LCOV_EXCL_BR_LINE
					checkReturnedOrigins(stmt, retStmt["values"][0], nullptr, (*currentFunc_)["ret-type"]);
				// The caller takes over a returned owned variable, so this return
				// leaves it out of its frees; other paths still free it.
				// A `$` struct moves into the return slot as an owned one does.
				string returned;
				if (retStmt.contains("values") && retStmt["values"].size() == 1
						&& retStmt["values"][0].value("expr-type","") == "id") {
					string name = retStmt["values"][0]["name"];
					if (isOwnedVar(name) || (!retSlot_.empty() && name != retSlot_ && isFrameVar(name)))
						returned = name;
				}
				json ret = sa_return_stmt(retStmt);
				// `return x as T` between an opaque type and its contents, or
				// setting an array's sizes, moves x.
				string retCategory = ret.contains("values") ? ret["values"][0].value("category", "") : "";
				if (returned.empty() && (retCategory == "opaque-convert" || retCategory == "resized")) {
					const json& conv = retStmt["values"][0]["src"];
					if (conv.value("expr-type", "") == "id" && isOwnedVar(conv["name"]))
						returned = conv["name"];
				}
				if (!retSlot_.empty() && ret.contains("values"))
					for (auto& s : returnIntoSlot(retStmt, ret, returned)) result.push_back(s);
				else if (returned.empty())
					for (auto& s : copyReturnBlock(retStmt, ret)) result.push_back(s);
				json frees = collectFreeStmts(funcBodyScopeIdx_, arrayScopeVars_.size(), returned);
				// The return value may read what the frees release, so it is
				// evaluated into a temp first.
				if (!frees.empty() && ret.contains("values"))
					result.push_back(bindReturnValueToTemp(retStmt, ret));
				for (auto& s : frees) result.push_back(s);
				result.push_back(ret);
				if (retStmt.contains("values") && retStmt["values"].size() == 1 && currentFuncDef_) // LCOV_EXCL_BR_LINE
					checkGuaranteedGiven(currentFuncDef_->value("ret-type", json::object()), retStmt["values"][0], stmt);
				checkFilledAtExit(stmt);
				checkRetsOrigins(stmt);
			} else
				result.push_back(sa_return_stmt(stmt)); // LCOV_EXCL_BR_LINE
			given_.flow.reachable = false;
		}
		else if (t == "tapple-decl") { for (auto& s : sa_tapple_decl(stmt)) result.push_back(s); }
		else if (t == "tapple-assign" && chainsFromStore(stmt["value"])) { for (auto& s : sa_store_scope(stmt)) result.push_back(s); }
		else if (t == "tapple-assign") result.push_back(sa_tapple_assign(stmt));
		else if (t == "if")       result.push_back(sa_if_stmt(stmt));
		else if (t == "while")    result.push_back(sa_while_stmt(stmt));
		else if (t == "for")      result.push_back(sa_for_stmt(stmt));
		else if (t == "break") {
			if (!whileScopeStack_.empty()) {
				json frees = collectFreeStmts(whileScopeStack_.back(), arrayScopeVars_.size());
				for (auto& s : frees) result.push_back(s);
			}
			result.push_back(sa_break_stmt(stmt));
			// A function in a loop's body has no loop of its own here.
			if (!given_.loops.empty()) mergeGivenFlow(given_.loops.back().exit, given_.flow);
			given_.flow.reachable = false;
		}
		else if (t == "continue") {
			if (!whileScopeStack_.empty()) {
				json frees = collectFreeStmts(whileScopeStack_.back(), arrayScopeVars_.size());
				for (auto& s : frees) result.push_back(s);
				for (auto& s : loopSteps_.back()) result.push_back(s);
			}
			result.push_back(sa_continue_stmt(stmt));
			// A function in a loop's body has no loop of its own here.
			if (!given_.loops.empty()) mergeGivenFlow(given_.loops.back().back, given_.flow);
			given_.flow.reachable = false;
		}
		else if (t == "if-is")    result.push_back(sa_if_is_stmt(stmt));
		else if (t == "not-impl") {
			if (stmt.contains("untyped-var"))
				cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_VarTypeInferenceNotImpl, stmt["untyped-var"]) << endl;
			else
				cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_StmtNotImplemented) << endl;
			exit(1);
		}
		else if (t == "func-def") {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_InternalError, "1") << endl;
			exit(1);
		}
		else if (t == "block")    result.push_back(sa_block(stmt));
		else {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_InternalError, "2") << endl;
			exit(1);
		}
		applyPendingGiven();
		endGivenSources();
		endOrigins([](const Origin& o) { return o.kind == Origin::Kind::Temp; });
	}
	return result;
}

// Null when nothing changes. A statement list (a block's, a loop's body) is
// left to sa_statements, which reaches it in its own scope; an `else if`'s
// condition is not, so it is resolved here with its `if`.
json PlnSemanticAnalyzer::resolveQualifiedGlobals(const json& node) const
{
	// LCOV_EXCL_BR_START
	// The global `M.count` that a field access, or a field-assign's target, names.
	auto globalOf = [&](const json& n) -> string {
		if (n.value("expr-type", "") != "field-access" && n.value("stmt-type", "") != "field-assign") return "";
		if (n["object"].value("expr-type", "") != "id") return "";
		string alias = typeNameWritten(n["object"]);
		if (alias.empty()) return "";
		string q = alias + "." + n["field"].get<string>();
		return findVar(q) || globals_.count(q) ? q : "";
	};
	if (node.is_object()) {
		if (node.value("stmt-type", "") == "block") return json();
		string q = globalOf(node);
		if (!q.empty()) {
			if (node.contains("expr-type")) {
				json id = {{"expr-type", "id"}, {"name", q}};
				if (node.contains("loc")) id["loc"] = node["loc"];
				return id;
			}
			json assign = node;
			assign["stmt-type"] = "assign";
			assign["name"] = q;
			assign.erase("object");
			assign.erase("field");
			json value = resolveQualifiedGlobals(assign["value"]);
			if (!value.is_null()) assign["value"] = move(value);
			return assign;
		}
		json out;
		for (auto& [k, v] : node.items()) {
			if (k == "functions") continue;
			json r = resolveQualifiedGlobals(v);
			if (r.is_null()) continue;
			if (out.is_null()) out = node;
			out[k] = move(r);
		}
		return out;
	}
	if (node.is_array()) {
		if (!node.empty() && node[0].is_object() && node[0].contains("stmt-type")) return json();
		json out;
		for (size_t i = 0; i < node.size(); i++) {
			json r = resolveQualifiedGlobals(node[i]);
			if (r.is_null()) continue;
			if (out.is_null()) out = node;
			out[i] = move(r);
		}
		return out;
	}
	return json();
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::sa_functions(const json& funcs)
{
	for (auto& f : funcs) sa_function(f, true);
}

json PlnSemanticAnalyzer::sa_block(const json& stmt)
{
	enterScope();
	// Before the functions, whose signatures may name the block's types.
	enterBlockDecls(stmt["body"]);

	const json& funcs = stmt.value("functions", json::array());
	string savedSymbolScope = symbolScope_;
	if (!funcs.empty())
		symbolScope_ += "..b" + to_string(++blockSymbolSeq_);

	// pre-register block-local func-defs (forward reference support)
	for (auto& f : funcs) {
		if (f.value("export", false)) {
			cerr << locPrefix(f) << PlnSaMessage::getMessage(E_ExportInBlock, f["name"].get<string>()) << endl;
			exit(1);
		}
		preregisterFunc(f, symbolScope_);
	}

	// analyze block-local func bodies -> appended to sa["functions"]
	for (auto& f : funcs)
		sa_function(f);
	symbolScope_ = savedSymbolScope;

	// analyze body statements (no func-defs)
	json body = sa_statements(stmt["body"]);

	// Append free() for array vars declared in this block (reverse declaration order)
	size_t idx = arrayScopeVars_.size() - 1;
	json frees = collectFreeStmts(idx, idx + 1);
	for (auto& s : frees) body.push_back(s);

	leaveBlockDecls();
	leaveScope();
	return {{"stmt-type", "block"}, {"body", move(body)}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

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
	json cond = stmt["cond"];
	json then = stmt["then"];
	vector<pair<string, json>> aliases;
	markIsBindings(cond, aliases);
	for (auto& [name, alias] : aliases) aliasName(then, name, alias);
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
	applyPendingGiven();
	GivenFlow before = given_.flow;
	noteNonNull(cond, true);
	if (binds) {
		enterScope();
		declareIsBound(scope);
	}
	result["then"] = sa_block(then);
	if (binds) leaveScope();
	pinnedRanges_.erase(pinnedRanges_.begin() + pins, pinnedRanges_.end());
	GivenFlow afterThen = move(given_.flow);
	given_.flow = move(before);
	noteNonNull(cond, false);
	if (stmt.contains("else")) {
		const json& els = stmt["else"];
		if (els["stmt-type"] == "if")
			result["else"] = sa_if_stmt(els);
		else
			result["else"] = sa_block(els);
	}
	mergeGivenFlow(given_.flow, afterThen);
	if (stmt.contains("loc"))
		result["loc"] = stmt["loc"];
	return binds ? closeIsScope(scope, outer, move(result)) : result;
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
			if (a["bind"]["borrow"] && a["bind"]["mutable"] && !isWritableThrough(saX["value-type"])) {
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
	applyPendingGiven();
	auto ptrDecl = [&](const string& name, bool mut, json init) {
		json type = {{"type-kind","pntr"},{"mutable",mut},{"base-type",saX["value-type"]["base-type"]}};
		declareVar(name, type);
		block.push_back({{"stmt-type","var-decl"},{"vars",json::array({{{"name",name},{"var-type",type},{"init",move(init)}}})}});
		return json{{"expr-type","id"},{"name",name},{"var-type",type},{"value-type",type}};
	};
	set<Origin> unionOrigins = containerOrigins(x);
	json base = ptrDecl("__is_" + to_string(tempVarCounter_++), writes, saX);
	setOrigins(base["name"], unionOrigins);

	GivenFlow before = given_.flow;
	GivenFlow after{{}, false};
	vector<pair<json, json>> branches;  // the test (null for the last) and the arm
	auto analyzeArm = [&](const json& astBlock) {
		given_.flow = before;
		json out = sa_block(astBlock);
		mergeGivenFlow(after, given_.flow);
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
		setOrigins(ptr, borrow ? variantOrigins(x, variant) : unionOrigins);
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
	given_.flow = after;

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
	json cond = stmt["cond"];
	json body = stmt["body"];
	vector<pair<string, json>> aliases;
	markIsBindings(cond, aliases);
	for (auto& [name, alias] : aliases) aliasName(body, name, alias);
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
	enterGivenLoop();
	result["cond"] = sa_expression(cond);
	applyPendingGiven();
	noteNonNull(cond, true);
	if (binds) {
		enterScope();
		declareIsBound(scope);
	}
	result["body"] = sa_loop_body(body, json::array(), json::array());
	if (binds) leaveScope();
	pinnedRanges_.erase(pinnedRanges_.begin() + pins, pinnedRanges_.end());
	leaveGivenLoop();
	if (stmt.contains("loc"))
		result["loc"] = stmt["loc"];
	return binds ? closeIsScope(scope, outer, move(result)) : result;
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

static string pointeeVar(const json& v);

namespace {
// Separates a path's steps; no name or step holds it (a step's JSON escapes it).
const char GivenStepSep = '\x1f';
// The step of an origin path naming an array's values as a whole: what a
// `for` reads and a `[]T` points to. A change of the array moves them, but no
// change of an element is one of them.
const char* const ValuesStep = "#";

vector<string> givenSteps(const string& path)
{
	vector<string> steps;
	size_t at = 0;
	for (size_t sep; (sep = path.find(GivenStepSep, at)) != string::npos; at = sep + 1)
		steps.push_back(path.substr(at, sep - at));
	steps.push_back(path.substr(at));
	return steps;
}

string joinGivenSteps(const vector<string>& steps)
{
	string path = steps[0];
	for (size_t i = 1; i < steps.size(); i++) path += GivenStepSep + steps[i];
	return path;
}

// The path of the caller's storage a borrow parameter points into, apart
// from the parameter's own, as a local borrow's is apart from the storage it
// points into; no name starts with the mark.
string paramStorage(const string& name)
{
	return "*" + name;
}

// The variable a path is in, as shown.
string pathVar(const string& path)
{
	string var = givenSteps(path)[0];
	return var.starts_with('*') ? var.substr(1) : var;
}

bool isBelowPath(const string& path, const string& above)
{
	return path.size() > above.size() && path.compare(0, above.size(), above) == 0
	    && path[above.size()] == GivenStepSep;
}

// A record through an index that may be any element says nothing for certain.
bool isUncertainPath(const string& path)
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
bool mayBeSameStep(const string& a, const string& b)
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
} // namespace

// A variable or a part of one that has given its value away holds NULL, so
// any use of it, or of what is below it, is an error until '->>' fills it
// again. A use a loop's head reaches is checked again when the loop ends,
// against what its iterations leave.
void PlnSemanticAnalyzer::checkNotGiven(const string& path, const json& locNode)
{
	if (!given_.flow.reachable || path == notUsePath_ || findingOrigins_) return;
	int since = 0;
	vector<string> steps = givenSteps(path);
	string prefix;
	for (size_t i = 0; i < steps.size(); i++) {
		prefix += (i ? string(1, GivenStepSep) : "") + steps[i]; // LCOV_EXCL_BR_LINE
		auto st = given_.flow.paths.find(prefix);
		if (st == given_.flow.paths.end()) continue;
		if (st->second.given && !isUncertainPath(prefix)) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_UseAfterGiven, st->second.shown) << endl;
			exit(1);
		}
		since = max(since, st->second.since);
	}
	if (auto st = metGiven(given_.flow.paths, path, false, true)) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_GuaranteedMaybeGiven, st->shown) << endl;
		exit(1);
	}
	if (auto st = metGiven(given_.flow.paths, path, false, false))
		warn("maybe_empty", locNode, PlnSaMessage::getMessage(W_MaybeGivenElem, st->shown));
	for (auto& loop : given_.loops)
		if (loop.entry > since) loop.exposed.emplace(path, GivenUse{locNode, allowedWarnings()}); // LCOV_EXCL_BR_LINE
}

// The latest loop entry count at which the path, what is above it, or with
// `below`, what is below it was declared or filled.
int PlnSemanticAnalyzer::givenSince(const string& path, bool below) const
{
	int since = 0;
	vector<string> steps = givenSteps(path);
	string prefix;
	for (size_t i = 0; i < steps.size(); i++) {
		prefix += (i ? string(1, GivenStepSep) : "") + steps[i]; // LCOV_EXCL_BR_LINE
		auto st = given_.flow.paths.find(prefix);
		if (st != given_.flow.paths.end()) since = max(since, st->second.since);
	}
	if (below)
		for (auto it = given_.flow.paths.upper_bound(path); it != given_.flow.paths.end() && it->first.compare(0, path.size(), path) == 0; ++it)
			if (isBelowPath(it->first, path)) since = max(since, it->second.since);
	return since;
}

// A '&' value must be filled wherever it can be seen from outside, and what
// holds it is seen once it is used as a whole: given to a call (a borrow of
// it too), stored, returned or copied. Merely reaching an element through it
// is not such a use.
void PlnSemanticAnalyzer::checkHolderFilled(const json& location)
{
	optional<GivenPath> p = givenPath(location);
	if (!p || p->key == notUsePath_ || p->key == throughPath_ || findingOrigins_) return;
	checkSeenFilled(p->key, location);
}

void PlnSemanticAnalyzer::checkSeenFilled(const string& path, const json& locNode)
{
	if (!given_.flow.reachable || findingOrigins_) return;
	if (auto st = metGiven(given_.flow.paths, path, true, true)) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_GuaranteedLeftEmpty, st->shown) << endl;
		exit(1);
	}
	for (auto& [p, st] : given_.flow.paths)
		if (st.maybeGuaranteed && (p == path || isBelowPath(p, path))) {
			warn("maybe_empty", locNode, PlnSaMessage::getMessage(W_MaybeEmptyLent, st.shown));
			break;
		}
	int since = givenSince(path, true);
	for (auto& loop : given_.loops)
		if (loop.entry > since) loop.exposedWhole.emplace(path, GivenUse{locNode, allowedWarnings()}); // LCOV_EXCL_BR_LINE
}

// The caller sees what it lent the function, and the named return values.
void PlnSemanticAnalyzer::checkFilledAtExit(const json& locNode, PlnSaMessageCode leftEmpty)
{
	for (auto& name : given_.seenAtExit) checkSeenFilled(name, locNode);
	if (!given_.flow.reachable) return;
	for (auto& name : given_.lentAtExit)
		if (const GivenState* st = givenAtOrBelow(name))
			warn("left_empty", locNode, PlnSaMessage::getMessage(leftEmpty, st->shown));
}

// `path`, or a path below it, given away without '&', if one is.
const PlnSemanticAnalyzer::GivenState* PlnSemanticAnalyzer::givenAtOrBelow(const string& path) const
{
	for (auto& [p, st] : given_.flow.paths)
		if (st.given && !st.guaranteed && (p == path || isBelowPath(p, path))) return &st;
	return nullptr;
}

// A call may read a global the function sees, through a Palan function it
// reaches, or one a C function calls back; it leaves it filled.
void PlnSemanticAnalyzer::noteCallReadsGlobals(const json& locNode)
{
	for (auto& name : given_.globals) {
		if (!given_.flow.reachable) break;
		checkSeenFilled(name, locNode);
		if (const GivenState* st = givenAtOrBelow(name))
			warn("left_empty", locNode, PlnSaMessage::getMessage(W_LeftEmptyAtCall, st->shown));
		given_.pending.push_back({GivenEvent::Kind::Lend, name, name});
	}
} // LCOV_EXCL_BR_LINE

// The paths of the local storage the origins name, up to a dictionary's values.
vector<string> PlnSemanticAnalyzer::storagePaths(const set<Origin>& storages)
{
	using K = Origin::Kind;
	vector<string> paths;
	for (auto& o : storages) {
		if ((o.kind != K::Own && o.kind != K::Param) || o.path.empty()) continue; // LCOV_EXCL_BR_LINE
		vector<string> steps = givenSteps(o.path);
		paths.push_back(joinGivenSteps(vector<string>(steps.begin(), find(steps.begin(), steps.end(), ValuesStep))));
	}
	return paths;
}

// A borrow from a call whose type one of these reaches takes that argument's
// origins, and those of the borrows it holds, as candidates.
vector<PlnSemanticAnalyzer::BorrowSource> PlnSemanticAnalyzer::borrowSources(
    const vector<CallArgOrigins::Pointing>& pointing) const
{
	vector<BorrowSource> sources;
	for (auto& p : pointing) {
		BorrowSource s;
		set<string> seen;
		reachableTypes(p.pointee, s.reach, seen);
		for (auto& o : p.storages) s.candidates.insert({o.kind, o.path, true, true});
		for (auto& path : storagePaths(p.storages))
			for (auto& o : originsIn(given_.flow, path, true)) s.candidates.insert({o.kind, o.path, true, true});
		sources.push_back(move(s));
	}
	return sources;
}

bool PlnSemanticAnalyzer::reachesPointee(const BorrowSource& source, const json& pointee)
{
	const json* t = &pointee;
	while (t->contains("base-type")) t = &(*t)["base-type"];
	string key = t->value("type-kind", "") + " " + t->value("type-name", "");
	// C's untyped pointer holds a borrow of anything.
	return key == "prim void" ? !source.reach.empty() : source.reach.count(key) > 0;
}

// A call may store a borrow it is given wherever it can write one: below an
// argument it is lent writable, or in a global.
void PlnSemanticAnalyzer::noteCallStoresBorrows(const vector<CallArgOrigins::Pointing>& pointing)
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
		for (auto& path : storagePaths(pointing[i].storages))
			store(path, pointing[i].pointee, pointing[i].elements, i);
	}
	for (auto& name : given_.globals) {
		auto g = globals_.find(name);
		const json* vt = g != globals_.end() ? &g->second.type : findVar(name);
		if (vt) store(name, *vt, false, pointing.size());
	}
} // LCOV_EXCL_BR_LINE

// What 'push' adds is an element at an index known only at run time, stored
// as by '->'.
void PlnSemanticAnalyzer::notePushedOrigins(const json& args, const json& saArgs, const json& elemType)
{
	if (!mayHoldBorrow(elemType) || !given_.flow.reachable) return;
	// A copy given is analyzed as the code making it, which names no origins.
	bool copied = isOwnedBlock(elemType);
	set<Origin> origins = originsOf(args[1], copied ? nullptr : &saArgs[1], copied);
	if (origins.empty()) return;
	const json& receiver = args[0];
	const json& loc = receiver.value("expr-type", "") == "addr-of" ? receiver["object"] : receiver;
	for (auto& path : storagePaths(storageOrigins(loc)))
		setOrigins(path + GivenStepSep + "[]", origins);
}

// The borrows a value of the type holds in its own storage, by the steps
// below it (none for the value itself) and the type each points to.
void PlnSemanticAnalyzer::borrowSlots(const json& vt, const string& at, vector<pair<string, json>>& out,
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
		borrowSlots(base, vt.contains("arr-size") || vt.contains("unsized") ? at + elem : at, out, open); // LCOV_EXCL_BR_LINE
		return;
	}
	if (vt.contains("base-type")) {
		borrowSlots(vt["base-type"], at + elem, out, open);
		return;
	}
	if (tk != "struct") return;
	const string& name = vt["type-name"].get_ref<const string&>();
	auto def = structDefs_.find(name);
	if (def == structDefs_.end() || !open.insert(name).second) return; // LCOV_EXCL_BR_LINE
	for (auto& f : def->second.fields) {
		if (!f.unsupported.empty() || f.typeKind == "prim") continue;
		string below = at + GivenStepSep + "." + f.name;
		if (f.typeKind == "raw-ptr") out.push_back({below, f.type.value("base-type", json::object())});
		else borrowSlots(fieldValueType(f), below, out, open);
	}
	open.erase(name);
}

// The types a value of the type reaches: itself, what it owns, and where the
// borrows it holds point. A primitive is named without its 'const'.
void PlnSemanticAnalyzer::reachableTypes(const json& vt, set<string>& out, set<string>& seen) const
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
	out.insert("struct " + name);
	auto def = structDefs_.find(name);
	if (def == structDefs_.end() || !seen.insert(name).second) return; // LCOV_EXCL_BR_LINE
	for (auto& f : def->second.fields)
		if (f.unsupported.empty()) reachableTypes(fieldValueType(f), out, seen);
}

// The type written for a local location, with its '&' marks; an empty object
// for any other, or for a part of a type not declared in Palan.
json PlnSemanticAnalyzer::writtenTypeAt(const json& location) const
{
	auto unwrap = [](json t) {
		while (t.value("type-kind", "") == "pntr" || t.value("type-kind", "") == "embed") t = t["base-type"]; // LCOV_EXCL_BR_LINE
		return t;
	};
	string et = location.value("expr-type", "");
	if (et == "id") {
		auto w = given_.written.find(location["name"].get<string>());
		return w == given_.written.end() ? json::object() : w->second;
	}
	if (et == "field-access") {
		json t = unwrap(writtenTypeAt(location["object"]));
		auto def = structDefs_.find(t.value("type-name", ""));
		if (t.value("type-kind", "") != "prim" || def == structDefs_.end()) return json::object(); // LCOV_EXCL_BR_LINE
		for (auto& f : def->second.fields)
			if (f.name == location["field"].get<string>()) return f.written.is_object() ? f.written : json::object();
		return json::object();
	}
	if (et == "arr-index") {
		json t = unwrap(writtenTypeAt(location["array"]));
		string tk = t.value("type-kind", "");
		return tk == "arr" || tk == "dict" ? t["base-type"] : json::object();
	}
	return json::object();
}

// A location (`a`, `a.f[i]`) read, or what is below it reached through it.
void PlnSemanticAnalyzer::checkPathNotGiven(const json& location)
{
	if (auto p = givenPath(location))
		checkNotGiven(p->key, location);
}

// The path of a location in a local variable; none for any other. Reached
// through a borrow pointing into one storage, it is that storage's path, so
// the storage has one state however it is reached. `asStorage`: the path as
// written, as an origin's path, which names where a borrow is kept.
optional<PlnSemanticAnalyzer::GivenPath> PlnSemanticAnalyzer::givenPath(const json& location, bool asStorage)
{
	string et = location.value("expr-type", "");
	if (et == "id") {
		const string& name = location["name"].get_ref<const string&>();
		if (!findVar(name) || (isGlobalName(name) && !given_.globals.count(name))) return nullopt; // LCOV_EXCL_BR_LINE
		return GivenPath{name, location.value("shown", name)}; // LCOV_EXCL_BR_LINE
	}
	bool field = et == "field-access";
	if (!field && et != "arr-index") return nullopt;
	optional<GivenPath> p = givenPath(location[field ? "object" : "array"], true);
	if (!p) return nullopt;
	GivenPath at;
	if (field) {
		const string& name = location["field"].get_ref<const string&>();
		at = {p->key + GivenStepSep + "." + name, p->shown + "." + name}; // LCOV_EXCL_BR_LINE
	} else {
		string shown;
		string step = givenIndexStep(location["index"], shown);
		at = {p->key + GivenStepSep + step, p->shown + "[" + shown + "]"}; // LCOV_EXCL_BR_LINE
	} // LCOV_EXCL_BR_LINE
	if (!asStorage)
		if (optional<string> storage = exactStorage(storageOrigins(location))) at.key = *storage;
	return at;
} // LCOV_EXCL_BR_LINE

// The one storage the origins name for certain; none for candidates, for what
// is not the function's or the caller's, or for an array's values as a whole.
optional<string> PlnSemanticAnalyzer::exactStorage(const set<Origin>& origins)
{
	if (origins.size() != 1) return nullopt;
	const Origin& o = *origins.begin();
	if ((o.kind != Origin::Kind::Own && o.kind != Origin::Kind::Param) || o.maybe || o.within || o.path.empty()) return nullopt; // LCOV_EXCL_BR_LINE
	vector<string> steps = givenSteps(o.path);
	if (find(steps.begin(), steps.end(), ValuesStep) != steps.end()) return nullopt; // LCOV_EXCL_BR_LINE
	return o.path;
}

// What is written through a borrow happens in the storage it points into, or,
// when that is not known, may happen in any of the candidates.
void PlnSemanticAnalyzer::noteGivenThrough(GivenEvent::Kind kind, const set<Origin>& origins, const string& shown)
{
	if (optional<string> storage = exactStorage(origins)) {
		given_.pending.push_back({kind, *storage, shown});
		return;
	}
	for (auto& o : origins) {
		if ((o.kind != Origin::Kind::Own && o.kind != Origin::Kind::Param) || o.path.empty()) continue; // LCOV_EXCL_BR_LINE
		vector<string> steps = givenSteps(o.path);
		auto values = find(steps.begin(), steps.end(), ValuesStep);
		GivenEvent ev{GivenEvent::Kind::Lend, joinGivenSteps(vector<string>(steps.begin(), values)), shown}; // LCOV_EXCL_BR_LINE
		ev.maybe = true;
		given_.pending.push_back(move(ev));
	}
}

// Whether a value of the type may hold a borrow: is one, or owns a struct or
// array that may.
bool PlnSemanticAnalyzer::mayHoldBorrow(const json& vt) const
{
	set<string> seen;
	function<bool(const json&)> holds = [&](const json& t) {
		// A dictionary's level is not a pointer but holds its values below.
		if (t.value("type-kind", "") != "pntr") return t.contains("base-type") && holds(t["base-type"]);
		if (t.contains("mutable")) return true;
		const json& base = t.value("base-type", json::object());
		if (base.value("type-kind", "") == "struct") {
			const string& name = base["type-name"].get_ref<const string&>();
			auto def = structDefs_.find(name);
			if (def == structDefs_.end() || !seen.insert(name).second) return false;
			for (auto& f : def->second.fields)
				if (f.unsupported.empty() && f.typeKind != "prim" && holds(fieldValueType(f))) return true;
			return false;
		}
		return holds(base);
	};
	return holds(vt);
}

// What the borrows a call's result holds may point into, or that it is a
// temporary itself; `copied` into storage of its own, only what it holds.
// Empty for anything else.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::resultOrigins(const json& sa, bool copied)
{
	using K = Origin::Kind;
	// A temp holding a call (a chained call's return values) may hold the temps it was given.
	if (sa.value("expr-type", "") == "temp" && sa["value"].value("expr-type", "") == "call" // LCOV_EXCL_BR_LINE
	    && returnsBorrow(sa["value"])) { // LCOV_EXCL_BR_LINE
		set<Origin> held = keptOrigins(sa["value"]);
		held.insert({K::Temp, "", true});
		return held;
	}
	if (returnsBorrow(sa))
		if (set<Origin> kept = keptOrigins(sa); !kept.empty()) return kept;
	if (isExpiringOwned(sa)) return copied ? keptOrigins(sa) : set<Origin>{{K::Temp}}; // LCOV_EXCL_BR_LINE
	string et = sa.value("expr-type", "");
	if (et == "call" || et == "call-ptr" || et == "temp") return {{K::Unknown}}; // LCOV_EXCL_BR_LINE
	return {};
} // LCOV_EXCL_BR_LINE

// The origins keepResultOrigins kept on a call.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::keptOrigins(const json& call)
{
	set<Origin> origins;
	for (auto& o : call.value("_origins", json::array()))
		origins.insert({static_cast<Origin::Kind>(o[0].get<int>()), o[1].get<string>(), o[2].get<bool>(), o[3].get<bool>()});
	return origins;
} // LCOV_EXCL_BR_LINE

// A temporary given to a call is one its result may point into.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::argOriginsOf(const json& argAst, const json& saArg)
{
	if (saArg.value("expr-type", "") != "temp") return originsOf(argAst, &saArg);
	set<Origin> origins = keptOrigins(saArg["value"]);
	origins.insert({Origin::Kind::Temp});
	return origins;
} // LCOV_EXCL_BR_LINE

// The origins of a call's result are known only where its arguments are bound
// to the parameters, so they are kept on the call while it is analyzed (analysis
// strips them from sa.json): those of the argument a `-> a` function returns,
// or else any of those it is given as borrows, as for a borrow the call stores.
void PlnSemanticAnalyzer::keepResultOrigins(json& call, const json& params, const string& retParam,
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
bool PlnSemanticAnalyzer::storageMayMove(const json& vt) const
{
	string tk = vt.value("type-kind", "");
	return vt.value("mutable", false) && (tk == "pntr" || tk == "arr") && holdsMovable(vt["base-type"]); // LCOV_EXCL_BR_LINE
}

// Whether the type is, or owns, storage that may move when changed.
bool PlnSemanticAnalyzer::holdsMovable(const json& vt) const
{
	set<string> seen;
	function<bool(const json&)> moves = [&](const json& t) {
		string tk = t.value("type-kind", "");
		if (tk == "varr" || tk == "strdict") return true;
		if ((tk == "pntr" && !t.contains("mutable")) || tk == "arr") return moves(t["base-type"]); // LCOV_EXCL_BR_LINE
		if (tk != "struct") return false;
		const string& name = t["type-name"].get_ref<const string&>();
		auto def = structDefs_.find(name);
		if (def == structDefs_.end() || !seen.insert(name).second) return false;
		if (def->second.isTagged) return true;
		for (auto& f : def->second.fields)
			if (f.unsupported.empty() && f.typeKind != "prim" && f.typeKind != "raw-ptr" && moves(fieldValueType(f)))
				return true;
		return false;
	};
	return moves(vt);
}

// A call given `@!v`, whose storage may move, and a borrow into what is below
// v: the callee may move what the second points into.
void PlnSemanticAnalyzer::checkAliasedArgs(const json& locNode, const vector<json>& argAsts, const json& saArgs,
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

// What the borrows a value holds may point into. `copied`: the value is
// copied into storage of its own, which holds only what it holds.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::originsOf(const json& ast, const json* sa, bool copied)
{
	using K = Origin::Kind;
	string et = ast.value("expr-type", "");
	const json& located = et == "addr-of" ? ast["object"] : ast;
	// An array given as its elements (`[]T`) points below it.
	if (sa && isValuesData(*sa) && isLocationExpr(located)) return originsBelow(containerOrigins(located), ValuesStep);
	// A dictionary's value is reached by a call, which is not what is borrowed.
	if (et == "addr-of" && isLocationExpr(located)) return storageOrigins(located);
	if (sa)
		if (set<Origin> result = resultOrigins(*sa, copied); !result.empty()) return result;
	if (et == "cast") return originsOf(ast["src"], sa && sa->contains("src") ? &(*sa)["src"] : nullptr, copied); // LCOV_EXCL_BR_LINE
	if (et == "pinned") return ast["sa"].value("expr-type", "") == "id" ? valueOrigins(ast["sa"], copied) : set<Origin>{}; // LCOV_EXCL_BR_LINE
	if (et == "addr-of") return storageOrigins(ast["object"]); // LCOV_EXCL_BR_LINE
	if (et == "id" || et == "field-access" || et == "arr-index") return valueOrigins(ast, copied);
	// A literal holds what its elements, or its struct's fields, point into.
	if (et == "arr-lit" || et == "dict-lit") {
		set<Origin> joined;
		for (auto& item : ast["items"]) {
			set<Origin> o = originsOf(et == "dict-lit" ? item["value"] : item, nullptr, true);
			joined.insert(o.begin(), o.end());
		}
		return joined;
	}
	if (hasCall(ast)) return {{K::Unknown}}; // LCOV_EXCL_BR_LINE
	return {};
} // LCOV_EXCL_BR_LINE

// The storage a location names: the function's own unless it is reached
// through a borrow, whose origins it then has.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::storageOrigins(const json& location)
{
	using K = Origin::Kind;
	struct Finding { bool& f; bool was; ~Finding() { f = was; } } finding{findingOrigins_, findingOrigins_};
	findingOrigins_ = true;
	// Below a borrow, the steps after it go below where it points, so a
	// borrow of an element is told from one of the whole. `p[0]` of a borrow
	// of a struct or a primitive is what it points to.
	auto throughBorrow = [&](const json& borrow) {
		set<Origin> origins = valueOrigins(borrow);
		optional<GivenPath> to = givenPath(location, true), from = givenPath(borrow, true);
		if (!to || !from || !isBelowPath(to->key, from->key)) return origins;
		string steps = to->key.substr(from->key.size());
		string pointee = operandValueType(borrow).value("base-type", json::object()).value("type-kind", "");
		if ((pointee == "struct" || pointee == "prim") && steps.compare(1, 1, "[") == 0) {
			size_t next = steps.find(GivenStepSep, 1);
			steps = next == string::npos ? "" : steps.substr(next);
		}
		set<Origin> below;
		for (Origin o : origins) {
			if ((o.kind == K::Own || o.kind == K::Param) && !o.path.empty()) o.path += steps;
			below.insert(move(o));
		}
		return below;
	};
	const json* at = &location;
	while (at->value("expr-type", "") != "id") {
		string et = at->value("expr-type", "");
		if (et != "field-access" && et != "arr-index") return originsOf(*at, nullptr);
		at = &(*at)[et == "arr-index" ? "array" : "object"];
		if (at->value("expr-type", "") == "id" && !findVar((*at)["name"])) return {{K::Global}}; // LCOV_EXCL_BR_LINE
		json vt = operandValueType(*at);
		if (!isOwnedBlock(vt) || vt.contains("mutable")) return throughBorrow(*at);
	}
	const string& name = (*at)["name"].get_ref<const string&>();
	const json* vt = findVar(name);
	if (!vt || isGlobalName(name)) return {{K::Global}}; // LCOV_EXCL_BR_LINE
	// isLocalVar leaves out the parameters; an owned one is the function's too.
	if (!isLocalVar(name) && !isOwnedBlock(*vt)) return {{K::Param, paramStorage(name)}}; // LCOV_EXCL_BR_LINE
	optional<GivenPath> p = givenPath(location, true);
	return {{K::Own, p ? p->key : name}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// The origins of the borrows a location holds, as recorded where it is. One
// reached through a borrow is not followed; a stack array is a borrow of
// itself.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::valueOrigins(const json& location, bool copied)
{
	using K = Origin::Kind;
	struct Finding { bool& f; bool was; ~Finding() { f = was; } } finding{findingOrigins_, findingOrigins_};
	findingOrigins_ = true;
	if (location.value("expr-type", "") == "id") {
		const string& name = location["name"].get_ref<const string&>();
		const json* vt = findVar(name);
		if (!vt || isGlobalName(name)) return {{K::Global}}; // LCOV_EXCL_BR_LINE
		if (!copied && isFrameVar(name) && isArrLevel(*vt)) return {{K::Own, name}}; // LCOV_EXCL_BR_LINE
	}
	for (const json* at = &location; at->value("expr-type", "") != "id";) {
		string et = at->value("expr-type", "");
		if (et != "field-access" && et != "arr-index") return originsOf(*at, nullptr);
		at = &(*at)[et == "arr-index" ? "array" : "object"];
		if (at->value("expr-type", "") == "id" && (!findVar((*at)["name"]) || isGlobalName((*at)["name"]))) // LCOV_EXCL_BR_LINE
			return {{K::Global}}; // LCOV_EXCL_BR_LINE
		json vt = operandValueType(*at);
		if (!isOwnedBlock(vt) || vt.contains("mutable")) return {{K::Unknown}}; // LCOV_EXCL_BR_LINE
	}
	optional<GivenPath> p = givenPath(location, true);
	if (!p) return {{K::Unknown}}; // LCOV_EXCL_BR_LINE
	return originsAt(p->key);
} // LCOV_EXCL_BR_LINE

// What holds for the path: its record and those above and below it.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::originsAt(const string& path) const
{
	return originsIn(given_.flow, path, true);
}

// The records holding for the path: its own, those above it, and with `below`,
// those below it, each visited once.
template <class Records, class Visit>
static void visitOriginRecords(const Records& records, const string& path, bool below, Visit visit)
{
	vector<string> steps = givenSteps(path);
	for (size_t n = 1; n <= steps.size(); n++) {
		auto r = records.find(joinGivenSteps(vector<string>(steps.begin(), steps.begin() + n)));
		if (r != records.end()) visit(*r);
	}
	if (below)
		for (auto r = records.upper_bound(path); r != records.end() && r->first.compare(0, path.size(), path) == 0; ++r)
			if (isBelowPath(r->first, path)) visit(*r);
}

set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::originsIn(const GivenFlow& flow, const string& path, bool below)
{
	set<Origin> found;
	visitOriginRecords(flow.origins, path, below, [&](auto& r) {
		if (isBelowPath(r.first, path)) found.insert(r.second.begin(), r.second.end());
		else found = r.second;
	});
	return found;
}

// The latest loop entry count at which what holds for the path was set; 0 for
// none.
int PlnSemanticAnalyzer::originsSetAt(const GivenFlow& flow, const string& path, bool below)
{
	int since = 0;
	visitOriginRecords(flow.originsSince, path, below, [&](auto& r) { since = max(since, r.second); });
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
void PlnSemanticAnalyzer::setOrigins(const string& path, set<Origin> origins)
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

// What a literal writes holds what its borrows point into: a struct's
// fields each their own, an array's or a dictionary's elements all of theirs.
void PlnSemanticAnalyzer::noteLitOrigins(const string& path, const json& lit, const json& vt)
{
	if (!mayHoldBorrow(vt)) return;
	if (!isStructStorage(vt) || lit.value("expr-type", "") != "dict-lit") { // LCOV_EXCL_BR_LINE
		setOrigins(path, originsOf(lit, nullptr, true));
		return;
	}
	setOrigins(path, {});
	const StructDef& def = structDefs_.at(vt["base-type"]["type-name"].get<string>());
	for (auto& item : lit["items"])
		for (auto& f : def.fields)
			if (f.name == item["name"].get<string>()) {
				string at = path + GivenStepSep + "." + f.name;
				json ft = fieldValueType(f);
				string et = item["value"].value("expr-type", "");
				if (et == "arr-lit" || et == "dict-lit") noteLitOrigins(at, item["value"], ft);
				else if (mayHoldBorrow(ft)) setOrigins(at, originsOf(item["value"], nullptr, isOwnedBlock(ft)));
			}
}

// Candidates a call may have stored, beside what the path held.
void PlnSemanticAnalyzer::addOrigins(const string& path, const set<Origin>& origins)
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

void PlnSemanticAnalyzer::noteOrigins(const json& target, const json& valueAst, const json* saValue, const json& dstType)
{
	if (!mayHoldBorrow(dstType)) return;
	if (optional<GivenPath> p = givenPath(target, true))
		storeOrigins(target, p->key, originsOf(valueAst, saValue, isOwnedBlock(dstType)));
}

// A store through a borrow happens in the storage it points into, or may
// happen in any of the candidates, beside what each held.
void PlnSemanticAnalyzer::storeOrigins(const json& target, const string& key, const set<Origin>& origins)
{
	vector<pair<string, bool>> through = storagePathsOf(target, key);
	if (through.empty()) return setOrigins(key, origins);
	for (auto& [path, maybe] : through) {
		if (!maybe) {
			setOrigins(path, origins);
			continue;
		}
		set<Origin> may;
		for (Origin o : origins) {
			o.maybe = true;
			may.insert(o);
		}
		addOrigins(path, may);
	}
}

// A call's result holding a borrow that may point into a temporary it was given.
bool PlnSemanticAnalyzer::holdsTempBorrow(const json& sa)
{
	if (isExpiringOwned(sa)) return false;
	set<Origin> origins = resultOrigins(sa);
	return any_of(origins.begin(), origins.end(), [](const Origin& o) { return o.kind == Origin::Kind::Temp; });
}

// Using a borrow reads where it points. `whole`: the value is read as a whole,
// so the borrows it holds are seen too; reaching an element through it is not.
void PlnSemanticAnalyzer::checkNotFreed(const json& location, const json& vt, bool whole)
{
	if (!given_.flow.reachable || findingOrigins_) return;
	bool borrow = isBorrowValue(vt);
	if (!borrow && !(whole && mayHoldBorrow(vt))) return;
	optional<GivenPath> p = givenPath(location, true);
	if (!p || p->key == notUsePath_) return;
	whole = whole && p->key != throughPath_;
	if (!borrow && !whole) return;
	set<string> allowed = allowedWarnings();
	vector<pair<string, bool>> through = storagePathsOf(location, p->key);
	set<Origin> origins = originsThrough(given_.flow, p->key, through, whole);
	judgeFreed(origins, p->shown, location, allowed);
	int since = originsSetAt(given_.flow, p->key, whole);
	for (auto& [path, maybe] : through) since = max(since, originsSetAt(given_.flow, path, whole));
	for (auto& loop : given_.loops) {
		if (loop.entry <= since) continue;
		set<Origin> atEntry = originsThrough(loop.entry_flow, p->key, through, whole), fromIteration;
		for (auto& o : origins)
			if (!atEntry.count(o)) fromIteration.insert(o);
		GivenLoop::BorrowUse use{{location, allowed}, p->shown, move(fromIteration), whole};
		use.through = through;
		loop.exposedBorrow.emplace(p->key, move(use)); // LCOV_EXCL_BR_LINE
	}
}

// The storage a location below a borrow is in, other than its own path: the
// one the borrow points into, or else each candidate, marked as maybe.
vector<pair<string, bool>> PlnSemanticAnalyzer::storagePathsOf(const json& location, const string& key)
{
	vector<pair<string, bool>> paths;
	if (location.value("expr-type", "") == "id") return paths;
	set<Origin> storages = storageOrigins(location);
	bool exact = exactStorage(storages).has_value();
	for (auto& o : storages)
		if ((o.kind == Origin::Kind::Own || o.kind == Origin::Kind::Param) && !o.path.empty() && o.path != key)
			paths.push_back({o.path, !exact || o.maybe});
	return paths;
}

// What holds for the path, or, below a borrow, what holds for the storage it
// reaches, all of which only may be there when the borrow is not known to point
// into it. The records above the path are then those of the borrow, not of it.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::originsThrough(const GivenFlow& flow, const string& path,
                                                                     const vector<pair<string, bool>>& through, bool below)
{
	if (through.empty()) return originsIn(flow, path, below);
	set<Origin> found;
	for (auto r = flow.origins.lower_bound(path); r != flow.origins.end() && r->first.compare(0, path.size(), path) == 0; ++r)
		if (r->first == path || (below && isBelowPath(r->first, path))) found.insert(r->second.begin(), r->second.end());
	for (auto& [at, maybe] : through)
		for (Origin o : originsIn(flow, at, below)) {
			o.maybe = o.maybe || maybe;
			found.insert(o);
		}
	return found;
}

// A call lent storage may read the borrows it holds, as a copy of it does;
// one lent writable may also put others there first.
void PlnSemanticAnalyzer::checkLentHolds(const json& argAst, const set<Origin>& storages, const json& borrowType,
                                         bool writable)
{
	json lent = borrowType;
	lent.erase("mutable");
	if (!given_.flow.reachable || findingOrigins_ || !mayHoldBorrow(lent)) return;
	const json& loc = argAst.value("expr-type", "") == "addr-of" ? argAst["object"] : argAst;
	optional<GivenPath> p = givenPath(loc, true);
	if (!p) return;
	bool exact = exactStorage(storages).has_value();
	set<Origin> origins;
	for (auto& path : storagePaths(storages))
		for (Origin o : originsIn(given_.flow, path, true)) {
			o.maybe = o.maybe || !exact || writable;
			origins.insert(o);
		}
	judgeFreed(origins, p->shown, argAst, allowedWarnings());
}

// Every storage the borrow may point into freed is an error; some of them, or
// one it is only a candidate for, is a warning.
void PlnSemanticAnalyzer::judgeFreed(const set<Origin>& origins, const string& shown, const json& locNode,
                                     const set<string>& allowed, bool range)
{
	using K = Origin::Kind;
	auto ended = [](const Origin& o) { return o.kind == K::Freed || o.kind == K::Changed; };
	auto first = find_if(origins.begin(), origins.end(), ended);
	if (first == origins.end()) return;
	string var = first->path.empty() ? "" : pathVar(first->path);
	bool changed = first->kind == K::Changed;
	if (all_of(origins.begin(), origins.end(), [&](const Origin& o) { return ended(o) && !o.maybe; })) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(range ? E_ForRangeChanged : changed ? E_UseAfterChanged
		                                                       : E_UseAfterFreed, shown, var) << endl;
		exit(1);
	}
	warn("maybe_freed", locNode, PlnSaMessage::getMessage(range ? W_MaybeForRangeChanged : changed ? W_MaybeChanged
	                                                      : W_MaybeFreed, shown, var), &allowed);
}

// The storage of the variables of a scope being left is freed.
void PlnSemanticAnalyzer::endScopeOrigins(const map<string, json>& vars)
{
	endOrigins([&](const Origin& o) { return o.kind == Origin::Kind::Own && vars.count(givenSteps(o.path)[0]); });
}

// The origins `ends` names are freed, along the flow and the flows a 'break'
// or 'continue' carries out of the scopes being left.
void PlnSemanticAnalyzer::endOrigins(const function<bool(const Origin&)>& ends)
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
void PlnSemanticAnalyzer::endChanged(const set<Origin>& changed, bool exact, bool itself)
{
	using K = Origin::Kind;
	auto reached = [&](const Origin& o) -> optional<bool> {
		optional<bool> certain;
		if (o.kind != K::Own && o.kind != K::Param) return certain;
		vector<string> steps = givenSteps(o.path);
		for (auto& c : changed) {
			if (c.kind != o.kind || c.path.empty()) continue;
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
void PlnSemanticAnalyzer::endChangedByCall(const json& params, const vector<set<Origin>>& argOrigins, bool exact)
{
	for (size_t i = 0; i < argOrigins.size() && i < params.size(); i++)
		if (storageMayMove(params[i].value("var-type", json::object())))
			endChanged(argOrigins[i], exact);
}

// Storage given away keeps its place under its new owner.
void PlnSemanticAnalyzer::moveOrigins(const Origin& from, const Origin& to)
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
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::containerOrigins(const json& location)
{
	struct Finding { bool& f; bool was; ~Finding() { f = was; } } finding{findingOrigins_, findingOrigins_};
	findingOrigins_ = true;
	json vt = operandValueType(location);
	return !isOwnedBlock(vt) || vt.contains("mutable") ? valueOrigins(location) : storageOrigins(location);
}

// A borrow of a variant's contents points below the union, so changing the
// variant ends it.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::variantOrigins(const json& location, const string& variant)
{
	return originsBelow(containerOrigins(location), "." + variant);
}

// The origins one step below those given, where that step can be followed.
set<PlnSemanticAnalyzer::Origin> PlnSemanticAnalyzer::originsBelow(const set<Origin>& origins, const string& step)
{
	set<Origin> below;
	for (Origin o : origins) {
		if ((o.kind == Origin::Kind::Own || o.kind == Origin::Kind::Param) && !o.path.empty())
			o.path += string(1, GivenStepSep) + step;
		below.insert(move(o));
	}
	return below;
}

// A store replaces what was below its target, and changing a union's variant
// what was below the union; a key a dictionary may gain may move its values.
// What the store was given keeps its place under the target.
void PlnSemanticAnalyzer::endChangedByStore(const json& stmt, const json& target)
{
	using K = Origin::Kind;
	if (!given_.flow.reachable) return;
	string t = stmt["stmt-type"];
	bool transfer = stmt.value("ownership-transfer", false);
	auto typeOf = [&](const json& location) {
		struct Finding { bool& f; bool was; ~Finding() { f = was; } } finding{findingOrigins_, findingOrigins_};
		findingOrigins_ = true;
		return operandValueType(location);
	};
	if (t != "assign") {
		const json& owner = target[t == "arr-assign" ? "array" : "object"];
		json ownerType = typeOf(owner);
		const json& base = ownerType.value("type-kind", "") == "pntr" ? ownerType["base-type"] : ownerType; // LCOV_EXCL_BR_LINE
		if (isDictPntr(ownerType)) endChanged(containerOrigins(owner), false);
		if (base.value("type-kind", "") == "struct" && structDefs_.count(base["type-name"].get<string>()) // LCOV_EXCL_BR_LINE
		    && structDefs_.at(base["type-name"].get<string>()).isTagged) // LCOV_EXCL_BR_LINE
			endChanged(containerOrigins(owner), true);
	}
	// '->>' frees the storage the target held; a copy may move what it holds.
	const json* named = t == "assign" ? findVar(stmt["name"].get<string>()) : nullptr; // LCOV_EXCL_BR_LINE
	json vt = named ? *named : t == "assign" ? json::object() : typeOf(target);
	bool owned = !vt.contains("mutable") && isOwnedBlock(vt);
	set<Origin> to = owned ? storageOrigins(target) : set<Origin>{};
	if (owned && (transfer || holdsMovable(vt))) endChanged(to, true, transfer);
	if (!transfer) return;
	bool kept = to.size() == 1 && !to.begin()->maybe && !to.begin()->path.empty()
	         && (to.begin()->kind == K::Own || to.begin()->kind == K::Param);
	for (auto& given : givenSources_)
		for (auto& from : given) {
			bool tracked = !from.maybe && !from.path.empty() && (from.kind == K::Own || from.kind == K::Param);
			if (kept && tracked) moveOrigins(from, *to.begin());
			else endChanged({from}, false, true);
		}
	givenSources_.clear();
} // LCOV_EXCL_BR_LINE

// What was given away to anything but a store's target may be freed.
void PlnSemanticAnalyzer::endGivenSources()
{
	for (auto& given : givenSources_) endChanged(given, false, true);
	givenSources_.clear();
}

// An index as a step of a path: a constant, a computation of local variables
// and constants (the same element while none of them is written), or "[]".
string PlnSemanticAnalyzer::givenIndexStep(const json& index, string& shown)
{
	json key = foldConstExpr(index);
	if (key.value("expr-type", "") == "lit-str") {
		shown = "\"" + key["value"].get<string>() + "\"";
		return "[" + shown + "]";
	}
	if (optional<ConstVal> c = evalConst(index); c && c->kind != ConstVal::Kind::Flo) {
		shown = c->kind == ConstVal::Kind::Int ? to_string(c->i) : to_string(c->u);
		return "[" + shown + "]";
	}
	function<bool(const json&, string&)> computed = [&](const json& e, string& text) {
		string et = e.value("expr-type", "");
		if (et == "id") {
			const string& name = e["name"].get_ref<const string&>();
			text = name;
			return findVar(name) && !isGlobalName(name) && !escapedVars_.count(name);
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

// A local variable cannot take a parameter's name, so the name is the parameter.
bool PlnSemanticAnalyzer::isRetParam(const string& name) const
{
	return currentFuncDef_ && currentFuncDef_->value("ret-param", "") == name;
}

void PlnSemanticAnalyzer::noteGiven(GivenEvent::Kind kind, const json& location)
{
	if (kind == GivenEvent::Kind::Give && location.value("expr-type", "") == "id" && isRetParam(location["name"])) { // LCOV_EXCL_BR_LINE
		cerr << locPrefix(location) << PlnSaMessage::getMessage(E_RetParamGiven, location["name"].get<string>()) << endl;
		exit(1);
	}
	optional<GivenPath> p = givenPath(location);
	if (!p) return;
	given_.pending.push_back({kind, p->key, p->shown,
	                          kind == GivenEvent::Kind::Give && writtenTypeAt(location).value("guaranteed", false)}); // LCOV_EXCL_BR_LINE
	if (location.value("expr-type", "") != "id")
		if (set<Origin> origins = storageOrigins(location); !exactStorage(origins))
			noteGivenThrough(kind, origins, p->shown);
} // LCOV_EXCL_BR_LINE

// Whether a location in a local variable may hold no value, as far as the
// flow shows: '&' always holds one where it is not given away, and a borrow
// without it is NULL unless the flow shows what it was given.
bool PlnSemanticAnalyzer::mayBeEmpty(const json& location)
{
	json written = writtenTypeAt(location);
	if (written.value("guaranteed", false)) return false;
	optional<GivenPath> p = givenPath(location);
	if (!p) return false;
	auto& paths = given_.flow.paths;
	auto exact = paths.find(p->key);
	if (exact != paths.end()) return exact->second.given || exact->second.maybe;
	return written.value("type-kind", "") == "pntr" || inheritsMaybe(paths, p->key); // LCOV_EXCL_BR_LINE
}

// A value given where '&' is required: a location as the flow shows it, the
// result of a call by the '&' its declaration writes, and any other as made.
bool PlnSemanticAnalyzer::valueMayBeEmpty(const json& value)
{
	string et = value.value("expr-type", "");
	if (et == "transfer") return valueMayBeEmpty(value["value"]);
	if (et == "id" || et == "field-access" || et == "arr-index") return mayBeEmpty(value);
	if (isNullPtrLit(foldConstExpr(value))) return true;
	if (et == "cast") {
		const json& target = value["target-type"];
		if (target.value("type-kind", "") != "pntr") return false;
		return !target.value("guaranteed", false) && valueMayBeEmpty(value["src"]);
	}
	if (et == "call") {
		auto callees = findCallees(value["name"].get<string>());
		if (callees.empty()) return true;
		for (auto& c : callees)
			if (!c.def->value("_written-ret-type", json::object()).value("guaranteed", false)) return true;
		return false;
	}
	return et == "member-call" || et == "chain-call" || et == "call-ptr";
}

void PlnSemanticAnalyzer::checkGuaranteedGiven(const json& written, const json& value, const json& locNode)
{
	if (!written.is_object() || !written.value("guaranteed", false) || !given_.flow.reachable) return; // LCOV_EXCL_BR_LINE
	if (written.value("type-kind", "") == "pntr" && isNullPtrLit(foldConstExpr(value))) { // LCOV_EXCL_BR_LINE
		cerr << locPrefix(value.contains("loc") ? value : locNode) // LCOV_EXCL_BR_LINE
		     << PlnSaMessage::getMessage(E_NullToGuaranteedBorrow, typeDisplayName(written)) << endl;
		exit(1);
	}
	if (valueMayBeEmpty(value))
		warn("maybe_empty", value.contains("loc") ? value : locNode, PlnSaMessage::getMessage(W_MaybeEmptyGuarantee, // LCOV_EXCL_BR_LINE
			typeDisplayName(written)));
}

// The element of an array or dictionary as written: what is below its levels,
// and below a borrow of them.
json PlnSemanticAnalyzer::writtenLeafOf(json written)
{
	auto level = [](const json& t) { string tk = t.value("type-kind", ""); return tk == "arr" || tk == "dict"; };
	while (written.is_object()
	       && (level(written) || (written.value("type-kind", "") == "pntr" && level(written["base-type"])))) // LCOV_EXCL_BR_LINE
		written = json(written["base-type"]);
	return written;
}

// A borrow bound with '->' holds what it is given; '@&' is checked first.
void PlnSemanticAnalyzer::noteBorrowRebound(const json& target, const json& value, const json& locNode)
{
	json written = writtenTypeAt(target);
	if (written.value("type-kind", "") != "pntr") return;
	checkGuaranteedGiven(written, value, locNode);
	optional<GivenPath> p = givenPath(target);
	if (!p || !given_.flow.reachable) return; // LCOV_EXCL_BR_LINE
	eraseBelow(given_.flow.paths, p->key);
	GivenState& st = given_.flow.paths[p->key];
	st.maybe = !written.value("guaranteed", false) && valueMayBeEmpty(value);
	st.filled = !st.maybe;
}

// A writable borrow typed `to` of a location typed `from` may empty the
// elements `from` marks '&' when `to` does not mark them.
bool PlnSemanticAnalyzer::weakensGuarantee(const json& from, const json& to) const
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
void PlnSemanticAnalyzer::noteVarWritten(GivenFlow& flow, const string& name)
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

// '->>' fills the target; '->' writes into what it holds, which must be there,
// and may fill what is below it.
void PlnSemanticAnalyzer::noteStoreTarget(const json& stmt, const json& target)
{
	bool transfer = stmt.value("ownership-transfer", false);
	optional<GivenPath> p = givenPath(target);
	if (p && !transfer) checkNotGiven(p->key, target.contains("loc") ? target : stmt);
	bool maybe = transfer && stmt.contains("value") && valueMayBeEmpty(stmt["value"]); // LCOV_EXCL_BR_LINE
	if (transfer && stmt.contains("value")) checkGuaranteedGiven(writtenTypeAt(target), stmt["value"], stmt); // LCOV_EXCL_BR_LINE
	noteGiven(transfer ? GivenEvent::Kind::Fill : GivenEvent::Kind::Lend, target);
	if (maybe && !given_.pending.empty() && p && given_.pending.back().path == p->key)
		given_.pending.back().maybe = true;
}

void PlnSemanticAnalyzer::forgetGivenPaths(const string& name)
{
	eraseBelow(given_.flow.paths, name);
	given_.flow.paths.erase(name);
	eraseBelow(given_.flow.origins, name);
	given_.flow.origins.erase(name);
	eraseBelow(given_.flow.originsSince, name);
	given_.flow.originsSince.erase(name);
}

// Where `cond` is `whenTrue`, what it compares with NULL is shown filled.
void PlnSemanticAnalyzer::noteNonNull(const json& cond, bool whenTrue)
{
	string et = cond.value("expr-type", "");
	if ((et == "logical-and" && whenTrue) || (et == "logical-or" && !whenTrue)) {
		noteNonNull(cond["left"], whenTrue);
		noteNonNull(cond["right"], whenTrue);
		return;
	}
	if (et == "logical-not") return noteNonNull(cond["operand"], !whenTrue);
	if (et != "cmp" || cond["op"] != (whenTrue ? "!=" : "==")) return;
	json left = foldConstExpr(cond["left"]), right = foldConstExpr(cond["right"]);
	const json& tested = isNullPtrLit(left) ? cond["right"] : isNullPtrLit(right) ? cond["left"] : json(); // LCOV_EXCL_BR_LINE
	optional<GivenPath> p = tested.is_null() ? nullopt : givenPath(tested);
	if (!p) return;
	GivenState& st = given_.flow.paths[p->key];
	st.given = st.maybe = false;
	st.filled = true;
}

void PlnSemanticAnalyzer::applyPendingGiven()
{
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
			if (st.given) st.shown = ev.shown;
			else st.since = given_.seq;
		}
	}
	given_.pending.clear();
}

// Given on any path is given; a use is checked against the oldest fill.
void PlnSemanticAnalyzer::mergeGivenFlow(GivenFlow& into, const GivenFlow& from)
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

void PlnSemanticAnalyzer::enterGivenLoop(vector<string> steps, string forIndex)
{
	GivenLoop loop{++given_.seq, {}, {}, given_.flow};
	loop.steps = move(steps);
	loop.forIndex = move(forIndex);
	given_.loops.push_back(move(loop));
} // LCOV_EXCL_BR_LINE

// The loop's head is reached from before it and from the end of each
// iteration (or a 'continue'); it is left from its head or by a 'break'.
void PlnSemanticAnalyzer::leaveGivenLoop()
{
	GivenLoop loop = move(given_.loops.back());
	given_.loops.pop_back();
	mergeGivenFlow(loop.back, given_.flow);
	GivenFlow lastBack = loop.back;
	for (auto& name : loop.steps) noteVarWritten(loop.back, name);
	auto backFor = [&](const string& path) {
		GivenFlow f = forgetEarlierIterations(lastBack, path, loop.forIndex);
		for (auto& name : loop.steps) noteVarWritten(f, name);
		return f;
	};
	// A body usually lets what holds an emptied value be seen before it gives
	// that value again, so the earlier error is reported.
	for (auto& [path, use] : loop.exposedWhole) {
		if (!loop.back.reachable) break;
		GivenFlow back = backFor(path);
		if (auto st = metGiven(back.paths, path, true, true)) {
			cerr << locPrefix(use.loc) << PlnSaMessage::getMessage(E_GuaranteedLeftEmpty, st->shown) << endl;
			exit(1);
		}
	}
	for (auto& [path, use] : loop.exposed) {
		if (!loop.back.reachable) break;
		const json& locNode = use.loc;
		vector<string> steps = givenSteps(path);
		string prefix;
		for (size_t i = 0; i < steps.size(); i++) {
			prefix += (i ? string(1, GivenStepSep) : "") + steps[i]; // LCOV_EXCL_BR_LINE
			auto st = loop.back.paths.find(prefix);
			if (st != loop.back.paths.end() && st->second.given && !isUncertainPath(prefix)) {
				cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_UseAfterGiven, st->second.shown) << endl;
				exit(1);
			}
		}
		GivenFlow back = backFor(path);
		if (auto st = metGiven(back.paths, path, false, true)) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_GuaranteedMaybeGiven, st->shown) << endl;
			exit(1);
		}
		if (auto st = metGiven(back.paths, path, false, false))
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
	given_.flow = move(loop.entry_flow);
	mergeGivenFlow(given_.flow, loop.back);
	mergeGivenFlow(given_.flow, loop.exit);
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
		json key = foldConstExpr(e["index"]);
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
json PlnSemanticAnalyzer::sa_for_array(const json& stmt, json range)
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
	// A read-only view of a `[m][n]T` makes its rows read-only too, as a borrow does.
	auto readOnly = [](json t) {
		if (isArrLevel(t)) return withArrPermission(move(t), false);
		t["mutable"] = false;
		return t;
	};
	enterScope();
	json block = json::array();

	json arrType = range["value-type"];
	bool isDict = isDictPntr(arrType);
	bool typedIdx = stmt.contains("index-type");
	if (isDict && typedIdx) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ForDictKeyTyped) << endl;
		exit(1);
	}
	bool rangeBorrow = arrType.contains("mutable");
	string arr = "__for_" + to_string(tempVarCounter_++);
	// The range is moved into `arr` below; a length known only at run time is
	// kept by the location it names, which the copy's rows then index by.
	json runLens = bindRunLens(arr, range);
	if (isExpiringOwned(range)) {
		holdCallTemps(range);
		declareVar(arr, arrType);
		addOwnedScopeVar(arr, makeOwnedFreeStmt(arr, arrType));
	} else {
		if (holdsTempBorrow(range)) {
			cerr << locPrefix(stmt["range"]) << PlnSaMessage::getMessage(E_BorrowOfTempEscapes) << endl;
			exit(1);
		}
		// Through a read-only '@a', the range is only read.
		if (isWritableThrough(arrType) && !(elem["borrow"] && !elem["mutable"])) arrType["mutable"] = true;
		else arrType = readOnly(move(arrType));
		declareVar(arr, arrType);
		// `arr` points into the range, or where the range points.
		const json& rangeAst = stmt["range"];
		setOrigins(arr, rangeBorrow || rangeAst.value("expr-type", "") == "addr-of"
		                ? originsOf(rangeAst, &range) : storageOrigins(rangeAst));
	}
	block.push_back({{"stmt-type","var-decl"},
	                 {"vars",json::array({{{"name",arr},{"var-type",arrType},{"init",move(range)}}})}});
	for (auto& s : runLens) block.push_back(s);

	// A typed index is a conversion of a hidden int64 counter, so an index type
	// too narrow for a run-time length wraps like `int32(i)` instead of
	// looping forever, and the elements are still reached through the counter.
	string idx = typedIdx || isDict || !stmt.contains("index") ? "__for_i_" + to_string(tempVarCounter_++) : stmt["index"].get<string>();
	json saArr = {{"expr-type","id"},{"name",arr},{"var-type",arrType},{"value-type",arrType}};
	json idxPlus1 = {{"expr-type","add"},{"left",id(idx)},{"loc",loc},
	                 {"right",{{"expr-type","lit-int"},{"value","1"},{"loc",loc}}}};
	auto rtCall = [&](const string& name, json pos, json ret) {
		return json{{"expr-type","call"},{"name",name},{"func-type","c"},
		            {"args",json::array({saArr, move(pos)})},{"value-type",move(ret)}};
	};
	json step = json::array();
	if (isDict) {
		declareVar(idx, i64);
		block.push_back({{"stmt-type","var-decl"},
		                 {"vars",json::array({{{"name",idx},{"var-type",i64},{"init",rtCall("__pln_dict_next", lenLit(0), i64)}}})}});
		step.push_back({{"stmt-type","assign"},{"name",idx},{"value",rtCall("__pln_dict_next", sa_expression(idxPlus1), i64)}});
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
		step.push_back({{"stmt-type","assign"},{"name",idx},{"value",sa_expression(idxPlus1)}});
	}
	string len = "__for_len_" + to_string(tempVarCounter_++);
	json lenVal = isDict ? json{{"expr-type","field-access"},{"ptr-expr",saArr},{"offset",DictUsedOffset},{"value-type",i64}}
	                     : arrLenOf(saArr, stmt["range"]);
	declareVar(len, i64);
	block.push_back({{"stmt-type","var-decl"},
	                 {"vars",json::array({{{"name",len},{"var-type",i64},{"init",move(lenVal)}}})}});

	json cond = sa_expression({{"expr-type","cmp"},{"op","<"},{"left",id(idx)},{"right",id(len)},{"loc",loc}});

	// The values do not move, as the body cannot add a key; they are indexed as
	// an array is.
	if (isDict) {
		set<Origin> dictOrigins = arrType.contains("mutable") ? originsAt(arr) : set<Origin>{{Origin::Kind::Own, arr}};
		arr = "__for_vals_" + to_string(tempVarCounter_++);
		json data = varrData(saArr);
		arrType = data["value-type"];
		arrType["mutable"] = isWritableThrough(arrType);
		declareVar(arr, arrType);
		setOrigins(arr, move(dictOrigins));
		block.push_back({{"stmt-type","var-decl"},
		                 {"vars",json::array({{{"name",arr},{"var-type",arrType},{"init",move(data)}}})}});
		saArr = {{"expr-type","id"},{"name",arr},{"var-type",arrType},{"value-type",arrType}};
	}

	const json& elemType = isVarrPntr(arrType) ? arrType["base-type"]["base-type"] : arrType["base-type"];
	json declType = astElemTypeOf(elemType);
	if (declType.is_null()) declType = elemType;
	json heads = json::array();
	if (typedIdx) heads.push_back(forIndexHead(stmt, idx, &arrType));
	json astBody = stmt["body"];
	if (elem["borrow"]) {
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
			set<Origin> viewOrigins = originsAt(arr);
			declareVar(view, roType);
			setOrigins(view, move(viewOrigins));
			block.push_back({{"stmt-type","var-decl"},
			                 {"vars",json::array({{{"name",view},{"var-type",roType},{"init",saArr}}})}});
			for (auto& s : bindRunLens(view, saArr)) block.push_back(move(s));
		}
		// The name stays declared so the body can't declare it again.
		declareVar(elem["name"], {{"type-kind","pntr"},{"mutable",mut},{"base-type",move(declType)}});
		aliasName(astBody, elem["name"], {{"expr-type","arr-index"},{"array",id(view)},{"index",id(idx)}});
	} else {
		json init = {{"expr-type","arr-index"},{"array",id(arr)},{"index",id(idx)},{"loc",elem["loc"]}};
		heads.push_back(varDecl(elem["name"], declType, move(init), elem["loc"]));
	}

	const json& rangeAst = stmt["range"];
	bool viaAddrOf = rangeAst.value("expr-type", "") == "addr-of";
	vector<string> path;
	bool pinned = locationPath(viaAddrOf ? rangeAst["object"] : rangeAst, path);
	if (pinned) pinnedRanges_.push_back({move(path), isDict || isVarrPntr(arrType), !viaAddrOf && rangeBorrow});
	string idxName = stmt.value("index", idx);
	forIndexVars_.insert(idxName);
	// The loop reads the range's elements at the head of each iteration, so a
	// change through another borrow ends what it reads.
	const json& rangeLoc = viaAddrOf ? rangeAst["object"] : rangeAst;
	string held = "__for_held_" + to_string(tempVarCounter_++);
	setOrigins(held, isLocationExpr(rangeLoc) ? originsBelow(containerOrigins(rangeLoc), ValuesStep) : set<Origin>{});
	enterGivenLoop({idx, idxName}, idxName);
	optional<GivenPath> shownRange = isLocationExpr(rangeLoc) ? givenPath(rangeLoc, true) : nullopt;
	given_.loops.back().exposedBorrow.emplace(held, GivenLoop::BorrowUse{{stmt, allowedWarnings()},
		shownRange ? shownRange->shown : "", {}, false, true});
	json body = sa_loop_body(astBody, heads, move(step));
	leaveGivenLoop();
	given_.flow.origins.erase(held);
	given_.flow.originsSince.erase(held);
	forIndexVars_.erase(idxName);
	if (pinned) pinnedRanges_.pop_back();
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

// `for a, i in x { }`: over an array, or over a struct by its type's `iter`
// and `next`.
json PlnSemanticAnalyzer::sa_for_stmt(const json& stmt)
{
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
	string rangeKind = range.value("expr-type", "");
	bool writes = elem.value("borrow", false) && elem.value("mutable", false);
	json rangeSa = !writes ? sa_expression(range)
		: rangeKind == "field-access" ? sa_expr_field_access(range, true)
		: rangeKind == "arr-index"    ? sa_expr_arr_index(range, true)
		: sa_expression(range);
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
	             : json{{"expr-type","arr-index"},{"array",id(e)},{"index",{{"expr-type","lit-int"},{"value","0"},{"loc",loc}}}};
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
	enterGivenLoop({idx, idxName}, idxName);
	json body = sa_loop_body(astBody, heads, move(step));
	leaveGivenLoop();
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
	for (const json* t = &at["value-type"]; isArrLevel(*t); t = &(*t)["base-type"], k++) {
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

void PlnSemanticAnalyzer::sa_function(const json& funcDef, bool topLevel)
{
	// A syscall declaration is a prototype: no block to analyze, and nothing to emit.
	if (funcDef.value("func-type", "") == "syscall") return;
	// Resolved here, before the body's declarations are in scope.
	const json sig = resolveSigTypes(funcDef);

	// Save var scopes and use a fresh function scope instead
	auto savedVarScopes      = varScopes;
	auto savedCurrentFunc    = currentFunc_;
	auto savedCurrentFuncDef = currentFuncDef_;
	auto savedRetSlot        = retSlot_;
	auto savedArrayScopeVars = arrayScopeVars_;
	auto savedFuncBodyIdx    = funcBodyScopeIdx_;
	auto savedEscapedVars    = move(escapedVars_);
	auto savedForIndexVars   = move(forIndexVars_);
	auto savedPinnedRanges   = move(pinnedRanges_);
	auto savedPendingAliases = pendingAliases_;
	auto savedSymbolScope    = symbolScope_;
	auto savedBlockSymbolSeq = blockSymbolSeq_;
	auto savedPermitFunc     = move(permitFunc_);
	auto savedStaticBindings = move(staticBindings_);
	auto savedReadOnlyGlobals = move(readOnlyGlobals_);
	auto savedGiven          = move(given_);
	auto savedAllow          = move(allowStack_);
	given_ = {};
	allowStack_.clear();
	pushAllow(funcDef);
	permitFunc_ = topLevel ? funcDef["name"].get<string>() : "";
	staticBindings_ = json::array();
	readOnlyGlobals_.clear();
	escapedVars_.clear();
	forIndexVars_.clear();
	pinnedRanges_.clear();
	pendingAliases_ = 0;

	varScopes       = {{}}; // LCOV_EXCL_BR_LINE
	arrayScopeVars_ = {{}};  // scope[0] = params; no arrays expected here // LCOV_EXCL_BR_LINE

	// A named return owning a block is allocated at body entry, where an
	// initializer can't run yet. A struct is written into storage the caller
	// provides, which the function sees as a variable it does not own.
	auto isStructRet = [&](const json& t) { return isStructValue(sigType(funcDef, t)); };
	auto allocatedAtEntry = [&](const json& t) { return isOwnedBlock(sigType(funcDef, t)) && !isStructRet(t); };
	json ownedParams = json::array();
	// A variadic parameter is an array sized at run time, as a local `[n]E` is,
	// whose length arrives in a parameter of its own.
	string variadic;
	json variadicType;
	const json u64 = {{"type-kind","prim"},{"type-name","uint64"}}; // LCOV_EXCL_BR_LINE
	if (sig.contains("parameters"))
		for (auto& p : sig["parameters"]) {
			json vt = sigType(funcDef, p["var-type"]);
			if (vt.value("variadic", false)) {
				variadic = p["name"];
				variadicType = {{"type-kind","pntr"},{"run-size",true},{"base-type",vt["base-type"]}}; // LCOV_EXCL_BR_LINE
				declareVar(variadic, variadicType, &funcDef);
				declareVar("__" + variadic + "_d0", u64, &funcDef);
				continue;
			}
			if (isOwnedBlock(vt)) ownedParams.push_back(p["name"]);
			else {
				for (string seen : {p["name"].get<string>(), paramStorage(p["name"])}) {
					given_.seenAtExit.push_back(seen);
					given_.lentAtExit.push_back(seen);
				}
			}
			given_.written[p["name"]] = p["var-type"];
			bool marked = p["var-type"].value("guaranteed", false);
			bool borrow = p["var-type"].value("type-kind", "") == "pntr";
			given_.declaredMaybe[p["name"]] = {(isOwnedBlock(vt) || borrow) && !marked, true};
			bool holds = mayHoldBorrow(vt), owned = isOwnedBlock(vt);
			declareVar(p["name"], move(vt), &funcDef);
			string storage = paramStorage(p["name"]);
			// What the caller's storage holds is the caller's, filled or not.
			if (holds) setOrigins(p["name"], {{Origin::Kind::Param, storage}}); // LCOV_EXCL_BR_LINE
			if (holds && !owned) setOrigins(storage, {{Origin::Kind::Param, storage}}); // LCOV_EXCL_BR_LINE
			if (borrow) {
				GivenState& st = given_.flow.paths[storage] = {false, given_.seq};
				st.maybeBelow = st.filled = true;
			}
		}
	if (sig.contains("rets"))
		for (auto& r : sig["rets"]) {
			given_.seenAtExit.push_back(r["name"]);
			given_.written[r["name"]] = r["var-type"];
			if (r.contains("init")) checkGuaranteedGiven(r["var-type"], r["init"], funcDef);
			else requireNoGuaranteedBorrow(funcDef, r["name"], r["var-type"]);
			if (r["var-type"].value("type-kind", "") == "pntr" && !r["var-type"].value("guaranteed", false)) // LCOV_EXCL_BR_LINE
				given_.declaredMaybe[r["name"]] = {!r.contains("init") || valueMayBeEmpty(r["init"]), true}; // LCOV_EXCL_BR_LINE
			if (isStructRet(r["var-type"]) && r.contains("init")) {
				cerr << locPrefix(r["init"]) << PlnSaMessage::getMessage(E_NamedRetInitOnStruct, r["name"].get<string>()) << endl;
				exit(1);
			}
			if (!allocatedAtEntry(r["var-type"])) {
				declareVar(r["name"], sigType(funcDef, r["var-type"]), &funcDef);
			} else if (r.contains("init")) {
				cerr << locPrefix(r["init"]) << PlnSaMessage::getMessage(E_NamedRetInitOnStruct, r["name"].get<string>()) << endl;
				exit(1);
			}
		}

	if (topLevel)
		declarePermittedGlobals(permitFunc_, funcDef);

	currentFunc_ = findPlnFuncDef(funcDef);
	currentFuncDef_ = &sig;
	retSlot_.clear();
	if (sig.contains("ret-type") && isStructRet(sig["ret-type"])) {
		retSlot_ = "__ret";
		declareVar(retSlot_, sigType(funcDef, sig["ret-type"]), &funcDef);
	} else if (sig.contains("rets") && sig["rets"].size() == 1 && isStructRet(sig["rets"][0]["var-type"])) {
		retSlot_ = sig["rets"][0]["name"];
	}
	symbolScope_ = (*currentFunc_)["symbol"];
	blockSymbolSeq_ = 0;
	enterScope();  // push scope[1] = function body
	funcBodyScopeIdx_ = arrayScopeVars_.size() - 1;  // = 1
	// The caller hands an owned argument over (a copy, or a call's result), so
	// the function frees it as one of its own variables.
	// A release function's own parameter releases its contents: releasing it
	// as its type would call the release function again.
	for (auto& name : ownedParams) {
		const json& vt = *findVar(name);
		const StructDef* opaque = funcDef.value("release", false) ? opaqueDefOf(vt) : nullptr;
		json id = {{"expr-type","id"},{"name",name},{"var-type",vt},{"value-type",vt}}; // LCOV_EXCL_BR_LINE
		addOwnedScopeVar(name, opaque ? makeOwnedValueFreeStmt(asOpaqueContents(id, *opaque))
		                              : makeOwnedFreeStmt(name, vt));
	}
	// The array is the caller's, as a frame array is no one's to free; the
	// elements it owns are the function's.
	if (!variadic.empty())
		arrayScopeVars_.back().push_back({variadic, elemsFiniStmt(variadic, variadicType), false});

	const json& blk = funcDef["block"];
	enterBlockDecls(blk["body"]);

	// pre-register inner func-defs (visible only within this function)
	for (auto& f : blk.value("functions", json::array())) {
		if (f.value("export", false)) {
			cerr << locPrefix(f) << PlnSaMessage::getMessage(E_ExportInFunction, f["name"].get<string>()) << endl;
			exit(1);
		}
		preregisterFunc(f, symbolScope_);
	}

	// analyze inner func bodies -> appended to sa["functions"]
	for (auto& f : blk.value("functions", json::array()))
		sa_function(f);

	json saFunc = sig;
	// Each call is given every argument, so the definition keeps no defaults.
	if (saFunc.contains("parameters"))
		for (auto& p : saFunc["parameters"]) p.erase("init");
	saFunc.erase("ret-param");
	saFunc["name"] = (*currentFunc_)["symbol"];
	if (currentFunc_->value("export", false)) saFunc["export"] = true;
	normalizeSig(saFunc);
	if (!variadic.empty()) {
		saFunc["parameters"].back()["var-type"] = variadicType;
		saFunc["parameters"].push_back({{"name","__" + variadic + "_d0"},{"var-type",u64}}); // LCOV_EXCL_BR_LINE
	}
	// Single named return: add ret-type so codegen knows the return type
	if (!saFunc.contains("ret-type") && saFunc.contains("rets") && saFunc["rets"].size() == 1)
		saFunc["ret-type"] = saFunc["rets"][0]["var-type"];

	json body = json::array();
	if (!retSlot_.empty()) {
		const json& type = *findVar(retSlot_);
		const StructDef& def = structDefs_.at(type["base-type"]["type-name"].get<string>());
		json ebs = eightbytesJson(def, structDefs_, true);
		// Returned in registers, the struct is built in the frame first.
		if (!ebs.empty())
			body.push_back({{"stmt-type","var-decl"},{"vars",json::array({{{"name",retSlot_},{"var-type",type}, // LCOV_EXCL_BR_LINE
				{"init",{{"expr-type","frame-alloc"},{"size",def.totalSize},{"align",def.maxAlign},{"value-type",type}}}}})}}); // LCOV_EXCL_BR_LINE
		saFunc["ret-slot"] = {{"name",retSlot_},{"size",def.totalSize},{"eightbytes",move(ebs)}}; // LCOV_EXCL_BR_LINE
		// Only a named return is used before a return statement fills the slot.
		if (sig.contains("rets")) {
			json init = structInitStmt(retSlot_, type);
			if (!init.is_null()) body.push_back(move(init));
		}
	} else if (saFunc.contains("rets") && saFunc["rets"].size() >= 2) {
		for (auto& r : saFunc["rets"]) {
			if (!isStructValue(r["var-type"])) continue;
			r["slot"] = true;
			json init = structInitStmt(r["name"], r["var-type"]);
			if (!init.is_null()) body.push_back(move(init));
		}
	}
	if (sig.contains("rets")) {
		auto& bodyScopeVars = arrayScopeVars_[funcBodyScopeIdx_];
		size_t nonRetVars = bodyScopeVars.size();
		for (auto& r : sig["rets"]) {
			if (!allocatedAtEntry(r["var-type"])) continue;
			json decl = {{"stmt-type", "var-decl"},
			             {"vars", json::array({{{"name", r["name"]}, {"var-type", r["var-type"]}}})}, // LCOV_EXCL_BR_LINE
			             {"loc", r.value("loc", json::array())}}; // LCOV_EXCL_BR_LINE
			for (auto& s : sa_resolved_var_decl(decl)) body.push_back(move(s));
		}
		// The caller takes over the named returns, so they are not freed here.
		bodyScopeVars.resize(nonRetVars);
	}
	if (saFunc.contains("rets"))
		for (auto& r : saFunc["rets"]) {
			if (!r.contains("init")) continue;
			json assign = {{"stmt-type", "assign"}, {"name", r["name"]}, {"value", r["init"]},
			               {"loc", r["init"].value("loc", json::array())}}; // LCOV_EXCL_BR_LINE
			for (auto& st : sa_assign_stmt(assign)) body.push_back(move(st));
			r.erase("init");
		}
	json stmts = blk["body"];
	// The parameter a function returns itself is returned at the end too.
	if (sig.contains("ret-param") && (stmts.empty() || stmts.back().value("stmt-type", "") != "return")) { // LCOV_EXCL_BR_LINE
		json ret = {{"stmt-type", "return"}}; // LCOV_EXCL_BR_LINE
		if (funcDef.contains("loc")) ret["loc"] = funcDef["loc"]; // LCOV_EXCL_BR_LINE
		stmts.push_back(move(ret));
	}
	for (auto& s : sa_statements(stmts)) body.push_back(move(s));
	checkFilledAtExit(funcDef);
	checkRetsOrigins(funcDef);

	// Append free() for array vars in function body scope (reverse declaration order).
	// A trailing return already freed what it doesn't return.
	if (body.empty() || body.back().value("stmt-type", "") != "return") {
		json frees = collectFreeStmts(funcBodyScopeIdx_, arrayScopeVars_.size());
		for (auto& s : frees) body.push_back(s);
	}

	if (pendingAliases_)
		resolvePending(body);
	saFunc["body"] = move(body);
	saFunc.erase("block");
	if (!staticBindings_.empty())
		saFunc["globals"] = staticBindings_;

	leaveBlockDecls();
	leaveScope();
	varScopes        = savedVarScopes;
	arrayScopeVars_  = savedArrayScopeVars;
	funcBodyScopeIdx_ = savedFuncBodyIdx;
	currentFunc_     = savedCurrentFunc;
	currentFuncDef_  = savedCurrentFuncDef;
	retSlot_         = savedRetSlot;
	escapedVars_     = move(savedEscapedVars);
	forIndexVars_    = move(savedForIndexVars);
	pinnedRanges_    = move(savedPinnedRanges);
	pendingAliases_  = savedPendingAliases;
	symbolScope_     = savedSymbolScope;
	permitFunc_      = move(savedPermitFunc);
	staticBindings_  = move(savedStaticBindings);
	readOnlyGlobals_ = move(savedReadOnlyGlobals);
	blockSymbolSeq_  = savedBlockSymbolSeq;
	given_           = move(savedGiven);
	allowStack_      = move(savedAllow);

	sa["functions"].push_back(saFunc);
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_assign_stmt(const json& stmt)
{
	string name = stmt["name"];
	const json* varType = lookupVar(name, stmt, !stmt.value("ownership-transfer", false));
	if (varType == nullptr) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_UndefinedVariable, name) << endl;
		exit(1);
	}
	requireAssignable(name, stmt);
	if (isRetParam(name) && varType->value("type-kind", "") == "pntr" && !isOwnedBlock(*varType)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_RetParamRebound, name) << endl;
		exit(1);
	}
	if (!stmt.value("ownership-transfer", false)) noteVarWritten(given_.flow, name);
	json litStmt = withStrLitBytes(stmt, {{"expr-type", "id"}, {"name", name}}, *varType); // LCOV_EXCL_BR_LINE
	bool lit = isAggregateLit(litStmt["value"]) && !isUnionPntr(*varType);
	if (lit && (isVarrStorage(*varType) || isDictStorage(*varType) || assignsByFunc(*varType)))
		return sa_lit_assign_via_temp(litStmt, *varType);
	if (lit && (isStructPntr(*varType) || isArrLevel(*varType)))
		return json::array({sa_aggregate_lit_assign(litStmt, {{"expr-type", "id"}, {"name", name}}, *varType)}); // LCOV_EXCL_BR_LINE
	const PlnType* toType = registry_.fromJson(*varType);
	if (stmt.value("ownership-transfer", false))
		return sa_transfer_to_var(stmt, name, *varType, toType);
	json value = typedNull(sa_expression_for(literalConversion(stmt["value"], *varType), *varType), *varType);
	// A borrowed array variable ("mutable" on its levels) is rebound to what
	// '@x' names.
	json targetAst = {{"expr-type","id"},{"name",name}}; // LCOV_EXCL_BR_LINE
	if (isCopiedByValue(*varType) && !varType->contains("mutable")) {
		noteOrigins(targetAst, stmt["value"], &value, *varType);
		json dst = {{"expr-type","id"},{"name",name},{"var-type",*varType},{"value-type",*varType}}; // LCOV_EXCL_BR_LINE
		return json::array({makeCopyStmt(stmt, dst, value, CopyInto::Existing)}); // LCOV_EXCL_BR_LINE
	}
	if (varType->contains("arr-size") && !isOwnedVar(name))
		checkArrBorrowBinding(stmt, stmt["value"], value, *varType);
	value = convertForBinding(stmt, value, toType, registry_.toJson(toType));
	checkElemShape(stmt, value, *varType);
	checkBorrowSource(stmt, value, *varType);
	checkPtrPermission(stmt, value["value-type"], *varType);
	checkRangeBorrowBinding(stmt, stmt["value"], *varType);
	noteBorrowRebound(targetAst, stmt["value"], stmt);
	noteOrigins(targetAst, stmt["value"], &value, *varType);
	return json::array({{{"stmt-type", "assign"}, {"name", name}, {"value", value}}}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// The name an array-literal diagnostic gives the target: the variable or
// field that holds it (a row's array).
static string arrLitTargetName(const json& ast)
{
	string et = ast.value("expr-type", "");
	if (et == "field-access")
		return ast["field"].get<string>();
	if (et == "arr-index")
		return arrLitTargetName(ast["array"]);
	// A dictionary's value is reached through its pinned address.
	return ast.value("name", "");
}

// `->` with its value as strLitAsBytes gives it for the target.
json PlnSemanticAnalyzer::withStrLitBytes(const json& stmt, const json& targetAst, const json& targetType)
{
	const json& value = stmt["value"];
	string et = value.value("expr-type", "");
	if (!isAggregateLit(value) && et != "lit-str" && et != "id") return stmt;
	json type = astTypeOf(targetType);
	string tk = type.is_object() ? type.value("type-kind", "") : ""; // LCOV_EXCL_BR_LINE
	if (tk != "arr" && tk != "dict") return stmt;
	json s = stmt;
	s["value"] = strLitAsBytes(value, type, arrLitTargetName(targetAst));
	return s;
}

// `[..] -> v` is `$[]T __lit = [..]; __lit -> v;`: every element is
// evaluated before v changes, and the frame array costs no allocation. An
// empty literal is an empty frame `$[+]T`, as a sized array has elements.
// So is a literal for a value whose parts a type's '->' writes: the literal
// is a new value, made whole, and the store decides which existing parts
// '->' writes and which a `[+]T` gains.
json PlnSemanticAnalyzer::sa_lit_assign_via_temp(const json& stmt, const json& varType, json* litAddr)
{
	if (stmt.value("ownership-transfer", false)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferFromNonOwner, "->>") << endl;
		exit(1);
	}
	// LCOV_EXCL_BR_START
	json result = json::array();
	json store = stmt;
	string st = stmt["stmt-type"];
	json targetAst = st == "assign" ? json{{"expr-type", "id"}, {"name", stmt["name"]}}
	               : st == "arr-assign" ? stmt["target"]
	               : json{{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", stmt["field"]}};
	if (litAddr) {
		targetAst = pinLocation(move(targetAst), result);
		if (st == "arr-assign") store["target"] = targetAst;
		else if (st == "field-assign") store["object"] = targetAst["object"];
	}
	json loc = stmt.value("loc", json::array());
	string temp = "__lit_" + to_string(tempVarCounter_++);
	json arr = astTypeOf(varType);
	bool isDict = isDictPntr(varType);
	if (!isStructPntr(varType) && !isDict && !stmt["value"]["items"].empty()) arr["specifier"] = "raw";
	string target = arrLitTargetName(targetAst);
	json decl = {{"stmt-type","var-decl"},{"loc",loc},
		{"vars",json::array({{{"name",temp},{"lit-name",target},{"var-type",move(arr)},{"init",stmt["value"]}}})}};
	store["value"] = {{"expr-type","id"},{"name",temp},{"loc",loc}};
	enterScope();
	// std/rt allocates a dictionary, so it cannot be laid out in the frame.
	json body = sa_resolved_var_decl(decl, {isDict ? VarStorage::Heap : VarStorage::Frame});
	for (auto& st : sa_store_stmt(store)) body.push_back(move(st));
	size_t idx = arrayScopeVars_.size() - 1;
	for (auto& st : collectFreeStmts(idx, idx + 1)) body.push_back(move(st));
	leaveScope();
	result.push_back({{"stmt-type","block"},{"body",move(body)}});
	if (litAddr) *litAddr = {{"expr-type","pinned"},{"sa",sa_expression(targetAst)}};
	return result;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The variable releases what it held the way its scope exit would, which
// knows its sizes, so the value must have those same sizes.
json PlnSemanticAnalyzer::sa_transfer_to_var(const json& stmt, const string& name, const json& varType,
                                             const PlnType* toType)
{
	if (!isOwnedVar(name)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferToNonOwnedVar, name, "->>") << endl;
		exit(1);
	}
	const json& src = stmt["value"];
	if (src.value("expr-type", "") == "id" && src["name"] == name) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferToSelf, name) << endl;
		exit(1);
	}
	json value = sa_move_source(src, toType);
	noteOrigins({{"expr-type","id"},{"name",name}}, src, &value, varType); // LCOV_EXCL_BR_LINE
	json store = {{"stmt-type", "assign"}, {"name", name}, {"value", value}}; // LCOV_EXCL_BR_LINE
	// Whether the source owns what it gives is told first.
	json result = transferStmts(stmt, scopeRelease(name), move(store), value);
	checkMoveShape(stmt, value, varType, /*inherits=*/true);
	// Its block was released by the lengths it had.
	for (auto& s : inheritRunLens(name, varType, value)) result.push_back(move(s));
	checkGuaranteedGiven(given_.written.count(name) ? given_.written[name] : json::object(), src, stmt);
	given_.pending.push_back({GivenEvent::Kind::Fill, name, name});
	given_.pending.back().maybe = valueMayBeEmpty(src);
	return result;
} // LCOV_EXCL_BR_LINE

// The move of `value` into a location of type `to`; `inherits` when the
// location is a variable, which takes over lengths known only at run time.
void PlnSemanticAnalyzer::checkMoveShape(const json& locNode, const json& value, const json& to, bool inherits)
{
	const json& from = value["value-type"];
	MoveFit fit = moveShapeFit(from, to, inherits, value.value("resized", false));
	if (fit == MoveFit::Match) return;
	cerr << locPrefix(locNode) << PlnSaMessage::getMessage(fit == MoveFit::RunSize ? E_MoveRunSize : E_TransferShapeMismatch,
		typeDisplayName(to), typeDisplayName(from)) << endl;
	exit(1);
}

// The lengths known only at run time of the variable `name` taking `value` over.
json PlnSemanticAnalyzer::inheritRunLens(const string& name, const json& varType, const json& value)
{
	// LCOV_EXCL_BR_START
	json out = json::array();
	if (!hasRunSize(varType)) return out;
	json lens = valueLens(value);
	const json u64 = {{"type-kind","prim"},{"type-name","uint64"}};
	size_t k = 0;
	for (const json* t = &varType; isArrLevel(*t); t = &(*t)["base-type"], k++)
		if (t->value("run-size", false))
			out.push_back({{"stmt-type","assign"},{"name","__" + name + "_d" + to_string(k)},
			               {"value",wrapConvert(lens[k], u64)}});
	return out;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// `v ->> loc as T` stores the pointer to what v owns into loc, for C to hold.
// What loc held is no Palan owner's, so nothing frees it.
json PlnSemanticAnalyzer::sa_transfer_to_owner_view(const json& stmt, const json& target)
{
	string et = target["expr-type"];
	json loc = et == "id" ? sa_expression(target)
	         : et == "arr-index" ? sa_expr_arr_index(target, /*forWrite=*/true)
	         : sa_expr_field_access(target, /*forWrite=*/true); // LCOV_EXCL_BR_LINE
	const json& locType = loc["value-type"];
	json owned = ownedCastType(stmt, stmt["owner-view-type"]);
	if (owned.is_null() || !isPtrBorrow(locType) || !locType["mutable"].get<bool>()) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_OwnerViewTargetNeedsPtr, typeDisplayName(locType)) << endl;
		exit(1);
	}
	json value = sa_move_source(stmt["value"]);
	if (!isOwnedBlock(value["value-type"])) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferFromNonOwner, "->>") << endl;
		exit(1);
	}
	if (!copyShapeMatch(value["value-type"], owned)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferShapeMismatch,
			typeDisplayName(owned), typeDisplayName(value["value-type"])) << endl;
		exit(1);
	}
	// LCOV_EXCL_BR_START
	json result = json::array();
	value = heapStructRet(move(value), result);
	json pointer = value;
	pointer.erase("category");
	pointer["value-type"] = locType;
	json store = stmt;
	store.erase("ownership-transfer");
	store.erase("owner-view-type");
	store["value"] = {{"expr-type","pinned"},{"sa",move(pointer)}};
	for (auto& s : sa_store_stmt(store)) result.push_back(move(s));
	appendTransferSourceReset(result, stmt, value);
	return result;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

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
	enterScope();
	json body = json::array();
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
	size_t idx = arrayScopeVars_.size() - 1;
	json frees = collectFreeStmts(idx, idx + 1);
	leaveScope();
	if (!declaresTemp(body) && frees.empty())
		return body;
	for (auto& f : frees)
		body.push_back(move(f));
	return json::array({{{"stmt-type", "block"}, {"body", move(body)}}}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// The variable an expression's storage is reached from, as written.
static string astRoot(const json& ast)
{
	string et = ast.value("expr-type", "");
	if (et == "id") return ast["name"];
	if (et == "field-access") return astRoot(ast["object"]);
	if (et == "arr-index") return astRoot(ast["array"]);
	return "";
}

static bool astMentions(const json& ast, const string& name)
{
	if (ast.is_object()) {
		if (ast.value("expr-type", "") == "id" && ast["name"] == name) return true;
		for (auto& [k, v] : ast.items())
			if (astMentions(v, name)) return true;
	} else if (ast.is_array()) {
		for (auto& v : ast)
			if (astMentions(v, name)) return true;
	}
	return false;
}

json PlnSemanticAnalyzer::sa_store_stmt(const json& stmt, json* litAddr)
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
	json result = storeInto(stmt, target, litAddr);
	endChangedByStore(stmt, target);
	return result;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::storeInto(const json& stmt, const json& target, json* litAddr)
{
	string t = stmt["stmt-type"];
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
			for (auto& st : sa_store_stmt(s, litAddr)) body.push_back(move(st));
			for (auto& p : post) body.push_back(move(p));
			return body;
			// LCOV_EXCL_BR_STOP
		}
	}
	if (t == "assign")
		return sa_assign_stmt(stmt);
	if (t == "arr-assign")
		return sa_arr_assign_stmt(stmt, litAddr);
	return sa_field_assign(stmt, litAddr);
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
	if (holdsTempBorrow(saValue)) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_BorrowOfTempEscapes) << endl;
		exit(1);
	}
	// LCOV_EXCL_BR_START
	string name = "__pin_" + to_string(tempVarCounter_++);
	const json type = saValue["value-type"];
	declareVar(name, type);
	if (mayHoldBorrow(type)) setOrigins(name, originsOf(locNode, &saValue, isOwnedBlock(type)));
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
// evaluated first (`len(@d) -> d["n"]` counts without "n") and stored at the
// address the adding returns.
json PlnSemanticAnalyzer::sa_dict_store_stmt(const json& stmt, json saDict, json* litAddr)
{
	checkRangeChange(stmt, stmt["target"]["array"], RangeChange::Borrow);
	if (!isWritableThrough(saDict["value-type"])) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_WriteThroughReadOnlyPtr) << endl;
		exit(1);
	}
	const json& value = stmt["value"];
	const json elem = saDict["value-type"]["base-type"]["base-type"];
	json litStmt = withStrLitBytes(stmt, stmt["target"]["array"], elem);
	if (isAggregateLit(litStmt["value"]) && !isUnionPntr(elem) && (isStructPntr(elem) || isCopiedByValue(elem) || elem["type-kind"] == "struct"))
		return sa_lit_assign_via_temp(litStmt, elem, litAddr);
	// LCOV_EXCL_BR_START
	const json& target = stmt["target"];
	json body = json::array();
	json store = stmt;
	if (hasCall(value)) {
		json saValue = stmt.value("ownership-transfer", false) ? sa_move_source(value) : sa_expression(value);
		store["value"] = pinValue(move(saValue), value, body);
	}
	if (!stmt.value("ownership-transfer", false)) noteBorrowRebound(target, value, stmt);
	json addr = dictValueAddr(move(saDict), target["array"], target["index"], "put", stmt);
	store["target"] = {{"expr-type","arr-index"},{"array",pinValue(move(addr), target, body)},
	                   {"index",{{"expr-type","lit-int"},{"value","0"}}},{"loc",target.value("loc", json::array())}};
	for (auto& s : sa_arr_assign_stmt(store)) body.push_back(move(s));
	// The store above writes through the address, which names no key.
	noteOrigins(target, value, nullptr, elem);
	return body;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_arr_assign_stmt(const json& stmt, json* litAddr)
{
	noteStoreTarget(stmt, stmt["target"]);
	json sa_base = sa_index_base(stmt["target"]["array"], /*forWrite=*/true);
	if (isDictPntr(sa_base["value-type"]))
		return sa_dict_store_stmt(stmt, move(sa_base), litAddr);
	if (isStructPntr(sa_base["value-type"])) {
		vector<Callee> puts = subscriptCallees("->[]", sa_base["value-type"]);
		if (!puts.empty()) return json::array({sa_subscript_put_stmt(stmt, move(sa_base), puts)});
	}
	json sa_target = sa_expr_arr_index(stmt["target"], /*forWrite=*/true, move(sa_base));
	bool transfer = stmt.value("ownership-transfer", false);
	if (!isWritableThrough(sa_target["array"]["value-type"])) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_WriteThroughReadOnlyPtr) << endl;
		exit(1);
	}
	json litStmt = withStrLitBytes(stmt, stmt["target"], sa_target["value-type"]);
	bool lit = isAggregateLit(litStmt["value"]) && !isUnionPntr(sa_target["value-type"]);
	if (lit && (isVarrStorage(sa_target["value-type"]) || isDictStorage(sa_target["value-type"]) // LCOV_EXCL_BR_LINE
	    || assignsByFunc(withoutArrPermission(sa_target["value-type"])))) // LCOV_EXCL_BR_LINE
		return sa_lit_assign_via_temp(litStmt, sa_target["value-type"], litAddr);
	if (lit && (isStructPntr(sa_target["value-type"]) || isArrLevel(sa_target["value-type"]))) {
		json lit = sa_aggregate_lit_assign(litStmt, stmt["target"], sa_target["value-type"], litAddr);
		return litAddr ? lit : json::array({move(lit)}); // LCOV_EXCL_BR_LINE
	}
	if (!transfer && isCopiedByValue(sa_target["value-type"]))
		return json::array({makeCopyStmt(stmt, sa_target, // LCOV_EXCL_BR_LINE
			sa_expression(literalConversion(stmt["value"], sa_target["value-type"])), CopyInto::Existing)}); // LCOV_EXCL_BR_LINE
	if (sa_target.value("addr-only", false)) {
		// The element itself is an address computation (e.g. a struct array
		// element), not a storage slot to overwrite -- assign to its fields instead.
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_AssignToWholeStructElem) << endl;
		exit(1);
	}
	const json& targetType = sa_target["value-type"];
	// A borrowed slot never owns what it points to, so it cannot be given anything.
	if (transfer && isPtrBorrow(targetType)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferToBorrowSlot) << endl;
		exit(1);
	}
	const PlnType* toType = registry_.fromJson(targetType);
	json sa_value = transfer ? sa_move_source(stmt["value"], toType)
	                         : typedNull(sa_expression_for(literalConversion(stmt["value"], targetType), targetType), targetType); // LCOV_EXCL_BR_LINE
	sa_value = convertForBinding(stmt, sa_value, toType, registry_.toJson(toType));
	checkElemShape(stmt, sa_value, targetType);
	checkBorrowSource(stmt, sa_value, targetType);
	checkPtrPermission(stmt, sa_value["value-type"], targetType);
	checkRangeBorrowBinding(stmt, stmt["value"], targetType);
	if (!transfer) noteBorrowRebound(stmt["target"], stmt["value"], stmt);
	noteOrigins(stmt["target"], stmt["value"], &sa_value, targetType);

	json arr_assign = {{"stmt-type", "arr-assign"}, {"target", sa_target}, {"value", sa_value}}; // LCOV_EXCL_BR_LINE
	if (!transfer)
		return json::array({arr_assign}); // LCOV_EXCL_BR_LINE

	arr_assign["ownership-transfer"] = true;
	json result = transferStmts(stmt, makeOwnedValueFreeStmt(sa_target), move(arr_assign), sa_value);
	// The row's owner frees it by the row's lengths, which the new row must have.
	if (isArrLevel(targetType)) checkMoveShape(stmt, sa_value, targetType, /*inherits=*/false);
	return result;
} // LCOV_EXCL_BR_LINE

// Every value is evaluated into a temp before anything is written, so
// `[v.y, v.x] -> v[0]` swaps, and the target's address is taken once, so an
// index expression in it is evaluated once rather than once per element.
json PlnSemanticAnalyzer::sa_aggregate_lit_assign(const json& stmt, const json& targetAst, const json& targetType,
                                                   json* litAddr)
{
	if (stmt.value("ownership-transfer", false)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferFromNonOwner, "->>") << endl;
		exit(1);
	}
	bool isStruct = isStructPntr(targetType);
	const StructDef* def = nullptr;
	ArrLitShape shape;
	json values;
	if (isStruct) {
		if (!isStructStorage(targetType)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_StructLitTarget) << endl;
			exit(1);
		}
		def = &requireCompleteStruct(targetType["base-type"]["type-name"].get<string>(), stmt);
		values = sa_struct_lit(stmt["value"], *def);
	} else {
		string name = arrLitTargetName(targetAst);
		// A row reached through a borrowed array has the same type, but it is
		// the borrowed storage itself, so only the variable or field is a borrow.
		string tet = targetAst.value("expr-type", "");
		if ((tet == "id" || tet == "field-access") && isArrBorrowVar(targetType)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ArrLitTarget, name) << endl;
			exit(1);
		}
		const json& lit = stmt["value"];
		if (lit.value("expr-type", "") != "arr-lit") {
			cerr << locPrefix(lit) << PlnSaMessage::getMessage(E_DictLitContext) << endl;
			exit(1);
		}
		shape = arrLitShape(stmt, name, targetType);
		shape.writtenLeaf = writtenLeafOf(writtenTypeAt(targetAst));
		values = sa_arr_lit_values(lit, shape, name);
		checkArrLitCount(stmt, lit["items"], name, shape);
	}

	if (!litAddr)
		enterScope();
	// LCOV_EXCL_BR_START
	json body = json::array();
	auto bindTemp = [&](json init) -> string {
		string name = "__lit_" + to_string(tempVarCounter_++);
		const json type = init["value-type"];
		declareVar(name, type);
		body.push_back({{"stmt-type", "var-decl"},
		                {"vars", json::array({{{"name", name}, {"var-type", type}, {"init", move(init)}}})}});
		return name;
	};
	// A struct value is copied into a temp struct of its own, so a source
	// overlapping the target (`[q.b, q.a] -> q`) is read before any write.
	auto bindStructTemp = [&](json v) -> string {
		if (isStructRetCall(v)) {
			string name = "__lit_" + to_string(tempVarCounter_++);
			const json type = v["value-type"];
			declareVar(name, type);
			for (auto& s : declareStructRet(name, type, move(v), VarStorage::Heap)) body.push_back(move(s));
			addOwnedScopeVar(name, makeOwnedFreeStmt(name, type));
			return name;
		}
		string name = "__lit_" + to_string(tempVarCounter_++);
		json decl = {{"stmt-type", "var-decl"}, {"loc", stmt.value("loc", json::array())},
			{"vars", json::array({{{"name", name},
				{"var-type", {{"type-kind", "prim"}, {"type-name", v["value-type"]["base-type"]["type-name"]}}}}})}};
		for (auto& s : sa_struct_var_decl(decl, VarStorage::Heap)) body.push_back(s);
		const json type = *findVar(name);
		body.push_back(makeCopyStmt(stmt, {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}}, v, CopyInto::New));
		return name;
	};
	// A value bound by the type it is written to: a struct is copied, a
	// borrow kept as the pointer it is.
	auto bindLeaf = [&](json& v, bool structValue) {
		string name = structValue ? bindStructTemp(move(v)) : bindTemp(move(v));
		const json type = *findVar(name);
		v = {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}};
	};
	function<void(json&, const StructDef&)> bindStruct;
	function<void(json&, const ArrLitShape&, size_t)> bindArr = [&](json& vals, const ArrLitShape& sh, size_t depth) {
		if (isDictLitValues(vals)) {
			bindArr(vals["values"], sh, depth);
			return;
		}
		for (auto& v : vals) {
			if (depth + 1 < sh.levels.size()) bindArr(v, sh, depth + 1);
			else if (sh.structDef && !v.is_object()) bindStruct(v, *sh.structDef);
			else bindLeaf(v, sh.structDef != nullptr);
		}
	};
	bindStruct = [&](json& vals, const StructDef& d) {
		for (size_t k = 0; k < d.fields.size(); k++) {
			const FieldLayout& f = d.fields[k];
			if (f.typeKind == "prim" || f.typeKind == "raw-ptr") bindLeaf(vals[k], false);
			else if (isLitArrField(f)) bindArr(vals[k], arrLitShape(stmt, f.name, fieldValueType(f), true), 0);
			else if (vals[k].is_object()) bindLeaf(vals[k], true);
			else bindStruct(vals[k], requireCompleteStruct(fieldStructName(f), stmt));
		}
	};
	if (isStruct) bindStruct(values, *def);
	else bindArr(values, shape, 0);
	json target = {{"expr-type", "id"},
	               {"name", bindTemp(sa_expression({{"expr-type", "addr-of"}, {"mutable", true}, {"object", targetAst}}))}};
	if (isStruct) {
		json obj = {{"expr-type", "arr-index"}, {"array", target},
		            {"index", {{"expr-type", "lit-uint"}, {"value", "0"}}}};
		emitStructLitAssigns(obj, *def, values, body);
	} else {
		emitArrLitAssigns(target, shape, values, body);
	}
	if (optional<GivenPath> p = litAddr ? nullopt : givenPath(targetAst, true)) {
		vector<pair<string, bool>> through = storagePathsOf(targetAst, p->key);
		if (through.size() == 1 && !through[0].second) noteLitOrigins(through[0].first, stmt["value"], targetType);
		else if (through.empty()) noteLitOrigins(p->key, stmt["value"], targetType);
		else if (mayHoldBorrow(targetType)) storeOrigins(targetAst, p->key, originsOf(stmt["value"], nullptr, true));
	}
	// The caller's scope holds the temps and releases them.
	if (litAddr) {
		const json type = *findVar(target["name"].get<string>());
		*litAddr = {{"expr-type", "pinned"},
		            {"sa", {{"expr-type", "id"}, {"name", target["name"]}, {"var-type", type}, {"value-type", type}}}};
		return body;
	}
	size_t idx = arrayScopeVars_.size() - 1;
	for (auto& s : collectFreeStmts(idx, idx + 1)) body.push_back(s);
	// LCOV_EXCL_BR_STOP
	leaveScope();
	return {{"stmt-type", "block"}, {"body", move(body)}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::transferStmts(const json& stmt, json targetRelease, json store, const json& value)
{
	json result = json::array();
	if (isStructRetCall(value))
		store["value"] = heapStructRet(store["value"], result);
	// A computed value may read what the target holds (`f(v) ->> v`), so it is
	// evaluated before the target releases that.
	else if (value.value("category", "") == "expiring" && !isLocationExpr(value)) {
		// LCOV_EXCL_BR_START
		json type = value["value-type"];
		string name = "__pin_" + to_string(tempVarCounter_++);
		declareVar(name, type);
		result.push_back({{"stmt-type", "var-decl"},
		                  {"vars", json::array({{{"name", name}, {"var-type", type}, {"init", move(store["value"])}}})}});
		store["value"] = {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}, {"category", "expiring"}};
		// LCOV_EXCL_BR_STOP
	}
	result.push_back(move(targetRelease));
	result.push_back(move(store));
	appendTransferSourceReset(result, stmt, value);
	return result;
} // LCOV_EXCL_LINE

// A struct a call returns, given to an owner, as a heap block of its own
// declared in pre.
json PlnSemanticAnalyzer::heapStructRet(json value, json& pre)
{
	if (!isStructRetCall(value))
		return value;
	// LCOV_EXCL_BR_START
	json type = value["value-type"];
	string name = "__pin_" + to_string(tempVarCounter_++);
	declareVar(name, type);
	for (auto& s : declareStructRet(name, type, move(value), VarStorage::Heap)) pre.push_back(move(s));
	return {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}, {"category", "expiring"}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// Only an owner may give its value away, and it then holds NULL so its own free
// is a no-op: C free and the build-mgr generated __pln_free_* functions all
// accept NULL. A call result has no owner to reset.
void PlnSemanticAnalyzer::appendTransferSourceReset(json& stmts, const json& stmt, const json& saValue, const string& op)
{
	if (isExpiringOwned(saValue))
		return;
	if (saValue.value("category", "") == "opaque-convert" || saValue.value("category", "") == "resized") {
		json converted = stmt;
		converted["value"] = stmt["value"]["src"];
		appendTransferSourceReset(stmts, converted, saValue["src"], op);
		return;
	}
	// A pointer viewed as an owner is no Palan owner to reset.
	if (saValue.value("category", "") == "owner-view") {
		if (saValue.value("read-only", false)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_MoveFromReadOnlyView, op) << endl;
			exit(1);
		}
		return;
	}
	const json& src = stmt["value"];
	checkRangeChange(stmt, src, RangeChange::Give);
	if (isLocationExpr(src)) givenSources_.push_back(storageOrigins(src));
	string et = src.value("expr-type", "");
	auto nullOf = [](const json& vt) -> json {
		return {{"expr-type","lit-int"},{"value","0"},{"value-type",vt}}; // LCOV_EXCL_BR_LINE
	}; // LCOV_EXCL_BR_LINE
	if (et == "id" && saValue.value("category", "") == "owned") {
		stmts.push_back({{"stmt-type", "assign"}, {"name", saValue["name"]}, // LCOV_EXCL_BR_LINE
		                 {"value", nullOf(saValue["value-type"])}});
		noteGiven(GivenEvent::Kind::Give, src);
		return;
	}
	if (et == "field-access" || et == "arr-index") {
		json loc = et == "field-access" ? sa_expr_field_access(src, /*forWrite=*/true)
		                                : sa_expr_arr_index(src, /*forWrite=*/true);
		if (!loc.value("addr-only", false) && isCopiedByValue(loc["value-type"])) {
			// A union given its contents away is its first variant, so no
			// variant is left with NULL contents.
			if (et == "field-access") {
				FieldChain chain = resolveObjectChain(src["object"], /*forWrite=*/true);
				if (structDefs_.at(chain.structName).isTagged) {
					recordAllocShape(chain.structName);
					stmts.push_back({{"stmt-type", "expr"}, {"body", allocHelperCall(structShape(chain.structName), // LCOV_EXCL_BR_LINE
						"init", json::array({unionAddr(chain)}))}});
					return;
				}
			}
			if (et == "arr-index") {
				if (!isWritableThrough(loc["array"]["value-type"])) {
					cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_WriteThroughReadOnlyPtr) << endl;
					exit(1);
				}
				stmts.push_back({{"stmt-type", "arr-assign"}, {"target", loc}, // LCOV_EXCL_BR_LINE
				                 {"value", nullOf(loc["value-type"])}});
			} else {
				json reset = {{"stmt-type", "field-assign"}, {"offset", loc["offset"]},
				              {"value-type", loc["value-type"]}, {"value", nullOf(loc["value-type"])}}; // LCOV_EXCL_BR_LINE
				if (loc.contains("var")) reset["var"] = loc["var"];
				else reset["ptr-expr"] = loc["ptr-expr"];
				stmts.push_back(move(reset));
			}
			noteGiven(GivenEvent::Kind::Give, src);
			return;
		}
	}
	cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferFromNonOwner, op) << endl;
	exit(1);
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_move_source(const json& ast, const PlnType* expectedType)
{
	if (ast.value("expr-type", "") == "cast") return sa_expr_cast(ast, true);
	return sa_expression(ast, expectedType);
}

// A length known only at run time is read where the array keeps it: a cast
// or a temp holding the array keeps it as "lens", a variable in its own.
json PlnSemanticAnalyzer::valueLens(const json& value)
{
	// LCOV_EXCL_BR_START
	if (value.contains("lens")) return value["lens"];
	const json& vt = value["value-type"];
	const json& at = value.value("expr-type", "") == "addr-of" ? value["object"] : value;
	json lens = json::array();
	const json* t = &vt;
	// A `[+]T`'s rows have constant lengths.
	if (isVarrPntr(vt)) {
		lens.push_back(varrLen(value));
		t = &vt["base-type"]["base-type"];
	}
	for (size_t k = 0; isArrLevel(*t); t = &(*t)["base-type"], k++) {
		if (t->contains("arr-size")) {
			lens.push_back(lenLit((*t)["arr-size"].get<int64_t>()));
		} else {
			auto [root, depth] = arrRoot(at);
			lens.push_back(runtimeLen(*root, depth + k));
		}
	}
	return lens;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::giveValue(const json& srcAst, const json& locNode, const string& op, json& body, json& reset)
{
	// The location is read again to reset it; its calls run once.
	json src = isLocationExpr(srcAst) && hasCall(srcAst) ? pinLocation(srcAst, body) : srcAst;
	json saValue = sa_move_source(src);
	if (!isOwnedBlock(saValue["value-type"])) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_TransferFromNonOwner, op) << endl;
		exit(1);
	}
	if (isExpiringOwned(saValue))
		return saValue;
	// LCOV_EXCL_BR_START
	json owner = {{"value", src}, {"loc", locNode.value("loc", json::array())}};
	json given = pinValue(saValue, src, body)["sa"];
	appendTransferSourceReset(reset, owner, saValue, op);
	given["category"] = "expiring";
	return given;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// A borrow the function returns, or a struct holding one, cannot point into
// what ends with the function or before it: its own storage, a temporary, or
// what is freed. Some of them is a warning. An owned block returned is a copy
// (copyReturnBlock) unless it holds borrows.
void PlnSemanticAnalyzer::checkReturnedOrigins(const json& stmt, const json& valueAst, const json* saValue,
                                               const json& retType)
{
	using K = Origin::Kind;
	bool copied = isOwnedBlock(retType);
	if (copied ? !mayHoldBorrow(retType) : retType.value("type-kind", "") != "pntr") return; // LCOV_EXCL_BR_LINE
	set<Origin> origins = originsOf(valueAst, saValue, copied);
	auto ends = [](const Origin& o) {
		return o.kind == K::Own || o.kind == K::Temp || o.kind == K::Freed || o.kind == K::Changed;
	};
	auto ended = find_if(origins.begin(), origins.end(), ends);
	if (ended == origins.end()) return;
	string var = ended->path.empty() ? "" : pathVar(ended->path);
	optional<GivenPath> p = givenPath(valueAst, true);
	string shown = p ? p->shown : "the returned value";
	if (all_of(origins.begin(), origins.end(), [&](const Origin& o) { return ends(o) && !o.maybe; })) {
		if (valueAst.value("expr-type", "") == "id" && isFrameVar(valueAst["name"])) { // LCOV_EXCL_BR_LINE
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ReturnFrameArr, valueAst["name"].get<string>()) << endl;
			exit(1);
		}
		cerr << locPrefix(stmt) << (ended->kind == K::Own ? PlnSaMessage::getMessage(E_ReturnOwnBorrow, var) // LCOV_EXCL_BR_LINE
		                          : ended->kind == K::Temp ? PlnSaMessage::getMessage(E_BorrowOfTempEscapes) // LCOV_EXCL_BR_LINE
		                          : ended->kind == K::Changed ? PlnSaMessage::getMessage(E_UseAfterChanged, shown, var) // LCOV_EXCL_BR_LINE
		                          : PlnSaMessage::getMessage(E_UseAfterFreed, shown, var)) << endl; // LCOV_EXCL_BR_LINE
		exit(1);
	}
	bool changed = any_of(origins.begin(), origins.end(), [](const Origin& o) { return o.kind == K::Changed; });
	warn("maybe_freed", stmt, PlnSaMessage::getMessage(changed ? W_MaybeChanged : W_MaybeFreed, shown, var)); // LCOV_EXCL_BR_LINE
}

// Named return values are seen by the caller as they are when the function returns.
void PlnSemanticAnalyzer::checkRetsOrigins(const json& locNode)
{
	if (!given_.flow.reachable || !currentFunc_) return;
	for (auto& r : currentFunc_->value("rets", json::array())) {
		const string& name = r["name"].get_ref<const string&>();
		if (const json* vt = findVar(name))
			checkReturnedOrigins(locNode, {{"expr-type", "id"}, {"name", name}}, nullptr, *vt); // LCOV_EXCL_BR_LINE
	}
}

json PlnSemanticAnalyzer::sa_return_stmt(const json& stmt)
{
	if (currentFunc_ == nullptr) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ReturnOutsideFunction) << endl;
		exit(1);
	}
	bool hasRets   = currentFunc_->contains("rets");
	bool hasRetType = currentFunc_->contains("ret-type");
	bool hasValues = stmt.contains("values");

	if (hasRets) {
		// Named return values: bare return only
		if (hasValues) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_NamedRetBareReturn) << endl;
			exit(1);
		}
		return {{"stmt-type", "return"}}; // LCOV_EXCL_BR_LINE
	}
	if (hasRetType) {
		// Single return value: exactly one expression required
		if (!hasValues || stmt["values"].size() != 1) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_SingleRetOneExpr) << endl;
			exit(1);
		}
		const json& retType = (*currentFunc_)["ret-type"];
		const PlnType* toType = registry_.fromJson(retType);
		const json& valueAst = stmt["values"][0];
		json value = valueAst.value("expr-type", "") == "cast" && isArrLevel(retType) ? sa_move_source(valueAst)
		           : typedNull(sa_expression_for(literalConversion(valueAst, retType), retType), retType); // LCOV_EXCL_BR_LINE
		// A borrow is returned as a copy (copyReturnBlock), which checks its shape.
		if (isOwnedBlock(retType) && isPtrBorrow(value["value-type"]))
			return {{"stmt-type", "return"}, {"values", json::array({value})}}; // LCOV_EXCL_BR_LINE
		// The type registry ignores sizes, and an owned array variable is
		// returned without a copy that would check them.
		if (isArrLevel(retType) && isOwnedBlock(retType)) {
			// An owned variable is moved out; anything else is copied (copyReturnBlock).
			bool moved = value.value("category", "") == "resized"
				|| (valueAst.value("expr-type", "") == "id" && isOwnedVar(valueAst["name"]));
			if (moved) {
				checkMoveShape(stmt, value, retType, /*inherits=*/false);
			} else if (!copySourceMatch(value["value-type"], retType)) {
				cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_CopyShapeMismatch,
					typeDisplayName(retType), typeDisplayName(value["value-type"])) << endl;
				exit(1);
			}
			return {{"stmt-type", "return"}, {"values", json::array({value})}}; // LCOV_EXCL_BR_LINE
		}
		json analyzed = value;
		value = convertForBinding(stmt, value, toType, registry_.toJson(toType));
		checkElemShape(stmt, value, (*currentFunc_)["ret-type"]);
		checkBorrowSource(stmt, value, (*currentFunc_)["ret-type"]);
		checkPtrPermission(stmt, value["value-type"], (*currentFunc_)["ret-type"]);
		checkReturnedOrigins(stmt, valueAst, &analyzed, retType);
		return {{"stmt-type", "return"}, {"values", json::array({value})}}; // LCOV_EXCL_BR_LINE
	}
	// Void function: bare return only
	if (hasValues) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_VoidBareReturn) << endl;
		exit(1);
	}
	return {{"stmt-type", "return"}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// Moves ret's single value into a fresh temp var; returns that var's decl and
// rewrites ret to return the temp.
json PlnSemanticAnalyzer::bindReturnValueToTemp(const json& stmt, json& ret)
{
	json& value = ret["values"][0];
	json type = value.contains("value-type") ? value["value-type"] : (*currentFunc_)["ret-type"];
	string name = "__ret_" + to_string(tempVarCounter_++);
	declareVar(name, type, &stmt);
	json decl = {
		{"stmt-type", "var-decl"},
		{"vars", json::array({{{"name", name}, {"var-type", type}, {"init", value}}})} // LCOV_EXCL_BR_LINE
	}; // LCOV_EXCL_BR_LINE
	value = {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}}; // LCOV_EXCL_BR_LINE
	return decl;
} // LCOV_EXCL_BR_LINE

// `return [..];` from a function returning a block becomes
// `T __ret_N = [..]; return __ret_N;`, so the literal goes through the
// variable's initializer and the return through the path of a returned
// variable. The declared type is the resolved one, not the normalized
// ret-type, which is the block's storage pointer.
json PlnSemanticAnalyzer::bindReturnLit(json& stmt)
{
	if (currentFunc_->contains("rets") || !currentFunc_->contains("ret-type")
			|| !isOwnedBlock((*currentFunc_)["ret-type"]) || !stmt.contains("values") || stmt["values"].size() != 1
			|| !isAggregateLit(stmt["values"][0]) || isUnionPntr((*currentFunc_)["ret-type"]))
		return json::array();
	if (!retSlot_.empty()) {
		// LCOV_EXCL_BR_START
		json& value = stmt["values"][0];
		const json& type = *findVar(retSlot_);
		const StructDef& def = structDefs_.at(type["base-type"]["type-name"].get<string>());
		json out = json::array();
		json init = structInitStmt(retSlot_, type);
		if (!init.is_null()) out.push_back(move(init));
		emitStructLitAssigns({{"expr-type", "id"}, {"name", retSlot_}}, def, sa_struct_lit(value, def), out);
		value = {{"expr-type", "id"}, {"name", retSlot_}, {"loc", value.value("loc", stmt.value("loc", json::array()))}};
		return out;
		// LCOV_EXCL_BR_STOP
	}
	string name = "__ret_" + to_string(tempVarCounter_++);
	json& value = stmt["values"][0];
	const json loc = stmt.value("loc", json::array());
	json var = {{"name", name}, {"var-type", (*currentFuncDef_)["ret-type"]}, {"init", value}}; // LCOV_EXCL_BR_LINE
	const json& retType = (*currentFunc_)["ret-type"];
	if (!isStructStorage(retType)) var["lit-name"] = typeDisplayName(retType);
	json decl = {{"stmt-type", "var-decl"}, {"loc", loc}, {"vars", json::array({move(var)})}}; // LCOV_EXCL_BR_LINE
	value = {{"expr-type", "id"}, {"name", name}, {"loc", value.value("loc", loc)}}; // LCOV_EXCL_BR_LINE
	return sa_resolved_var_decl(decl);
} // LCOV_EXCL_BR_LINE

// Writes ret's struct into the return slot and leaves ret bare. `returned`
// names a variable whose contents move there, so only its block is freed.
json PlnSemanticAnalyzer::returnIntoSlot(const json& stmt, json& ret, const string& returned)
{
	// LCOV_EXCL_BR_START
	json value = move(ret["values"][0]);
	ret.erase("values");
	const json& type = *findVar(retSlot_);
	json slot = {{"expr-type", "id"}, {"name", retSlot_}, {"var-type", type}, {"value-type", type}};
	if (value.value("expr-type", "") == "id" && value["name"] == retSlot_)
		return json::array();
	if (isStructRetCall(value))
		return bindStructRet(move(value), move(slot));
	json out = json::array();
	if (!returned.empty()) {
		const StructDef& def = structDefs_.at(type["base-type"]["type-name"].get<string>());
		json uint64_type = {{"type-kind", "prim"}, {"type-name", "uint64"}};
		json size = {{"expr-type", "lit-uint"}, {"value", to_string(def.totalSize)}, {"value-type", uint64_type}};
		out.push_back({{"stmt-type", "expr"}, {"body", {{"expr-type", "call"}, {"name", "memcpy"}, {"func-type", "c"},
			{"args", json::array({slot, value, size})}}}});
		if (isOwnedVar(returned)) out.push_back(makeFreeStmt(returned, value["value-type"]));
		return out;
	}
	json init = structInitStmt(retSlot_, type);
	if (!init.is_null()) out.push_back(move(init));
	out.push_back(makeCopyStmt(stmt, slot, value, CopyInto::New));
	return out;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// A returned block is freed by the caller, so one the function doesn't own
// (a borrow, a field, an element, a `$` variable) is returned as a copy. The copy is made after sa_return_stmt so a wrong value is still
// reported as a return error.
json PlnSemanticAnalyzer::copyReturnBlock(const json& stmt, json& ret)
{
	if (!ret.contains("values") || !isOwnedBlock((*currentFunc_)["ret-type"]))
		return json::array();
	json& value = ret["values"][0];
	if (!value.contains("value-type") || isExpiringOwned(value)
			|| !(isStructPntr(value["value-type"]) || isVarrPntr(value["value-type"])
			     || isDictPntr(value["value-type"]) || isArrLevel(value["value-type"])))
		return json::array();
	string name = "__ret_" + to_string(tempVarCounter_++);
	json decl = {{"stmt-type", "var-decl"}, {"loc", stmt.value("loc", json::array())}, // LCOV_EXCL_BR_LINE
		{"vars", json::array({{{"name", name}, {"var-type", (*currentFuncDef_)["ret-type"]}}})}}; // LCOV_EXCL_BR_LINE
	json result = sa_resolved_var_decl(decl);
	removeFromArrayScope(name);
	const json type = *findVar(name);
	json dst = {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}}; // LCOV_EXCL_BR_LINE
	result.push_back(makeCopyStmt(stmt, dst, value, CopyInto::New));
	value = dst;
	return result;
} // LCOV_EXCL_BR_LINE

// A variable whose declared type differs from its return value's receives it
// through a temp and is declared as `T x = temp;`, so it follows the same
// conversion rules as a single-value declaration.
json PlnSemanticAnalyzer::sa_tapple_decl(const json& stmt)
{
	json stmt2 = stmt;
	vector<VarStorage> storage;
	for (auto& v : stmt2["vars"]) {
		// A variable without a type is a temp taking the return value's.
		if (!v.contains("var-type")) {
			storage.push_back(VarStorage::Heap);
			continue;
		}
		storage.push_back(takeVarStorage(v["var-type"]));
		v["var-type"] = resolveKnownType(stmt2, v["var-type"]);
	}
	return sa_resolved_tapple_decl(stmt2, storage);
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_resolved_tapple_decl(const json& stmt, const vector<VarStorage>& storages)
{
	json callExpr = tappleCallExpr(stmt);
	checkMultiRetCall(stmt, callExpr, stmt["vars"].size());
	callExpr["multi-ret"] = stmt["vars"].size();
	json saCall = sa_expr_maybe_void(callExpr);
	const json rets = saCall["value-types"];

	json vars = json::array();
	json pre = json::array();
	json convDecls = json::array();
	vector<VarStorage> convStorage;
	// A returned struct is written into storage declared ahead of the call.
	auto structDest = [&](const string& name, const json& type, VarStorage storage) {
		// LCOV_EXCL_BR_START
		const StructDef& def = structDefs_.at(type["base-type"]["type-name"].get<string>());
		json post = json::array();
		json init = placeAggregateVar(stmt, name, type, structAllocExpr(def.name, false), makeOwnedFreeStmt(name, type),
		                              storage, def.totalSize, def.maxAlign, post, structShape(def.name));
		pre.push_back({{"stmt-type", "var-decl"}, {"vars", json::array({{{"name", name}, {"var-type", type}, {"init", move(init)}}})}});
		vars.push_back({{"ret-dest", {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}}}});
		// LCOV_EXCL_BR_STOP
	}; // LCOV_EXCL_BR_LINE
	// What a returned borrow, or struct holding one, points into.
	auto noteResult = [&](const string& name, const json& type) {
		if (mayHoldBorrow(type)) setOrigins(name, resultOrigins(saCall, isOwnedBlock(type)));
	};
	for (size_t i = 0; i < stmt["vars"].size(); i++) {
		const json& v = stmt["vars"][i];
		const json& retType = rets[i];
		json varType = v.value("var-type", retType);
		VarStorage storage = storages[i];
		string name = v["var-name"];
		// A frame variable can't take a returned array block over, so it is
		// declared from the temp, which moves the block's contents into the
		// frame and frees the block.
		bool movesIntoFrame = storage == VarStorage::Frame && isOwnedBlock(retType) && !isStructValue(retType);
		// A length known only at run time is no signature's, so such an array
		// copies from the returned one.
		json declared = !v.contains("var-type") ? retType
		              : varType.value("type-kind","") == "arr" || isDictAstType(varType) ? takeOverType(stmt, varType)
		              : sigType(stmt, varType);
		if (isStructValue(retType) && declared == retType) {
			declareVar(name, retType);
			noteResult(name, retType);
			structDest(name, retType, storage);
			continue;
		}
		if (storage == VarStorage::Frame || declared != retType) {
			string temp = "__tap_" + to_string(tempVarCounter_++);
			json init = {{"expr-type", "id"}, {"name", temp}, {"loc", stmt["loc"]}}; // LCOV_EXCL_BR_LINE
			if (movesIntoFrame)
				init = {{"expr-type", "pinned"}, {"loc", stmt["loc"]}, {"sa", {{"expr-type", "id"}, {"name", temp}, // LCOV_EXCL_BR_LINE
					{"var-type", retType}, {"value-type", retType}, {"category", "expiring"}}}}; // LCOV_EXCL_BR_LINE
			convDecls.push_back({{"stmt-type", "var-decl"}, {"loc", stmt["loc"]}, // LCOV_EXCL_BR_LINE
				{"vars", json::array({{{"name", name}, {"var-type", varType}, {"init", move(init)}}})}}); // LCOV_EXCL_BR_LINE
			convStorage.push_back(storage);
			name = temp;
		}
		declareVar(name, retType);
		noteResult(name, retType);
		if (isStructValue(retType)) {
			structDest(name, retType, VarStorage::Heap);
			continue;
		}
		// A returned block is owned by the caller.
		if (isOwnedBlock(retType) && !movesIntoFrame)
			addOwnedScopeVar(name, makeOwnedFreeStmt(name, retType));
		vars.push_back({{"var-name", name}, {"var-type", retType}}); // LCOV_EXCL_BR_LINE
	} // LCOV_EXCL_LINE -- only exception cleanup is attributed here

	json result = pre;
	result.push_back({{"stmt-type", "tapple-decl"}, {"vars", vars}, {"value", saCall}}); // LCOV_EXCL_BR_LINE
	for (size_t i = 0; i < convDecls.size(); i++)
		for (auto& s : sa_resolved_var_decl(convDecls[i], {convStorage[i]}))
			result.push_back(s);
	return result;
} // LCOV_EXCL_BR_LINE

// All return values are received into temps first, then assigned left to
// right through the single-target assignment paths, so `f() -> (i, arr[i])`
// indexes with the new i. The block limits the temps to this statement and
// releases a returned struct once it has been copied into its target.
json PlnSemanticAnalyzer::sa_tapple_assign(const json& stmt)
{
	const json& targets = stmt["targets"];
	json callExpr = tappleCallExpr(stmt);
	checkMultiRetCall(stmt, callExpr, targets.size());

	json decl = {{"stmt-type", "tapple-decl"}, {"vars", json::array()}, {"value", callExpr},
	             {"loc", stmt["loc"]}}; // LCOV_EXCL_BR_LINE
	vector<string> temps;
	for (size_t i = 0; i < targets.size(); i++) {
		temps.push_back("__tap_" + to_string(tempVarCounter_++));
		decl["vars"].push_back({{"var-name", temps.back()}}); // LCOV_EXCL_BR_LINE
	}
	json body = json::array({decl}); // LCOV_EXCL_BR_LINE

	for (size_t i = 0; i < targets.size(); i++) {
		const json& t = targets[i];
		json value = {{"expr-type", "id"}, {"name", temps[i]}, {"loc", t["loc"]}}; // LCOV_EXCL_BR_LINE
		string et = t["expr-type"];
		if (et == "id")
			body.push_back({{"stmt-type", "assign"}, {"name", t["name"]}, {"value", value}, {"loc", t["loc"]}}); // LCOV_EXCL_BR_LINE
		else if (et == "arr-index")
			body.push_back({{"stmt-type", "arr-assign"}, {"target", t}, {"value", value}, {"loc", t["loc"]}}); // LCOV_EXCL_BR_LINE
		else
			body.push_back({{"stmt-type", "field-assign"}, {"object", t["object"]}, // LCOV_EXCL_BR_LINE
			                {"field", t["field"]}, {"value", value}, {"loc", t["loc"]}});
	}
	return sa_block({{"stmt-type", "block"}, {"body", body}}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// A store to a variant makes the union that variant. The value is evaluated
// first when it reads the union's variable, as making it another variant
// releases what it held; a value reached through another pointer is not
// followed.
json PlnSemanticAnalyzer::sa_variant_assign(const json& stmt, const FieldChain& chain, json* litAddr)
{
	bool transfer = stmt.value("ownership-transfer", false);
	const FieldLayout& fld = findFieldOrExit(chain.structName, stmt["field"].get<string>(), stmt, true);
	json fieldType = fieldValueType(fld);
	const json& value = stmt["value"];
	json litStmt = withStrLitBytes(stmt, {{"expr-type", "field-access"}, {"field", fld.name}}, fieldType); // LCOV_EXCL_BR_LINE
	if (isAggregateLit(litStmt["value"]))
		return sa_lit_assign_via_temp(litStmt, fieldType, litAddr);
	// LCOV_EXCL_BR_START
	json body = json::array(), post = json::array();
	json s = stmt;
	string root = astRoot(stmt["object"]);
	if (root.empty() || astMentions(value, root))
		takeValueFirst(s, fieldType, fld.typeKind == "raw-ptr", body, post);
	const StructDef& def = structDefs_.at(chain.structName);
	recordAllocShape(chain.structName);
	json args = json::array({unionAddr(chain), variantTag(def, fld.name),
		{{"expr-type","lit-int"},{"value",transfer ? "0" : "1"},{"value-type",{{"type-kind","prim"},{"type-name","bool"}}}}});
	body.push_back({{"stmt-type","expr"},{"body",allocHelperCall(structShape(chain.structName), "become", move(args))}});
	for (auto& st : sa_field_store(s, chain, fld, litAddr)) body.push_back(move(st));
	for (auto& p : post) body.push_back(move(p));
	return body;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// s's value evaluated into body as a temp it is replaced by: a copy, which post
// releases, or what '->>' gives, its owner reset.
void PlnSemanticAnalyzer::takeValueFirst(json& s, const json& toType, bool borrows, json& body, json& post)
{
	// LCOV_EXCL_BR_START
	const json value = s["value"];
	if (s.value("ownership-transfer", false)) {
		json reset = json::array();
		json given = giveValue(value, s, "->>", body, reset);
		for (auto& r : reset) body.push_back(move(r));
		s["value"] = {{"expr-type","pinned"},{"sa",move(given)}};
		return;
	}
	json saValue = sa_expression_for(literalConversion(value, toType), toType);
	s["value"] = !borrows && isCopiedByValue(toType) && !isExpiringOwned(saValue)
		? snapshotCopy(saValue, value, body, post) : pinValue(move(saValue), value, body);
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_field_assign(const json& stmt, json* litAddr)
{
	json target = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", stmt["field"]}}; // LCOV_EXCL_BR_LINE
	if (stmt["object"].contains("loc")) target["loc"] = stmt["object"]["loc"];
	noteStoreTarget(stmt, target);
	FieldChain chain = resolveObjectChain(stmt["object"], /*forWrite=*/true);
	if (structDefs_.at(chain.structName).isTagged)
		return sa_variant_assign(stmt, chain, litAddr);
	const FieldLayout& fld = findFieldOrExit(chain.structName, stmt["field"].get<string>(), stmt, true);
	return sa_field_store(stmt, chain, fld, litAddr);
}

json PlnSemanticAnalyzer::sa_field_store(const json& stmt, const FieldChain& chain, const FieldLayout& field,
                                         json* litAddr)
{
	string fn = stmt["field"].get<string>();
	const FieldLayout* it = &field;
	bool transfer = stmt.value("ownership-transfer", false);
	if (transfer && it->typeKind != "owned") {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferToNonOwnedField, fn) << endl;
		exit(1);
	}
	json fieldType = fieldValueType(*it);
	json litStmt = withStrLitBytes(stmt, {{"expr-type", "field-access"}, {"field", fn}}, fieldType); // LCOV_EXCL_BR_LINE
	bool lit = isAggregateLit(litStmt["value"]) && !isUnionPntr(fieldType);
	if (lit && !transfer
	    && (isVarrStorage(fieldType) || isDictStorage(fieldType) || assignsByFunc(withoutArrPermission(fieldType))))
		return sa_lit_assign_via_temp(litStmt, fieldType, litAddr);
	if (lit && (isStructPntr(fieldType) || isArrLevel(fieldType))) {
		json fieldAst = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", fn}}; // LCOV_EXCL_BR_LINE
		json lit = sa_aggregate_lit_assign(litStmt, fieldAst, fieldType, litAddr);
		return litAddr ? lit : json::array({move(lit)}); // LCOV_EXCL_BR_LINE
	}
	const PlnType* toType = registry_.fromJson(fieldType);
	json value = transfer ? sa_move_source(stmt["value"], toType)
	                      : typedNull(sa_expression_for(literalConversion(stmt["value"], fieldType), fieldType), fieldType); // LCOV_EXCL_BR_LINE
	if (!transfer && it->typeKind != "raw-ptr" && isCopiedByValue(fieldType))
		return json::array({makeCopyStmt(stmt, makeFieldAccess(chain, *it), value, CopyInto::Existing)}); // LCOV_EXCL_BR_LINE
	if (it->typeKind == "raw-ptr" && fieldType.contains("arr-size"))
		checkArrBorrowBinding(stmt, stmt["value"], value, fieldType);
	value = convertForBinding(stmt, value, toType, fieldType);
	checkElemShape(stmt, value, fieldType);
	checkBorrowSource(stmt, value, fieldType);
	checkPtrPermission(stmt, value["value-type"], fieldType);
	checkRangeBorrowBinding(stmt, stmt["value"], fieldType);
	json fieldAst = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", fn}}; // LCOV_EXCL_BR_LINE
	if (!transfer) noteBorrowRebound(fieldAst, stmt["value"], stmt);
	noteOrigins(fieldAst, stmt["value"], &value, fieldType);
	if (!transfer)
		return json::array({makeFieldAssign(chain, *it, move(value))}); // LCOV_EXCL_BR_LINE
	// The field owns what it held, so '->>' releases that before taking over.
	json result = transferStmts(stmt, makeOwnedValueFreeStmt(makeFieldAccess(chain, *it)),
	                            makeFieldAssign(chain, *it, value), value);
	if (isArrLevel(fieldType)) checkMoveShape(stmt, value, fieldType, /*inherits=*/false);
	return result;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::makeFieldAssign(const FieldChain& chain, const FieldLayout& field, json value)
{
	// LCOV_EXCL_BR_START
	int off = chain.offset + field.offset;
	json fieldType = fieldValueType(field);
	if (field.bitWidth) checkBitFieldLiteral(field, value);
	json out = !chain.isPointerBased
		? json{{"stmt-type","field-assign"},{"var",chain.varName}}
		: json{{"stmt-type","field-assign"},{"ptr-expr",chain.ptrExpr}};
	out["offset"] = off;
	out["value-type"] = move(fieldType);
	out["value"] = move(value);
	if (field.bitWidth) out["bits"] = {{"shift", field.bitShift}, {"width", field.bitWidth}};
	return out;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE
