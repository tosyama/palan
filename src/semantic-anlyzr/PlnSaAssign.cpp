/// Palan Semantic Analyzer — assignments, transfers, tapples and field assignments
///
/// @file PlnSaAssign.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <algorithm>
#include <functional>
#include <cstdint>
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"

json PlnSemanticAnalyzer::sa_assign_stmt(const json& stmt)
{
	string name = stmt["name"];
	const json* varType = lookupVar(name, stmt, !stmt.value("ownership-transfer", false));
	if (varType == nullptr) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_UndefinedVariable, name) << endl;
		exit(1);
	}
	requireAssignable(name, stmt);
	if (isMaskType(*varType))
		return json::array({{{"stmt-type","assign"},{"name",name}, // LCOV_EXCL_BR_LINE
		                     {"value",sa_mask(stmt["value"], (*varType)["type-name"], E_MaskVarNotMask, name)}}}); // LCOV_EXCL_BR_LINE
	if (isRetParam(name) && varType->value("type-kind", "") == "pntr" && !isOwnedBlock(*varType)) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_RetParamRebound, name) << endl;
		exit(1);
	}
	if (!stmt.value("ownership-transfer", false)) safety_.noteVarWritten(name);
	json litStmt = withStrLitBytes(stmt, {{"expr-type", "id"}, {"name", name}}, *varType); // LCOV_EXCL_BR_LINE
	json analyzed;
	json fillStmt = arrFillStmt(litStmt, *varType, analyzed);
	if (!fillStmt.is_null())
		return json::array({sa_aggregate_lit_assign(fillStmt, {{"expr-type", "id"}, {"name", name}}, *varType)}); // LCOV_EXCL_BR_LINE
	bool lit = isAggregateLit(litStmt["value"]) && !isUnionPntr(*varType);
	if (lit && (isVarrStorage(*varType) || isDictStorage(*varType) || assignsByFunc(*varType)))
		return sa_lit_assign_via_temp(litStmt, *varType);
	if (lit && (isStructPntr(*varType) || isArrLevel(*varType)))
		return json::array({sa_aggregate_lit_assign(litStmt, {{"expr-type", "id"}, {"name", name}}, *varType)}); // LCOV_EXCL_BR_LINE
	const PlnType* toType = registry_.fromJson(*varType);
	if (stmt.value("ownership-transfer", false))
		return sa_transfer_to_var(stmt, name, *varType, toType);
	json value = typedNull(analyzed.is_null() ? sa_expression_for(literalConversion(stmt["value"], *varType), *varType) // LCOV_EXCL_BR_LINE
	                                          : move(analyzed), *varType);
	// A borrowed array variable ("mutable" on its levels) is rebound to what
	// '@x' names.
	json targetAst = {{"expr-type","id"},{"name",name}}; // LCOV_EXCL_BR_LINE
	if (isCopiedByValue(*varType) && !varType->contains("mutable")) {
		safety_.noteOrigins(targetAst, stmt["value"], &value, *varType);
		json dst = {{"expr-type","id"},{"name",name},{"var-type",*varType},{"value-type",*varType}}; // LCOV_EXCL_BR_LINE
		return json::array({makeCopyStmt(stmt, dst, value, CopyInto::Existing)}); // LCOV_EXCL_BR_LINE
	}
	if (varType->contains("arr-size") && !isOwnedVar(name))
		checkArrBorrowBinding(stmt, stmt["value"], value, *varType);
	json count;
	if (isSliceType(*varType)) value = asSlice(move(value), stmt, count);
	json valuePlace = partPlace(stmt["value"], value);
	value = convertForBinding(stmt, value, toType, registry_.toJson(toType));
	checkElemShape(stmt, value, *varType);
	checkBorrowSource(stmt, value, *varType);
	checkPtrPermission(stmt, value["value-type"], *varType);
	checkRangeBorrowBinding(stmt, stmt["value"], *varType);
	safety_.noteBorrowRebound(targetAst, stmt["value"], stmt, nullptr, placeOrNull(valuePlace));
	safety_.noteOrigins(targetAst, stmt["value"], &value, *varType, nullptr, placeOrNull(valuePlace));
	if (count.is_null())
		return json::array({{{"stmt-type", "assign"}, {"name", name}, {"value", value}}}); // LCOV_EXCL_BR_LINE
	// LCOV_EXCL_BR_START
	// The count and where the part starts are both read before either is
	// rebound, after the temps the count reads are set.
	const json u64 = {{"type-kind","prim"},{"type-name","uint64"}};
	json out = json::array();
	if (value.value("expr-type", "") == "temp" && value["release"].empty()) {
		for (auto& s : value["body"]) out.push_back(move(s));
		value = json(value["value"]);
	}
	count = wrapConvert(count, u64);
	if (constArrSize(count) < 0) {
		string pinned = pinTemp(move(count), stmt, out);
		count = {{"expr-type","id"},{"name",pinned},{"var-type",u64},{"value-type",u64}};
	} // LCOV_EXCL_LINE -- only exception cleanup is attributed here
	out.push_back({{"stmt-type", "assign"}, {"name", name}, {"value", value}});
	out.push_back({{"stmt-type", "assign"}, {"name", "__" + name + "_d0"}, {"value", count}});
	return out;
	// LCOV_EXCL_BR_STOP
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
	if (!isAggregateLit(value) && (*foldConstExpr(value)).value("expr-type", "") != "lit-str") return stmt; // LCOV_EXCL_BR_LINE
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
	json srcPlace;
	json value = sa_move_source(src, toType, &srcPlace);
	safety_.noteOrigins({{"expr-type","id"},{"name",name}}, src, &value, varType, nullptr, placeOrNull(srcPlace)); // LCOV_EXCL_BR_LINE
	json store = {{"stmt-type", "assign"}, {"name", name}, {"value", value}}; // LCOV_EXCL_BR_LINE
	// Whether the source owns what it gives is told first.
	json result = transferStmts(stmt, scopeRelease(name), move(store), value);
	checkMoveShape(stmt, value, varType, /*inherits=*/true);
	// Its block was released by the lengths it had.
	for (auto& s : inheritRunLens(name, varType, value)) result.push_back(move(s));
	safety_.noteFilled(name, &src, &stmt, placeOrNull(srcPlace));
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
	for (const json* t = &varType; t; t = rowBelow(*t), k++)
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

// A value of the element type stored where an array is fills it, told from a
// copy by the value's type as a declaration's is. A value analyzed to tell
// that is given back in `analyzed` when it is an array, so a call or a move in
// it is analyzed once. A null given to a borrowed array variable rebinds it.
json PlnSemanticAnalyzer::arrFillStmt(const json& stmt, const json& targetType, json& analyzed)
{
	if (stmt.value("ownership-transfer", false)) return json();
	if (!isArrLevel(targetType) && !isVarrStorage(targetType)) return json();
	const json& value = stmt["value"];
	string et = value.value("expr-type", "");
	if (et == "arr-lit" || et == "arr-fill") return json();
	json fill = {{"expr-type", "arr-fill"}, {"value", value}}; // LCOV_EXCL_BR_LINE
	FillLeaf leaf = fillLeaf(targetType);
	if (et == "dict-lit") {
		if (leaf != FillLeaf::Struct) return json();
	} else if (et.rfind("lit-", 0) == 0) {
		bool null = isNullPtrLit(value);
		if (null ? leaf != FillLeaf::Pointer || isArrBorrowVar(targetType) : leaf != FillLeaf::Value) return json();
	} else {
		json src = sa_expression(value);
		if (!fillsArr(src, leaf) || (isNullPtrLit(src) && isArrBorrowVar(targetType))) {
			analyzed = move(src);
			return json();
		}
		if (hasCall(value)) fill["_sa-value"] = move(src);
	}
	if (value.contains("loc")) fill["loc"] = value["loc"];
	json s = stmt;
	s["value"] = move(fill);
	return s;
} // LCOV_EXCL_BR_LINE

PlnSemanticAnalyzer::FillLeaf PlnSemanticAnalyzer::fillLeaf(const json& saType) const
{
	const json* t = &saType;
	while ((isArrLevel(*t) && (t == &saType || isRow(*t))) || isVarrStorage(*t))
		t = isArrLevel(*t) ? &(*t)["base-type"] : &(*t)["base-type"]["base-type"];
	if (isStructStorage(*t) || t->value("type-kind", "") == "struct") return FillLeaf::Struct; // LCOV_EXCL_BR_LINE
	return t->value("type-kind", "") == "pntr" ? FillLeaf::Pointer : FillLeaf::Value;
}

// As fillLeaf, from a declaration's type as written (resolved), before it is laid out.
PlnSemanticAnalyzer::FillLeaf PlnSemanticAnalyzer::fillLeafOfWritten(const json& astType) const
{
	const json* t = &astType;
	while (t->value("type-kind", "") == "arr") t = &(*t)["base-type"];
	if (t->value("type-kind", "") == "pntr") return FillLeaf::Pointer;
	return structDefs_.count(t->value("type-name", "")) ? FillLeaf::Struct : FillLeaf::Value;
}

// Every value is evaluated into a temp before anything is written, so
// `[v.y, v.x] -> v[0]` swaps, and the target's address is taken once, so an
// index expression in it is evaluated once rather than once per element.
json PlnSemanticAnalyzer::sa_aggregate_lit_assign(const json& stmt, const json& targetAst, const json& targetType,
                                                   json* litAddr, const json* targetPlace)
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
		if (isArrBorrowVar(targetType)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ArrLitTarget, name) << endl;
			exit(1);
		}
		const json& lit = stmt["value"];
		bool fill = lit.value("expr-type", "") == "arr-fill";
		if (lit.value("expr-type", "") != "arr-lit" && !fill) {
			cerr << locPrefix(lit) << PlnSaMessage::getMessage(E_DictLitContext) << endl;
			exit(1);
		}
		shape = arrLitShape(stmt, name, targetType, fill, fill);
		shape.into = CopyInto::Existing;
		shape.writtenLeaf = safety_.writtenLeafOf(safety_.writtenTypeAt(targetAst));
		values = sa_arr_lit_values(lit, shape, name);
		if (!fill) checkArrLitCount(stmt, lit["items"], name, shape);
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
			for (auto& s : declareStructRet(name, type, move(v), VarStorage::Frame)) body.push_back(move(s));
			arrayScopeVars_.back().push_back({name, frameStructRelease(name, type), false});
			return name;
		}
		string name = "__lit_" + to_string(tempVarCounter_++);
		json decl = {{"stmt-type", "var-decl"}, {"loc", stmt.value("loc", json::array())},
			{"vars", json::array({{{"name", name},
				{"var-type", {{"type-kind", "prim"}, {"type-name", v["value-type"]["base-type"]["type-name"]}}}}})}};
		for (auto& s : sa_struct_var_decl(decl, VarStorage::Frame)) body.push_back(s);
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
		if (isFillValues(vals)) {
			if (sh.structDef && !vals["fill"].is_object()) bindStruct(vals["fill"], *sh.structDef);
			else bindLeaf(vals["fill"], sh.structDef != nullptr);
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
			else if (isNullPtrLit(vals[k])) continue;
			else if (vals[k].is_object()) bindLeaf(vals[k], true);
			else bindStruct(vals[k], requireCompleteStruct(fieldStructName(f), stmt));
		}
	};
	if (isStruct) bindStruct(values, *def);
	else bindArr(values, shape, 0);
	json target = {{"expr-type", "id"},
	               {"name", bindTemp(sa_expression({{"expr-type", "addr-of"}, {"mutable", true}, {"object", targetAst}}))}};
	// A fill loops over lengths only the target's own variable keeps, so the temp
	// keeps them as an array variable of its own would.
	if (!isStruct && isFillValues(values) && !isVarrStorage(targetType)) {
		json lens = valueLens(sa_expression(targetAst));
		size_t k = 0;
		for (const json* t = arrTop(targetType); t; t = rowBelow(*t), k++) {
			if (t->contains("arr-size")) continue;
			string lenName = "__" + target["name"].get<string>() + "_d" + to_string(k);
			json u64 = {{"type-kind", "prim"}, {"type-name", "uint64"}};
			declareVar(lenName, u64);
			body.push_back({{"stmt-type", "var-decl"}, {"vars", json::array({{{"name", lenName}, {"var-type", u64}, {"init", lens[k]}}})}});
		}
	}
	if (isStruct) {
		json obj = {{"expr-type", "arr-index"}, {"array", target},
		            {"index", {{"expr-type", "lit-uint"}, {"value", "0"}}}};
		emitStructLitAssigns(obj, *def, values, body);
	} else {
		emitArrLitAssigns(target, shape, values, body);
	}
	if (optional<GivenPath> p = litAddr ? nullopt : safety_.givenPath(targetAst, true, targetPlace)) {
		vector<pair<string, bool>> through = safety_.storagePathsOf(targetAst, p->key, targetPlace);
		if (through.size() == 1 && !through[0].second) safety_.noteLitOrigins(through[0].first, stmt["value"], targetType);
		else if (through.empty()) safety_.noteLitOrigins(p->key, stmt["value"], targetType);
		else if (safety_.mayHoldBorrow(targetType))
			safety_.storeOrigins(targetAst, p->key, {safety_.originsOf(stmt["value"], nullptr, true), {}}, targetPlace);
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
	string et = src.value("expr-type", "");
	if (et == "id") safety_.noteGivenFrom(src);
	auto nullOf = [](const json& vt) -> json {
		return {{"expr-type","lit-int"},{"value","0"},{"value-type",vt}}; // LCOV_EXCL_BR_LINE
	}; // LCOV_EXCL_BR_LINE
	if (et == "id" && saValue.value("category", "") == "owned") {
		stmts.push_back({{"stmt-type", "assign"}, {"name", saValue["name"]}, // LCOV_EXCL_BR_LINE
		                 {"value", nullOf(saValue["value-type"])}});
		safety_.noteGivenAway(src);
		return;
	}
	if (et == "field-access" || et == "arr-index") {
		json loc = et == "field-access" ? sa_expr_field_access(src, /*forWrite=*/true)
		                                : sa_expr_arr_index(src, /*forWrite=*/true);
		json place = takePlace(loc, src);
		safety_.noteGivenFrom(src, &place);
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
				if (!isWritablePath(loc["array"])) {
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
			safety_.noteGivenAway(src, &place);
			return;
		}
	}
	cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferFromNonOwner, op) << endl;
	exit(1);
} // LCOV_EXCL_BR_LINE

// `place`: that of the location the value is given from, a cast's source's.
json PlnSemanticAnalyzer::sa_move_source(const json& ast, const PlnType* expectedType, json* place)
{
	if (ast.value("expr-type", "") == "cast") return sa_expr_cast(ast, true, place);
	json sa = sa_expression(ast, expectedType);
	if (place) *place = partPlace(ast, sa);
	return sa;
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
	t = arrTop(*t);
	for (size_t k = 0; t; t = rowBelow(*t), k++) {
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

json PlnSemanticAnalyzer::giveValue(const json& srcAst, const json& locNode, const string& op, json& body, json& reset,
                                    json* srcPlace)
{
	// The location is read again to reset it; its calls run once.
	bool pinned = isLocationExpr(srcAst) && hasCall(srcAst);
	json src = pinned ? pinLocation(srcAst, body) : srcAst;
	json place;
	json saValue = sa_move_source(src, nullptr, &place);
	if (srcPlace && !place.is_null()) *srcPlace = pinned ? unpinnedPlace(place, srcAst) : move(place);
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

// A variable whose declared type differs from its return value's receives it
// through a temp and is declared as `T x = temp;`, so it follows the same
// conversion rules as a single-value declaration.
json PlnSemanticAnalyzer::sa_tapple_decl(const json& stmt)
{
	json stmt2 = stmt;
	vector<VarStorage> storage;
	for (auto& v : stmt2["vars"]) {
		// A variable without a type takes the return value's.
		if (!v.contains("var-type")) {
			if (findVar(v["var-name"].get<string>())) {
				cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_UntypedVarRedeclared, v["var-name"].get<string>()) << endl;
				exit(1);
			}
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
	// Temps a chain evaluates first are released after the statement, as for a
	// chain giving one value; the variables are declared outside their scope.
	bool chained = stmt["value"].value("expr-type", "") == "chain-call";
	if (chained) enterScope();
	json ahead = json::array(), aheadRelease = json::array();
	json callExpr = tappleCallExpr(stmt, ahead);
	checkMultiRetCall(stmt, callExpr, stmt["vars"].size());
	callExpr["multi-ret"] = stmt["vars"].size();
	json saCall = sa_expr_maybe_void(callExpr);
	if (chained) {
		size_t idx = arrayScopeVars_.size() - 1;
		aheadRelease = collectFreeStmts(idx, idx + 1);
		leaveScope();
	}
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
	// A chain's call is given the temps released after this statement, as a
	// temp expression holding it is.
	json originOf = !ahead.empty() ? json{{"expr-type", "temp"}, {"value", saCall}} : saCall; // LCOV_EXCL_BR_LINE
	auto noteResult = [&](const string& name, const json& type) {
		if (safety_.mayHoldBorrow(type)) safety_.setOrigins(name, safety_.resultOrigins(originOf, isOwnedBlock(type)));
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

	json result = ahead;
	for (auto& s : pre) result.push_back(move(s));
	result.push_back({{"stmt-type", "tapple-decl"}, {"vars", vars}, {"value", saCall}}); // LCOV_EXCL_BR_LINE
	for (auto& s : aheadRelease) result.push_back(move(s));
	for (size_t i = 0; i < convDecls.size(); i++)
		for (auto& s : sa_resolved_var_decl(convDecls[i], {convStorage[i]}))
			result.push_back(s);
	return result;
} // LCOV_EXCL_BR_LINE

// All return values are received into temps first, then assigned left to
// right through the single-target assignment paths, so `f() -> (i, arr[i])`
// indexes with the new i. The scope limits the temps to this statement and
// releases a returned struct once it has been copied into its target. A temp is
// given to its assignment as analyzed already: reading it to pass its value on
// is no use of the borrows it holds, as with a call's value assigned directly.
json PlnSemanticAnalyzer::sa_tapple_assign(const json& stmt)
{
	const json& targets = stmt["targets"];
	json decl = {{"stmt-type", "tapple-decl"}, {"vars", json::array()}, {"value", stmt["value"]},
	             {"loc", stmt["loc"]}}; // LCOV_EXCL_BR_LINE
	vector<string> temps;
	for (size_t i = 0; i < targets.size(); i++) {
		temps.push_back("__tap_" + to_string(tempVarCounter_++));
		decl["vars"].push_back({{"var-name", temps.back()}}); // LCOV_EXCL_BR_LINE
	}
	enterScope();
	json body = sa_statements(json::array({decl})); // LCOV_EXCL_BR_LINE

	json assigns = json::array();
	for (size_t i = 0; i < targets.size(); i++) {
		const json& t = targets[i];
		json id = {{"expr-type", "id"}, {"name", temps[i]}, {"loc", t["loc"]}}; // LCOV_EXCL_BR_LINE
		const json* varType = lookupVar(temps[i], id);
		BOOST_ASSERT(varType);
		id["var-type"] = *varType;
		id["value-type"] = *varType;
		if (isOwnedVar(temps[i])) id["category"] = "owned";
		json value = {{"expr-type", "pinned"}, {"sa", move(id)}}; // LCOV_EXCL_BR_LINE
		string et = t["expr-type"];
		if (et == "id")
			assigns.push_back({{"stmt-type", "assign"}, {"name", t["name"]}, {"value", value}, {"loc", t["loc"]}}); // LCOV_EXCL_BR_LINE
		else if (et == "arr-index")
			assigns.push_back({{"stmt-type", "arr-assign"}, {"target", t}, {"value", value}, {"loc", t["loc"]}}); // LCOV_EXCL_BR_LINE
		else
			assigns.push_back({{"stmt-type", "field-assign"}, {"object", t["object"]}, // LCOV_EXCL_BR_LINE
			                   {"field", t["field"]}, {"value", value}, {"loc", t["loc"]}});
	}
	for (auto& s : sa_statements(assigns)) body.push_back(move(s));
	size_t idx = arrayScopeVars_.size() - 1;
	for (auto& s : collectFreeStmts(idx, idx + 1)) body.push_back(move(s));
	leaveScope();
	return {{"stmt-type", "block"}, {"body", move(body)}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// A store to a variant makes the union that variant. The value is evaluated
// first when it reads the union's variable, as making it another variant
// releases what it held; a value reached through another pointer is not
// followed.
json PlnSemanticAnalyzer::sa_variant_assign(const json& stmt, const FieldChain& chain, json* litAddr, const json* targetPlace)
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
	for (auto& st : sa_field_store(s, chain, fld, litAddr, targetPlace)) body.push_back(move(st));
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

json PlnSemanticAnalyzer::sa_field_assign(const json& stmt, json* litAddr, json* targetPlace)
{
	json target = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", stmt["field"]}}; // LCOV_EXCL_BR_LINE
	if (stmt["object"].contains("loc")) target["loc"] = stmt["object"]["loc"];
	FieldChain chain = resolveObjectChain(stmt["object"], /*forWrite=*/true);
	// The field's type is found once the store has told a missing field.
	json place = chain.place;
	extendPlace(place, target, json());
	safety_.noteStoreTarget(stmt, target, &place);
	json stored = structDefs_.at(chain.structName).isTagged ? sa_variant_assign(stmt, chain, litAddr, &place)
	            : sa_field_store(stmt, chain, findFieldOrExit(chain.structName, stmt["field"].get<string>(), stmt, true), litAddr, &place);
	if (targetPlace) {
		place.back()["type"] = fieldValueType(findFieldOrExit(chain.structName, stmt["field"].get<string>(), stmt, false));
		*targetPlace = move(place);
	}
	return stored;
}

json PlnSemanticAnalyzer::sa_field_store(const json& stmt, const FieldChain& chain, const FieldLayout& field,
                                         json* litAddr, const json* targetPlace)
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
	json analyzed;
	if (json fillStmt = arrFillStmt(litStmt, fieldType, analyzed); !fillStmt.is_null()) {
		json fieldAst = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", fn}}; // LCOV_EXCL_BR_LINE
		json lit = sa_aggregate_lit_assign(fillStmt, fieldAst, fieldType, litAddr, targetPlace);
		return litAddr ? lit : json::array({move(lit)}); // LCOV_EXCL_BR_LINE
	}
	// A field's initializer fills it as "arr-fill", which only palan-sa writes.
	bool lit = (isAggregateLit(litStmt["value"]) || litStmt["value"].value("expr-type", "") == "arr-fill") // LCOV_EXCL_BR_LINE
	           && !isUnionPntr(fieldType);
	if (lit && !transfer
	    && (isVarrStorage(fieldType) || isDictStorage(fieldType) || assignsByFunc(withoutArrPermission(fieldType))))
		return sa_lit_assign_via_temp(litStmt, fieldType, litAddr);
	if (lit && (isStructPntr(fieldType) || isArrLevel(fieldType))) {
		json fieldAst = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", fn}}; // LCOV_EXCL_BR_LINE
		json lit = sa_aggregate_lit_assign(litStmt, fieldAst, fieldType, litAddr, targetPlace);
		return litAddr ? lit : json::array({move(lit)}); // LCOV_EXCL_BR_LINE
	}
	const PlnType* toType = registry_.fromJson(fieldType);
	json value = transfer ? sa_move_source(stmt["value"], toType)
	           : !analyzed.is_null() ? typedNull(move(analyzed), fieldType)
	           : typedNull(sa_expression_for(literalConversion(stmt["value"], fieldType), fieldType), fieldType); // LCOV_EXCL_BR_LINE
	if (!transfer && it->typeKind != "raw-ptr" && isCopiedByValue(fieldType)) {
		json fieldAst = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", fn}}; // LCOV_EXCL_BR_LINE
		json valueAt = partPlace(stmt["value"], value);
		safety_.noteOrigins(fieldAst, stmt["value"], &value, fieldType, targetPlace, placeOrNull(valueAt));
		return json::array({makeCopyStmt(stmt, makeFieldAccess(chain, *it), value, CopyInto::Existing)}); // LCOV_EXCL_BR_LINE
	}
	if (it->typeKind == "raw-ptr" && fieldType.contains("arr-size"))
		checkArrBorrowBinding(stmt, stmt["value"], value, fieldType);
	json count;
	if (isSliceType(fieldType)) value = asSlice(move(value), stmt, count);
	json valuePlace = partPlace(stmt["value"], value);
	json fieldAst = {{"expr-type", "field-access"}, {"object", stmt["object"]}, {"field", fn}}; // LCOV_EXCL_BR_LINE
	if (transfer) safety_.noteTransferredValue(stmt, fieldAst, targetPlace, placeOrNull(valuePlace));
	value = convertForBinding(stmt, value, toType, fieldType);
	checkElemShape(stmt, value, fieldType);
	checkBorrowSource(stmt, value, fieldType);
	checkPtrPermission(stmt, value["value-type"], fieldType);
	checkRangeBorrowBinding(stmt, stmt["value"], fieldType);
	if (!transfer) safety_.noteBorrowRebound(fieldAst, stmt["value"], stmt, targetPlace, placeOrNull(valuePlace));
	safety_.noteOrigins(fieldAst, stmt["value"], &value, fieldType, targetPlace, placeOrNull(valuePlace));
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
	out["value-type"] = fieldType;
	if (field.bitWidth) out["bits"] = {{"shift", field.bitShift}, {"width", field.bitWidth}};
	if (!isSliceType(fieldType)) {
		out["value"] = move(value);
		return out;
	}
	// The count follows where the part starts; both are read before either is
	// written, after the temps the count reads are set.
	const json u64 = {{"type-kind","prim"},{"type-name","uint64"}};
	json body = json::array();
	if (chain.isPointerBased && hasCall(chain.ptrExpr)) out["ptr-expr"] = reachOnce(chain.ptrExpr, body);
	if (value.value("expr-type", "") == "temp" && value["release"].empty()) {
		for (auto& s : value["body"]) body.push_back(move(s));
		value = json(value["value"]);
	}
	json count = wrapConvert(isNullPtrLit(value) ? lenLit(0) : sliceLen(value), u64);
	if (constArrSize(count) < 0) {
		string pinned = pinTemp(move(count), value, body);
		count = {{"expr-type","id"},{"name",pinned},{"var-type",u64},{"value-type",u64}};
	} // LCOV_EXCL_LINE -- only exception cleanup is attributed here
	json countAssign = out;
	countAssign["offset"] = off + 8;
	countAssign["value-type"] = u64;
	countAssign["value"] = move(count);
	out["value"] = move(value);
	body.push_back(move(out));
	body.push_back(move(countAssign));
	return {{"stmt-type","block"},{"body",move(body)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE
