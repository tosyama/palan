/// Palan Semantic Analyzer — statements, blocks, functions and returns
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
		json resolved = qualifiedNames_ && !isTypeDecl(rawStmt["stmt-type"])
		              ? resolveQualifiedNames(rawStmt) : json();
		const json& stmt = resolved.is_null() ? rawStmt : resolved;
		auto allow = safety_.allowing(stmt);
		string t = stmt["stmt-type"];
		if      (t == "import")   sa_import(stmt);
		else if (t == "cinclude") sa_cinclude(stmt);
		else if (t == "expr" && chainsFromStore(stmt["body"])) { for (auto& s : sa_store_scope(stmt)) result.push_back(s); }
		else if (t == "expr")     result.push_back(sa_expression_stmt(stmt));
		else if (t == "var-decl" && stmt.value("global", false)) sa_global_decl(stmt);
		else if (t == "var-decl") { for (auto& s : sa_var_decl(stmt)) result.push_back(s); }
		else if (t == "global-permit") sa_global_permit(stmt);
		else if (isStoreStmt(stmt)) { for (auto& s : sa_store_scope(stmt)) result.push_back(s); }
		else if (t == "step") { for (auto& s : sa_step_stmt(stmt)) result.push_back(s); }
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
					safety_.checkReturnedOrigins(stmt, retStmt["values"][0], nullptr, (*currentFunc_)["ret-type"]);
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
				json valuePlace;
				json ret = sa_return_stmt(retStmt, &valuePlace);
				if (ret.contains("values") && ret["values"].size() == 2)
					for (auto& s : sliceRetAssigns(ret)) result.push_back(move(s));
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
					safety_.checkGuaranteedGiven(currentFuncDef_->value("ret-type", json::object()), retStmt["values"][0], stmt,
					                             placeOrNull(valuePlace));
				safety_.noteExit(stmt, currentFunc_ ? currentFunc_->value("rets", json::array()) : json::array());
			} else
				result.push_back(sa_return_stmt(stmt)); // LCOV_EXCL_BR_LINE
			safety_.noteReturned();
		}
		else if (t == "tapple-decl") { for (auto& s : sa_tapple_decl(stmt)) result.push_back(s); }
		else if (t == "tapple-assign" && chainsFromStore(stmt["value"])) { for (auto& s : sa_store_scope(stmt)) result.push_back(s); }
		else if (t == "tapple-assign") result.push_back(sa_tapple_assign(stmt));
		else if (t == "if")       result.push_back(sa_if_stmt(stmt));
		else if (t == "while")    result.push_back(sa_while_stmt(stmt));
		else if (t == "for")      result.push_back(sa_for_stmt(stmt));
		else if (t == "for-count") result.push_back(sa_for_count(stmt));
		else if (t == "break") {
			if (!whileScopeStack_.empty()) {
				json frees = collectFreeStmts(whileScopeStack_.back(), arrayScopeVars_.size());
				for (auto& s : frees) result.push_back(s);
			}
			result.push_back(sa_break_stmt(stmt));
			safety_.noteBreak();
		}
		else if (t == "continue") {
			if (!whileScopeStack_.empty()) {
				json frees = collectFreeStmts(whileScopeStack_.back(), arrayScopeVars_.size());
				for (auto& s : frees) result.push_back(s);
				for (auto& s : loopSteps_.back()) result.push_back(s);
			}
			result.push_back(sa_continue_stmt(stmt));
			safety_.noteContinue();
		}
		else if (t == "if-is")    result.push_back(sa_if_is_stmt(stmt));
		else if (t == "not-impl") {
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
		safety_.applyPendingGiven();
		safety_.endGivenSources();
		safety_.endOrigins([](const Origin& o) { return o.kind == Origin::Kind::Temp; });
	}
	return result;
}

// Null when nothing changes. A statement list (a block's, a loop's body) is
// left to sa_statements, which reaches it in its own scope; an `else if`'s
// condition is not, so it is resolved here with its `if`.
json PlnSemanticAnalyzer::resolveQualifiedNames(const json& node) const
{
	// LCOV_EXCL_BR_START
	// The global, const or function `M.count` that a field access, or a field-assign's target, names.
	auto globalOf = [&](const json& n) -> string {
		if (n.value("expr-type", "") != "field-access" && n.value("stmt-type", "") != "field-assign") return "";
		if (n["object"].value("expr-type", "") != "id") return "";
		string alias = typeNameWritten(n["object"]);
		if (alias.empty()) return "";
		string q = alias + "." + n["field"].get<string>();
		return findVar(q) || globals_.count(q) || constDecls_.count(q) || !findCallees(q).empty() ? q : "";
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
			json value = resolveQualifiedNames(assign["value"]);
			if (!value.is_null()) assign["value"] = move(value);
			return assign;
		}
		json out;
		for (auto& [k, v] : node.items()) {
			if (k == "functions") continue;
			json r = resolveQualifiedNames(v);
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
			json r = resolveQualifiedNames(node[i]);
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

// A local variable cannot take a parameter's name, so the name is the parameter.
bool PlnSemanticAnalyzer::isRetParam(const string& name) const
{
	return currentFuncDef_ && currentFuncDef_->value("ret-param", "") == name;
}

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
	string savedPackVar      = exchange(packVar_, "");
	auto savedPendingAliases = pendingAliases_;
	auto savedSymbolScope    = symbolScope_;
	auto savedBlockSymbolSeq = blockSymbolSeq_;
	auto savedPermitFunc     = move(permitFunc_);
	auto savedStaticBindings = move(staticBindings_);
	auto savedReadOnlyGlobals = move(readOnlyGlobals_);
	auto savedSafety         = safety_.enterFunction(funcDef);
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
			safety_.noteParam(p["name"], p["var-type"], vt);
			declareVar(p["name"], vt, &funcDef);
			safety_.noteParamDeclared(p["name"], vt);
			if (isSliceType(vt)) declareVar("__" + p["name"].get<string>() + "_d0", u64, &funcDef);
		}
	if (sig.contains("rets"))
		for (auto& r : sig["rets"]) {
			safety_.noteNamedRet(r, funcDef);
			if (!r.contains("init")) requireNoGuaranteedBorrow(funcDef, r["name"], r["var-type"]);
			if (isStructRet(r["var-type"]) && r.contains("init")) {
				cerr << locPrefix(r["init"]) << PlnSaMessage::getMessage(E_NamedRetInitOnStruct, r["name"].get<string>()) << endl;
				exit(1);
			}
			if (!allocatedAtEntry(r["var-type"])) {
				json vt = sigType(funcDef, r["var-type"]);
				declareVar(r["name"], vt, &funcDef);
				if (isSliceType(vt)) declareVar("__" + r["name"].get<string>() + "_d0", u64, &funcDef);
			} else if (r.contains("init")) {
				cerr << locPrefix(r["init"]) << PlnSaMessage::getMessage(E_NamedRetInitOnStruct, r["name"].get<string>()) << endl;
				exit(1);
			}
		}

	// An unnamed part is returned through variables of its own, as a named one.
	if (sig.contains("ret-type") && isSliceType(sigType(funcDef, sig["ret-type"]))) { // LCOV_EXCL_BR_LINE
		declareVar(SliceRet, sigType(funcDef, sig["ret-type"]), &funcDef);
		declareVar("__" + string(SliceRet) + "_d0", u64, &funcDef);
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
	// A part's count follows it as a parameter of its own, as a variadic one's.
	json params = json::array();
	for (auto& p : saFunc["parameters"]) {
		params.push_back(p);
		if (isSliceType(p["var-type"]))
			params.push_back({{"name","__" + p["name"].get<string>() + "_d0"},{"var-type",u64}}); // LCOV_EXCL_BR_LINE
	}
	saFunc["parameters"] = move(params);
	// A part is returned as two values, its count after it.
	if (saFunc.contains("ret-type") && isSliceType(saFunc["ret-type"])) {
		saFunc["rets"] = json::array({{{"name",SliceRet},{"var-type",saFunc["ret-type"]}}}); // LCOV_EXCL_BR_LINE
		saFunc.erase("ret-type");
	}
	if (saFunc.contains("rets") && saFunc["rets"].size() == 1 && isSliceType(saFunc["rets"][0]["var-type"]))
		saFunc["rets"].push_back({{"name","__" + saFunc["rets"][0]["name"].get<string>() + "_d0"},{"var-type",u64}}); // LCOV_EXCL_BR_LINE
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
	const json& written = blk["body"];
	json withRet;
	// The parameter a function returns itself is returned at the end too.
	if (sig.contains("ret-param") && (written.empty() || written.back().value("stmt-type", "") != "return")) { // LCOV_EXCL_BR_LINE
		withRet = written;
		json ret = {{"stmt-type", "return"}}; // LCOV_EXCL_BR_LINE
		if (funcDef.contains("loc")) ret["loc"] = funcDef["loc"]; // LCOV_EXCL_BR_LINE
		withRet.push_back(move(ret));
	}
	for (auto& s : sa_statements(withRet.is_null() ? written : withRet)) body.push_back(move(s));
	if (funcDef.contains("ret-type") && safety_.reachable()) {
		cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(E_MissingReturn, funcDef["name"]) << endl;
		exit(1);
	}
	safety_.noteExit(funcDef, currentFunc_->value("rets", json::array()));

	// Append free() for array vars in function body scope (reverse declaration order).
	// A trailing return already freed what it doesn't return.
	if (body.empty() || body.back().value("stmt-type", "") != "return") {
		json frees = collectFreeStmts(funcBodyScopeIdx_, arrayScopeVars_.size());
		for (auto& s : frees) body.push_back(s);
	}

	if (pendingAliases_)
		resolvePending(body);
	saFunc["body"] = move(body);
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
	packVar_         = move(savedPackVar);
	pinnedRanges_    = move(savedPinnedRanges);
	pendingAliases_  = savedPendingAliases;
	symbolScope_     = savedSymbolScope;
	permitFunc_      = move(savedPermitFunc);
	staticBindings_  = move(savedStaticBindings);
	readOnlyGlobals_ = move(savedReadOnlyGlobals);
	blockSymbolSeq_  = savedBlockSymbolSeq;
	safety_.leaveFunction(move(savedSafety));

	sa["functions"].push_back(move(saFunc));
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_return_stmt(const json& stmt, json* valuePlace)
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
		if (isSliceType(retType)) return sliceReturn(stmt, valueAst, retType, *valuePlace);
		json value = valueAst.value("expr-type", "") == "cast" && isArrLevel(retType) ? sa_move_source(valueAst)
		           : typedNull(sa_expression_for(literalConversion(valueAst, retType), retType), retType); // LCOV_EXCL_BR_LINE
		if (valuePlace) *valuePlace = partPlace(valueAst, value);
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
		safety_.checkReturnedOrigins(stmt, valueAst, &analyzed, retType);
		return {{"stmt-type", "return"}, {"values", json::array({value})}}; // LCOV_EXCL_BR_LINE
	}
	// Void function: bare return only
	if (hasValues) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_VoidBareReturn) << endl;
		exit(1);
	}
	return {{"stmt-type", "return"}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// `return v` of a part: v and its count, set into the variables the function
// returns them from (sliceRetAssigns) before it frees anything.
json PlnSemanticAnalyzer::sliceReturn(const json& stmt, const json& valueAst, const json& retType, json& valuePlace)
{
	json value = sa_expression_for(valueAst, retType);
	valuePlace = partPlace(valueAst, value);
	json count;
	value = asSlice(move(value), stmt, count);
	json analyzed = value;
	value = convertForBinding(stmt, value, registry_.fromJson(retType), retType);
	checkPtrPermission(stmt, value["value-type"], retType);
	safety_.checkReturnedOrigins(stmt, valueAst, &analyzed, retType);
	return {{"stmt-type", "return"}, {"values", json::array({move(value), move(count)})}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sliceRetAssigns(json& ret)
{
	// LCOV_EXCL_BR_START
	const json u64 = {{"type-kind","prim"},{"type-name","uint64"}};
	json assign = {{"stmt-type","assign"},{"name",SliceRet},{"value",move(ret["values"][0])}};
	json count = wrapConvert(ret["values"][1], u64);
	ret.erase("values");
	json out = json::array();
	json value = assign["value"];
	if (value.value("expr-type", "") == "temp" && value["release"].empty()) {
		for (auto& s : value["body"]) out.push_back(move(s));
		assign["value"] = json(value["value"]);
	}
	if (constArrSize(count) < 0) {
		string pinned = pinTemp(move(count), ret, out);
		count = {{"expr-type","id"},{"name",pinned},{"var-type",u64},{"value-type",u64}};
	} // LCOV_EXCL_LINE -- only exception cleanup is attributed here
	out.push_back(move(assign));
	out.push_back({{"stmt-type","assign"},{"name","__" + string(SliceRet) + "_d0"},{"value",move(count)}});
	return out;
	// LCOV_EXCL_BR_STOP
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
