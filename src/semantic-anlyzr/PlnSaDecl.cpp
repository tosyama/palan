/// Palan Semantic Analyzer — declaration analysis
///
/// @file PlnSaDecl.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <algorithm>
#include <functional>
#include <cstdint>
#include <optional>
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"
#include "../common/PlnDefs.h"
#include "../common/PlnStrLit.h"

// The non-pointer type a pointer finally points to.
static const json& pointeeLeaf(const json& pntr)
{
	const json* leaf = &pntr["base-type"];
	while (leaf->value("type-kind", "") == "pntr") leaf = &(*leaf)["base-type"];
	return *leaf;
}

// Only a cinclude'd struct can have such a field: a native function type is
// checked where it is written, and a native array is borrowed.
static string unsupportedPointee(const json& leaf)
{
	if (leaf.value("type-kind", "") != "func") return "";
	return unrepresentableTypeName(leaf).empty() ? "" : "function pointer";
}

// Its levels are checked first, so that their errors are the field's own. A
// C pointer slot keeps its place even when its pointee cannot be accessed.
FieldLayout PlnSemanticAnalyzer::inlineArrField(const json& locNode, const json& arr)
{
	const json* leaf = &arr;
	for (; leaf->value("type-kind", "") == "arr" && !isVarrAstType(*leaf); leaf = &(*leaf)["base-type"]) {
		if ((*leaf)["size-expr"].is_null()) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_UnsupportedStructFieldType) << endl;
			exit(1);
		}
		fieldArrSize(locNode, (*leaf)["size-expr"]);
	}
	FieldLayout f{.typeKind="embed-arr"}; // LCOV_EXCL_BR_LINE
	json laidOut = arr;
	if (leaf->value("type-kind", "") == "pntr") {
		f.unsupported = unsupportedPointee(pointeeLeaf(*leaf));
		// Only the slots' layout is needed of a field nothing can access.
		if (!f.unsupported.empty()) {
			json* slot = &laidOut;
			while (slot->value("type-kind", "") == "arr") slot = &(*slot)["base-type"];
			*slot = {{"type-kind","pntr"},{"mutable",false},{"base-type",{{"type-kind","prim"},{"type-name","void"}}}}; // LCOV_EXCL_BR_LINE
		}
	} else {
		requireKnownTypeNames(locNode, arr);
		f.enumName = leaf->value("enum", "");
	}
	f.type = sizedArrLevel(locNode, laidOut, false);
	f.size = inPlaceSize(f.type);
	return f;
} // LCOV_EXCL_BR_LINE

StructDef PlnSemanticAnalyzer::buildStructDef(const string& name, const json& fields,
                                              const json& locNode, bool isUnion, bool packed, int aligned)
{
	string errPrefix = locPrefix(locNode);
	StructDef def;
	def.name = name;
	def.isUnion = isUnion;
	StructPlacer placer(isUnion, packed, aligned);
	bool fieldPacked = false;
	int fieldAligned = 1;
	auto place = [&](int64_t size, int align) {
		return placer.place(size, align, fieldPacked, fieldAligned, def.hasUnalignedField);
	};
	for (auto& f : fields) {
		fieldPacked = f.value("packed", false);
		fieldAligned = f.value("aligned", 1);
		const json& vtype = f["var-type"];
		string tk = vtype.value("type-kind", "");
		string fieldName = f.value("name", "");

		if (f.contains("bits")) {
			// Only C structs have bit-fields, always of an integer type. One is
			// read and written through the unit of its type holding it; one a
			// packed struct lays across two units has none and stays unreadable.
			string tname = vtype["type-name"].get<string>();
			int64_t width = f["bits"].get<int64_t>();
			int align = elemSizeBytes(tname);
			int64_t at = placer.placeBits(width, align, fieldPacked, !fieldName.empty());
			if (fieldName.empty()) continue;
			int64_t unitBits = int64_t(align) * 8, unit = at / unitBits;
			if ((at + width - 1) / unitBits == unit) {
				def.fields.push_back({.name=fieldName, .typeKind="prim", .typeName=tname,
				                      .offset=int(unit * align), .size=align, .enumName=vtype.value("enum", ""),
				                      .bitShift=int(at - unit * unitBits), .bitWidth=int(width)});
			} else {
				def.fields.push_back({.name=fieldName, .typeKind="prim", .typeName=tname,
				                      .offset=int(at / 8), .size=int((at + width + 7) / 8 - at / 8),
				                      .unsupported="packed bit-field across two units"});
			}
			continue;
		}

		if (tk == "prim") {
			string tname = vtype["type-name"].get<string>();
			bool startsNull = f.contains("init") && isNullPtrLit(f["init"]);
			if (structDefs_.count(tname) || (startsNull && awaitsLayout(tname))) {
				auto target = structDefs_.find(tname);
				if (target != structDefs_.end() && !target->second.isComplete && !target->second.isOpaque) {
					cerr << errPrefix << PlnSaMessage::getMessage(E_IncompleteStructType, structDisplayName(tname),
					                                  target->second.incompleteReason, target->second.keyword()) << endl;
					exit(1);
				}
				int at = place(8, 8);
				// LCOV_EXCL_BR_START
				json type = {{"type-kind","pntr"}, {"base-type",{{"type-kind","struct"},{"type-name",tname}}}};
				// LCOV_EXCL_BR_STOP
				def.fields.push_back({.name=fieldName, .typeKind="owned",
				                      .offset=at, .size=8, .type=move(type), .startsNull=startsNull});
				def.ownsFields = true;
			} else {
				int sz = elemSizeBytes(tname);
				if (sz < 0) {
					cerr << errPrefix << PlnSaMessage::getMessage(unknownTypeCode(tname), tname) << endl;
					exit(1);
				}
				int at = place(sz, sz);
				def.fields.push_back({.name=fieldName, .typeKind="prim",
				                      .typeName=tname,
				                      .offset=at, .size=sz, .enumName=vtype.value("enum", "")});
			}
		} else if (tk == "embed" && isVarrAstType(vtype["base-type"])) {
			// `$[+]U`: the header laid out in the struct, as `$[+]U` lays it out in a frame.
			int at = place(24, 8);
			def.fields.push_back({.name=fieldName, .typeKind="embed-varr",
			                      .offset=at, .size=24, .type=ownedFieldType(locNode, vtype["base-type"])});
			def.ownsFields = true;
		} else if (tk == "embed" && isDictAstType(vtype["base-type"])) {
			// std/rt allocates a dictionary's header, so it cannot be laid out in the struct.
			const json& dict = vtype["base-type"];
			string shown = typeDisplayName(dictPntrType(dict["base-type"], dict.value("embedded", false)));
			cerr << errPrefix << PlnSaMessage::getMessage(E_EmbedOwningType, shown) << endl;
			exit(1);
		} else if (tk == "embed" && vtype["base-type"].value("type-kind", "") == "arr") {
			// `$[n]U`: the array laid out in the struct, as `$[n]U` lays it out in a frame.
			FieldLayout fl = inlineArrField(locNode, vtype["base-type"]);
			fl.name = fieldName;
			if (f.contains("unsupported")) fl.unsupported = f["unsupported"];
			fl.offset = place(fl.size, inPlaceAlign(fl.type));
			// Its owned elements' slots are built with the struct.
			if (ownsElems(fl.type)) def.ownsFields = true;
			const json* leaf = isArrLevel(fl.type) ? &arrElemType(fl.type) : &fl.type;
			if (leaf->value("type-kind", "") == "struct" // LCOV_EXCL_BR_LINE
			    && structDefs_.at((*leaf)["type-name"].get<string>()).hasUnalignedField)
				def.hasUnalignedField = true;
			def.fields.push_back(move(fl));
		} else if (tk == "embed") {
			if (vtype["base-type"].value("type-kind", "") != "prim") {
				cerr << errPrefix << PlnSaMessage::getMessage(E_EmbedElemNotStruct,
				                                  typeDisplayName(vtype["base-type"])) << endl;
				exit(1);
			}
			string structName = vtype["base-type"]["type-name"].get<string>();
			if (!structDefs_.count(structName)) {
				PlnSaMessageCode code = elemSizeBytes(structName) >= 0 ? E_EmbedElemNotStruct : E_UnknownType;
				cerr << errPrefix << PlnSaMessage::getMessage(code, structName) << endl;
				exit(1);
			}
			const StructDef& sub = structDefs_.at(structName);
			if (!sub.isComplete) {
				cerr << errPrefix << PlnSaMessage::getMessage(E_IncompleteStructType, structDisplayName(structName),
				                                  sub.incompleteReason, sub.keyword()) << endl;
				exit(1);
			}
			if (sub.ownsFields) def.ownsFields = true;
			int align = sub.maxAlign;
			int at = place(sub.totalSize, align);
			if (sub.hasUnalignedField) def.hasUnalignedField = true;
			if (!f.contains("name")) {
				// A C11 anonymous member: promote its fields so every consumer
				// finds s.a as an ordinary field of the owner. sub was registered
				// first, so its own anonymous members are already promoted.
				for (FieldLayout fl : sub.fields) {
					fl.offset += at;
					def.fields.push_back(fl);
				}
				continue;
			}
			def.fields.push_back({.name=fieldName, .typeKind="embed",
			                      .typeName=structName,
			                      .offset=at, .size=sub.totalSize});
		} else if (tk == "pntr") {
			// A part is where it starts and its count, as C's `struct { T *p; size_t n; }`.
			int size = isSliceAstType(vtype) ? 16 : 8;
			FieldLayout fl{.name=fieldName, .typeKind="raw-ptr", .offset=place(size, 8), .size=size}; // LCOV_EXCL_BR_LINE
			fl.unsupported = f.value("unsupported", unsupportedPointee(pointeeLeaf(vtype)));
			if (fl.unsupported.empty()) fl.type = ptrFieldType(locNode, vtype);
			def.fields.push_back(move(fl));
		} else {
			BOOST_ASSERT(tk == "arr" || tk == "dict");
			int at = place(8, 8);
			def.fields.push_back({.name=fieldName, .typeKind="owned",
			                      .offset=at, .size=8, .type=ownedFieldType(locNode, vtype)});
			def.ownsFields = true;
		}
	}
	def.totalSize  = placer.totalSize();
	def.maxAlign   = placer.maxAlign();
	def.isComplete = true;
	// A packed struct can end inside a bit-field's unit.
	for (auto& f : def.fields) {
		if (!f.bitWidth || f.offset + f.size <= def.totalSize) continue;
		int64_t at = int64_t(f.offset) * 8 + f.bitShift;
		f.offset = int(at / 8);
		f.size = int((at + f.bitWidth + 7) / 8 - at / 8);
		f.bitShift = f.bitWidth = 0;
		f.unsupported = "packed bit-field across two units";
	}
	setFieldInits(def, fields);
	for (auto& f : fields)
		for (auto& fl : def.fields)
			if (fl.name == f.value("name", "")) fl.written = f["var-type"];
	return def;
} // LCOV_EXCL_BR_LINE

// Each initializer is a constant, analyzed here into a literal of typed
// values, which a literal leaving the field out takes and the module defining
// the struct stores (emitFieldInitFuncs): a module importing the struct needs
// none of the names the values came from.
void PlnSemanticAnalyzer::setFieldInits(StructDef& def, const json& fields)
{
	// Variables and functions are not known yet when types are declared, so a
	// value naming one is rejected before it is analyzed. An enum member is a
	// field access on its type.
	function<bool(const json&)> readsRuntime = [&](const json& e) {
		string et = e.is_object() ? e.value("expr-type", "") : "";
		if (et == "id" || et == "call" || et == "chain-call" || et == "member-call") return true;
		if (et == "field-access") return false;
		if (e.is_structured())
			for (auto& child : e)
				if (readsRuntime(child)) return true;
		return false;
	};
	function<json(const json&, const string&)> folded = [&](const json& e, const string& fieldName) -> json {
		if (isAggregateLit(e)) {
			json lit = e;
			bool named = e["expr-type"] == "dict-lit";
			for (auto& item : lit["items"])
				(named ? item["value"] : item) = folded(named ? item["value"] : item, fieldName);
			return lit;
		}
		const FoldedExpr vFolded = foldConstExpr(e);
		const json& v = *vFolded;
		if (readsRuntime(v)) {
			cerr << locPrefix(e) << PlnSaMessage::getMessage(E_FieldInitNotConst, fieldName) << endl;
			exit(1);
		}
		return v;
	};
	// The analyzed value back as a literal of the field's type: a struct by
	// name, so that one with hidden fields is written as its own module can.
	// A value reaches here typed and, from an integer to a float, converted.
	function<json(const json&, const json&, const string&, const json&)> literal
		= [&](const json& v, const json& type, const string& fieldName, const json& locNode) -> json {
		if (isFillValues(v)) {
			const json* leaf = isArrLevel(type) ? &arrElemType(type) : &type;
			json lit = {{"expr-type", "arr-fill"}, {"value", literal(v["fill"], *leaf, fieldName, locNode)}}; // LCOV_EXCL_BR_LINE
			if (locNode.contains("loc")) lit["loc"] = locNode["loc"];
			return lit;
		}
		if (isDictLitValues(v)) {
			// LCOV_EXCL_BR_START
			json lit = {{"expr-type", "dict-lit"}, {"items", json::array()}};
			for (size_t i = 0; i < v["keys"].size(); i++)
				lit["items"].push_back({{"key", v["keys"][i]},
					{"value", literal(v["values"][i], type["base-type"]["base-type"], fieldName, locNode)}});
			if (locNode.contains("loc")) lit["loc"] = locNode["loc"];
			return lit;
			// LCOV_EXCL_BR_STOP
		}
		if (v.is_array()) {
			json lit;
			if (isArrLevel(type) || isVarrStorage(type)) {
				const json& elem = isVarrStorage(type) ? type["base-type"]["base-type"] : type["base-type"];
				lit = {{"expr-type", "arr-lit"}, {"items", json::array()}}; // LCOV_EXCL_BR_LINE
				for (auto& item : v) lit["items"].push_back(literal(item, elem, fieldName, locNode));
			} else {
				const StructDef& sub = structDefs_.at(type.value("type-kind", "") == "struct"
					? type["type-name"].get<string>() : type["base-type"]["type-name"].get<string>());
				lit = {{"expr-type", "dict-lit"}, {"items", json::array()}}; // LCOV_EXCL_BR_LINE
				for (size_t k = 0; k < sub.fields.size(); k++)
					lit["items"].push_back({{"name", sub.fields[k].name}, // LCOV_EXCL_BR_LINE
						{"value", literal(v[k], fieldValueType(sub.fields[k]), fieldName, locNode)}});
			}
			if (locNode.contains("loc")) lit["loc"] = locNode["loc"];
			return lit;
		}
		const json* c = &v;
		if (c->value("expr-type", "") == "convert") c = &(*c)["src"];
		string et = c->value("expr-type", "");
		if (et != "lit-int" && et != "lit-uint" && et != "lit-flo") {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_FieldInitNotConst, fieldName) << endl;
			exit(1);
		}
		json lit = *c;
		if (locNode.contains("loc")) lit["loc"] = locNode["loc"];
		return lit;
	}; // LCOV_EXCL_BR_LINE
	for (auto& af : fields) {
		if (!af.contains("init")) continue;
		string fn = af["name"];
		auto f = find_if(def.fields.begin(), def.fields.end(), [&](const FieldLayout& l) { return l.name == fn; });
		const json& init = af["init"];
		if (f->startsNull) {
			if (af["var-type"].value("guaranteed", false)) {
				cerr << locPrefix(init) << PlnSaMessage::getMessage(E_NullToGuaranteedBorrow,
					"&" + structDisplayName(af["var-type"]["type-name"].get<string>())) << endl;
				exit(1);
			}
			continue;
		}
		json value = folded(init, fn);
		if (f->typeKind == "raw-ptr" && !isNullPtrLit(value)) {
			cerr << locPrefix(init) << PlnSaMessage::getMessage(E_FieldInitPtrNotNull, fn) << endl;
			exit(1);
		}
		f->initAst = literal(sa_field_lit_value(def.name, *f, value), fieldValueType(*f), fn, init);
		def.hasInits = true;
	}
	for (auto& f : def.fields) {
		const json* leaf = f.typeKind == "embed-arr" && isArrLevel(f.type) ? &arrElemType(f.type) : &f.type;
		string sub = f.typeKind == "embed" ? f.typeName
		           : f.typeKind == "embed-arr" && leaf->value("type-kind", "") == "struct" ? (*leaf)["type-name"].get<string>() : "";
		if (!sub.empty() && structDefs_.at(sub).hasInits) def.hasInits = true;
	}
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_expression_stmt(const json& stmt)
{
	return discardedValueStmt(stmt, sa_expr_maybe_void(stmt["body"]));
}

json PlnSemanticAnalyzer::discardedValueStmt(const json& stmt, json body)
{
	// A temp holding a call (a chained call's return values) becomes a block,
	// since only a call is lowered as an expression statement.
	if (body.value("expr-type", "") == "temp") {
		// LCOV_EXCL_BR_START
		json stmts = body["body"];
		stmts.push_back(discardedValueStmt(stmt, body["value"]));
		for (auto& r : body["release"])
			stmts.push_back(r);
		return {{"stmt-type","block"},{"body",move(stmts)}};
		// LCOV_EXCL_BR_STOP
	} // LCOV_EXCL_LINE -- only exception cleanup is attributed here
	if (body.value("_noreturn", false)) safety_.noteReturned();
	// A discarded struct is written into the frame and only what it owns released.
	if (isStructRetCall(body)) {
		// LCOV_EXCL_BR_START
		string temp = "__tmp_" + to_string(tempVarCounter_++);
		json st = body["value-type"];
		json stmts = declareStructRet(temp, st, move(body), VarStorage::Frame);
		json release = frameStructRelease(temp, st);
		if (!release.is_null()) stmts.push_back(move(release));
		return {{"stmt-type","block"},{"body",move(stmts)}};
		// LCOV_EXCL_BR_STOP
	}
	// A discarded block returned by a call has no other owner.
	if (isExpiringOwned(body)) {
		// LCOV_EXCL_BR_START
		string temp = "__tmp_" + to_string(tempVarCounter_++);
		const json& st = body["value-type"];
		json decl = {{"stmt-type","var-decl"},
		             {"vars",json::array({{{"name",temp},{"var-type",st},{"init",body}}})}};
		return {{"stmt-type","block"},{"body",json::array({decl, makeOwnedFreeStmt(temp, st)})}};
		// LCOV_EXCL_BR_STOP
	}
	string et = body.value("expr-type", "");
	if (et != "call" && et != "call-ptr") {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ExprStmtNotCall) << endl;
		exit(1);
	}
	return {
		{"stmt-type", "expr"},
		{"body", body}
	}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// The common type of a literal's numbers, as operands of a binary operator
// take one; null when an item is not a number. Rows are walked down to their
// numbers; a dictionary literal gives its values.
json PlnSemanticAnalyzer::numberLitType(const json& items, const json& stmt, const string& name)
{
	const PlnType* common = nullptr;
	for (auto& item : items) {
		const json& value = item.contains("key") ? item["value"] : item;
		const PlnType* t = nullptr;
		if (value.value("expr-type", "") == "arr-lit") {
			json rowType = numberLitType(value["items"], stmt, name);
			if (rowType.is_null()) return nullptr;
			t = registry_.fromJson(rowType);
		} else if (value.contains("expr-type")) {
			json vt = takesExpectedType(value) ? literalDefaultType(value) : knownValueType(value);
			if (vt.is_object()) t = registry_.fromJson(vt);
		}
		bool number = t && (isFloatPrim(t) || isIntegerPrim(t))
			&& static_cast<const PrimType*>(t)->name != PrimType::Name::Bool;
		if (!number) return nullptr;
		common = common ? usualArithConv(common, t) : t;
	}
	return common ? registry_.toJson(common) : json();
}

json PlnSemanticAnalyzer::sa_mask_var_decl(const json& stmt)
{
	const json& var = stmt["vars"][0];
	const string& name = var["name"].get_ref<const string&>();
	const string& typeName = var["var-type"]["type-name"].get_ref<const string&>();
	if (!var.contains("init")) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_MaskVarNoInit, name, typeName) << endl;
		exit(1);
	}
	json init = sa_mask(var["init"], typeName, E_MaskVarNotMask, name);
	declareVar(name, maskType(typeName), &stmt);
	return json::array({{{"stmt-type","var-decl"}, // LCOV_EXCL_BR_LINE
		{"vars",json::array({{{"name",name},{"var-type",maskType(typeName)},{"init",move(init)}}})}}}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_pack_var_decl(const json& stmt)
{
	const json& var = stmt["vars"][0];
	const string& name = var["name"].get_ref<const string&>();
	const string& typeName = var["var-type"]["type-name"].get_ref<const string&>();
	if (!var.contains("init")) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_PackVarNoInit, name, typeName) << endl;
		exit(1);
	}
	json init = sa_pack(var["init"], typeName, name);
	json type = init["value-type"];
	declareVar(name, type, &stmt);
	return json::array({{{"stmt-type","var-decl"}, // LCOV_EXCL_BR_LINE
		{"vars",json::array({{{"name",name},{"var-type",move(type)},{"init",move(init)}}})}}}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// Gives a variable declared without a type the type of its initializer
// (SpecAndDesign 3.4). A literal is typed here, as its analysis depends on the
// type; any other initializer is analyzed now, once, and kept for the
// declaration to use.
void PlnSemanticAnalyzer::inferVarType(const json& stmt, json& var)
{
	const string name = var["name"].get<string>();
	const json& at = var.contains("loc") ? var : stmt;
	auto fail = [&](PlnSaMessageCode code) {
		cerr << locPrefix(at) << PlnSaMessage::getMessage(code, name) << endl;
		exit(1);
	};
	if (findVar(name)) fail(E_UntypedVarRedeclared);
	if (!var.contains("init")) fail(E_UntypedVarNoInit);
	const json& init = var["init"];
	for (const string& simd : {maskTypeOf(init), packTypeOf(init)})
		if (!simd.empty()) {
			var["var-type"] = {{"type-kind","prim"},{"type-name",simd}}; // LCOV_EXCL_BR_LINE
			return;
		}
	const json folded = foldConstExpr(init).copy();
	string et = folded.value("expr-type", "");
	json type;
	if (et == "lit-str") {
		type = {{"type-kind","pntr"},{"mutable",false},{"base-type",
			{{"type-kind","arr"},{"specifier","raw"},{"size-expr",nullptr},
			 {"base-type",{{"type-kind","prim"},{"type-name","uint8"}}}}}}; // LCOV_EXCL_BR_LINE
	} else if (isAggregateLit(folded)) {
		const json& items = folded["items"];
		json elem = items.empty() ? json() : numberLitType(items, stmt, name);
		bool keyed = !items.empty() && items[0].contains("key");
		if (elem.is_null() || keyed != (et == "dict-lit")) fail(E_VarTypeNotInferred);
		type = astTypeOf(elem);
		if (keyed) {
			type = {{"type-kind","dict"},{"base-type",move(type)}}; // LCOV_EXCL_BR_LINE
		} else {
			// Each level's size is the literal's.
			for (const json* row = &items; ; row = &(*row)[0]["items"]) {
				type = {{"type-kind","arr"},{"specifier","raw"},{"size-expr",nullptr},{"base-type",move(type)}}; // LCOV_EXCL_BR_LINE
				if ((*row)[0].value("expr-type", "") != "arr-lit") break;
			}
		}
	} else if (var.value("ownership-transfer", false)) {
		json vt = knownValueType(init);
		if (vt.is_object()) type = astTypeOf(vt);
		else sa_expression(init);  // reports what makes it untypable, such as an undefined name
	} else if (takesExpectedType(init) && literalDefaultType(init).is_object()) {
		type = astTypeOf(literalDefaultType(init));
	} else if (!isNullPtrLit(folded)) {
		json sa = sa_expression(init);
		if (sa.contains("value-type") && !isNullPtrLit(sa)) {
			const json& vt = sa["value-type"];
			type = isFuncPtr(vt) ? vt : astTypeOf(vt);
			// A value type carries no '&'; it is the callee's or the location's, as written.
			bool guaranteed = et == "call" ? returnsGuaranteed(folded["name"].get<string>())
				: safety_.writtenTypeAt(init, placeOrNull(partPlace(init, sa))).value("guaranteed", false);
			if (type.is_object() && guaranteed) type["guaranteed"] = true;
			var["_sa-init"] = move(sa);
		}
	}
	if (!type.is_object()) fail(E_VarTypeNotInferred);
	type.erase("embedded");
	var["var-type"] = move(type);
	var.erase("loc");
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_var_decl(const json& stmt)
{
	const json& declVars = stmt["vars"];
	bool untyped = any_of(declVars.begin(), declVars.end(), [](const json& v) { return !v.contains("var-type"); });
	// A variable without a type is declared once those before it are, since its
	// initializer, analyzed to type it, may read them.
	bool simd = any_of(declVars.begin(), declVars.end(), [](const json& v) {
		return v.contains("var-type") && (writesMaskType(v["var-type"]) || writesPackType(v["var-type"])); });
	if ((untyped || simd) && declVars.size() > 1) {
		json result = json::array();
		for (auto& v : declVars) {
			json one = stmt;
			one["vars"] = json::array({v});
			for (auto& s : sa_var_decl(one)) result.push_back(move(s));
		}
		return result;
	}
	json stmt2 = stmt;
	if (untyped) inferVarType(stmt2, stmt2["vars"][0]);
	if (writesMaskType(stmt2["vars"][0]["var-type"]) && !packVar_.empty()) return sa_mask_var_decl(stmt2);
	if (writesPackType(stmt2["vars"][0]["var-type"])) return sa_pack_var_decl(stmt2);
	vector<VarStorage> storage;
	bool takes = false;
	for (auto& var : stmt2["vars"]) {
		storage.push_back(takeVarStorage(var["var-type"]));
		var["var-type"] = resolveKnownType(stmt2, var["var-type"]);
		const json& written = var["var-type"];
		if (!var.contains("init")) requireNoGuaranteedBorrow(stmt2, var["name"], written);
		if (!initReadsPlace(var)) noteVarInitChecks(var, nullptr, stmt2);
		if (var.contains("init")) var["init"] = strLitAsBytes(var["init"], var["var-type"], var["name"]);
		takes = takes || var.value("ownership-transfer", false);
	}
	if (!takes)
		return sa_resolved_var_decl(stmt2, move(storage));
	// A `<<=` initializer is evaluated (and its owner reset) before its variable
	// is declared, so each variable is declared on its own, in order.
	// LCOV_EXCL_BR_START
	json result = json::array();
	const json& vars = stmt2["vars"];
	for (size_t i = 0; i < vars.size(); i++) {
		json one = stmt2, takenPlace;
		one["vars"] = json::array({vars[i]});
		if (vars[i].value("ownership-transfer", false)) {
			json& var = one["vars"][0];
			json srcPlace;
			var["init"] = takeOverInit(one, var, storage[i], result, srcPlace);
			if (initReadsPlace(vars[i])) noteVarInitChecks(vars[i], placeOrNull(srcPlace), one);
			takenPlace = move(srcPlace);
			var.erase("ownership-transfer");
			// The next variable's initializer runs after this one has taken it.
			safety_.applyPendingGiven();
		}
		for (auto& s : sa_resolved_var_decl(one, {storage[i]}))
			result.push_back(move(s));
		if (vars[i].value("ownership-transfer", false)) safety_.noteTakenOver(vars[i]["init"], vars[i]["name"], placeOrNull(takenPlace));
	}
	return result;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// What an initializer names when it is a location, or what '@' borrows of one.
static const json& initLocation(const json& init)
{
	const json* e = &init;
	for (string et = e->value("expr-type", ""); et == "transfer" || et == "cast"; et = e->value("expr-type", ""))
		e = &(*e)[et == "transfer" ? "value" : "src"];
	return e->value("expr-type", "") == "addr-of" ? (*e)["object"] : *e;
}

// The checks of an initializer that read where it is run once it is analyzed
// when it is part of a location, whose place the analysis finds.
bool PlnSemanticAnalyzer::initReadsPlace(const json& var) const
{
	return var.contains("init") && isPartExpr(initLocation(var["init"]));
}

void PlnSemanticAnalyzer::noteVarInitChecks(const json& var, const json* initPlace, const json& locNode)
{
	const json& written = var["var-type"];
	bool isBorrow = written.value("type-kind", "") == "pntr";
	bool maybe = var.contains("init") ? safety_.valueMayBeEmpty(var["init"], initPlace) : isBorrow;
	safety_.noteDeclaring(var["name"], written, maybe && !written.value("guaranteed", false), maybe || isBorrow);
	if (var.contains("init")) safety_.noteVarInit(written, var["init"], locNode, initPlace);
}

json PlnSemanticAnalyzer::takeOverInit(const json& stmt, json& var, VarStorage storage, json& pre, json& srcPlace)
{
	const string& name = var["name"].get<string>();
	if (storage == VarStorage::Frame) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TakeIntoFrameVar, name) << endl;
		exit(1);
	}
	json owned = ownedTypeOf(stmt, var["var-type"]);
	if (owned.is_null()) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_TransferToNonOwnedVar, name, "<<=") << endl;
		exit(1);
	}
	json value = giveValue(var["init"], stmt, "<<=", pre, pre, &srcPlace);
	checkMoveShape(stmt, value, owned, /*inherits=*/true);
	// A length the declaration leaves to run time is the one the array has,
	// held in a temp so that the level stays one known only at run time.
	// LCOV_EXCL_BR_START
	if (hasRunSize(owned)) {
		json lens = valueLens(value);
		const json u64 = {{"type-kind","prim"},{"type-name","uint64"}};
		json* level = &var["var-type"];
		size_t k = 0;
		for (const json* t = &owned; t; t = rowBelow(*t), level = &(*level)["base-type"], k++) {
			if (!t->value("run-size", false)) continue;
			string temp = "__len_" + to_string(tempVarCounter_++);
			declareVar(temp, u64);
			pre.push_back({{"stmt-type","var-decl"},
			               {"vars",json::array({{{"name",temp},{"var-type",u64},{"init",wrapConvert(lens[k], u64)}}})}});
			(*level)["size-expr"] = {{"expr-type","id"},{"name",temp}};
		}
	}
	// LCOV_EXCL_BR_STOP
	value["value-type"] = owned;
	return {{"expr-type", "pinned"}, {"sa", move(value)}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_resolved_var_decl(const json& stmt2, vector<VarStorage> storage)
{
	storage.resize(stmt2["vars"].size(), VarStorage::Heap);
	auto isArrInit = [](const json& var) {
		const json& vt = var["var-type"];
		return (vt.value("type-kind", "") == "arr" || isDictAstType(vt)) && var.contains("init");
	};
	auto isLitInit = [](const json& var) { return var.contains("init") && isAggregateLit(var["init"]); };
	auto isStructInit = [&](const json& var) {
		return var["var-type"].value("type-kind", "") == "prim" && var.contains("init")
			&& structDefs_.count(var["var-type"].value("type-name", ""));
	};
	auto ownRun = [&](const json& var) { return isArrInit(var) || isLitInit(var) || isStructInit(var); };

	// The lowering paths below apply one var-type to every var in a statement,
	// so the declaration is split into runs of equal var-type. The comparison
	// includes loc, so only vars inheriting the same source type node (`[f()]int32 a, b`)
	// share one evaluation of its size expression. Each array literal fixes its own
	// variable's size (`[]int32 a = [1,2], b = [1,2,3]`), so it always gets its own run,
	// as does an array initialized by copying another one or a struct literal.
	// An initialized struct gets its own run too: a copy or a call returning into
	// it runs after the var-decl, so a shared run would break left-to-right order
	// (`Pair a = b, c = mutate(@!b);`).
	json result = json::array();
	const json& vars = stmt2["vars"];
	size_t begin = 0;
	for (size_t i = 1; i <= vars.size(); i++) {
		if (i < vars.size() && vars[i]["var-type"] == vars[i-1]["var-type"]
				&& storage[i] == storage[i-1] && !ownRun(vars[i]) && !ownRun(vars[i-1]))
			continue;
		json run = stmt2;
		run["vars"] = json(vars.begin() + begin, vars.begin() + i);
		json lowered;
		if (isLitInit(vars[begin]) && !isArrInit(vars[begin]))
			lowered = sa_struct_lit_var_decl(run, storage[begin]);
		else if (!isArrInit(vars[begin]))
			lowered = sa_var_decl_group(run, storage[begin]);
		else {
			string initKind = vars[begin]["init"].value("expr-type", "");
			if (isDictAstType(vars[begin]["var-type"]) && initKind == "dict-lit")
				lowered = sa_dict_lit_var_decl(run, storage[begin]);
			else if (initKind == "arr-lit" || initKind == "arr-fill")
				lowered = sa_arr_lit_var_decl(run, storage[begin]);
			else
				lowered = sa_arr_copy_var_decl(run, storage[begin]);
		}
		for (auto& s : lowered)
			result.push_back(move(s));
		begin = i;
	}
	return result;
} // LCOV_EXCL_LINE

json PlnSemanticAnalyzer::sa_arr_copy_var_decl(const json& stmt, VarStorage storage)
{
	json var = stmt["vars"][0];
	string name = var["name"];
	// Evaluated before the declaration so the variable is not in scope in its
	// own initializer.
	// A struct literal has no type until it is analyzed as the element.
	string initKind = var["init"].value("expr-type", "");
	bool dict = isDictAstType(var["var-type"]);
	FillLeaf leaf = fillLeafOfWritten(var["var-type"]);
	// A dictionary given a '{...}' literal was lowered before reaching here.
	bool structLit = initKind == "dict-lit" && leaf == FillLeaf::Struct;
	json src = structLit ? json() : var.contains("_sa-init") ? var["_sa-init"] : sa_expression(var["init"]);
	if (!structLit && initReadsPlace(var)) noteVarInitChecks(var, placeOrNull(partPlace(var["init"], src)), stmt);
	if (structLit || (!dict && fillsArr(src, leaf))) {
		// One value of the element type fills the array. Analyzed again for the
		// element type, as a literal needs, unless a call makes that unsafe.
		json fill = {{"expr-type", "arr-fill"}, {"value", var["init"]}}; // LCOV_EXCL_BR_LINE
		if (var["init"].contains("loc")) fill["loc"] = var["init"]["loc"];
		if (!structLit && hasCall(var["init"])) fill["_sa-value"] = move(src);
		json run = stmt;
		run["vars"][0]["init"] = move(fill);
		run["vars"][0].erase("_sa-init");
		return sa_arr_lit_var_decl(run, storage);
	}
	// A heap `[+]T` or `[n]T` takes over a returned block instead of copying from it.
	if (storage == VarStorage::Heap && isExpiringOwned(src)) {
		json vt = takeOverType(stmt, var["var-type"]);
		if (!vt.is_null() && src["value-type"] == vt)
			return sa_arr_var_decl(stmt, storage, arrVarStorage(stmt, var["var-type"]), false, &src);
	}
	json declStmt = stmt;
	declStmt["vars"][0].erase("init");
	json result = sa_var_decl_group(declStmt, storage);
	const json& vt = *findVar(name);
	json dst = {{"expr-type","id"},{"name",name},{"var-type",vt},{"value-type",vt}}; // LCOV_EXCL_BR_LINE
	result.push_back(makeCopyStmt(stmt, dst, src, CopyInto::New));
	return result;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_var_decl_group(const json& stmt2, VarStorage storage)
{
	const json& vtype = stmt2["vars"][0]["var-type"];
	string tk = vtype.value("type-kind", "");

	string spec = vtype.value("specifier", "");
	// std/rt allocates a dictionary's header, so it cannot be laid out in the frame.
	if (isDictAstType(vtype) && storage == VarStorage::Frame) {
		string shown = typeDisplayName(dictPntrType(vtype["base-type"], vtype.value("embedded", false)));
		cerr << locPrefix(stmt2) << PlnSaMessage::getMessage(E_FrameVarType, shown) << endl;
		exit(1);
	}
	if (isDictAstType(vtype) || (tk == "arr" && (spec == "variable" || spec == "raw")))
		return sa_arr_var_decl(stmt2, storage);
	if (tk == "prim" && structDefs_.count(vtype.value("type-name", "")))
		return sa_struct_var_decl(stmt2, storage);
	if (storage == VarStorage::Frame) {
		cerr << locPrefix(stmt2) << PlnSaMessage::getMessage(E_FrameVarType, typeDisplayName(vtype)) << endl;
		exit(1);
	}

	json borrowType = normalizeArrBorrowType(stmt2, vtype);
	bool isArrBorrow = borrowType.contains("arr-size");
	bool reshaped = borrowType != vtype;

	json sa_stmt = {{"stmt-type", "var-decl"}, {"vars", json::array()}}; // LCOV_EXCL_BR_LINE
	for (auto& var : stmt2["vars"]) {
		string name = var["name"];
		json sa_var = var;
		sa_var.erase("_sa-init");
		json varType = deepNormalizePrimToStruct(stmt2, reshaped ? borrowType : var["var-type"]);
		sa_var["var-type"] = varType;
		PlnSaSafety::HeldOrigins origins;
		json sliceCount = lenLit(0);
		if (var.contains("init")) {
			// Evaluate init before declaring the variable so that the variable
			// itself is not in scope during its own initializer (e.g. `int32 z = z+1`
			// should be an error, not silently read uninitialized z).
			const PlnType* toType = registry_.fromJson(varType);
			json init = var.contains("_sa-init") ? var["_sa-init"]
				: typedNull(sa_expression_for(literalConversion(var["init"], varType), varType), varType);
			if (isSliceType(varType)) init = asSlice(move(init), stmt2, sliceCount);
			if (initReadsPlace(var)) noteVarInitChecks(var, placeOrNull(partPlace(var["init"], init)), stmt2);
			if (isArrBorrow)
				checkArrBorrowBinding(stmt2, var["init"], init, varType);
			init = convertForBinding(stmt2, init, toType, varType);
			checkElemShape(stmt2, init, varType);
			checkBorrowSource(stmt2, init, varType);
			checkPtrPermission(stmt2, init["value-type"], varType);
			checkRangeBorrowBinding(stmt2, var["init"], varType);
			if (safety_.mayHoldBorrow(varType)) origins = safety_.heldBy(var["init"], &init, isOwnedBlock(varType));
			sa_var["init"] = init;
		}
		declareVar(name, varType, &stmt2);
		safety_.setHeld(name, origins);
		sa_stmt["vars"].push_back(sa_var);
		if (isSliceType(varType)) {
			const json u64 = {{"type-kind","prim"},{"type-name","uint64"}}; // LCOV_EXCL_BR_LINE
			declareVar("__" + name + "_d0", u64);
			sa_stmt["vars"].push_back({{"name","__" + name + "_d0"},{"var-type",u64},{"init",wrapConvert(sliceCount, u64)}}); // LCOV_EXCL_BR_LINE
		} // LCOV_EXCL_LINE -- only exception cleanup is attributed here
	}
	return json::array({sa_stmt}); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_arr_size_expr(const json& stmt, const json& sizeExprAst)
{
	const PlnType* uint64Type = registry_.prim(PrimType::Name::Uint64);
	json sz = sa_expression(sizeExprAst, uint64Type);
	if (!sz.contains("value-type")) return sz;
	const PlnType* t = registry_.fromJson(sz["value-type"]);
	bool is_int = t->kind == PlnType::Kind::Prim && !isFloatPrim(t);
	if (!is_int) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ArraySizeNotInteger) << endl;
		exit(1);
	}
	// A constant length is an int64, as `len` gives it.
	string et = sz["expr-type"];
	if ((et == "lit-int" || et == "lit-uint") && !intLiteralFits(sz["value"], PrimType::Name::Int64)) {
		cerr << locPrefix(sz) << PlnSaMessage::getMessage(E_IntLiteralOutOfRange,
			sz["value"].get<string>(), "int64") << endl;
		exit(1);
	}
	// Every user of the size (a uint64 length variable, the byte-count
	// math) reads it as 8 bytes, so a narrower value -- a variable, an
	// expression, or a macro-folded lit-int that keeps its C-declared type --
	// must be widened here.
	if (t != uint64Type)
		sz = wrapConvert(sz, registry_.toJson(uint64Type));
	return sz;
} // LCOV_EXCL_LINE

// Fills an omitted dimension with `count`; otherwise returns the declared
// size, which must be a compile-time constant.
string PlnSemanticAnalyzer::arrLitDimSize(const json& stmt, const string& name, json& sizeExpr, size_t count)
{
	if (sizeExpr.is_null()) {
		sizeExpr = {{"expr-type", "lit-uint"}, {"value", to_string(count)}}; // LCOV_EXCL_BR_LINE
		return to_string(count);
	}
	json sz = sa_arr_size_expr(stmt, sizeExpr);
	const json& lit = sz.value("expr-type", "") == "convert" ? sz["src"] : sz;
	string et = lit.value("expr-type", "");
	if (et != "lit-int" && et != "lit-uint") {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ArrLitSizeNotConst, name) << endl;
		exit(1);
	}
	return lit["value"].get<string>();
} // LCOV_EXCL_BR_LINE

// An omitted fixed size is the literal's count (of its first row, for a
// row's size); a `[+]T` row takes any count. Returns the top level's size.
string PlnSemanticAnalyzer::fillArrLitSizes(const json& stmt, const string& name, json& varType, const json& items)
{
	static const json noRows = json::array();
	json* level = &varType;
	const json* rows = &items;
	string declared;
	for (bool top = true; level->value("type-kind", "") == "arr"; top = false) {
		bool isVarr = isVarrAstType(*level);
		if (!isVarr && (*level)["size-expr"].is_null() && rows->empty()) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ArrLitEmptySize, name) << endl;
			exit(1);
		}
		if (top || !isVarr) {
			string size = arrLitDimSize(stmt, name, (*level)["size-expr"], rows->size());
			if (top) declared = size;
		}
		rows = !rows->empty() && (*rows)[0].contains("items") ? &(*rows)[0]["items"] : &noRows;
		level = &(*level)["base-type"];
	}
	return declared;
} // LCOV_EXCL_LINE

// A string where a uint8 array is expected is the array literal of its bytes,
// sized as C sizes it: with its NUL where the array takes its size from the
// string or has room, without it where the size is the string's length, and
// zeros after it in a larger array. Rows of an array or dictionary literal are
// replaced the same way; anything else is returned as it is.
json PlnSemanticAnalyzer::strLitAsBytes(const json& value, const json& astType, const string& name)
{
	string tk = astType.is_object() ? astType.value("type-kind", "") : ""; // LCOV_EXCL_BR_LINE
	if (tk != "arr" && tk != "dict") return value;
	const json& elem = astType["base-type"];
	string et = value.value("expr-type", "");
	if (et == "arr-lit" || et == "dict-lit") {
		if (tk == "arr" && et == "dict-lit") return value;
		json out = value;
		for (auto& item : out["items"]) {
			json& row = et == "dict-lit" ? item["value"] : item;
			row = strLitAsBytes(row, elem, name);
		}
		return out;
	}
	if (tk != "arr" || elem.value("type-kind", "") != "prim" || elem.value("type-name", "") != "uint8") return value; // LCOV_EXCL_BR_LINE
	const FoldedExpr strFolded = foldConstExpr(value);
	const json& str = *strFolded;
	if (str.value("expr-type", "") != "lit-str") return value;
	string bytes = strLitBytes(str["value"].get<string>());

	int64_t size = -1;
	if (astType.value("specifier", "") != "variable" && !astType["size-expr"].is_null()) { // LCOV_EXCL_BR_LINE
		const FoldedExpr nFolded = foldConstExpr(astType["size-expr"]);
		const json& n = *nFolded;
		string nt = n.value("expr-type", "");
		if (nt == "lit-int" || nt == "lit-uint") {
			string v = n["value"].get<string>();
			bool hex = v.size() > 2 && v[0] == '0' && (v[1] == 'x' || v[1] == 'X');
			size = stoll(v, nullptr, hex ? 16 : 10);
		}
	}
	size_t count = bytes.size() + 1;
	if (size >= 0) {
		if (uint64_t(size) < bytes.size()) {
			cerr << locPrefix(value) << PlnSaMessage::getMessage(E_StrLitTooLong,
				name, to_string(size), to_string(bytes.size())) << endl;
			exit(1);
		}
		count = size;
	}
	// LCOV_EXCL_BR_START
	json items = json::array();
	for (size_t i = 0; i < count; i++) {
		json b = {{"expr-type", "lit-uint"}, {"value", to_string(i < bytes.size() ? (unsigned char)bytes[i] : 0)}};
		if (value.contains("loc")) b["loc"] = value["loc"];
		items.push_back(move(b));
	}
	json lit = {{"expr-type", "arr-lit"}, {"items", move(items)}};
	if (value.contains("loc")) lit["loc"] = value["loc"];
	return lit;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_arr_lit_var_decl(const json& stmt, VarStorage storage)
{
	const json& var = stmt["vars"][0];
	// A literal stored through a temp is reported by the store's target.
	string name = var.value("lit-name", var["name"].get<string>());
	bool fill = var["init"]["expr-type"] == "arr-fill";
	static const json noItems = json::array(); // LCOV_EXCL_BR_LINE
	const json& items = fill ? noItems : var["init"]["items"];

	json declStmt = stmt;
	json& declVar = declStmt["vars"][0];
	declVar.erase("init");
	declVar.erase("lit-name");

	string declared;
	if (fill) checkArrFillLength(stmt, name, declVar["var-type"]);
	else declared = fillArrLitSizes(stmt, name, declVar["var-type"], items);
	Storage st = arrVarStorage(stmt, declVar["var-type"]);
	ArrLitShape shape = arrLitShape(stmt, name, st.type, true, fill);
	shape.writtenLeaf = safety_.writtenLeafOf(safety_.writtenTypeAt({{"expr-type","id"},{"name",name}})); // LCOV_EXCL_BR_LINE

	// Elements are analyzed before the variable is declared, so an element
	// cannot read the array it is initializing.
	json values = sa_arr_lit_values(var["init"], shape, name);

	// A variable-length array's size is its length.
	bool isVarr = isVarrStorage(st.type);
	if (isVarr && !fill && stoull(declared) < items.size()) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ArrLitCountMismatch,
		                                  name, declared, to_string(items.size())) << endl;
		exit(1);
	}
	if (!fill) checkArrLitCount(stmt, items, name, shape);

	json result = sa_arr_var_decl(declStmt, storage, st, isVarr);
	if (fill) {
		if (!zeroFillByCalloc(result, declVar["name"], values["fill"]))
			emitArrLitAssigns({{"expr-type", "id"}, {"name", declVar["name"]}}, shape, values, result); // LCOV_EXCL_BR_LINE
	} else if (!staticArrLitData(result, declVar["name"], shape, values))
		emitArrLitAssigns({{"expr-type", "id"}, {"name", declVar["name"]}}, shape, values, result); // LCOV_EXCL_BR_LINE
	safety_.noteLitOrigins(declVar["name"], var["init"], *findVar(declVar["name"]));
	return result;
} // LCOV_EXCL_BR_LINE

// A global's frame block, which sa_global_decl makes static, takes the literal
// as its initial data when every element is a constant number laid out in
// place. Otherwise every element is stored: storing only the others in ..init
// would let a function the initializer calls see the constants early.
bool PlnSemanticAnalyzer::staticArrLitData(json& decl, const string& name, const ArrLitShape& shape,
                                           const json& values)
{
	if (!globalInitTopScope_ || name != globalInitName_ || shape.structDef)
		return false;
	json* init = nullptr;
	for (auto& s : decl)
		if (s.value("stmt-type", "") == "var-decl" && s["vars"][0]["name"] == name)
			init = &s["vars"][0]["init"];
	if (!init || init->value("expr-type", "") != "frame-alloc")
		return false;
	for (const json* t = &(*init)["value-type"]; (*t)["base-type"].value("type-kind", "") == "pntr";
	     t = &(*t)["base-type"])
		if (!t->value("embedded", false))
			return false;

	json data = json::array();
	auto flatten = [&](auto& self, const json& vs) -> bool {
		for (auto& v : vs) {
			if (v.is_array()) {
				if (!self(self, v)) return false;
				continue;
			}
			string et = v.value("expr-type", "");
			if (et != "lit-int" && et != "lit-uint" && et != "lit-flo")
				return false;
			data.push_back(v["value"]);
		}
		return true;
	};
	if (!flatten(flatten, values))
		return false;
	(*init)["data"] = {{"type", shape.leaf}, {"values", move(data)}}; // LCOV_EXCL_BR_LINE
	return true;
} // LCOV_EXCL_BR_LINE

// The levels of an already declared array, down to the elements a literal can
// give: numeric values or structs (stored in place or owned). A fixed level's
// size must be a compile-time constant.
PlnSemanticAnalyzer::ArrLitShape PlnSemanticAnalyzer::arrLitShape(const json& locNode, const string& name,
                                                                  const json& saType, bool varrTop, bool anySize)
{
	ArrLitShape shape = {{}, {}, nullptr};
	const json* t = &saType;
	while ((isArrLevel(*t) && (t == &saType || isRow(*t)))
	       || ((isVarrStorage(*t) || isDictStorage(*t)) && (varrTop || !shape.levels.empty()))) {
		if (isVarrStorage(*t) || isDictStorage(*t)) {
			shape.levels.push_back(isDictStorage(*t) ? ArrLitLevel{-1, json(), *t} : ArrLitLevel{-1, *t, json()});
			t = &(*t)["base-type"]["base-type"];
			continue;
		}
		if (!t->contains("arr-size") && !anySize) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_ArrLitSizeNotConst, name) << endl;
			exit(1);
		}
		shape.levels.push_back({t->value("arr-size", int64_t(-1)), json()});
		t = &(*t)["base-type"];
	}
	const json& leaf = *t;
	string leafKind = leaf.value("type-kind", "");
	shape.leaf = leaf;
	// Only an empty initializer comes before its elements' layout.
	if (isStructStorage(leaf) && awaitsLayout(leaf["base-type"]["type-name"]))
		return shape;
	if (isStructStorage(leaf))
		shape.structDef = &requireCompleteStruct(leaf["base-type"]["type-name"].get<string>(), locNode);
	else if (leafKind == "struct")
		shape.structDef = &requireCompleteStruct(leaf["type-name"].get<string>(), locNode);
	else
		BOOST_ASSERT(leafKind == "prim" || isBorrowValue(leaf));
	return shape;
} // LCOV_EXCL_BR_LINE

// The values level by level: a row is an array of the next level's values,
// a dictionary {keys, values} with its keys as `lit-str`s, and a struct
// element is the array sa_struct_lit gives.
json PlnSemanticAnalyzer::sa_arr_lit_values(const json& lit, const ArrLitShape& shape, const string& name, size_t depth)
{
	bool isRow = depth + 1 < shape.levels.size();
	const PlnType* elemType = shape.structDef || isRow ? nullptr : registry_.fromJson(shape.leaf);
	bool isDict = !shape.levels[depth].dict.is_null();
	string litKind = lit.value("expr-type", "");
	auto leafValue = [&](const json& item, json value) {
		json place = partPlace(item, value);
		safety_.noteLitItem(item, place);
		value = convertForBinding(item, value, elemType, shape.leaf);
		if (isBorrowValue(shape.leaf)) {
			checkBorrowSource(item, value, shape.leaf);
			checkPtrPermission(item, value["value-type"], shape.leaf);
			safety_.checkGuaranteedGiven(shape.writtenLeaf, item, item, placeOrNull(place));
		}
		return value;
	};
	if (litKind == "arr-fill") {
		const json& item = lit["value"];
		// A struct literal is analyzed as the element's struct, once its shape is checked.
		string itemKind = item.value("expr-type", "");
		bool structLit = shape.structDef && itemKind == "dict-lit";
		json value;
		if (lit.contains("_sa-value")) value = lit["_sa-value"];
		else if (structLit) value = json::object();
		else if (shape.structDef) value = sa_expression(item);
		else value = typedNull(sa_expression_for(literalConversion(item, shape.leaf), shape.leaf), shape.leaf);
		if (!structLit && isArrValue(value)) {
			cerr << locPrefix(lit) << PlnSaMessage::getMessage(E_ArrLitDimMismatch, name) << endl;
			exit(1);
		}
		// A row of a `[+]T` or a dictionary has no length of its own to fill.
		for (size_t d = 0; d < shape.levels.size(); d++)
			if (!shape.levels[d].dict.is_null() || (d > 0 && !shape.levels[d].varr.is_null())) {
				cerr << locPrefix(lit) << PlnSaMessage::getMessage(E_ArrFillNoLength, name) << endl;
				exit(1);
			}
		if (structLit) return {{"fill", sa_struct_lit(item, *shape.structDef)}}; // LCOV_EXCL_BR_LINE
		if (shape.structDef) {
			const json& vt = value["value-type"];
			if (vt["base-type"]["type-name"] != shape.structDef->name) {
				cerr << locPrefix(lit) << PlnSaMessage::getMessage(E_CopyShapeMismatch,
					typeDisplayName(shape.leaf), typeDisplayName(vt)) << endl;
				exit(1);
			}
			return {{"fill", move(value)}}; // LCOV_EXCL_BR_LINE
		}
		elemType = registry_.fromJson(shape.leaf);
		return {{"fill", leafValue(item, typedNull(move(value), shape.leaf))}}; // LCOV_EXCL_BR_LINE
	}
	if (litKind != (isDict ? "dict-lit" : "arr-lit")) {
		cerr << locPrefix(lit) << PlnSaMessage::getMessage(
			litKind == "arr-lit" ? E_DictArrLit : E_ArrLitDimMismatch, name) << endl;
		exit(1);
	}
	json values = json::array();
	for (auto& entry : lit["items"]) {
		const json& item = isDict ? entry["value"] : entry;
		if (!isRow && !shape.structDef && item.value("expr-type", "") == "arr-lit") {
			cerr << locPrefix(item) << PlnSaMessage::getMessage(E_ArrLitDimMismatch, name) << endl;
			exit(1);
		}
		if (isRow) {
			values.push_back(sa_arr_lit_values(item, shape, name, depth + 1));
		} else if (shape.structDef) {
			values.push_back(sa_struct_lit(item, *shape.structDef));
		} else {
			json value = typedNull(sa_expression_for(literalConversion(item, shape.leaf), shape.leaf), shape.leaf);
			values.push_back(leafValue(item, move(value)));
		}
	}
	if (isDict) return {{"keys", dictLitKeys(lit)}, {"values", move(values)}}; // LCOV_EXCL_BR_LINE
	return values;
} // LCOV_EXCL_LINE -- only exception cleanup is attributed here

// A `[+]T` level takes any count, which its row is resized to.
void PlnSemanticAnalyzer::checkArrLitCount(const json& locNode, const json& items, const string& name,
                                           const ArrLitShape& shape, size_t depth)
{
	int64_t size = shape.levels[depth].size;
	if (size >= 0 && uint64_t(size) != items.size()) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(
			depth == 0 ? E_ArrLitCountMismatch : E_ArrLitRowSizeMismatch,
			name, to_string(size), to_string(items.size())) << endl;
		exit(1);
	}
	if (depth + 1 == shape.levels.size())
		return;
	bool isDict = !shape.levels[depth].dict.is_null();
	for (auto& entry : items) {
		const json& row = isDict ? entry["value"] : entry;
		checkArrLitCount(row, row["items"], name, shape, depth + 1);
	}
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::emitArrLitAssigns(const json& arrAst, const ArrLitShape& shape, const json& values, json& out,
                                            bool sized, size_t depth)
{
	auto indexOf = [](json array, size_t i) -> json {
		return {{"expr-type", "arr-index"}, {"array", move(array)},
		        {"index", {{"expr-type", "lit-uint"}, {"value", to_string(i)}}}}; // LCOV_EXCL_BR_LINE
	}; // LCOV_EXCL_BR_LINE
	if (isFillValues(values)) {
		emitArrFill(arrAst, shape, values, out, depth);
		return;
	}
	const json& dict = shape.levels[depth].dict;
	if (!dict.is_null()) {
		// LCOV_EXCL_BR_START
		// An existing dictionary is given the literal's keys alone.
		if (!sized)
			out.push_back({{"stmt-type","expr"},{"body",allocHelperCall(dictShape(dict), "clear", json::array({sa_expression(arrAst)}))}});
		// Each key is added, then its value written into the value the adding builds.
		const json& keys = values["keys"];
		for (size_t i = 0; i < keys.size(); i++) {
			json addr = dictValueAddr(sa_expression(arrAst), arrAst, keys[i], "put", keys[i]);
			json elemAst = {{"expr-type", "arr-index"}, {"array", pinValue(move(addr), keys[i], out)},
			                {"index", {{"expr-type", "lit-int"}, {"value", "0"}}}};
			emitArrLitElem(elemAst, shape, values["values"][i], out, depth);
		}
		return;
		// LCOV_EXCL_BR_STOP
	}
	const json& varr = shape.levels[depth].varr;
	if (!sized && !varr.is_null()) {
		// LCOV_EXCL_BR_START
		json n = {{"expr-type","lit-int"},{"value",to_string(values.size())},
		          {"value-type",{{"type-kind","prim"},{"type-name","int64"}}}};
		json resize = allocHelperCall(varrShape(varr), "resize", json::array({sa_expression(arrAst), n}));
		out.push_back({{"stmt-type","expr"},{"body",move(resize)}});
		// LCOV_EXCL_BR_STOP
	}
	for (size_t i = 0; i < values.size(); i++)
		emitArrLitElem(indexOf(arrAst, i), shape, values[i], out, depth);
} // LCOV_EXCL_BR_LINE

// An element at `depth` of what sa_arr_lit_values gives, written into the
// built element elemAst.
void PlnSemanticAnalyzer::emitArrLitElem(const json& elemAst, const ArrLitShape& shape, const json& value, json& out,
                                         size_t depth)
{
	if (depth + 1 < shape.levels.size()) {
		emitArrLitAssigns(elemAst, shape, value, out, false, depth + 1);
	} else if (shape.structDef) {
		const json& v = isFillValues(value) ? value["fill"] : value;
		if (v.is_object()) out.push_back(makeCopyStmt(elemAst, sa_expression(elemAst), v, shape.into));
		else emitStructLitAssigns(elemAst, *shape.structDef, v, out);
	} else {
		const json& leaf = isFillValues(value) ? value["fill"] : value;
		out.push_back({{"stmt-type", "arr-assign"}, {"target", sa_expression(elemAst)}, {"value", leaf}}); // LCOV_EXCL_BR_LINE
	}
} // LCOV_EXCL_BR_LINE

// Every element at `depth` and below set to the one value, by a loop per level.
// The value is evaluated once, before the loops.
void PlnSemanticAnalyzer::emitArrFill(const json& arrAst, const ArrLitShape& shape, const json& values, json& out,
                                      size_t depth)
{
	// LCOV_EXCL_BR_START
	const json u64 = {{"type-kind","prim"},{"type-name","uint64"}};
	json fill = values;
	json body = json::array();
	auto bind = [&](const string& prefix, json init) {
		string name = prefix + to_string(tempVarCounter_++);
		json type = init["value-type"];
		declareVar(name, type);
		body.push_back({{"stmt-type","var-decl"},{"vars",json::array({{{"name",name},{"var-type",type},{"init",move(init)}}})}});
		return json{{"expr-type","id"},{"name",name},{"var-type",type},{"value-type",type}};
	};
	string vet = fill["fill"].is_object() ? fill["fill"].value("expr-type", "") : "";
	// What a struct value owns is released when the fill ends.
	bool scoped = depth == 0 && shape.structDef && vet != "id";
	if (scoped) {
		enterScope();
		fill["fill"] = bindFillStruct(fill["fill"], shape, body);
	} else if (depth == 0 && !shape.structDef && vet != "lit-int" && vet != "lit-uint" && vet != "lit-flo")
		fill["fill"] = bind("__fill_", fill["fill"]);
	int64_t size = shape.levels[depth].size;
	string leafName = shape.leaf.value("type-name", "");
	if (shape.levels.size() == 1 && shape.levels[0].varr.is_null()
	    && (leafName == "uint8" || leafName == "int8" || leafName == "bool")) {
		json bytes = size >= 0 ? wrapConvert(lenLit(size), u64) : wrapConvert(valueLens(sa_expression(arrAst))[0], u64);
		body.push_back({{"stmt-type","expr"},{"body",{{"expr-type","call"},{"name","memset"},{"func-type","c"},
			{"args",json::array({sa_expression(arrAst), wrapConvert(fill["fill"], {{"type-kind","prim"},{"type-name","int32"}}),
			                     move(bytes)})}}}});
		out.push_back({{"stmt-type","block"},{"body",move(body)}});
		return;
	} // LCOV_EXCL_LINE
	json n = size >= 0 ? wrapConvert(lenLit(size), u64) : bind("__filln_", wrapConvert(valueLens(sa_expression(arrAst))[0], u64));
	json i = bind("__filli_", wrapConvert(lenLit(0), u64));
	json cond = {{"expr-type","cmp"},{"op","<"},{"left",i},{"right",n},
		{"value-type",{{"type-kind","prim"},{"type-name","bool"}}}};
	json loop = json::array();
	json elemAst = {{"expr-type","arr-index"},{"array",arrAst},{"index",{{"expr-type","id"},{"name",i["name"]}}}};
	emitArrLitElem(elemAst, shape, fill, loop, depth);
	loop.push_back({{"stmt-type","assign"},{"name",i["name"]},{"value",{{"expr-type","add"},{"left",i},
		{"right",wrapConvert(lenLit(1), u64)},{"value-type",u64}}}});
	body.push_back({{"stmt-type","while"},{"cond",move(cond)},{"body",move(loop)}});
	if (scoped) {
		size_t idx = arrayScopeVars_.size() - 1;
		for (auto& st : collectFreeStmts(idx, idx + 1)) body.push_back(move(st));
		leaveScope();
	}
	out.push_back({{"stmt-type","block"},{"body",move(body)}});
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The struct an array is filled with, in a frame temp each element is copied
// from: a literal's fields and a call are evaluated once, before the elements.
json PlnSemanticAnalyzer::bindFillStruct(const json& value, const ArrLitShape& shape, json& body)
{
	// LCOV_EXCL_BR_START
	string name = "__fill_" + to_string(tempVarCounter_++);
	json id = {{"expr-type", "id"}, {"name", name}};
	if (value.is_object() && isStructRetCall(value)) {
		const json type = value["value-type"];
		declareVar(name, type);
		for (auto& s : declareStructRet(name, type, value, VarStorage::Frame)) body.push_back(move(s));
		arrayScopeVars_.back().push_back({name, frameStructRelease(name, type), false});
	} else {
		json decl = {{"stmt-type", "var-decl"},
			{"vars", json::array({{{"name", name}, {"var-type", {{"type-kind", "prim"}, {"type-name", shape.structDef->name}}}}})}};
		if (!value.is_object()) decl["vars"][0]["_sa-lit"] = true;
		for (auto& s : sa_struct_var_decl(decl, VarStorage::Frame)) body.push_back(move(s));
		const json type = *findVar(name);
		if (value.is_object())
			body.push_back(makeCopyStmt(value, {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}},
			                            value, CopyInto::New));
		else {
			emitStructLitAssigns(id, *shape.structDef, value, body);
			noteStartsNull({name}, *shape.structDef, &value);
		}
	}
	const json type = *findVar(name);
	return {{"expr-type", "id"}, {"name", name}, {"var-type", type}, {"value-type", type}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// Each level of an array filled with one value needs its length: `[]T` and `[+]T`
// have none, and the rows of a `[+]T` none of their own.
void PlnSemanticAnalyzer::checkArrFillLength(const json& stmt, const string& name, const json& varType)
{
	for (const json* t = &varType; t->value("type-kind", "") == "arr"; t = &(*t)["base-type"])
		if ((*t)["size-expr"].is_null() || (t != &varType && isVarrAstType(*t))) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ArrFillNoLength, name) << endl;
			exit(1);
		}
}

// A zero fills one heap block as calloc gives it, with no loop.
bool PlnSemanticAnalyzer::zeroFillByCalloc(json& decl, const string& name, const json& value)
{
	if (!value.is_object()) return false;
	const json* v = &value;
	if (v->value("expr-type", "") == "convert") v = &(*v)["src"];
	string et = v->value("expr-type", "");
	string lit = v->value("value", "");
	bool zero = ((et == "lit-int" || et == "lit-uint") && lit == "0")
	         || (et == "lit-flo" && lit[0] != '-' && stold(lit) == 0);
	if (!zero) return false;
	for (auto& s : decl) {
		if (s.value("stmt-type", "") != "var-decl") continue;
		if (s["vars"][0]["name"] != name) continue;
		json& init = s["vars"][0]["init"];
		if (init.value("name", "") != "__pln_malloc") return false;
		init["name"] = "__pln_calloc";
		init["args"].push_back(wrapConvert(lenLit(1), {{"type-kind","prim"},{"type-name","uint64"}})); // LCOV_EXCL_BR_LINE
		return true;
	}
	return false;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_struct_lit_var_decl(const json& stmt, VarStorage storage)
{
	const json& var = stmt["vars"][0];
	const json& vtype = var["var-type"];
	auto isStructName = [&](const json& t) {
		return t.value("type-kind", "") == "prim" && structDefs_.count(t.value("type-name", ""));
	};
	if (vtype.value("type-kind", "") == "pntr" && isStructName(vtype["base-type"])) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_StructLitTarget) << endl;
		exit(1);
	}
	if (!isStructName(vtype) || structDefs_.at(vtype["type-name"].get<string>()).isTagged)
		return sa_var_decl_group(stmt, storage);

	const StructDef& def = requireCompleteStruct(vtype["type-name"].get<string>(), stmt);
	// Evaluated before the declaration so the variable is not in scope in its
	// own initializer.
	json values = sa_struct_lit(var["init"], def);
	json declStmt = stmt;
	declStmt["vars"][0].erase("init");
	declStmt["vars"][0]["_sa-lit"] = true;
	json result = sa_var_decl_group(declStmt, storage);
	emitStructLitAssigns({{"expr-type", "id"}, {"name", var["name"]}}, def, values, result); // LCOV_EXCL_BR_LINE
	safety_.noteLitOrigins(var["name"], var["init"], *findVar(var["name"]));
	noteStartsNull({var["name"].get<string>()}, def, &values); // LCOV_EXCL_BR_LINE
	return result;
} // LCOV_EXCL_BR_LINE

// `[""]T d = {k: v, ...}` declares d, then adds each key and writes its value
// into the value the adding builds, as `v -> d[k]` does. The values are
// analyzed before d is in scope.
json PlnSemanticAnalyzer::sa_dict_lit_var_decl(const json& stmt, VarStorage storage)
{
	// LCOV_EXCL_BR_START
	const json& var = stmt["vars"][0];
	const json& lit = var["init"];
	string name = var["name"];
	ArrLitShape shape = arrLitShape(lit, name, dictStorageType(stmt, var["var-type"]), true);
	shape.writtenLeaf = safety_.writtenLeafOf(safety_.writtenTypeAt({{"expr-type","id"},{"name",name}}));
	json values = sa_arr_lit_values(lit, shape, name);
	checkArrLitCount(lit, lit["items"], name, shape);

	json declStmt = stmt;
	declStmt["vars"][0].erase("init");
	json result = sa_var_decl_group(declStmt, storage);
	emitArrLitAssigns({{"expr-type", "id"}, {"name", name}}, shape, values, result);
	safety_.noteLitOrigins(name, lit, *findVar(name));
	return result;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::dictLitKeys(const json& lit)
{
	json keys = json::array();
	set<string> seen;
	for (auto& item : lit["items"]) {
		json key;
		if (item.contains("key")) {
			key = item["key"];
		} else {
			key = foldConstExpr({{"expr-type", "id"}, {"name", item["name"]}}).copy(); // LCOV_EXCL_BR_LINE
			if (key.value("expr-type", "") != "lit-str") {
				cerr << locPrefix(item) << PlnSaMessage::getMessage(E_DictLitKeyNotConst, item["name"].get<string>()) << endl;
				exit(1);
			}
			if (item.contains("loc")) key["loc"] = item["loc"];
		}
		if (!seen.insert(key["value"].get<string>()).second) {
			cerr << locPrefix(item) << PlnSaMessage::getMessage(E_DictLitDupKey, key["value"].get<string>()) << endl;
			exit(1);
		}
		keys.push_back(move(key));
	}
	return keys;
} // LCOV_EXCL_BR_LINE

// Normalizes a struct value written in field order (`[0, 1]`) or by name
// (`{x: 0, y: 1}`) to one array of analyzed values in field declaration
// order; an entry for a struct field is itself such a value, and one for an
// array field is what sa_arr_lit_values gives. A struct value written as an
// expression stays that analyzed expression (an object, not an array): it is
// copied from, like the source of '->' to a struct.
json PlnSemanticAnalyzer::sa_struct_lit(const json& item, const StructDef& def)
{
	string et = item.value("expr-type", "");
	if (et != "arr-lit" && et != "dict-lit") {
		json structVT = {{"type-kind", "pntr"}, {"base-type", {{"type-kind", "struct"}, {"type-name", def.name}}}}; // LCOV_EXCL_BR_LINE
		json value = sa_expression(literalConversion(item, structVT));
		if (!value.contains("value-type") || !isStructPntr(value["value-type"])) {
			cerr << locPrefix(item) << PlnSaMessage::getMessage(E_StructLitExpected, structDisplayName(def.name)) << endl;
			exit(1);
		}
		const json& vt = value["value-type"];
		if (vt["base-type"]["type-name"] != def.name) {
			cerr << locPrefix(item) << PlnSaMessage::getMessage(E_CopyShapeMismatch,
				typeDisplayName(structVT), typeDisplayName(vt)) << endl;
			exit(1);
		} // LCOV_EXCL_LINE -- only cleanup skipped by exit(1) is attributed here
		safety_.noteLitItem(item, partPlace(item, value));
		return value;
	}
	if (def.isTagged) {
		json unionVT = {{"type-kind", "pntr"}, {"base-type", {{"type-kind", "struct"}, {"type-name", def.name}}}}; // LCOV_EXCL_BR_LINE
		return sa_expression_for(literalConversion(item, unionVT), unionVT);
	}
	const json& items = item["items"];
	vector<const json*> given(def.fields.size(), nullptr);
	// What a field starting null and left out is given.
	json nullLit = {{"expr-type", "lit-int"}, {"value", "0"}, // LCOV_EXCL_BR_LINE
	                {"value-type", {{"type-kind", "pntr"}, {"base-type", {{"type-kind", "prim"}, {"type-name", "void"}}}}}}; // LCOV_EXCL_BR_LINE
	if (item.contains("loc")) nullLit["loc"] = item["loc"];
	bool outside = outsideTypeModule(def.name);
	if (et == "arr-lit") {
		bool hidden = any_of(def.fields.begin(), def.fields.end(), [](const FieldLayout& f){ return !f.access.empty(); });
		if (outside && hidden) {
			cerr << locPrefix(item) << PlnSaMessage::getMessage(E_StructLitPositionalHidden,
				PlnSaMessage::writtenTypeName(def.name)) << endl;
			exit(1);
		}
		if (items.size() != def.fields.size()) {
			cerr << locPrefix(item) << PlnSaMessage::getMessage(E_StructLitFieldCount,
			                                  structDisplayName(def.name), to_string(def.fields.size()), to_string(items.size())) << endl;
			exit(1);
		}
		for (size_t k = 0; k < items.size(); k++)
			given[k] = &items[k];
	} else {
		for (auto& named : items) {
			if (named.contains("key")) {
				cerr << locPrefix(named) << PlnSaMessage::getMessage(E_StructLitStringKey, structDisplayName(def.name)) << endl;
				exit(1);
			}
			string fn = named["name"].get<string>();
			auto it = find_if(def.fields.begin(), def.fields.end(), [&](const FieldLayout& f){ return f.name == fn; });
			if (it == def.fields.end()) {
				cerr << locPrefix(named) << PlnSaMessage::getMessage(E_UnknownField, structDisplayName(def.name), fn, def.keyword()) << endl;
				exit(1);
			}
			if (outside && !it->access.empty()) {
				cerr << locPrefix(named) << PlnSaMessage::getMessage(E_StructLitHiddenField,
					PlnSaMessage::writtenTypeName(def.name), fn, it->access) << endl;
				exit(1);
			}
			const json*& slot = given[it - def.fields.begin()];
			if (slot) {
				cerr << locPrefix(named) << PlnSaMessage::getMessage(E_StructLitDupField, fn) << endl;
				exit(1);
			}
			slot = &named["value"];
		}
		for (size_t k = 0; k < given.size(); k++) {
			if (!given[k] && !def.fields[k].initAst.is_null()) given[k] = &def.fields[k].initAst;
			if (!given[k] && def.fields[k].startsNull) given[k] = &nullLit;
			if (!given[k] && outside && !def.fields[k].access.empty()) {
				cerr << locPrefix(item) << PlnSaMessage::getMessage(E_StructLitHiddenNoInit,
					PlnSaMessage::writtenTypeName(def.name), def.fields[k].name, def.fields[k].access) << endl;
				exit(1);
			}
			if (!given[k]) {
				cerr << locPrefix(item) << PlnSaMessage::getMessage(E_StructLitMissingField, structDisplayName(def.name), def.fields[k].name) << endl;
				exit(1);
			}
		}
	}

	json values = json::array();
	for (size_t k = 0; k < def.fields.size(); k++)
		values.push_back(sa_field_lit_value(def.name, def.fields[k], *given[k]));
	return values;
} // LCOV_EXCL_BR_LINE

// A field's entry in what sa_struct_lit gives.
json PlnSemanticAnalyzer::sa_field_lit_value(const string& structName, const FieldLayout& f, const json& v)
{
	if (!f.unsupported.empty()) {
		cerr << locPrefix(v) << PlnSaMessage::getMessage(E_UnsupportedCFieldType, structDisplayName(structName), f.name, f.unsupported) << endl;
		exit(1);
	}
	string sub = fieldStructName(f);
	// An owned struct field given null holds nothing.
	if (f.typeKind == "owned" && !sub.empty() && v.is_object()) {
		auto folded = foldConstExpr(v);
		if (isNullPtrLit(*folded)) {
			if (f.written.value("guaranteed", false)) {
				cerr << locPrefix(v) << PlnSaMessage::getMessage(E_NullToGuaranteedBorrow, "&" + structDisplayName(sub)) << endl;
				exit(1);
			}
			return *folded;
		}
	}
	if (!sub.empty())
		return sa_struct_lit(v, requireCompleteStruct(sub, v));
	if (isLitArrField(f)) {
		json arrType = fieldValueType(f);
		json bytes = strLitAsBytes(v, astTypeOf(arrType), f.name);
		if (bytes != v) return sa_field_lit_value(structName, f, bytes);
		string et = v.value("expr-type", "");
		if (et == "dict-lit" && !isDictStorage(f.type)) {
			cerr << locPrefix(v) << PlnSaMessage::getMessage(E_DictLitContext) << endl;
			exit(1);
		}
		if (et != "arr-lit" && et != "dict-lit" && et != "arr-fill") {
			json fill = {{"expr-type", "arr-fill"}, {"value", v}}; // LCOV_EXCL_BR_LINE
			if (v.contains("loc")) fill["loc"] = v["loc"];
			return sa_field_lit_value(structName, f, fill);
		}
		if (et == "arr-fill" && isVarrStorage(arrType)) {
			cerr << locPrefix(v) << PlnSaMessage::getMessage(E_ArrFillNoLength, f.name) << endl;
			exit(1);
		}
		ArrLitShape shape = arrLitShape(v, f.name, arrType, true);
		shape.writtenLeaf = safety_.writtenLeafOf(f.written);
		json values = sa_arr_lit_values(v, shape, f.name);
		if (et != "arr-fill") checkArrLitCount(v, v["items"], f.name, shape);
		return values;
	}
	BOOST_ASSERT(f.typeKind == "prim" || f.typeKind == "raw-ptr");
	json fieldType = fieldValueType(f);
	const PlnType* toType = registry_.fromJson(fieldType);
	json value = typedNull(sa_expression_for(v, fieldType), fieldType);
	json place = partPlace(v, value);
	safety_.noteLitItem(v, place);
	if (fieldType.contains("arr-size"))
		checkArrBorrowBinding(v, v, value, fieldType);
	json count;
	if (isSliceType(fieldType)) value = asSlice(move(value), v, count);
	value = convertForBinding(v, value, toType, fieldType);
	if (f.typeKind == "raw-ptr") {
		checkElemShape(v, value, fieldType);
		checkBorrowSource(v, value, fieldType);
		checkPtrPermission(v, value["value-type"], fieldType);
		safety_.checkGuaranteedGiven(f.written, v, v, placeOrNull(place));
	}
	return value;
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::noteStartsNull(vector<string> steps, const StructDef& def, const json* values)
{
	for (size_t k = 0; k < def.fields.size(); k++) {
		const FieldLayout& f = def.fields[k];
		string sub = fieldStructName(f);
		if (sub.empty() || def.isTagged) continue;
		const json* v = values ? &(*values)[k] : nullptr;
		steps.push_back(f.name);
		if (v ? isNullPtrLit(*v) : f.startsNull) safety_.noteStartsNull(steps);
		else if (!v || v->is_array()) noteStartsNull(steps, structDefs_.at(sub), v);
		steps.pop_back();
	}
}

void PlnSemanticAnalyzer::emitStructLitAssigns(const json& objAst, const StructDef& def, const json& values, json& out)
{
	for (size_t k = 0; k < def.fields.size(); k++) {
		const FieldLayout& f = def.fields[k];
		if (f.typeKind == "prim" || f.typeKind == "raw-ptr") {
			out.push_back(makeFieldAssign(resolveObjectChain(objAst, /*forWrite=*/true), f, values[k]));
			continue;
		}
		json fieldAst = {{"expr-type", "field-access"}, {"object", objAst}, {"field", f.name}}; // LCOV_EXCL_BR_LINE
		bool null = isNullPtrLit(values[k]);
		// A field that starts empty has no value of its own to write into.
		if (null || f.startsNull) {
			json slot = makeFieldAccess(resolveObjectChain(objAst, /*forWrite=*/true), f);
			out.push_back(makeOwnedValueFreeStmt(slot));
			out.push_back(makeFieldAssign(resolveObjectChain(objAst, /*forWrite=*/true), f,
				null ? values[k] : structAllocExpr(fieldStructName(f)))); // LCOV_EXCL_BR_LINE
			if (null) continue;
		}
		if (isLitArrField(f))
			emitArrLitAssigns(fieldAst, arrLitShape(objAst, f.name, fieldValueType(f), true), values[k], out, false); // LCOV_EXCL_BR_LINE
		else if (values[k].is_object())
			out.push_back(makeCopyStmt(objAst, makeFieldAccess(resolveObjectChain(objAst, /*forWrite=*/true), f), values[k], CopyInto::New)); // LCOV_EXCL_BR_LINE
		else
			emitStructLitAssigns(fieldAst, requireCompleteStruct(fieldStructName(f), objAst), values[k], out);
	}
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::enterBlockDecls(const json& stmts)
{
	vector<string> names;
	set<string> vars;
	for (auto& stmt : stmts) {
		addDeclaredVarNames(stmt, vars);
		string t = stmt.value("stmt-type", "");
		if (!isTypeDecl(t) && t != "const-decl") continue;
		string name = stmt["name"].get<string>();
		bool varTaken = t == "const-decl" && (findVar(name) || vars.count(name));
		if (varTaken || isSimdTypeName(name) || isDeclNameTaken(name) || find(names.begin(), names.end(), name) != names.end()) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(
				t == "const-decl" ? E_DuplicateConstDecl : E_DuplicateTypeName, name) << endl;
			exit(1);
		}
		names.push_back(name);
		topDecls_.emplace(name, TopDecl{&stmt});
		if (declaresStructType(t) || t == "enum-def") declareTypeIdentity(stmt, ++blockTypeSeq_);
	}
	blockDeclNames_.push_back(names);
	blockImportedTypes_.emplace_back();
	for (auto& name : names) ensureTypeName(name, false);
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::declareTypeIdentity(const json& stmt, int seq)
{
	string name = stmt["name"].get<string>();
	string internal = isAllocatorsModule(moduleId_) ? name : PlnSaMessage::typeIdentity(moduleId_, seq, name);
	typeIdentities_[name] = internal;
	// A pointer may name the struct before its layout is resolved.
	if (declaresStructType(stmt["stmt-type"])) {
		typeAliases_[name] = {{"type-kind", "prim"}, {"type-name", internal}}; // LCOV_EXCL_BR_LINE
		declaredStructs_.insert(internal);
	}
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::leaveBlockDecls()
{
	for (auto& name : blockDeclNames_.back()) {
		topDecls_.erase(name);
		typeAliases_.erase(name);
		constDecls_.erase(name);
		typeIdentities_.erase(name);
	}
	blockDeclNames_.pop_back();
	// An imported type stays registered: a type the block used may depend on it.
	for (auto& written : blockImportedTypes_.back()) {
		typeAliases_.erase(written);
		constDecls_.erase(written);
		importedConsts_.erase(written);
	}
	blockImportedTypes_.pop_back();
}

string PlnSemanticAnalyzer::declaredTypeName(const string& written) const
{
	auto it = typeIdentities_.find(written);
	return it == typeIdentities_.end() ? written : it->second;
}

string PlnSemanticAnalyzer::topTypeIdentity(const string& written) const
{
	return isAllocatorsModule(moduleId_) ? written : PlnSaMessage::typeIdentity(moduleId_, 0, written);
}

bool PlnSemanticAnalyzer::isDeclNameTaken(const string& name) const
{
	return topDecls_.count(name) || isWrittenNameTaken(name);
}

// A const is visible from the top of its block, so a variable declared
// before it in the same block still clashes with it.
void PlnSemanticAnalyzer::addDeclaredVarNames(const json& stmt, set<string>& names)
{
	string t = stmt.value("stmt-type", "");
	if (t != "var-decl" && t != "tapple-decl") return;
	const char* key = t == "var-decl" ? "name" : "var-name";
	for (auto& v : stmt["vars"]) names.insert(v[key].get<string>());
}

// A Palan type registered only as another type's dependency, or as `V.T`,
// is not written by its name here, so a declaration may reuse that name.
bool PlnSemanticAnalyzer::isWrittenNameTaken(const string& name) const
{
	bool isCType = (structDefs_.count(name) || enumDefs_.count(name)) && !typeOrigins_.count(name);
	return importedTypes_.count(name) || typeAliases_.count(name) || isCType
		|| constDecls_.count(name) || elemSizeBytes(name) >= 0;
}

void PlnSemanticAnalyzer::rejectSelfEmbedding(const json& structDef) const
{
	for (auto& f : structDef.contains("fields") ? structDef["fields"] : structDef["variants"]) {
		if (f.value("var-type", json::object()).value("type-kind", "") != "embed") continue;
		const json* t = &f["var-type"]["base-type"];
		while (t->value("type-kind", "") == "arr" && !isVarrAstType(*t)) t = &(*t)["base-type"];
		if (t->value("type-kind", "") != "prim" || (*t)["type-name"] != structDef["name"]) continue;
		cerr << locPrefix(structDef) << PlnSaMessage::getMessage(E_RecursiveStruct, structDef["name"],
			structDef.contains("variants") ? "union" : "struct") << endl;
		exit(1);
	}
}

json PlnSemanticAnalyzer::sa_struct_def(const json& stmt)
{
	string written = stmt["name"].get<string>();
	string name = declaredTypeName(written);
	claimTypeName(name, moduleId_);
	// A local struct was bound to its program-wide name when declared.
	typeAliases_.emplace(written, json{{"type-kind", "prim"}, {"type-name", name}}); // LCOV_EXCL_BR_LINE
	json fields = stmt["fields"];
	resolveFieldTypes(stmt, fields);
	StructDef def = buildStructDef(name, fields, stmt);
	if (copyFuncStructs_.count(&stmt)) def.copyFunc = copyFuncSymbol(name);
	for (auto& f : fields) {
		if (!f.contains("access")) continue;
		if (!stmt.value("export", false)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_FieldAccessNotExported,
				f["access"].get<string>(), f["name"].get<string>()) << endl;
			exit(1);
		}
		for (auto& fl : def.fields)
			if (fl.name == f["name"].get<string>()) fl.access = f["access"].get<string>();
	}
	setStructDef(name, move(def));
	return json::array();
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::resolveFieldTypes(const json& stmt, json& fields)
{
	for (auto& f : fields) {
		f["var-type"] = resolveWrittenType(stmt, f["var-type"]);
		// Every other field type is checked by buildStructDef.
		const json* type = &f["var-type"];
		if (type->value("type-kind", "") == "embed") type = &(*type)["base-type"];
		const json* t = type;
		while (t->value("type-kind", "") == "arr") t = &(*t)["base-type"];
		if (t->value("type-kind", "") != "pntr") continue;
		requireKnownTypeNames(stmt, *type);
		json* leaf = const_cast<json*>(t);
		while (leaf->value("type-kind", "") == "pntr") leaf = &(*leaf)["base-type"];
		if (leaf->value("type-kind", "") == "func") *leaf = deepNormalizePrimToStruct(stmt, *leaf);
	}
}

json PlnSemanticAnalyzer::sa_union_def(const json& stmt)
{
	string written = stmt["name"].get<string>();
	string name = declaredTypeName(written);
	claimTypeName(name, moduleId_);
	typeAliases_.emplace(written, json{{"type-kind", "prim"}, {"type-name", name}}); // LCOV_EXCL_BR_LINE
	StructDef def;
	def.name = name;
	def.isTagged = true;
	json contents = json::array();
	for (auto& v : stmt["variants"]) {
		string vn = v["name"].get<string>();
		if (find(def.variants.begin(), def.variants.end(), vn) != def.variants.end()) {
			cerr << locPrefix(v) << PlnSaMessage::getMessage(E_DuplicateVariant, vn, written) << endl;
			exit(1);
		}
		def.variants.push_back(vn);
		if (v.contains("var-type"))
			contents.push_back({{"name", vn}, {"var-type", v["var-type"]}}); // LCOV_EXCL_BR_LINE
	}
	resolveFieldTypes(stmt, contents);
	StructDef overlay = buildStructDef(name, contents, stmt, /*isUnion=*/true);
	// The tag, then the variants' values overlaid.
	StructPlacer placer(false, false, 1);
	bool unaligned = false;
	placer.place(4, 4, false, 1, unaligned);
	int at = placer.place(overlay.totalSize, overlay.maxAlign, false, 1, unaligned);
	def.fields.push_back({.name="", .typeKind="prim", .typeName="uint32", .offset=0, .size=4});
	for (FieldLayout f : overlay.fields) {
		f.offset += at;
		def.fields.push_back(move(f));
	}
	def.totalSize = placer.totalSize();
	def.maxAlign = placer.maxAlign();
	def.ownsFields = overlay.ownsFields;
	def.hasUnalignedField = overlay.hasUnalignedField;
	// The tag is written wherever one comes to exist.
	def.hasInits = true;
	def.isComplete = true;
	if (copyFuncStructs_.count(&stmt)) def.copyFunc = copyFuncSymbol(name);
	setStructDef(name, move(def));
	return json::array();
} // LCOV_EXCL_BR_LINE

// c2ast has no concept of Palan's $T inline-embedding sugar, so it represents
// a C struct/union-by-value field as a plain tag; translate the normalizeCType'd
// "struct" to the "embed" shape buildStructDef expects.
static json cFieldVarType(const json& vtype)
{
	auto isStruct = [](const json& t) { return t.value("type-kind", "") == "struct"; };
	if (isStruct(vtype)) {
		return {{"type-kind", "embed"}, // LCOV_EXCL_BR_LINE
		        {"base-type", {{"type-kind", "prim"}, {"type-name", vtype["type-name"]}}}}; // LCOV_EXCL_BR_LINE
	}
	if (vtype.value("type-kind", "") != "arr" || !vtype.contains("base-type"))
		return vtype;
	// A C array lies in its struct, as Palan's `$[n]T` does; c2ast marks every
	// level "embedded", which in Palan marks only the levels whose elements
	// (rows, struct values) are laid out in place.
	function<json(json)> level = [&](json t) { // LCOV_EXCL_LINE -- only exception cleanup is attributed here
		json& bt = t["base-type"];
		if (bt.value("type-kind", "") == "arr" && bt.contains("base-type")) {
			bt = level(move(bt));
		} else if (isStruct(bt)) {
			bt = {{"type-kind", "prim"}, {"type-name", bt["type-name"]}}; // LCOV_EXCL_BR_LINE
		} else {
			t.erase("embedded");
		}
		return t;
	}; // LCOV_EXCL_BR_LINE
	return {{"type-kind", "embed"}, {"base-type", level(vtype)}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// An unsupported field type (e.g. a C bitfield) registers its
// owning tag as an incomplete struct -- usable only through @T/@!T -- rather
// than exit(1), since cinclude pulls in glibc-internal structs never
// referenced by Palan interop code. A field naming a still-incomplete struct
// is rejected the same way.
static bool isSupportedCFieldType(const json& vtype, const map<string, StructDef>& structDefs,
                                   const string& ownerName)
{
	auto isCompleteStruct = [&](const string& name) {
		return name != ownerName && structDefs.count(name) && structDefs.at(name).isComplete;
	};
	string tk = vtype.value("type-kind", "");
	if (tk == "prim")
		return elemSizeBytes(vtype.value("type-name", "")) >= 0;
	if (tk != "embed")
		return tk == "pntr";
	const json* t = &vtype["base-type"];
	for (; t->value("type-kind", "") == "arr"; t = &(*t)["base-type"]) {
		if (!t->contains("size-expr") || !t->contains("base-type")) return false;
		// e.g. "T name[];" -- not a constant size
		string set = (*t)["size-expr"].is_null() ? "" : (*t)["size-expr"].value("expr-type", "");
		if (set != "lit-int" && set != "lit-uint") return false;
	}
	if (t->value("type-kind", "") == "pntr") return true;
	string leaf = t->value("type-name", "");
	return elemSizeBytes(leaf) >= 0 || isCompleteStruct(leaf);
}

// The array a C pointer field or array of pointers points to, which no
// signature takes either (E_UnsupportedCSignature); null when there is none.
static json* cArrPointee(json& vtype)
{
	bool inPntr = false;
	for (json* t = &vtype; t->contains("base-type"); t = &(*t)["base-type"]) {
		const string& kind = (*t)["type-kind"].get_ref<const string&>();
		if (inPntr && kind == "arr") return t;
		if (kind == "pntr") inPntr = true;
	}
	return nullptr;
}

void PlnSemanticAnalyzer::registerCStruct(const json& cincludeStmt, const json& s)
{
	string name = s["name"].get<string>();
	requireNotPalanType(name, cincludeStmt);
	if (s.contains("typedef-name"))
		cStructDisplayNames_[name] = s["typedef-name"].get<string>();
	auto existing = structDefs_.find(name);
	if (existing != structDefs_.end() && existing->second.isComplete)
		return;  // first complete definition wins

	if (!s.contains("fields")) {
		// A forward-declared or bare-referenced tag registers as incomplete
		// rather than not at all, so requireCompleteStruct can name it in a
		// diagnostic instead of leaving it unresolved.
		if (existing == structDefs_.end()) {
			StructDef def;
			def.name             = name;
			def.isUnion          = s.value("union", false);
			def.incompleteReason = "forward-declared";
			setStructDef(name, def);
		}
		return;
	}

	json fields = json::array();
	for (auto& f : s["fields"]) {
		json vt = f["var-type"];
		resolveCTypeRefs(vt);
		vt = cFieldVarType(normalizeCType(vt));
		bool unknownWidth = f.contains("bits") && f["bits"].is_null();
		if (unknownWidth || !isSupportedCFieldType(vt, structDefs_, name)) {
			// Register the tag as an incomplete struct rather than not at all: the
			// name is real (glibc defines it), only its layout is unavailable this
			// version. This lets SA report E_IncompleteStructType -- distinct from
			// "no such type" -- and still allows @T/@!T use of the tag.
			StructDef def;
			def.name             = name;
			def.isUnion          = s.value("union", false);
			def.incompleteReason = "unsupported-field";
			setStructDef(name, def);
			return;
		}
		json field = {{"var-type", vt}}; // LCOV_EXCL_BR_LINE
		if (json* slot = cArrPointee(field["var-type"])) {
			*slot = {{"type-kind", "prim"}, {"type-name", "void"}}; // LCOV_EXCL_BR_LINE
			field["unsupported"] = "array";
		}
		for (const char* key : {"name", "packed", "aligned", "bits"})
			if (f.contains(key)) field[key] = f[key];
		fields.push_back(field);
	}
	setStructDef(name, buildStructDef(name, fields, cincludeStmt,
	                                   s.value("union", false), s.value("packed", false), s.value("aligned", 1)));
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_type_alias(const json& stmt)
{
	// An alias has no program-wide name to claim: it is only written.
	string name = stmt["name"].get<string>();
	json type = resolveWrittenType(stmt, stmt["type"]);
	foldTypeSizes(type);
	typeAliases_[name] = move(type);
	return json::array();
}

json PlnSemanticAnalyzer::sa_opaque_def(const json& stmt)
{
	string written = stmt["name"].get<string>();
	string name = declaredTypeName(written);
	claimTypeName(name, moduleId_);
	typeAliases_.emplace(written, json{{"type-kind", "prim"}, {"type-name", name}}); // LCOV_EXCL_BR_LINE
	StructDef def;
	def.name = name;
	def.isOpaque = true;
	def.releaseFunc = releaseFuncSymbol(name);
	if (stmt.contains("contents")) {
		json resolved = resolveKnownType(stmt, stmt["contents"]);
		bool ownable = resolved.value("type-kind", "") == "arr"
			|| (isStructType(resolved) && (structDefs_.at(resolved["type-name"].get<string>()).isComplete
			                               || structDefs_.at(resolved["type-name"].get<string>()).isOpaque));
		json owned = ownable ? ownedTypeOf(stmt, resolved) : json();
		if (owned.is_null() || !isOwnedBlock(owned)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_OpaqueContents,
				typeDisplayName(stmt["contents"])) << endl;
			exit(1);
		}
		def.contents = move(resolved);
		def.contentsOwned = move(owned);
	}
	def.holdsBorrow = stmt.value("holds-borrow", false);
	json contentsOwned = def.contentsOwned;
	setStructDef(name, move(def));
	// Found once the type is there, as its contents may hold it again; that adds nothing.
	if (!contentsOwned.is_null() && safety_.mayHoldBorrow(contentsOwned)) {
		StructDef held = structDefs_.at(name);
		held.holdsBorrow = true;
		setStructDef(name, move(held));
		opaquesHoldingBorrow_.push_back(written);
	}
	return json::array();
} // LCOV_EXCL_BR_LINE

// An alias is written where other names are in scope, even in another module,
// so its sizes take the values their names have where it is declared.
void PlnSemanticAnalyzer::foldTypeSizes(json& type)
{
	if (type.is_array()) {
		for (auto& e : type) foldTypeSizes(e);
		return;
	}
	if (!type.is_object()) return;
	for (auto& [key, value] : type.items()) {
		if (key == "size-expr" && !value.is_null()) value = foldConstExpr(value).copy();
		else foldTypeSizes(value);
	}
}

json PlnSemanticAnalyzer::sa_const_decl(const json& stmt)
{
	string name = stmt["name"].get<string>();
	// Stored untyped so each reference is typed by its own context, exactly
	// like the literal written in place of the name.
	json value = foldConstExpr(stmt["value"]).copy();
	string et = sa_expression(value).value("expr-type", "");
	if (et != "lit-int" && et != "lit-uint" && et != "lit-flo" && et != "lit-str") {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ConstNotCompileTimeValue, name) << endl;
		exit(1);
	}
	value.erase("loc");
	constDecls_[name] = value;
	return json::array();
}

json PlnSemanticAnalyzer::sa_enum_def(const json& stmt)
{
	string written = stmt["name"].get<string>();
	string name = declaredTypeName(written);
	claimTypeName(name, moduleId_);

	map<string, int64_t> values;
	int64_t next = 0;
	bool nextOverflows = false;
	for (auto& e : stmt["enumerators"]) {
		string ename = e["name"].get<string>();
		int64_t v = next;
		if (e.contains("value")) {
			const FoldedExpr litFolded = foldConstExpr(e["value"]);
			const json& lit = *litFolded;
			if (lit.value("expr-type", "") != "lit-int" && lit.value("expr-type", "") != "lit-uint") {
				cerr << locPrefix(e) << PlnSaMessage::getMessage(E_EnumValueNotConst, ename) << endl;
				exit(1);
			}
			string text = lit["value"].get<string>();
			try { v = stoll(text); }
			catch (const out_of_range&) {
				cerr << locPrefix(e) << PlnSaMessage::getMessage(E_EnumValueOutOfRange, ename, text) << endl;
				exit(1);
			} // LCOV_EXCL_LINE -- only cleanup skipped by exit(1) is attributed here
		} else if (nextOverflows) {
			cerr << locPrefix(e) << PlnSaMessage::getMessage(E_EnumValueOutOfRange, ename, "9223372036854775808") << endl;
			exit(1);
		}
		if (!values.emplace(ename, v).second) {
			cerr << locPrefix(e) << PlnSaMessage::getMessage(E_DuplicateEnumerator, ename, name) << endl;
			exit(1);
		}
		nextOverflows = v == INT64_MAX;
		next = nextOverflows ? v : v + 1;
	}
	registerEnum(name, move(values), stmt["loc"], written);
	return json::array();
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::registerEnum(const string& name, map<string, int64_t> values, const json& loc,
                                       const string& written)
{
	int64_t minV = 0, maxV = 0;
	bool first = true;
	for (auto& [ename, v] : values) {
		minV = first ? v : min(minV, v);
		maxV = first ? v : max(maxV, v);
		first = false;
	}
	// C types an enumerator as int when it fits, and GCC widens past that the
	// same way; the width always matches the C enum's, so values pass to and
	// from C unchanged.
	string base = minV >= INT32_MIN && maxV <= INT32_MAX ? "int32"
		: minV >= 0 && maxV <= UINT32_MAX ? "uint32"
		: minV < 0 ? "int64" : "uint64";
	enumDefs_[name] = {move(values), loc};
	typeAliases_[written] = {{"type-kind", "prim"}, {"type-name", base}, {"enum", name}}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::registerCEnum(const json& cincludeStmt, const json& e)
{
	string name = e["name"].get<string>();
	auto existing = enumDefs_.find(name);
	if (existing != enumDefs_.end() && existing->second.loc.is_null())
		return;  // first definition wins, as for a C struct
	if (existing != enumDefs_.end() || structDefs_.count(name) || typeAliases_.count(name)) {
		cerr << locPrefix(cincludeStmt) << PlnSaMessage::getMessage(E_DuplicateTypeName, name) << endl;
		exit(1);
	}
	map<string, int64_t> values;
	for (auto& en : e["enumerators"])
		values[en["name"].get<string>()] = stoll(en["value"].get<string>());
	registerEnum(name, move(values), json(), name);
} // LCOV_EXCL_BR_LINE

// Each cinclude is a separate c2ast run, so a header relying on an earlier
// one's typedef (jpeglib.h on stdio.h's size_t) gets "user" for it; that is
// replaced here by what c2ast would have emitted had both been one
// translation unit. An unregistered enum (c2ast couldn't compute its values)
// or unknown "user" name stays as is, reported as unrepresentable where used.
void PlnSemanticAnalyzer::resolveCTypeRefs(json& node) const
{
	if (node.is_array()) {
		for (auto& e : node) resolveCTypeRefs(e);
		return;
	}
	if (!node.is_object()) return;
	if (node.value("type-kind", "") == "user" && node.contains("type-name")) {
		auto it = cTypedefs_.find(node["type-name"].get<string>());
		if (it == cTypedefs_.end()) return;
		bool isConst = node.value("const", false);
		node = it->second;
		if (isConst) node["const"] = true;
		return;
	}
	if (node.value("type-kind", "") == "enum" && node.contains("type-name")) {
		json t = enumTypeNamed(node["type-name"].get<string>());
		if (t.is_null()) return;
		if (node.value("const", false)) t["const"] = true;
		node = move(t);
		return;
	}
	for (auto& [key, val] : node.items()) resolveCTypeRefs(val);
} // LCOV_EXCL_BR_LINE

const json* PlnSemanticAnalyzer::findTypeBinding(const string& written) const
{
	auto it = typeAliases_.find(written);
	return it == typeAliases_.end() ? nullptr : &it->second;
}

// Every Palan type source may write here is bound in typeAliases_; an
// unbound one is registered only as another type's dependency, or as `V.T`.
void PlnSemanticAnalyzer::requireWritableTypeName(const json& locNode, const string& written) const
{
	if (typeAliases_.count(written)) return;
	auto it = hiddenTypeNames_.find(written);
	if (it == hiddenTypeNames_.end()) return;
	cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_UnqualifiedAliasType, written, it->second) << endl;
	exit(1);
}

// A binding already holds program-wide names, so it is never looked up again:
// in another scope the same string may name a different type. Leaves a name
// as "prim" rather than "struct", so callers' structDefs_.count(type-name)
// checks keep working.
json PlnSemanticAnalyzer::resolveWrittenType(const json& locNode, const json& type) const
{
	string tk = type.value("type-kind", "");
	if (tk == "prim") {
		string tname = type.value("type-name", "");
		requireWritableTypeName(locNode, tname);
		const json* bound = findTypeBinding(tname);
		json resolved = bound ? *bound : type;
		// Only a borrow written '@&T' is marked; a name of a borrow is not.
		if (type.value("guaranteed", false) && resolved.value("type-kind", "") == "pntr") { // LCOV_EXCL_BR_LINE
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_GuaranteedNotOwned, "&" + typeDisplayName(resolved)) << endl;
			exit(1);
		}
		if (type.value("guaranteed", false)) resolved["guaranteed"] = true;
		requireGuaranteeOwned(locNode, resolved);
		return resolved;
	}
	json resolved = type;
	if ((tk == "pntr" || tk == "arr" || tk == "dict" || tk == "embed") && type.contains("base-type"))
		resolved["base-type"] = resolveWrittenType(locNode, type["base-type"]);
	if (tk == "func") {
		for (auto& p : resolved["parameters"]) p["var-type"] = resolveWrittenType(locNode, p["var-type"]);
		resolved["ret-type"] = resolveWrittenType(locNode, resolved["ret-type"]);
	}
	requireGuaranteeOwned(locNode, resolved);
	return resolved;
}

// gen-ast rejects what is written next to '&'; what a name stands for is
// known only here.
void PlnSemanticAnalyzer::requireGuaranteeOwned(const json& locNode, const json& type) const
{
	string tk = type.value("type-kind", "");
	bool ok = true;
	if (type.value("guaranteed", false))
		ok = tk == "arr" || tk == "dict" || tk == "pntr"
		  || (tk == "prim" && !type.contains("enum") && !isPrimPointeeName(type.value("type-name", ""))); // LCOV_EXCL_BR_LINE
	// A name marked '&' borrowed (a borrow is marked only as '@&T'), or laid out in place.
	if (tk == "pntr" || tk == "embed" || (tk == "arr" && type.value("embedded", false)))
		ok = ok && !type["base-type"].value("guaranteed", false);
	if (ok) return;
	string shown = tk == "embed" || tk == "arr" ? "$" + typeDisplayName(type["base-type"]) : typeDisplayName(type); // LCOV_EXCL_BR_LINE
	cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_GuaranteedNotOwned, shown) << endl;
	exit(1);
}

// A '@&' borrow has nothing to point to until it is given one, so what is
// made without a value must not hold one: a sized array's elements and an
// owned struct's fields are made with the value they hold.
const json* PlnSemanticAnalyzer::heldGuaranteedBorrow(const json& written, set<string>& seen) const
{
	string tk = written.value("type-kind", "");
	if (tk == "pntr") return written.value("guaranteed", false) ? &written : nullptr;
	if (tk == "embed") return heldGuaranteedBorrow(written["base-type"], seen);
	if (tk == "arr")
		return !isVarrAstType(written) && written.contains("size-expr") && !written["size-expr"].is_null() // LCOV_EXCL_BR_LINE
		     ? heldGuaranteedBorrow(written["base-type"], seen) : nullptr;
	if (tk != "prim") return nullptr;
	string name = written.value("type-name", "");
	auto def = structDefs_.find(name);
	if (def == structDefs_.end() || !seen.insert(name).second) return nullptr;
	for (auto& f : def->second.fields)
		if (f.written.is_object())
			if (const json* held = heldGuaranteedBorrow(f.written, seen)) return held;
	return nullptr;
}

void PlnSemanticAnalyzer::requireNoGuaranteedBorrow(const json& locNode, const string& name, const json& written) const
{
	set<string> seen;
	const json* held = heldGuaranteedBorrow(written, seen);
	if (!held) return;
	cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_GuaranteedBorrowNoInit, name, typeDisplayName(*held)) << endl;
	exit(1);
}

json PlnSemanticAnalyzer::resolveKnownType(const json& locNode, const json& type) const
{
	json resolved = resolveWrittenType(locNode, type);
	requireKnownTypeNames(locNode, resolved);
	return resolved;
}

// The name is the type's identity, which holds its module, so it comes again
// only as the same type, reached by another import; a clash of written names
// is reported where they are declared or imported.
bool PlnSemanticAnalyzer::claimTypeName(const string& name, const string& origin)
{
	return typeOrigins_.emplace(name, origin).second;
}

bool PlnSemanticAnalyzer::namesPalanType(const json& binding) const
{
	return typeOrigins_.count(binding.value("type-name", "")) || typeOrigins_.count(binding.value("enum", ""));
}

// A cinclude inside a block runs after the Palan types are declared.
void PlnSemanticAnalyzer::requireNotPalanType(const string& name, const json& locNode) const
{
	auto d = topDecls_.find(name);
	bool isAlias = d != topDecls_.end() && (*d->second.stmt)["stmt-type"] == "type-alias";
	auto b = typeAliases_.find(name);
	if (typeIdentities_.count(name) || (b != typeAliases_.end() && (isAlias || namesPalanType(b->second)))) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_DuplicateTypeName, name) << endl;
		exit(1);
	}
}

// The same type may come in through two imports. A C type's name is written
// as is, so an imported Palan type cannot be written by it too.
void PlnSemanticAnalyzer::bindImportedTypeName(const json& locNode, const string& name, const json& type)
{
	bool cType = (structDefs_.count(name) || enumDefs_.count(name)) && namesPalanType(type);
	auto [it, isNew] = typeAliases_.emplace(name, type);
	if (cType || constDecls_.count(name) || (!isNew && it->second != type)) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_DuplicateTypeName, name) << endl;
		exit(1);
	}
}

// The same const may come in through two imports.
void PlnSemanticAnalyzer::adoptConst(const json& locNode, const json& decl, PlnSemanticAnalyzer& sub, const string& written)
{
	if (&sub == this) return;
	auto known = importedConsts_.find(written);
	if (known != importedConsts_.end() && known->second == &decl) return;
	bool cType = structDefs_.count(written) || enumDefs_.count(written);
	if (cType || constDecls_.count(written) || typeAliases_.count(written) || findVar(written)) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_DuplicateConstDecl, written) << endl;
		exit(1);
	}
	constDecls_[written] = sub.constDecls_.at(decl["name"]);
	importedConsts_[written] = &decl;
	if (locNode.contains("alias")) qualifiedNames_ = true;
}

void PlnSemanticAnalyzer::setTypeNameable(const string& name, bool nameable, const string& alias)
{
	if (nameable)
		hiddenTypeNames_.erase(name);
	else if (!alias.empty() && !typeAliases_.count(name))
		hiddenTypeNames_.emplace(name, alias);
}

// Registers the types `stmt` imports, as the exporting module resolved them.
void PlnSemanticAnalyzer::adoptExportedTypes(const json& stmt, PlnSemanticAnalyzer& sub)
{
	set<string> targets;
	bool selective = stmt.contains("targets");
	if (selective)
		for (auto& t : stmt["targets"])
			targets.insert(t.get<string>());

	string alias = stmt.value("alias", "");
	for (auto& e : sub.exports()) {
		if (e.kind != ModuleExport::TypeOrConst) continue;
		string name = e.name();
		if (selective && !targets.count(name)) continue;
		string written = alias.empty() ? name : alias + "." + name;
		bool wasWritable = typeAliases_.count(written) || constDecls_.count(written);
		adoptExportedType(stmt, *e.decl, *e.module);
		if (!blockImportedTypes_.empty() && !wasWritable) blockImportedTypes_.back().push_back(written);
	}
}

void PlnSemanticAnalyzer::adoptExportedType(const json& stmt, const json& decl, PlnSemanticAnalyzer& sub)
{
	Adopting adopting(*this);
	string alias = stmt.value("alias", "");
	string name = decl["name"].get<string>();
	sub.ensureTypeName(name, false);
	string kind = decl["stmt-type"].get<string>();
	if (kind == "const-decl") {
		adoptConst(stmt, decl, sub, alias.empty() ? name : alias + "." + name);
	} else if (declaresStructType(kind)) {
		string id = sub.topTypeIdentity(name);
		adoptStruct(sub, id, name, alias, stmt);
		if (!alias.empty())
			typeAliases_[alias + "." + name] = {{"type-kind", "prim"}, {"type-name", id}}; // LCOV_EXCL_BR_LINE
	} else if (kind == "enum-def") {
		adoptEnum(sub, sub.topTypeIdentity(name), name, alias, stmt);
		if (!alias.empty())
			typeAliases_[alias + "." + name] = sub.typeAliases_.at(name);
	} else {
		const json& t = sub.typeAliases_.at(name);
		adoptTypeDeps(sub, t, stmt);
		if (alias.empty()) {
			bindImportedTypeName(stmt, name, t);
			setTypeNameable(name, true, alias);
		} else {
			typeAliases_[alias + "." + name] = t;
		}
	}
} // LCOV_EXCL_BR_LINE

// A struct comes with every struct and enum its fields use, nameable or not:
// its layout and allocator need them. `written` is the imported type's name in
// its module, empty for one adopted only as a dependency.
void PlnSemanticAnalyzer::adoptStruct(PlnSemanticAnalyzer& sub, const string& name, const string& written,
		const string& alias, const json& locNode)
{
	auto origin = sub.typeOrigins_.find(name);
	// This module's own struct, which it resolves itself.
	if (origin != sub.typeOrigins_.end() && origin->second == moduleId_) return;
	Adopting adopting(*this);
	const StructDef& def = sub.structDefs_.at(name);
	bool adopted;
	if (origin == sub.typeOrigins_.end()) {
		// A C struct, global as in C: first complete definition wins, as for a cinclude.
		auto it = structDefs_.find(name);
		adopted = it == structDefs_.end() || (!it->second.isComplete && def.isComplete);
		if (adopted) setStructDef(name, def);
	} else {
		adopted = claimTypeName(name, origin->second);
		if (adopted) setStructDef(name, def);
		if (!written.empty() && alias.empty())
			bindImportedTypeName(locNode, written, {{"type-kind", "prim"}, {"type-name", name}}); // LCOV_EXCL_BR_LINE
		if (!written.empty()) setTypeNameable(written, alias.empty(), alias);
	}
	if (!adopted) return;
	for (auto& f : def.fields) {
		if (f.typeKind == "owned" || f.typeKind == "embed-arr" || f.typeKind == "embed-varr") {
			adoptVarTypeDeps(sub, f.type, locNode);
			adoptLaterPointee(sub, f.type, locNode);
			continue;
		}
		if (f.typeKind == "raw-ptr") {
			if (!f.unsupported.empty()) continue;
			adoptVarTypeDeps(sub, f.type, locNode);
			adoptLaterPointee(sub, f.type, locNode);
			continue;
		}
		if (sub.structDefs_.count(f.typeName)) adoptStruct(sub, f.typeName, "", "", locNode);
		if (!f.enumName.empty()) adoptEnum(sub, f.enumName, "", "", locNode);
	}
} // LCOV_EXCL_BR_LINE

// A struct the type reaches that the exporting module has yet to resolve.
void PlnSemanticAnalyzer::adoptLaterPointee(PlnSemanticAnalyzer& sub, const json& type, const json& locNode)
{
	const json* leaf = &type;
	while (leaf->contains("base-type")) leaf = &(*leaf)["base-type"];
	string pointee = leaf->value("type-name", "");
	if (!sub.awaitsLayout(pointee)) return;
	const json* loc = &locNode;
	whenSettled([this, &sub, pointee, loc] { // LCOV_EXCL_BR_LINE
		sub.ensureStructDef(pointee);
		adoptStruct(sub, pointee, "", "", *loc);
	});
}

void PlnSemanticAnalyzer::adoptEnum(const PlnSemanticAnalyzer& sub, const string& name, const string& written,
		const string& alias, const json& locNode)
{
	auto origin = sub.typeOrigins_.find(name);
	if (origin != sub.typeOrigins_.end() && origin->second == moduleId_) return;
	if (origin == sub.typeOrigins_.end()) {
		if (!enumDefs_.count(name)) {
			enumDefs_[name]   = sub.enumDefs_.at(name);
			typeAliases_[name] = sub.typeAliases_.at(name);
		}
		return;
	}
	bool adopted = claimTypeName(name, origin->second);
	if (adopted) enumDefs_[name] = sub.enumDefs_.at(name);
	if (written.empty()) return;
	if (alias.empty()) bindImportedTypeName(locNode, written, sub.typeAliases_.at(written));
	setTypeNameable(written, alias.empty(), alias);
}

// The defining module got the builtins of each `[+]U` level from
// varrStorageType; an access here needs them too.
void PlnSemanticAnalyzer::adoptVarTypeDeps(PlnSemanticAnalyzer& sub, const json& type, const json& locNode)
{
	Adopting adopting(*this);
	adoptTypeDeps(sub, type, locNode);
	for (const json* t = &type; t->contains("base-type"); t = &(*t)["base-type"]) {
		json storage = *t;
		storage.erase("mutable");
		if (isVarrStorage(storage)) recordVarrShape(storage);
		else if (isDictStorage(storage)) recordDictShape(storage);
	}
}

void PlnSemanticAnalyzer::adoptTypeDeps(PlnSemanticAnalyzer& sub, const json& type, const json& locNode)
{
	const json* t = &type;
	while (t->contains("base-type")) t = &(*t)["base-type"];
	string tname = t->value("type-name", "");
	if (sub.structDefs_.count(tname)) adoptStruct(sub, tname, "", "", locNode);
	if (t->contains("enum")) adoptEnum(sub, (*t)["enum"].get<string>(), "", "", locNode);
}

// A module seeing the contents allocates and copies them in a hidden owner of
// their type, which the variable then takes over, so its release is still the
// opaque type's.
json PlnSemanticAnalyzer::sa_opaque_var_decl(const json& stmt, VarStorage storage)
{
	// LCOV_EXCL_BR_START
	const string& typeName = stmt["vars"][0]["var-type"]["type-name"].get<string>();
	const StructDef& def = structDefs_.at(typeName);
	if (storage == VarStorage::Frame) requireCompleteStruct(typeName, stmt, "'$'");
	json vt = {{"type-kind","pntr"},{"base-type",{{"type-kind","struct"},{"type-name",typeName}}}};
	json result = json::array();
	for (auto& var : stmt["vars"]) {
		string name = var["name"].get<string>();
		json init, copySrc;
		if (var.contains("init")) {
			json given = var.contains("_sa-init") ? var["_sa-init"] : sa_expression(var["init"]);
			if (initReadsPlace(var)) noteVarInitChecks(var, placeOrNull(partPlace(var["init"], given)), stmt);
			if (given.value("category", "") == "opaque-convert") {
				cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_OpaqueConvertMove) << endl;
				exit(1);
			}
			if (isExpiringOwned(given) && given["value-type"] == vt) init = move(given);
			else copySrc = move(given);
		}
		if (init.is_null()) {
			if (!opaqueContentsVisible(def))
				requireCompleteStruct(typeName, stmt, copySrc.is_null() ? "a declaration without an initializer" : "a copy");
			string hidden = "__opq_" + to_string(tempVarCounter_++);
			json decl = stmt;
			decl["vars"] = json::array({{{"name",hidden},{"var-type",def.contents}}});
			for (auto& s : sa_resolved_var_decl(decl, {VarStorage::Heap})) result.push_back(move(s));
			const json& hvt = *findVar(hidden);
			json hiddenId = {{"expr-type","id"},{"name",hidden},{"var-type",hvt},{"value-type",hvt}};
			if (!copySrc.is_null())
				result.push_back(makeCopyStmt(stmt, hiddenId, opaqueDefOf(copySrc.value("value-type", json())) == &def
				                              ? asOpaqueContents(copySrc, def) : copySrc, CopyInto::New));
			result.push_back({{"stmt-type","var-decl"},{"vars",json::array({{{"name",name},{"var-type",vt},
				{"init",wrapConvert(hiddenId, vt)}}})}});
			result.push_back({{"stmt-type","assign"},{"name",hidden},
				{"value",{{"expr-type","lit-int"},{"value","0"},{"value-type",hvt}}}});
		} else {
			result.push_back({{"stmt-type","var-decl"},{"vars",json::array({{{"name",name},{"var-type",vt},{"init",init}}})}});
		}
		declareVar(name, vt, &stmt);
		addOwnedScopeVar(name, makeOwnedFreeStmt(name, vt));
	}
	return result;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::sa_struct_var_decl(const json& stmt, VarStorage storage)
{
	const string& structName = stmt["vars"][0]["var-type"]["type-name"].get<string>();
	if (structDefs_.at(structName).isOpaque) return sa_opaque_var_decl(stmt, storage);
	const StructDef& def = requireCompleteStruct(structName, stmt);
	json pntr_type = {{"type-kind","pntr"},
	                  {"base-type",{{"type-kind","struct"},{"type-name",structName}}}}; // LCOV_EXCL_BR_LINE
	json result = json::array();
	json sa_stmt = {{"stmt-type","var-decl"},{"vars",json::array()}}; // LCOV_EXCL_BR_LINE
	// sa_var_decl gives each initialized var its own run, so these only follow
	// the var-decl that allocates their storage.
	json initStmts = json::array();
	json post = json::array();
	// LCOV_EXCL_BR_START
	for (auto& var : stmt["vars"]) {
		string name = var["name"].get<string>();
		json copySrc;        // stays null unless `var` is initialized by copying another struct
		json returned;       // stays null unless a call returns `var`'s value into it
		json takenOver;      // stays null unless `var` takes over a block given by `<<=`
		PlnSaSafety::HeldOrigins origins;
		if (var.contains("init")) {
			// Evaluate before declareVar: the initializer must not see the
			// variable it is initializing (same rule as sa_var_decl).
			json userInit = var.contains("_sa-init") ? var["_sa-init"]
				: sa_expression_for(literalConversion(var["init"], pntr_type), pntr_type);
			if (initReadsPlace(var)) noteVarInitChecks(var, placeOrNull(partPlace(var["init"], userInit)), stmt);
			if (safety_.mayHoldBorrow(pntr_type)) origins = safety_.heldBy(var["init"], &userInit, true);
			bool sameStruct = userInit.contains("value-type")
				&& userInit["value-type"].value("base-type", json()) == pntr_type["base-type"];
			if (isStructRetCall(userInit) && sameStruct) {
				returned = move(userInit);
			} else if (isExpiringOwned(userInit) && sameStruct) {
				takenOver = move(userInit);
			} else {
				// A struct of another type is left to makeCopyStmt's shape check.
				if (!userInit.contains("value-type")
						|| (userInit.value("category", "") == "expiring" && !isExpiringOwned(userInit))) {
					cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_StructInitNotSupported, structName) << endl;
					exit(1);
				}
				copySrc = move(userInit);
			}
		}
		declareVar(name, pntr_type, &stmt);
		safety_.setHeld(name, origins);
		if (!var.contains("init") && !var.contains("_sa-lit")) noteStartsNull({name}, def, nullptr);
		json var_id = {{"expr-type","id"},{"name",name},{"var-type",pntr_type},{"value-type",pntr_type}};

		json init;
		if (!takenOver.is_null()) {
			// takeOverInit rejects '<<=' into frame storage, and a call's struct
			// is `returned` instead, so a block is only taken over by the heap.
			BOOST_ASSERT(storage == VarStorage::Heap);
			init = move(takenOver);
			addOwnedScopeVar(name, makeOwnedFreeStmt(name, pntr_type));
		} else {
			// The callee builds what a returned struct owns, so its storage is only allocated.
			init = placeAggregateVar(stmt, name, pntr_type, structAllocExpr(structName, returned.is_null()),
			                         makeOwnedFreeStmt(name, pntr_type), storage, def.totalSize, def.maxAlign,
			                         post, structShape(structName));
		}
		sa_stmt["vars"].push_back({{"name",name},{"var-type",pntr_type},{"init",init}});
		if (!returned.is_null())
			for (auto& st : bindStructRet(move(returned), var_id)) initStmts.push_back(move(st));
		if (!copySrc.is_null())
			initStmts.push_back(makeCopyStmt(stmt, var_id, copySrc, CopyInto::New));
	}
	result.push_back(sa_stmt);
	for (auto& s : post)
		result.push_back(s);
	for (auto& s : initStmts)
		result.push_back(s);
	// LCOV_EXCL_BR_STOP
	return result;
} // LCOV_EXCL_BR_LINE

const json* PlnSemanticAnalyzer::lookupVar(const string& name, const json& locNode, bool use)
{
	if (const json* vt = findVar(name)) {
		if (isPackType(*vt)) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_PackUse, name, (*vt)["type-name"].get<string>()) << endl;
			exit(1);
		}
		if (use) safety_.checkNotGiven(name, locNode);
		return vt;
	}
	return lookupCGlobal(name, locNode);
}

const json* PlnSemanticAnalyzer::lookupCGlobal(const string& name, const json& locNode)
{
	const json* g = findCGlobal(name);
	if (!g) return nullptr;
	requireSupportedCGlobal(*g, name, locNode);
	bindStatic(name, name, (*g)["var-type"]);
	safety_.followCGlobal(name, (*g)["var-type"]);
	return &(*g)["var-type"];
}

void PlnSemanticAnalyzer::bindStatic(const string& name, const string& label, const json& type, bool storage)
{
	for (auto& b : staticBindings_)
		if (b["name"] == name) return;
	staticBindings_.push_back({{"name", name}, {"label", label}, {"var-type", type}}); // LCOV_EXCL_BR_LINE
	if (storage) staticBindings_.back()["storage"] = true; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

bool PlnSemanticAnalyzer::isStaticBound(const string& name) const
{
	for (auto& b : staticBindings_)
		if (b["name"] == name) return true;
	return false;
}

// Only reached for a name lookupVar resolved, so one not in varScopes is a C global.
void PlnSemanticAnalyzer::requireAssignable(const string& name, const json& locNode) const
{
	if (forIndexVars_.count(name)) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_AssignToForIndex, name) << endl;
		exit(1);
	}
	auto ro = readOnlyGlobals_.find(name);
	if (ro != readOnlyGlobals_.end()) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(
			ro->second ? E_GlobalNotReplaceable : E_GlobalNotWritable, name) << endl;
		exit(1);
	}
	if (findVar(name)) return;
	auto p = cGlobalPermits_.find(name);
	bool writable = p != cGlobalPermits_.end()
		&& (!currentFunc_ || (p->second.count(permitFunc_) && p->second.at(permitFunc_)));
	if (!writable) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_GlobalNotWritable, name) << endl;
		exit(1);
	}
}

// A global's declaration lowers as a top-level variable's does, into the
// module's `..init`; its value then lives in static storage under its label
// instead of in the frame. The top level sees it as before, bound at its entry.
void PlnSemanticAnalyzer::sa_global_decl(const json& stmt)
{
	if (varScopes.size() != 1 || currentFunc_) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_GlobalNotTopLevel) << endl;
		exit(1);
	}
	json plain = stmt;
	plain.erase("global");
	plain.erase("export");
	string name = stmt["vars"][0]["name"];
	string label = symbolScope_ + "." + name;
	bool exported = stmt.value("export", false);
	bool storage = isStorageGlobal(stmt);
	json importedType = exported ? exportedGlobalType(stmt) : json();

	swap(varScopes, initVarScopes_);
	swap(arrayScopeVars_, initScopeVars_);
	swap(staticBindings_, initBindings_);
	globalInitTopScope_ = &initVarScopes_[0];
	globalInitName_ = name;
	// `..init` runs before the top-level statements, apart from what they give away.
	GivenFlow topFlow = safety_.takeFlow();
	if (!plain["vars"][0].contains("var-type")) inferVarType(plain, plain["vars"][0]);
	json written = globalWrittenType(plain);
	bool labeled = false;
	for (auto& s : sa_var_decl(plain)) {
		if (!labeled && s.value("stmt-type", "") == "var-decl")
			for (auto& v : s["vars"])
				if (v["name"] == name) {
					v["label"] = label;
					bool frame = v.contains("init") && v["init"].value("expr-type", "") == "frame-alloc";
					BOOST_ASSERT(frame == storage);
					if (frame) {
						v["init"]["expr-type"] = "static-alloc";
						v["init"]["label"] = label;
						v["storage"] = true;
					}
					labeled = true;
				}
		initBody_.push_back(move(s));
	}
	BOOST_ASSERT(labeled);
	globalInitTopScope_ = nullptr;
	// As its declaration left it, from what its initializer may be.
	bool maybe = !stmt["vars"][0].contains("init") || safety_.declaredMaybeEmpty(name);
	safety_.setFlow(move(topFlow));
	optional<ScopeVar> scopeVar;
	for (auto& v : arrayScopeVars_.back())
		if (v.name == name) {
			v.global = true;
			scopeVar = v;
		}
	json type = *findVar(name);
	swap(varScopes, initVarScopes_);
	swap(arrayScopeVars_, initScopeVars_);
	swap(staticBindings_, initBindings_);

	BOOST_ASSERT(!exported || importedType == type);

	bindGlobal(name, label, type, written, maybe, storage, scopeVar, &stmt);
	registerGlobal(name, label, type, written, &stmt);
	json entry = {{"label", label}, {"var-type", type}}; // LCOV_EXCL_BR_LINE
	if (exported) entry["export"] = true; // LCOV_EXCL_BR_LINE
	if (storage) entry["storage"] = true; // LCOV_EXCL_BR_LINE
	sa["globals"].push_back(move(entry));
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::bindGlobal(const string& name, const string& label, const json& type, const json& written,
                                     bool maybe, bool storage, const optional<ScopeVar>& scopeVar, const json* locNode)
{
	safety_.followGlobal(name, written, maybe);
	declareVar(name, type, locNode);
	if (scopeVar) arrayScopeVars_.back().push_back(*scopeVar);
	bindStatic(name, label, type, storage);
}

// After bindGlobal: a function's view of an owned block depends on its ScopeVar.
void PlnSemanticAnalyzer::registerGlobal(const string& name, const string& label, const json& type,
                                         const json& written, const json* decl)
{
	GlobalVar g{label, type, written, decl, {}, {}, isStorageGlobal(*decl)}; // LCOV_EXCL_BR_LINE
	if (!isArrBorrowVar(type) && !isStructBorrow(type)) {
		g.view[0] = storageBorrowType(name, type, false);
		g.view[1] = storageBorrowType(name, type, true);
	}
	globals_[name] = move(g);
}

void PlnSemanticAnalyzer::sa_global_permit(const json& stmt)
{
	if (varScopes.size() != 1 || currentFunc_) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_GlobalNotTopLevel) << endl;
		exit(1);
	}
	string name = stmt["name"];
	map<string, bool>* funcs;
	auto g = globals_.find(name);
	size_t dot = name.find('.');
	if (g != globals_.end()) {
		funcs = &g->second.funcs;
	} else if (dot == string::npos && !findVar(name) && findCGlobal(name)) { // LCOV_EXCL_BR_LINE
		funcs = &cGlobalPermits_[name];
		safety_.followCGlobal(name, (*findCGlobal(name))["var-type"]);
	} else {
		if (dot != string::npos) requireAlias(stmt, name.substr(0, dot));
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_GlobalPermitUnknownVar, name) << endl;
		exit(1);
	}
	for (auto& f : stmt["funcs"]) {
		string fn = f["name"];
		if (!topFuncSymbols_.count(fn)) {
			cerr << locPrefix(f) << PlnSaMessage::getMessage(E_GlobalPermitNotFunc, fn) << endl;
			exit(1);
		}
		if (funcs->count(fn)) {
			cerr << locPrefix(f) << PlnSaMessage::getMessage(E_GlobalPermitDuplicate, name, fn) << endl;
			exit(1);
		}
		(*funcs)[fn] = f["writable"].get<bool>();
	}
}

// A function sees a global as it would a parameter: an array or struct as a
// borrow of it, anything else with its own type.
void PlnSemanticAnalyzer::declarePermittedGlobals(const string& funcName, const json& funcDef)
{
	for (auto& [name, g] : globals_) {
		auto f = g.funcs.find(funcName);
		if (f == g.funcs.end()) continue;
		bool writable = f->second;
		const json& borrowed = g.view[writable];
		const json& type = borrowed.is_null() ? g.type : borrowed;
		// Any function may have changed it before this one runs.
		safety_.followGlobal(name, g.written, g.written.value("type-kind", "") == "pntr");
		declareVar(name, type, &funcDef);
		bindStatic(name, g.label, type, g.storage);
		if (!borrowed.is_null()) readOnlyGlobals_[name] = true;
		else if (!writable) readOnlyGlobals_[name] = false;
	}
	for (auto& [name, funcs] : cGlobalPermits_)
		if (const json* g = findCGlobal(name); g && funcs.count(funcName))
			safety_.followCGlobal(name, (*g)["var-type"]);
}

// Runs once: a circle of imports reaches it again while it runs. The flag is
// set first, so such a call returns at once.
void PlnSemanticAnalyzer::emitInitFunc()
{
	// LCOV_EXCL_BR_START
	string name = moduleId_ + "..init";
	json body = json::array();
	if (!initImports_.empty() || !initBody_.empty()) {
		json flagType = {{"type-kind","prim"},{"type-name","uint8"}};
		string flag = "__init_done";
		string label = name + ".done";
		sa["globals"].push_back({{"label", label}, {"var-type", flagType}});
		initBindings_.insert(initBindings_.begin(), json{{"name", flag}, {"label", label}, {"var-type", flagType}});
		json id = {{"expr-type","id"},{"name",flag},{"var-type",flagType},{"value-type",flagType}};
		auto lit = [&](const char* v) { return json{{"expr-type","lit-int"},{"value",v},{"value-type",flagType}}; };
		json cond = {{"expr-type","cmp"},{"op","!="},{"left",id},{"right",lit("0")},
			{"value-type",{{"type-kind","prim"},{"type-name","bool"}}}};
		body.push_back({{"stmt-type","if"},{"cond",move(cond)},
			{"then",{{"stmt-type","block"},{"body",json::array({{{"stmt-type","return"}}})}}}});
		body.push_back({{"stmt-type","assign"},{"name",flag},{"value",lit("1")}});
		for (auto& m : initImports_)
			body.push_back({{"stmt-type","expr"},{"body",{{"expr-type","call"},{"name",m + "..init"},
				{"func-type","palan"},{"args",json::array()}}}});
		for (auto& s : initBody_) body.push_back(move(s));
	}
	json func = {{"name",name},{"func-type","palan"},{"export",true},{"parameters",json::array()},{"body",move(body)}};
	if (!initBindings_.empty()) func["globals"] = initBindings_;
	sa["functions"].push_back(move(func));
	sa["init"] = name;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE
