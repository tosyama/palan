/// Palan Semantic Analyzer — core: scope management, registry, analysis entry
///
/// @file PlnSemanticAnalyzer.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <fstream>
#include <filesystem>
#include <set>
#include <deque>
#include <optional>
#include <stdexcept>
#include <boost/assert.hpp>
#include <cstdint>
#include "PlnSemanticAnalyzer.h"
#include "PlnSaMessage.h"
#include "PlnSaInternal.h"
#include "../common/PlnInterface.h"

struct PlnSemanticAnalyzer::TypeProgram {
	map<string, PlnSemanticAnalyzer*> modules;  // moduleId -> its type context, the root's included
	vector<unique_ptr<PlnSemanticAnalyzer>> imported;
	struct Resolving { PlnSemanticAnalyzer* module; string name; const json* stmt; };
	vector<Resolving> resolving;
	int adopting = 0;  // types being copied between modules, or a settled task running
	deque<function<void()>> settled;
	deque<function<void()>> shapes;
	bool busy() const { return !resolving.empty() || adopting > 0; }
	// An allocator's shape is told by every type reached from it, so shapes
	// wait until no task is left that may bring one in.
	void settle()
	{
		while (!busy() && !(settled.empty() && shapes.empty())) {
			bool isShape = settled.empty();
			auto& queue = isShape ? shapes : settled;
			auto f = move(queue.front());
			queue.pop_front();
			adopting += !isShape;
			f();
			adopting -= !isShape;
		}
	}
	optional<string> workRoot;  // none: the AST is outside the work tree layout
	map<string, string> libraries;
	// An imported AST's path -> its module: each is read once, however many
	// statements and modules import it.
	map<string, PlnSemanticAnalyzer*> importedAsts;
};

// Collect release stmts for arrayScopeVars_[from_idx, to_idx) in reverse scope/decl order
json PlnSemanticAnalyzer::collectFreeStmts(size_t from_idx, size_t to_idx, const string& keep)
{
	json result = json::array();
	for (size_t i = to_idx; i > from_idx; --i) {
		auto& scope = arrayScopeVars_[i - 1];
		for (auto it = scope.rbegin(); it != scope.rend(); ++it)
			if (!it->release.is_null() && it->name != keep && !it->global)
				result.push_back(it->release);
	}
	return result;
}

PlnSemanticAnalyzer::PlnSemanticAnalyzer(string c2ast_path)
	: c2astPath(c2ast_path), inputFilePath(""),
	  ownedProgram_(make_unique<TypeProgram>()), program_(ownedProgram_.get())
{
}

PlnSemanticAnalyzer::~PlnSemanticAnalyzer() = default;

void PlnSemanticAnalyzer::enterScope()
{
	varScopes.push_back({});
	cFuncScopes.push_back({});
	cGlobalScopes.push_back({});
	expandableScopes.push_back({});
	plnFuncScopes.push_back({});
	importScopes.push_back({});
	arrayScopeVars_.push_back({});
}

void PlnSemanticAnalyzer::leaveScope()
{
	safety_.noteScopeEnd(varScopes.back());
	varScopes.pop_back();
	cFuncScopes.pop_back();
	cGlobalScopes.pop_back();
	expandableScopes.pop_back();
	plnFuncScopes.pop_back();
	importScopes.pop_back();
	arrayScopeVars_.pop_back();
}

string PlnSemanticAnalyzer::locPrefix(const json& node, const char* severity) const
{
	if (node.contains("loc") && node["loc"].is_array() && node["loc"].size() >= 2)
		return inputFilePath + ":" + to_string(node["loc"][0].get<int>())
		       + ":" + to_string(node["loc"][1].get<int>()) + ": " + severity + ": ";
	return "";
}

void PlnSemanticAnalyzer::declareVar(const string& name, const json& type, const json* loc_node)
{
	bool taken = constDecls_.count(name) > 0;
	for (auto& scope : varScopes) taken = taken || scope.count(name);
	if (taken) {
		cerr << locPrefix(loc_node ? *loc_node : json{})
		     << PlnSaMessage::getMessage(E_DuplicateVarDecl, name) << endl;
		exit(1);
	}
	// A const may have read this type early, from the declaration's shape.
	if (varScopes.size() == 1 && loc_node) {
		auto v = topVars_.find(name);
		BOOST_ASSERT(v == topVars_.end() || v->second.type.is_null()
		             || (*v->second.stmt)["loc"] != loc_node->value("loc", json()) || v->second.type == type);
	}
	varScopes.back()[name] = type;
	safety_.noteDeclared(name);
}

const json* PlnSemanticAnalyzer::findVar(const string& name) const
{
	for (auto it = varScopes.rbegin(); it != varScopes.rend(); ++it) {
		auto f = it->find(name);
		if (f != it->end()) return &f->second;
	}
	return nullptr;
}

bool PlnSemanticAnalyzer::isLocalVar(const string& name) const
{
	for (size_t i = varScopes.size(); i > 0; --i)
		if (varScopes[i-1].count(name))
			return (i-1) >= funcBodyScopeIdx_;
	return false; // LCOV_EXCL_LINE -- callers only invoke this after findVar() succeeded
}

bool PlnSemanticAnalyzer::isOwnedVar(const string& name) const
{
	for (auto& scope : arrayScopeVars_)
		for (auto& v : scope)
			if (v.name == name) return v.owned;
	return false;
}

bool PlnSemanticAnalyzer::isFrameVar(const string& name) const
{
	for (auto& scope : arrayScopeVars_)
		for (auto& v : scope)
			if (v.name == name) return !v.owned;
	return false;
}

const json* PlnSemanticAnalyzer::globalType(const string& name) const
{
	auto g = globals_.find(name);
	if (g != globals_.end()) return &g->second.type;
	if (const json* vt = findVar(name)) return vt;
	const json* c = findCGlobal(name);
	return c ? &(*c)["var-type"] : nullptr;
}

const StructDef* PlnSemanticAnalyzer::findStructDef(const string& name) const
{
	auto def = structDefs_.find(name);
	return def != structDefs_.end() ? &def->second : nullptr;
}

bool PlnSemanticAnalyzer::returnsGuaranteed(const string& name) const
{
	auto callees = findCallees(name);
	if (callees.empty()) return false;
	for (auto& c : callees)
		if (!c.def->value("_written-ret-type", json::object()).value("guaranteed", false)) return false;
	return true;
}

void PlnSemanticAnalyzer::removeFromArrayScope(const string& name)
{
	for (auto& scope : arrayScopeVars_) {
		auto it = find_if(scope.begin(), scope.end(),
			[&](const ScopeVar& v){ return v.name == name; });
		if (it != scope.end()) { scope.erase(it); return; }
	}
}

void PlnSemanticAnalyzer::addOwnedScopeVar(const string& name, json release)
{
	arrayScopeVars_.back().push_back({name, move(release), true});
} // LCOV_EXCL_BR_LINE

// `@[+]@[]uint8` as its owner would hold it; `args` borrows it read-only.
static json argsStorageType()
{
	// LCOV_EXCL_BR_START
	json elem = {{"type-kind","pntr"},{"mutable",false},{"base-type",{{"type-kind","prim"},{"type-name","uint8"}}}};
	return varrPntrType(elem, false);
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// Whether a top-level statement names `args`, which no declaration there can
// shadow. A function's body has a scope of its own, so it is not looked into.
static bool namesArgs(const json& node)
{
	if (node.is_object()) {
		if ((node.value("expr-type","") == "id" || node.value("stmt-type","") == "assign")
		    && node.value("name","") == "args")
			return true;
		for (auto& [k, v] : node.items())
			if (k != "functions" && namesArgs(v)) return true;
	} else if (node.is_array()) {
		for (auto& v : node)
			if (namesArgs(v)) return true;
	}
	return false;
}

// Its builtins and shape are registered only when the top level names it, so
// a module that does not leaves its output as it was. A call looks its
// callee up by name before reading its arguments, so this comes first.
void PlnSemanticAnalyzer::noteImplicitArgs(const json& stmts)
{
	if (!namesArgs(stmts)) return;
	argsUsed_ = true;
	recordVarrShape(argsStorageType());
}

// The header lives in the top-level function's frame and is never freed.
json PlnSemanticAnalyzer::implicitArgsDecl() const
{
	// LCOV_EXCL_BR_START
	const json& vt = *findVar("args");
	const json& params = sa["main"]["parameters"];
	auto param = [&](size_t i) {
		const json& t = params[i]["var-type"];
		return json{{"expr-type","id"},{"name",params[i]["name"]},{"var-type",t},{"value-type",t}};
	};
	json data = {{"type-kind","pntr"},{"base-type",vt["base-type"]["base-type"]}};
	auto store = [&](int offset, const json& type, json value) {
		return json{{"stmt-type","field-assign"},{"var","args"},{"offset",offset},
		            {"value-type",type},{"value",move(value)}};
	};
	json init = {{"expr-type","frame-alloc"},{"size",24},{"align",8},{"value-type",vt}};
	return json::array({
		{{"stmt-type","var-decl"},{"vars",json::array({{{"name","args"},{"var-type",vt},{"init",move(init)}}})}},
		store(0, params[0]["var-type"], param(0)),
		store(8, params[0]["var-type"], param(0)),
		store(16, data, param(1)),
	});
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::registerCFunc(const string& name, const json& def)
{
	cFuncScopes.back()[name] = def;  // shadow allowed
}

void PlnSemanticAnalyzer::registerCGlobal(const string& name, const json& def)
{
	cGlobalScopes.back()[name] = def;  // shadow allowed
}

const json* PlnSemanticAnalyzer::findCGlobal(const string& name) const
{
	for (auto it = cGlobalScopes.rbegin(); it != cGlobalScopes.rend(); ++it) {
		auto f = it->find(name);
		if (f != it->end()) return &f->second;
	}
	return nullptr;
}

// gen-ast marks a reference to a cinclude'd macro c2ast could not export, so it
// is not reported as an undefined name the header plainly defines.
void PlnSemanticAnalyzer::undefinedNameError(const json& at, const json& ref, PlnSaMessageCode undefinedCode) const
{
	string macro = ref.value("c-macro", "");
	PlnSaMessageCode code = macro == "function-like" ? E_CMacroFuncLike
	                      : macro == "not-constant" ? E_CMacroNotConstant
	                      : undefinedCode;
	string name = ref["name"].get<string>();
	if (code == E_CMacroFuncLike && ref.contains("c-macro-form")) {
		cerr << locPrefix(at) << PlnSaMessage::getMessage(code, name, ref["c-macro-form"].get<string>()) << endl;
		exit(1);
	}
	if (code == E_UndefinedVariable && globalInitTopScope_ && globalInitTopScope_->count(name)) {
		cerr << locPrefix(at) << PlnSaMessage::getMessage(E_GlobalInitUsesTopVar, name, globalInitName_) << endl;
		exit(1);
	}
	if (code == E_UndefinedVariable) {
		vector<string> spellings = enumeratorSpellings(name);
		if (!spellings.empty()) {
			string list;
			for (size_t i = 0; i < spellings.size(); i++)
				list += (i == 0 ? "" : i + 1 == spellings.size() ? " or " : ", ") + ("'" + spellings[i] + "'");
			cerr << locPrefix(at) << PlnSaMessage::getMessage(E_UnqualifiedEnumerator, name, list) << endl;
			exit(1);
		}
	}
	cerr << locPrefix(at) << PlnSaMessage::getMessage(code, name) << endl;
	exit(1);
}

void PlnSemanticAnalyzer::reportDiag(const json& locNode, const SaDiag& diag) const
{
	cerr << locPrefix(locNode) << PlnSaMessage::getMessage(diag.code, diag.arg1, diag.arg2) << endl;
	exit(1);
}

static bool sameParamTypes(const json& a, const json& b)
{
	const json& pa = a.value("parameters", json::array());
	const json& pb = b.value("parameters", json::array());
	if (pa.size() != pb.size()) return false;
	for (size_t i = 0; i < pa.size(); i++)
		if (pa[i]["var-type"] != pb[i]["var-type"]) return false;
	return true;
}

// The builtins exist for every T, whether or not a `[+]T` or `[""]T` has made them
// candidates yet, so declaration order does not matter. A `len` of a borrowed
// constant-size array would never be called: such a len is folded first.
static bool definesBuiltin(const string& name, const json& def)
{
	const json& params = def.value("parameters", json::array());
	if (params.empty()) return false;
	const json& first = params[0]["var-type"];
	if (name == "len" && params.size() == 1 && first.contains("arr-size") && first.contains("mutable"))
		return true;
	json builtins = isVarrPntr(first) ? varrBuiltinDefs(first["base-type"])
	              : isDictPntr(first) ? dictBuiltinDefs(first["base-type"]) : json::array();
	for (auto& builtin : builtins)
		if (builtin["name"] == name && sameParamTypes(builtin, def)) return true;
	return false;
}

// Functions of one name are told apart by their parameter types alone, since
// a call chooses among them by its arguments.
void PlnSemanticAnalyzer::registerPlnFunc(const string& name, const json& def, const json& locNode)
{
	if (definesBuiltin(name, def)) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_DuplicateFuncDef, name) << endl;
		exit(1);
	}
	for (auto& scope : plnFuncScopes) {
		auto it = scope.find(name);
		if (it == scope.end()) continue;
		for (auto& other : it->second) {
			if (other.value("c-export", false) || def.value("c-export", false)) {
				cerr << locPrefix(locNode)
				     << PlnSaMessage::getMessage(E_CExportFunc, name, "it is overloaded") << endl;
				exit(1);
			}
			if (sameParamTypes(other, def)) {
				cerr << locPrefix(locNode)
				     << PlnSaMessage::getMessage(E_DuplicateFuncDef, name) << endl;
				exit(1);
			}
		}
	}
	plnFuncScopes.back()[name].push_back(def);
}

bool PlnSemanticAnalyzer::isStructType(const json& type) const
{
	// LCOV_EXCL_BR_START
	return type.value("type-kind","") == "prim" &&
	       structDefs_.count(type.value("type-name",""));
	// LCOV_EXCL_BR_STOP
}

bool PlnSemanticAnalyzer::isKnownTypeName(const string& name) const
{
	return structDefs_.count(name) || elemSizeBytes(name) >= 0;
}

bool PlnSemanticAnalyzer::isKnownPointeeTypeName(const string& name) const
{
	// `void` is pointee-only (PlnType.h PrimType::Name::Void): @void/@!void are
	// C's void*, while a standalone `void x;` stays rejected by isKnownTypeName.
	// A declared struct may be pointed to before its layout is resolved.
	return isPrimPointeeName(name) || isKnownTypeName(name) || declaredStructs_.count(name);
}

void PlnSemanticAnalyzer::requireKnownTypeNames(const json& locNode, const json& type) const
{
	const json* t = &type;
	bool isPointee = false;
	while (t->value("type-kind","") == "arr" || t->value("type-kind","") == "pntr" || isDictAstType(*t)) {
		isPointee = t->value("type-kind","") == "pntr";
		if (t != &type && isSliceAstType(*t)) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_SliceNotOuter) << endl;
			exit(1);
		}
		if (isFuncPtr(*t) && t->value("mutable", false)) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_FuncPtrMutable) << endl;
			exit(1);
		}
		if (t->value("embedded", false)) {
			const json& elem = (*t)["base-type"];
			string ek = elem.value("type-kind","");
			string ename = elem.value("type-name","");
			if (ek == "prim" && !isKnownTypeName(ename)) { // LCOV_EXCL_BR_LINE
				cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_UnknownType, ename) << endl;
				exit(1);
			}
			if ((ek == "prim" && !structDefs_.count(ename)) || (ek != "prim" && ek != "arr" && ek != "dict")) {
				cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_EmbedElemNotStruct, typeDisplayName(elem)) << endl;
				exit(1);
			}
		}
		t = &(*t)["base-type"];
	}
	if (isPointee && t->value("type-kind","") == "embed") {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_EmbedUnderPointer) << endl;
		exit(1);
	}
	if (t->value("type-kind","") == "func") {
		requireFuncSigTypes(locNode, *t);
		return;
	}
	if (t->value("type-kind","") != "prim") return;
	string tname = t->value("type-name","");
	if (awaitsLayout(tname)) return;
	if (isPointee ? isKnownPointeeTypeName(tname) : isKnownTypeName(tname)) return;
	cerr << locPrefix(locNode) << PlnSaMessage::getMessage(unknownTypeCode(tname), tname) << endl;
	exit(1);
}

// `func` is a function type as written, its names already resolved.
void PlnSemanticAnalyzer::requireFuncSigTypes(const json& locNode, const json& func) const
{
	auto check = [&](const json& written, bool isRet) {
		const json& t = isVariadicAstType(written) ? written["base-type"] : written;
		string tk = t.value("type-kind","");
		if (tk == "keep") {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_KeepOutsideCast) << endl;
			exit(1);
		}
		bool ownedArr = tk == "arr" && !t.value("embedded", false)
		             && (isVarrAstType(t) || !t["size-expr"].is_null());
		bool ok = tk == "prim" ? isRet || t.value("type-name","") != "void"
		        : tk == "pntr" || tk == "dict" || ownedArr;
		if (!ok) {
			cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_FuncPtrSigType, typeDisplayName(t)) << endl;
			exit(1);
		}
		if (!(isRet && t.value("type-name","") == "void")) requireKnownTypeNames(locNode, t);
	};
	for (auto& p : func["parameters"]) check(p["var-type"], false);
	check(func["ret-type"], true);
}

json PlnSemanticAnalyzer::deepNormalizePrimToStruct(const json& locNode, const json& type)
{
	// Converts prim(Name) -> struct(Name) at every level of a pntr chain.
	json resolved = type;
	if (resolved.value("type-kind","") == "pntr") {
		json t = resolved;
		t.erase("guaranteed");
		t["base-type"] = deepNormalizePrimToStruct(locNode, resolved["base-type"]);
		return t;
	}
	if (resolved.value("type-kind","") == "func") {
		json t = resolved;
		for (auto& p : t["parameters"]) p["var-type"] = sigType(locNode, p["var-type"]);
		t["ret-type"] = sigType(locNode, t["ret-type"]);
		return t;
	}
	if (isStructType(resolved) || declaredStructs_.count(resolved.value("type-name","")))
		return {{"type-kind","struct"},{"type-name",resolved["type-name"]}}; // LCOV_EXCL_BR_LINE
	return resolved;
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::validateVariadicSig(const json& funcDef)
{
	const json& params = funcDef["parameters"];
	if (!palanVariadicParam(params)) return;
	const string& name = funcDef["name"].get<string>();
	auto fail = [&](PlnSaMessageCode code) {
		cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(code, name) << endl;
		exit(1);
	};
	if (funcDef.value("func-type", "") == "syscall") fail(E_SyscallVariadic);
	if (operatorFuncNames().count(name)) fail(E_OperatorFuncVariadic);
	if (any_of(params.begin(), params.end(), [](const json& p) { return p.contains("init"); }))
		fail(E_VariadicWithDefault);
}

// C calls the function directly by its name, so it is one function with
// the signature a callback has.
void PlnSemanticAnalyzer::validateCExportSig(const json& funcDef)
{
	const json& params = funcDef["parameters"];
	string has;
	if (operatorFuncNames().count(funcDef["name"].get<string>())) has = "it is an operator";
	else if (funcDef.value("rets", json::array()).size() > 1) has = "it returns several values";
	else if (palanVariadicParam(params)) has = "it is variadic";
	else if (any_of(params.begin(), params.end(), [](const json& p) { return p.contains("default"); }))
		has = "it has default arguments";
	if (has.empty()) return;
	cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(E_CExportFunc, funcDef["name"].get<string>(), has) << endl;
	exit(1);
}

// A type's '->' is part of the type, as how it is freed is: every module
// the StructDef reaches calls it, whether it sees the defining module's
// functions or not, so the module defining the type alone defines it. Every
// module's '->' passes through here, its own and an imported one alike.
// It links from any module and from the generated allocators, so it is global.
void PlnSemanticAnalyzer::registerCopyFunc(json& funcEntry, const string& scope)
{
	auto fail = [&](PlnSaMessageCode code) {
		cerr << locPrefix(funcEntry) << PlnSaMessage::getMessage(code) << endl;
		exit(1);
	};
	if (funcEntry.value("export", false)) fail(E_CopyFuncExported);
	const json& params = funcEntry["parameters"];
	bool shaped = params.size() == 2 && !funcEntry.contains("ret-type") && !funcEntry.contains("rets"); // LCOV_EXCL_BR_LINE
	for (size_t i = 0; shaped && i < 2; i++) {
		const json& vt = params[i]["var-type"];
		shaped = !params[i].contains("init") && isStructBorrow(vt) && vt["mutable"].get<bool>() == (i == 1) // LCOV_EXCL_BR_LINE
		      && vt["base-type"] == params[0]["var-type"]["base-type"]; // LCOV_EXCL_BR_LINE
	}
	if (!shaped) fail(E_CopyFuncSig);
	string name = params[0]["var-type"]["base-type"]["type-name"];
	auto origin = typeOrigins_.find(name);
	if (scope != moduleId_ || origin == typeOrigins_.end() || origin->second != moduleId_) fail(E_CopyFuncPlace);
	funcEntry["symbol"] = copyFuncSymbol(name);
	funcEntry["export"] = true;
	BOOST_ASSERT(structDefs_.at(name).copyFunc == funcEntry["symbol"].get<string>());
}

// The release function is reached only through the opaque type's own release
// function, which its module defines (emitReleaseFuncs), so only that module
// needs to know it.
void PlnSemanticAnalyzer::registerReleaseFunc(const json& funcEntry, const string& scope)
{
	auto fail = [&](PlnSaMessageCode code, const string& arg = "\x01") {
		cerr << locPrefix(funcEntry) << PlnSaMessage::getMessage(code, arg) << endl;
		exit(1);
	};
	const json& params = funcEntry["parameters"];
	bool shaped = params.size() == 1 && !params[0].contains("init") && !funcEntry.contains("ret-type") // LCOV_EXCL_BR_LINE
		&& !funcEntry.contains("rets") && isStructStorage(params[0]["var-type"]) && opaqueDefOf(params[0]["var-type"]); // LCOV_EXCL_BR_LINE
	if (!shaped) fail(E_ReleaseFuncSig);
	string name = params[0]["var-type"]["base-type"]["type-name"];
	auto origin = typeOrigins_.find(name);
	if (origin == typeOrigins_.end() || origin->second != moduleId_ || scope != moduleId_) fail(E_ReleaseFuncPlace);
	auto [it, added] = releaseFuncs_.emplace(name, funcEntry["symbol"].get<string>());
	if (!added && it->second != funcEntry["symbol"].get<string>())
		fail(E_ReleaseFuncDup, typeDisplayName({{"type-kind", "prim"}, {"type-name", name}})); // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_BR_LINE

// Each opaque type of this module gets the function every owner releases it
// with. NULL, an owner whose value was moved away, releases nothing.
void PlnSemanticAnalyzer::emitReleaseFuncs()
{
	// LCOV_EXCL_BR_START
	for (auto& [name, def] : structDefs_) {
		if (!def.isOpaque) continue;
		auto origin = typeOrigins_.find(name);
		if (origin == typeOrigins_.end() || origin->second != moduleId_) continue;
		json vt = {{"type-kind","pntr"},{"base-type",{{"type-kind","struct"},{"type-name",name}}}};
		json h = {{"expr-type","id"},{"name","h"},{"var-type",vt},{"value-type",vt}};
		json release;
		auto user = releaseFuncs_.find(name);
		if (user != releaseFuncs_.end())
			release = {{"stmt-type","expr"},{"body",{{"expr-type","call"},{"name",user->second},
				{"func-type","palan"},{"args",json::array({h})}}}};
		else
			release = makeOwnedValueFreeStmt(asOpaqueContents(h, def));
		json bytePtr = {{"type-kind","pntr"},{"base-type",{{"type-kind","prim"},{"type-name","uint8"}}},{"mutable",false}};
		json voidPtr = {{"type-kind","pntr"},{"base-type",{{"type-kind","prim"},{"type-name","void"}}}};
		json cond = {{"expr-type","cmp"},{"op","!="},{"left",wrapConvert(h, bytePtr)},
			{"right",{{"expr-type","lit-int"},{"value","0"},{"value-type",voidPtr}}},
			{"value-type",{{"type-kind","prim"},{"type-name","bool"}}}};
		json ifStmt = {{"stmt-type","if"},{"cond",move(cond)},
			{"then",{{"stmt-type","block"},{"body",json::array({move(release)})}}}};
		sa["functions"].push_back({{"name",def.releaseFunc},{"func-type","palan"},{"export",true},
			{"parameters",json::array({{{"name","h"},{"var-type",vt}}})},{"body",json::array({move(ifStmt)})}});
	}
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// A struct's field initializers are stored by a function of the module
// defining it, which knows its fields; the generated __pln_init_T calls it once
// the owned fields are built. A struct laid out in it with initializers of its
// own is stored by its own function, unless the field has an initializer or the
// generated functions build that struct whole, as one a type's '->' writes.
void PlnSemanticAnalyzer::emitFieldInitFuncs()
{
	// LCOV_EXCL_BR_START
	for (auto& [name, def] : structDefs_) {
		// A union's tag is written by its generated functions.
		if (!def.hasInits || def.isTagged) continue;
		auto origin = typeOrigins_.find(name);
		if (origin == typeOrigins_.end() || origin->second != moduleId_) continue;
		auto ptrTo = [](const string& s) {
			return json{{"type-kind","pntr"},{"mutable",true},{"base-type",{{"type-kind","struct"},{"type-name",s}}}};
		};
		json body = json::array();
		for (auto& f : def.fields)
			if (!f.initAst.is_null())
				body.push_back({{"stmt-type","field-assign"},{"object",{{"expr-type","id"},{"name","p"}}},
					{"field",f.name},{"value",f.initAst},{"loc",f.initAst["loc"]}});
		json funcDef = {{"name",fieldInitSymbol(name)},{"func-type","palan"},{"symbol",fieldInitSymbol(name)},
			{"parameters",json::array({{{"name","p"},{"var-type",{{"type-kind","pntr"},{"mutable",true},
				{"base-type",{{"type-kind","prim"},{"type-name",name}}}}}}})},{"block",{{"body",move(body)}}}};
		preregisterFunc(funcDef, moduleId_);
		sa_function(funcDef);
		json& func = sa["functions"].back();
		func["export"] = true;
		json nested = json::array();
		for (auto& f : def.fields) {
			if (!f.initAst.is_null()) continue;
			const json* leaf = &f.type;
			int64_t count = 1;
			if (f.typeKind == "embed-arr" && isArrLevel(f.type)) {
				for (const json* t = &f.type; t; t = rowBelow(*t)) count *= (*t)["arr-size"].get<int64_t>();
				leaf = &arrElemType(f.type);
			}
			string sub = f.typeKind == "embed" ? f.typeName
			           : f.typeKind == "embed-arr" && leaf->value("type-kind", "") == "struct" ? (*leaf)["type-name"].get<string>() : "";
			if (sub.empty() || !structDefs_.at(sub).hasInits || builtWhole(sub)) continue;
			json at = {{"expr-type","field-access"},{"var","p"},{"offset",f.offset},{"addr-only",true},{"value-type",ptrTo(sub)}};
			if (f.typeKind == "embed")
				nested.push_back({{"stmt-type","expr"},{"body",{{"expr-type","call"},{"name",fieldInitSymbol(sub)},
					{"func-type","palan"},{"args",json::array({move(at)})}}}});
			else
				nested.push_back(initRunCall(sub, move(at), lenLit(count)));
		}
		json& fbody = func["body"];
		fbody.insert(fbody.begin(), nested.begin(), nested.end());
	}
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// Each variant's maker (variantMakerDef), exported by the module defining the
// union for every module that names the variant. Its contents are stored as a
// store to the variant does; one without contents only has its tag written.
void PlnSemanticAnalyzer::emitVariantMakers()
{
	// LCOV_EXCL_BR_START
	for (auto& [name, def] : structDefs_) {
		if (!def.isTagged) continue;
		auto origin = typeOrigins_.find(name);
		if (origin == typeOrigins_.end() || origin->second != moduleId_) continue;
		for (auto& variant : def.variants) {
			json sig = variantMakerDef(def, variant);
			json r = {{"expr-type","id"},{"name","r"}};
			json body = json::array();
			json params = json::array();
			for (auto& f : def.fields) {
				if (f.name != variant) continue;
				params.push_back({{"name","x"},{"var-type",astTypeOf(sig["parameters"][0]["var-type"])}});
				body.push_back({{"stmt-type","field-assign"},{"object",r},{"field",variant},
					{"value",{{"expr-type","id"},{"name","x"}}},{"ownership-transfer",f.typeKind == "owned"}});
			}
			json funcDef = {{"name",sig["name"]},{"func-type","palan"},{"symbol",sig["symbol"]},{"parameters",move(params)},
				{"rets",json::array({{{"name","r"},{"var-type",{{"type-kind","prim"},{"type-name",name}}}}})},
				{"block",{{"body",move(body)}}}};
			preregisterFunc(funcDef, moduleId_);
			sa_function(funcDef);
			json& func = sa["functions"].back();
			func["export"] = true;
			if (func["parameters"].empty()) {
				recordAllocShape(name);
				json args = json::array({unionAddr({false, "r", 0, {}, name}), variantTag(def, variant),
					{{"expr-type","lit-int"},{"value","0"},{"value-type",{{"type-kind","prim"},{"type-name","bool"}}}}});
				json become = {{"stmt-type","expr"},{"body",allocHelperCall(structShape(name), "become", move(args))}};
				func["body"].push_back(move(become));
			}
		}
	}
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// An operator function is called only where an operand is a struct, and an
// operand is never written with '@!' (see sa_operator_call), but for the one
// '<<' appends to.
void PlnSemanticAnalyzer::validateOperatorSig(const json& funcDef)
{
	const string& name = funcDef["name"].get<string>();
	if (!operatorFuncNames().count(name)) return;
	const json& params = funcDef["parameters"];
	for (auto& p : params)
		if (p.contains("init")) {
			cerr << locPrefix(p["init"]) << PlnSaMessage::getMessage(
				E_OperatorFuncDefault, name, p["name"].get<string>()) << endl;
			exit(1);
		}
	if (name == "[]" || name == "->[]") {
		validateSubscriptSig(funcDef);
		return;
	}
	size_t n = params.size();
	if (n != 2 && !(name == "-" && n == 1)) {
		cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(E_OperatorFuncArity, name,
			name == "-" ? "one or two parameters" : "two parameters") << endl;
		exit(1);
	}
	// '<<' writes into its left operand, which sa_expr_append gives as '@!'.
	if (name == "<<") {
		const json& first = params[0]["var-type"];
		if (!isStructBorrow(first) || !first.value("mutable", false)) {
			cerr << locPrefix(params[0].contains("loc") ? params[0] : funcDef)
			     << PlnSaMessage::getMessage(E_AppendFuncFirstParam) << endl;
			exit(1);
		}
		const json* ret = funcDef.contains("ret-type") ? &funcDef["ret-type"] : nullptr;
		if (!ret || !isStructBorrow(*ret) || !ret->value("mutable", false)
		    || registry_.fromJson(*ret) != registry_.fromJson(first)) {
			cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(E_AppendFuncRet, typeDisplayName(first)) << endl;
			exit(1);
		}
	}
	for (size_t i = name == "<<" ? 1 : 0; i < n; i++) {
		const json& p = params[i];
		if (p["var-type"].value("mutable", false)) {
			cerr << locPrefix(p.contains("loc") ? p : funcDef) << PlnSaMessage::getMessage(
				E_OperatorFuncWritableParam, name, p["name"].get<string>()) << endl;
			exit(1);
		}
	}
	if (none_of(params.begin(), params.end(), [](const json& p) { return isStructPntr(p["var-type"]); })) {
		cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(E_OperatorFuncNoStruct, name) << endl;
		exit(1);
	}
	if ((name == "==" || name == "<")
	    && !(funcDef.contains("ret-type") && isBoolPrim(registry_.fromJson(funcDef["ret-type"])))) {
		cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(E_CompareFuncRet, name) << endl;
		exit(1);
	}
}

// The container is borrowed, '@!' only where the element is written, so that
// a read through '@T' finds a function.
void PlnSemanticAnalyzer::validateSubscriptSig(const json& funcDef)
{
	const json& params = funcDef["parameters"];
	bool put = funcDef["name"] == "->[]";
	auto writable = [](const json& vt) { return vt.value("mutable", false); };
	auto isBorrow = [](const json& vt) { return vt.value("type-kind", "") == "pntr" && vt.contains("mutable"); };
	const json* ret = funcDef.contains("ret-type") ? &funcDef["ret-type"] : nullptr;
	bool ok;
	if (put) {
		ok = params.size() == 3 && !ret && isStructBorrow(params[1]["var-type"]) && writable(params[1]["var-type"])
		     && !writable(params[0]["var-type"]) && !writable(params[2]["var-type"]);
	} else {
		ok = params.size() == 2 && ret && isStructBorrow(params[0]["var-type"]) && !writable(params[1]["var-type"]);
		if (ok) ok = writable(params[0]["var-type"]) ? isBorrow(*ret) && writable(*ret) : !writable(*ret);
	}
	if (!ok) {
		cerr << locPrefix(funcDef) << PlnSaMessage::getMessage(put ? E_PutFuncSig : E_SubscriptFuncSig) << endl;
		exit(1);
	}
}

// The header's data pointer: what `v[i]` indexes and a C function or a `[]T`
// receives. Through a read-only borrow the elements are read-only too. A
// dictionary's values are a `[+]T` header embedded at the end of its own.
json PlnSemanticAnalyzer::varrData(json varr)
{
	// LCOV_EXCL_BR_START
	const json& vt = varr["value-type"];
	json elems = valuesDataType(vt, varr.value("expr-type","") == "arr-index" && !isWritableElem(varr));
	int offset = isDictPntr(vt) ? DictValuesOffset + 16 : 16;
	return {{"expr-type","field-access"},{"ptr-expr",move(varr)},{"offset",offset},{"value-type",move(elems)}};
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

// The type of the data pointer of vt's values, readOnly also when vt is
// reached through what cannot be written.
json PlnSemanticAnalyzer::valuesDataType(const json& vt, bool readOnly)
{
	// LCOV_EXCL_BR_START
	json elems = {{"type-kind","pntr"},{"base-type",vt["base-type"]["base-type"]}};
	if (isVarrEmbedded(vt)) {
		elems["embedded"] = true;
		elems["stride"] = inPlaceSize(vt["base-type"]["base-type"]);
	}
	if (readOnly || !isWritableThrough(vt)) elems["mutable"] = false;
	return elems;
	// LCOV_EXCL_BR_STOP
} // LCOV_EXCL_BR_LINE

optional<SaDiag> PlnSemanticAnalyzer::arrBorrowBindingMismatch(const json& srcAst,
		const json& saValue, const json& dstType)
{
	string et = saValue.value("expr-type","");
	bool namesBorrow = (et == "id" && saValue.contains("var-type") && isArrBorrowVar(saValue["var-type"]))
	                   || ((et == "call" || et == "call-ptr" || et == "field-access" || et == "arr-index")
	                       && isArrBorrowVar(saValue["value-type"]));
	// Only an explicit cast converts into a borrowed array type.
	bool castBorrow = et == "convert";
	bool null = isNullPtrLit(saValue) && isArrBorrowVar(saValue["value-type"]);
	if (srcAst.value("expr-type","") != "addr-of" && !namesBorrow && !castBorrow && !null)
		return SaDiag{E_ArrBorrowNeedsAddrOf}; // LCOV_EXCL_BR_LINE
	if (!arrShapeMatch(saValue["value-type"], dstType)) {
		// Shown as the owned type, without the permission the borrow added.
		const json& srcType = saValue.contains("var-type") ? saValue["var-type"]
			: saValue.value("expr-type","") == "arr-index" ? saValue["array"]["value-type"]["base-type"]
			: saValue["value-type"];
		return SaDiag{E_ArrBorrowShapeMismatch, typeDisplayName(dstType), typeDisplayName(srcType)}; // LCOV_EXCL_BR_LINE
	}
	return nullopt;
}

void PlnSemanticAnalyzer::checkArrBorrowBinding(const json& locNode, const json& srcAst,
		const json& saValue, const json& dstType)
{
	if (auto d = arrBorrowBindingMismatch(srcAst, saValue, dstType)) reportDiag(locNode, *d);
}

optional<SaDiag> PlnSemanticAnalyzer::elemShapeMismatch(const json& saValue, const json& dstType)
{
	if (!saValue.contains("value-type") || elemShapeMatch(saValue["value-type"], dstType)) return nullopt;
	json dstShape = dstType;
	dstShape.erase("mutable");  // a slot reads as the array it points to
	return SaDiag{E_ArrElemShapeMismatch, typeDisplayName(dstShape), typeDisplayName(saValue["value-type"])}; // LCOV_EXCL_BR_LINE
} // LCOV_EXCL_LINE -- only exception cleanup is attributed here

void PlnSemanticAnalyzer::checkElemShape(const json& locNode, const json& saValue, const json& dstType)
{
	if (auto d = elemShapeMismatch(saValue, dstType)) reportDiag(locNode, *d);
}

// Diagnoses a "syscall" declaration against the Linux syscall ABI (<=6
// GP-register args, no float, single raw-rax return) and folds its number
// into a plain integer. The number must be a literal, not a symbolic
// constant, since a constant's value can't be resolved across an import
// boundary. Must run after normalizeSig.
void PlnSemanticAnalyzer::validateSyscallDecl(json& funcDef)
{
	string funcName = funcDef["name"].get<string>();
	const json& numNode = funcDef["syscall-number"];
	string et = numNode.value("expr-type", "");
	if (et != "lit-int" && et != "lit-uint") {
		cerr << locPrefix(funcDef)
		     << PlnSaMessage::getMessage(E_SyscallNumberNotConstant, funcName) << endl;
		exit(1);
	}
	string numStr = numNode["value"].get<string>();
	uint64_t num = 0;
	bool outOfRange = false;
	try {
		num = stoull(numStr);
	} catch (const out_of_range&) {
		outOfRange = true;
	}
	if (outOfRange || num > UINT32_MAX) {
		cerr << locPrefix(funcDef)
		     << PlnSaMessage::getMessage(E_SyscallNumberOutOfRange, funcName, numStr) << endl;
		exit(1);
	}
	funcDef["syscall-number"] = num;

	if (funcDef.contains("parameters") && funcDef["parameters"].size() > 6) {
		cerr << locPrefix(funcDef)
		     << PlnSaMessage::getMessage(E_SyscallTooManyParams, funcName,
		                                  to_string(funcDef["parameters"].size())) << endl;
		exit(1);
	}

	// The Linux syscall ABI has no sub-word argument/return slot: every GP
	// register is read/written in full, so a narrower declared type would
	// leave stale high bits behind a partial-register move (e.g. movb into
	// %dil) instead of the zero/sign-extension the ABI assumes.
	auto isAbiUnrepresentable = [](const json& vt) {
		if (vt.value("type-kind", "") != "prim") return false;
		string tn = vt.value("type-name", "");
		return tn == "flo32" || tn == "flo64" || tn == "flo80"
		       || tn == "int8" || tn == "int16" || tn == "uint8" || tn == "uint16"
		       || tn == "bool";
	};
	string badType;
	if (funcDef.contains("parameters"))
		for (auto& p : funcDef["parameters"]) {
			if (p.contains("var-type") && isAbiUnrepresentable(p["var-type"])) {
				badType = typeDisplayName(p["var-type"]);
				break;
			}
		}
	if (badType.empty() && funcDef.contains("ret-type") && isAbiUnrepresentable(funcDef["ret-type"]))
		badType = typeDisplayName(funcDef["ret-type"]);
	if (!badType.empty()) {
		cerr << locPrefix(funcDef)
		     << PlnSaMessage::getMessage(E_SyscallUnsupportedParamType, funcName, badType) << endl;
		exit(1);
	}
}

// A default is analyzed by the module declaring the function, so a caller
// needs none of the names it was written with. A string literal stays
// unanalyzed: its label belongs to the table of the module whose call uses it.
void PlnSemanticAnalyzer::normalizeParamDefaults(json& funcEntry)
{
	if (!funcEntry.contains("parameters")) return;
	const string& funcName = funcEntry["name"].get<string>();
	json& params = funcEntry["parameters"];
	function<bool(const json&)> hasCall = [&](const json& e) {
		string et = e.is_object() ? e.value("expr-type", "") : ""; // LCOV_EXCL_BR_LINE
		if (et == "call" || et == "member-call" || et == "chain-call") return true;
		if (e.is_structured())
			for (auto& child : e)
				if (hasCall(child)) return true;
		return false;
	};
	bool defaulted = false;
	for (size_t i = 0; i < params.size(); i++) {
		json& p = params[i];
		const string& name = p["name"].get<string>();
		if (!p.contains("init")) {
			if (defaulted) {
				cerr << locPrefix(p.contains("loc") ? p : funcEntry)
				     << PlnSaMessage::getMessage(E_ParamDefaultNotLast, name) << endl;
				exit(1);
			}
			continue;
		}
		defaulted = true;
		json init = move(p["init"]);
		p.erase("init");
		const json& vt = p["var-type"];
		auto notConst = [&] {
			cerr << locPrefix(init) << PlnSaMessage::getMessage(E_ParamDefaultNotConst, name) << endl;
			exit(1);
		};
		ensureTypeRefs(init);
		rejectDeferredConstRefs(init, init);
		const FoldedExpr initFolded = foldConstExpr(init);
		const json& folded = *initFolded;
		if (firstNonConstName(folded) || hasCall(folded) || isStructStorage(vt) || isStructBorrow(vt))
			notConst();
		json value;
		if (folded.value("expr-type", "") == "lit-str") {
			value = {{"expr-type", "lit-str"}, {"value", folded["value"]}}; // LCOV_EXCL_BR_LINE
			json probe = value;
			probe["value-type"] = strLitType();
			if (auto d = callArgMismatch(init, probe, p, i, false, funcName)) reportDiag(init, *d);
		} else {
			value = typedNull(sa_expression_for(folded, vt), vt);
			if (auto d = callArgMismatch(init, value, p, i, false, funcName)) reportDiag(init, *d);
			value = convertCallArg(move(value), vt);
			const json& lit = value.value("expr-type", "") == "convert" ? value["src"] : value; // LCOV_EXCL_BR_LINE
			string et = lit.value("expr-type", "");
			if (et != "lit-int" && et != "lit-uint" && et != "lit-flo") notConst();
		}
		value.erase("loc");
		if (value.contains("src")) value["src"].erase("loc");
		p["default"] = move(value);
	}
} // LCOV_EXCL_BR_LINE

// gen-ast keeps a parameter or return it parses but does not implement in the
// signature (see ASTSpec.md); every Palan signature, local or imported, is
// checked here before anything reads its types.
void PlnSemanticAnalyzer::rejectNotImplSig(const json& f)
{
	for (auto& p : f["parameters"]) {
		const json& at = p.contains("loc") ? p : f;
		if (p.contains("untyped-var")) {
			cerr << locPrefix(at) << PlnSaMessage::getMessage(E_VarTypeInferenceNotImpl, p["untyped-var"].get<string>()) << endl;
			exit(1);
		}
		if (!p.contains("var-type") || p.value("ownership-transfer", false)) {
			cerr << locPrefix(at) << PlnSaMessage::getMessage(E_ParamNotImplemented) << endl;
			exit(1);
		}
	}
	for (auto& r : f.value("rets", json::array()))
		if (!r.contains("var-type")) {
			cerr << locPrefix(r.contains("loc") ? r : f)
			     << PlnSaMessage::getMessage(E_RetNotImplemented) << endl;
			exit(1);
		}
	// gen-ast marks only declarations and expressions it does not implement, never a type.
	BOOST_ASSERT(!f.contains("ret-type") || !f["ret-type"].contains("not-impl"));
}

json PlnSemanticAnalyzer::normalizeFuncSig(const json& f, const string& scope)
{
	rejectNotImplSig(f);
	auto ensureSigType = [&](const json& t) {
		ensureTypeRefs(t);
		rejectDeferredConstRefs(f, t);
	};
	for (auto& p : f.value("parameters", json::array()))
		ensureSigType(p["var-type"]);
	for (auto& r : f.value("rets", json::array()))
		ensureSigType(r["var-type"]);
	if (f.contains("ret-type")) ensureSigType(f["ret-type"]);

	json funcEntry = resolveSigTypes(f);
	// Diagnostics name a parameter as written: `@[]T` resolves to the same type as `@T`.
	json written = json::array();
	for (auto& p : f.value("parameters", json::array()))
		written.push_back(writeType(p["var-type"]));
	funcEntry["_written-params"] = written;
	json writtenTypes = json::array();
	for (auto& p : funcEntry.value("parameters", json::array()))
		writtenTypes.push_back(p["var-type"]);
	funcEntry["_written-param-types"] = writtenTypes;
	if (funcEntry.contains("ret-type")) funcEntry["_written-ret-type"] = funcEntry["ret-type"];
	else if (funcEntry.contains("rets") && funcEntry["rets"].size() == 1)
		funcEntry["_written-ret-type"] = funcEntry["rets"][0]["var-type"];
	normalizeSig(funcEntry);
	if (!funcEntry.contains("ret-type") && funcEntry.contains("rets") && funcEntry["rets"].size() == 1)
		funcEntry["ret-type"] = funcEntry["rets"][0]["var-type"];
	validateVariadicSig(funcEntry);
	validateOperatorSig(funcEntry);
	normalizeParamDefaults(funcEntry);
	if (funcEntry["name"] == "->")
		registerCopyFunc(funcEntry, scope);
	else if (funcEntry.value("func-type", "") == "syscall")
		validateSyscallDecl(funcEntry);
	else if (funcEntry.value("c-export", false)) {
		validateCExportSig(funcEntry);
		funcEntry["symbol"] = funcEntry["name"];
	} else if (!f.contains("symbol"))  // a function palan-sa makes names its own
		funcEntry["symbol"] = scope + ".."
			+ funcSymbol(funcEntry["name"].get<string>(), funcEntry.value("parameters", json::array()));
	if (funcEntry.value("release", false))
		registerReleaseFunc(funcEntry, scope);
	return funcEntry;
} // LCOV_EXCL_LINE -- only exception cleanup is attributed here

json PlnSemanticAnalyzer::resolveSigTypes(const json& f) const
{
	json sig = withoutChildren(f, {"block"});
	if (sig.contains("parameters"))
		for (auto& p : sig["parameters"])
			p["var-type"] = resolveKnownType(f, p["var-type"]);
	if (sig.contains("rets"))
		for (auto& r : sig["rets"])
			r["var-type"] = resolveKnownType(f, r["var-type"]);
	if (sig.contains("ret-type")) sig["ret-type"] = resolveKnownType(f, sig["ret-type"]);
	if (sig.contains("ret-param"))
		for (auto& p : sig["parameters"])
			if (p["name"] == sig["ret-param"]) {
				if (isVariadicAstType(p["var-type"])) {
					cerr << locPrefix(f) << PlnSaMessage::getMessage(E_RetParamVariadic, p["name"].get<string>()) << endl;
					exit(1);
				}
				sig["ret-type"] = p["var-type"];
			}
	return sig;
}

void PlnSemanticAnalyzer::preregisterFunc(const json& f, const string& scope)
{
	json funcEntry = normalizeFuncSig(f, scope);
	registerPlnFunc(funcEntry["name"], funcEntry, f);
}

// The value of the const a name (`X` or `V.X`) stands for, or null.
const json* PlnSemanticAnalyzer::findConst(const json& expr) const
{
	string et = expr.value("expr-type", "");
	auto c = constDecls_.find(et == "id" ? expr["name"].get<string>() : et == "field-access" ? typeNameWritten(expr) : "");
	return c == constDecls_.end() ? nullptr : &c->second;
}

const json* PlnSemanticAnalyzer::firstNonConstName(const json& expr) const
{
	vector<const json*> ids;
	nonConstNames(expr, ids);
	return ids.empty() ? nullptr : ids[0];
}

void PlnSemanticAnalyzer::nonConstNames(const json& expr, vector<const json*>& ids) const
{
	if (expr.is_object()) {
		if (findConst(expr)) return;
		if (expr.value("expr-type","") == "id") {
			ids.push_back(&expr);
			return;
		}
		if (expr.value("expr-type","") == "field-access" // LCOV_EXCL_BR_LINE
		    && !enumTypeNamed(typeNameWritten(expr["object"])).is_null())
			return;
		for (auto& [k, v] : expr.items()) nonConstNames(v, ids);
	} else if (expr.is_array()) {
		for (auto& v : expr) nonConstNames(v, ids);
	}
}

void PlnSemanticAnalyzer::beginModule(const json& ast)
{
	inputFilePath = ast["original"];
	moduleId_     = ast["module"];
	symbolScope_  = moduleId_;
	safety_.setStrict(ast.value("strict", false));
	sa["original"]      = ast["original"];
	sa["target"]        = ast["target"];
	// LCOV_EXCL_BR_START
	json u8 = {{"type-kind","prim"},{"type-name","uint8"}};
	sa["main"] = {{"name", symbolScope_ + "..main"}, {"parameters", {
		{{"name","__argc"}, {"var-type", {{"type-kind","prim"},{"type-name","int64"}}}},
		{{"name","__argv"}, {"var-type", {{"type-kind","pntr"},{"base-type", {{"type-kind","pntr"},{"base-type",u8}}}}}},
	}}};
	// LCOV_EXCL_BR_STOP
	sa["str-literals"]  = json::array();
	sa["functions"]     = json::array();
	sa["alloc-shapes"]  = json::array();
	sa["libs"]          = json::array();
	sa["objs"]          = json::array();
	sa["opaque-holds-borrow"] = json::array();
	program_->modules[moduleId_] = this;
	moduleAstRoot_ = &ast;
	enterScope();
	json argsType = argsStorageType();
	argsType["mutable"] = false;
	declareVar("args", argsType);
} // LCOV_EXCL_BR_LINE

// Resolve every top-level type and const declaration, and the types
// top-level imports bring in, so function signatures pre-registered in
// step 1 see fully-resolved types, not alias names. A const whose value
// names a variable is left to step 2.
void PlnSemanticAnalyzer::prescanTypes(const json& stmts, const json& funcs)
{
	indexTopDecls(stmts);
	indexCopyFuncs(funcs);
	// Imports first, so a type they hide is known as hidden by the time a
	// declaration here writes it.
	for (auto& stmt : stmts)
		if (stmt.value("stmt-type", "") == "import")
			for (auto& [key, t] : importedTypes_)
				if (t.importStmt == &stmt) ensureTypeName(key, false);
	for (auto& stmt : stmts) {
		auto d = topDecls_.find(stmt.value("name", ""));
		if (d != topDecls_.end() && d->second.stmt == &stmt) ensureTypeName(d->first, false);
	}
}

// A '->' names its type as written; one written by an alias, of this module, is
// for the struct the alias names. registerCopyFunc checks the rest.
void PlnSemanticAnalyzer::indexCopyFuncs(const json& funcs)
{
	for (auto& f : funcs) {
		if (f["name"] != "->" || !f.contains("parameters") || f["parameters"].empty()) continue;
		const json& vt = f["parameters"][0]["var-type"];
		if (vt.value("type-kind", "") != "pntr") continue;
		const json* written = &vt["base-type"];
		for (int hops = 0; hops <= (int)topDecls_.size(); hops++) {
			if (written->value("type-kind", "") != "prim" || !written->contains("type-name")) break;
			auto d = topDecls_.find((*written)["type-name"].get<string>());
			if (d == topDecls_.end()) break;
			const json& decl = *d->second.stmt;
			if (decl["stmt-type"] == "struct-def" || decl["stmt-type"] == "union-def") { copyFuncStructs_.insert(&decl); break; }
			if (decl["stmt-type"] != "type-alias") break;
			written = &decl["type"];
		}
	}
}

// C types depend on no Palan type, so a top-level cinclude's are registered
// here, ahead of any Palan declaration that may use them.
void PlnSemanticAnalyzer::indexTopDecls(const json& stmts)
{
	for (size_t pos = 0; pos < stmts.size(); pos++) {
		const json& stmt = stmts[pos];
		string t = stmt.value("stmt-type", "");
		if (t == "var-decl") {
			for (size_t i = 0; i < stmt["vars"].size(); i++)
				topVars_.emplace(stmt["vars"][i]["name"].get<string>(), TopVar{&stmt, i, (int)pos});
		} else if (isTypeDecl(t) || t == "const-decl") {
			string name = stmt["name"].get<string>();
			topDecls_.emplace(name, TopDecl{&stmt, TopDecl::Pending, (int)pos});
			if (declaresStructType(t)) declaredStructs_.insert(topTypeIdentity(name));
		} else if (t == "cinclude") {
			registerCIncludeTypes(stmt);
		} else if (t == "import") {
			PlnSemanticAnalyzer* imported = importedContext(stmt);
			if (!imported) continue;
			PlnSemanticAnalyzer& mod = *imported;
			string alias = stmt.value("alias", "");
			set<string> targets;
			if (stmt.contains("targets"))
				for (auto& tg : stmt["targets"]) targets.insert(tg.get<string>());
			for (auto& e : mod.exports()) {
				if (e.kind != ModuleExport::TypeOrConst) continue;
				string name = e.name();
				if (stmt.contains("targets") && !targets.count(name)) continue;
				importedTypes_.emplace(alias.empty() ? name : alias + "." + name, ImportedType{&stmt, e.module, e.decl});
				if (declaresStructType((*e.decl)["stmt-type"])) declaredStructs_.insert(e.module->topTypeIdentity(name));
			}
		}
	}
	// Once every C and imported name is known, so a clash with one is
	// reported at the Palan declaration wherever it is written.
	set<string> vars;
	for (auto& stmt : stmts) {
		addDeclaredVarNames(stmt, vars);
		string t = stmt.value("stmt-type", "");
		if (!isTypeDecl(t) && t != "const-decl") continue;
		string name = stmt["name"].get<string>();
		bool clash = isSimdTypeName(name) || topDecls_.at(name).stmt != &stmt || isWrittenNameTaken(name);
		if (t == "const-decl") clash = clash || vars.count(name) || findVar(name);
		if (clash) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(
				t == "const-decl" ? E_DuplicateConstDecl : E_DuplicateTypeName, name) << endl;
			exit(1);
		}
		if (declaresStructType(t) || t == "enum-def") declareTypeIdentity(stmt, 0);
	}
}

void PlnSemanticAnalyzer::ensureTypeName(const string& name, bool viaPointer)
{
	auto d = topDecls_.find(name);
	if (d != topDecls_.end()) {
		if (viaPointer && declaresStructType((*d->second.stmt)["stmt-type"]))
			whenSettled([this, name] { ensureTypeName(name, false); });
		else
			resolveTopDecl(name, d->second);
		return;
	}
	auto t = importedTypes_.find(name);
	if (t == importedTypes_.end() || t->second.adopted) return;
	const json& decl = *t->second.decl;
	if (viaPointer && declaresStructType(decl["stmt-type"])) {
		// The pointer's type names the struct by its program-wide name now;
		// its layout comes with the adoption.
		typeAliases_[name] = {{"type-kind", "prim"}, {"type-name", t->second.module->topTypeIdentity(decl["name"])}}; // LCOV_EXCL_BR_LINE
		ImportedType* it = &t->second;
		whenSettled([this, it] { if (!it->adopted) adoptImportedType(*it); });
		return;
	}
	adoptImportedType(t->second);
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::ensureTypeRefs(const json& node, TypeReach reach)
{
	if (node.is_array()) {
		for (auto& e : node) ensureTypeRefs(e, reach);
		return;
	}
	if (!node.is_object()) return;
	string tk = node.value("type-kind", "");
	if (!tk.empty()) {
		bool inPlace = node.value("embedded", false) || tk == "embed";
		if (inPlace) reach = TypeReach::Layout;
		else if (tk == "pntr") reach = TypeReach::Pointer;
		// What it holds is allocated only as it grows.
		else if (tk == "dict" || isVarrAstType(node)) reach = TypeReach::Holder;
		// A borrowed array is typed by its elements' layout.
		else if (tk == "arr" && reach == TypeReach::Pointer) reach = TypeReach::Layout;
		if (node.contains("type-name") && node["type-name"].is_string())
			ensureTypeName(node["type-name"].get<string>(), reach != TypeReach::Layout);
		// A size expression (`[N]@T`) is evaluated whatever the element is.
		for (auto& [k, v] : node.items())
			ensureTypeRefs(v, k == "base-type" ? reach : TypeReach::Layout);
		return;
	}
	// An owned struct field starting null is allocated only as it is filled.
	if (node.contains("var-type") && node["var-type"].is_object() && node.contains("init")
	    && isNullPtrLit(node["init"]) && node["var-type"].value("type-kind", "") == "prim") { // LCOV_EXCL_BR_LINE
		for (auto& [k, v] : node.items())
			ensureTypeRefs(v, k == "var-type" ? TypeReach::Holder : TypeReach::Layout);
		return;
	}
	string et = node.value("expr-type", "");
	if (et == "id" || et == "call") {
		if (node.contains("name") && node["name"].is_string())
			ensureTypeName(node["name"].get<string>(), false);
	} else if (et == "field-access") {
		// `V.Color.Red`: the object spells the imported type `V.Color`.
		const json& obj = node["object"];
		if (obj.value("expr-type", "") == "id")
			ensureTypeName(obj["name"].get<string>() + "." + node["field"].get<string>(), false);
	}
	for (auto& [k, v] : node.items()) ensureTypeRefs(v, TypeReach::Layout);
}

// An initializer with elements is analyzed with the field, by their layout.
void PlnSemanticAnalyzer::ensureInitElems(const json& structDef)
{
	for (auto& f : structDef["fields"]) {
		if (!f.contains("init") || f["init"].value("items", json::array()).empty()) continue;
		const json* leaf = &f["var-type"];
		while (leaf->contains("base-type") && (*leaf)["type-kind"] != "pntr") leaf = &(*leaf)["base-type"];
		if (leaf->value("type-kind", "") == "prim") ensureTypeName((*leaf)["type-name"], false);
	}
}

void PlnSemanticAnalyzer::ensureStructDef(const string& name)
{
	for (auto& [written, internal] : typeIdentities_)
		if (internal == name) {
			ensureTypeName(written, false);
			return;
		}
	for (auto& [key, t] : importedTypes_)
		if (t.module->topTypeIdentity((*t.decl)["name"]) == name) {
			ensureTypeName(key, false);
			return;
		}
}

void PlnSemanticAnalyzer::resolveTopDecl(const string& name, TopDecl& d)
{
	if (d.state == TopDecl::Done) return;
	auto& resolving = program_->resolving;
	if (d.state == TopDecl::Resolving) {
		string path;
		bool inCycle = false;
		for (auto& r : resolving) {
			inCycle = inCycle || (r.module == this && r.name == name);
			if (inCycle) path += r.name + " -> ";
		}
		auto& closer = resolving.back();
		cerr << closer.module->locPrefix(*closer.stmt)
		     << PlnSaMessage::getMessage(E_CircularTypeDecl, name, path + name) << endl;
		exit(1);
	} // LCOV_EXCL_LINE -- only cleanup skipped by exit(1) is attributed here
	d.state = TopDecl::Resolving;
	resolving.push_back({this, name, d.stmt});
	const json& stmt = *d.stmt;
	string t = stmt["stmt-type"].get<string>();
	if (t == "struct-def" || t == "union-def") rejectSelfEmbedding(stmt);
	ensureTypeRefs(stmt);
	if (t == "struct-def") ensureInitElems(stmt);
	bool resolved = true;
	if (t != "const-decl") rejectDeferredConstRefs(stmt, stmt);
	if      (t == "struct-def") sa_struct_def(stmt);
	else if (t == "union-def")  sa_union_def(stmt);
	else if (t == "enum-def")   sa_enum_def(stmt);
	else if (t == "type-alias") sa_type_alias(stmt);
	else if (t == "opaque-def") sa_opaque_def(stmt);
	else resolved = resolveTopConst(d);
	if (resolved) prescannedDecls_.insert(&stmt);
	resolving.pop_back();
	d.state = TopDecl::Done;
	program_->settle();
} // LCOV_EXCL_BR_LINE

// A const naming variables is evaluated now only when each is already in
// scope or is a top-level variable declared before it whose declaration fixes
// its type: the value needs only that type, never the initializer. Any other
// is left to its statement, where the variables it names are declared.
bool PlnSemanticAnalyzer::resolveTopConst(TopDecl& d)
{
	const json& stmt = *d.stmt;
	vector<const json*> ids;
	nonConstNames(stmt["value"], ids);
	map<string, json> vars;
	for (const json* id : ids) {
		string name = (*id)["name"].get<string>();
		if (findVar(name)) continue;
		auto v = topVars_.find(name);
		const json* vt = d.pos >= 0 && v != topVars_.end() && v->second.pos < d.pos ? topVarType(name) : nullptr;
		if (!vt) {
			auto c = topDecls_.find(name);
			bool waits = c != topDecls_.end() && !c->second.deferredBy.empty();
			d.deferredBy = waits ? c->second.deferredBy : name;
			if (stmt.value("export", false)) {
				cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ExportedConstNotKnown, stmt["name"], d.deferredBy) << endl;
				exit(1);
			}
			return false;
		}
		vars[name] = *vt;
	} // LCOV_EXCL_BR_LINE
	varScopes.push_back(move(vars));
	sa_const_decl(stmt);
	varScopes.pop_back();
	return true;
}

const json* PlnSemanticAnalyzer::topVarType(const string& name)
{
	TopVar& v = topVars_.at(name);
	if (v.state == TopDecl::Done) return v.type.is_null() ? nullptr : &v.type;
	v.state = TopDecl::Resolving;
	program_->resolving.push_back({this, name, v.stmt});
	const json& var = (*v.stmt)["vars"][v.idx];
	// An inferred type is known only once its initializer is analyzed.
	json vt = var.value("var-type", json());
	if (vt.is_null()) {
		program_->resolving.pop_back();
		v.state = TopDecl::Done;
		return nullptr;
	}
	takeVarStorage(vt);
	// Only an array's length can make a const; any other variable is left to
	// its statement.
	string spec = vt.value("specifier", "");
	if (vt.value("type-kind", "") == "arr" && (spec == "variable" || spec == "raw")
			&& fixArrDeclSizes(*v.stmt, var, vt) && !vt["size-expr"].is_null())
		v.type = arrVarStorage(*v.stmt, vt).type;
	program_->resolving.pop_back();
	v.state = TopDecl::Done;
	program_->settle();
	return v.type.is_null() ? nullptr : &v.type;
} // LCOV_EXCL_BR_LINE

bool PlnSemanticAnalyzer::fixArrDeclSizes(const json& stmt, const json& var, json& vt)
{
	ensureTypeRefs(vt);
	vt = resolveKnownType(stmt, vt);
	// A size known only at run time would have its expression analyzed
	// before the functions it may call are registered.
	for (const json* l = &vt; l->value("type-kind", "") == "arr"; l = &(*l)["base-type"]) {
		const json& size = (*l)["size-expr"];
		if (!size.is_null() && (hasCall(size) || firstNonConstName(size))) return false;
	}
	json init = var.contains("init") ? strLitAsBytes(var["init"], vt, var["name"]) : json::object(); // LCOV_EXCL_BR_LINE
	if (init.value("expr-type", "") == "arr-lit")
		fillArrLitSizes(stmt, var["name"], vt, init["items"]);
	return true;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::exportedGlobalType(const json& stmt)
{
	const json& var = stmt["vars"][0];
	string name = var["name"];
	json vt = var["var-type"];
	takeVarStorage(vt);
	program_->resolving.push_back({this, name, &stmt});
	string spec = vt.value("specifier", "");
	if (isDictAstType(vt)) {
		ensureTypeRefs(vt);
		vt = arrVarStorage(stmt, resolveKnownType(stmt, vt)).type;
	} else if (vt.value("type-kind", "") == "arr" && (spec == "variable" || spec == "raw")) {
		if (!fixArrDeclSizes(stmt, var, vt)) {
			cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ExportedGlobalSizeNotConst, name) << endl;
			exit(1);
		}
		vt = arrVarStorage(stmt, vt).type;
	} else {
		ensureTypeRefs(vt);
		vt = resolveKnownType(stmt, vt);
		if (vt.value("type-kind", "") == "prim" && structDefs_.count(vt.value("type-name", "")))
			vt = {{"type-kind","pntr"},{"base-type",{{"type-kind","struct"},{"type-name",vt["type-name"]}}}}; // LCOV_EXCL_BR_LINE
		else
			vt = deepNormalizePrimToStruct(stmt, normalizeArrBorrowType(stmt, vt));
	}
	program_->resolving.pop_back();
	program_->settle();
	return vt;
} // LCOV_EXCL_BR_LINE

json PlnSemanticAnalyzer::globalWrittenType(const json& stmt)
{
	json vt = stmt["vars"][0]["var-type"];
	takeVarStorage(vt);
	return resolveKnownType(stmt, vt);
}

// A const left to its statement is unknown until then.
void PlnSemanticAnalyzer::rejectDeferredConstRefs(const json& locNode, const json& node) const
{
	vector<const json*> ids;
	nonConstNames(node, ids);
	for (const json* id : ids) {
		string name = (*id)["name"].get<string>();
		auto c = topDecls_.find(name);
		if (c == topDecls_.end() || c->second.deferredBy.empty()) continue;
		cerr << locPrefix(id->contains("loc") ? *id : locNode)
		     << PlnSaMessage::getMessage(E_ConstUsedBeforeKnown, name, c->second.deferredBy) << endl;
		exit(1);
	}
}

void PlnSemanticAnalyzer::adoptImportedType(ImportedType& t)
{
	adoptExportedType(*t.importStmt, *t.decl, *t.module);
	t.adopted = true;
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::whenSettled(function<void()> f)
{
	program_->settled.push_back(move(f));
	program_->settle();
}

void PlnSemanticAnalyzer::whenShapesKnown(function<void()> f)
{
	program_->shapes.push_back(move(f));
	program_->settle();
}

PlnSemanticAnalyzer::Adopting::Adopting(PlnSemanticAnalyzer& sa) : program(*sa.program_)
{
	program.adopting++;
}

PlnSemanticAnalyzer::Adopting::~Adopting()
{
	program.adopting--;
	program.settle();
}

// Work files mirror their sources' absolute paths, so where this AST is tells
// where the ASTs of the modules it imports are.
static optional<string> workRootOf(const string& astPath, const string& original)
{
	string path = filesystem::absolute(astPath).lexically_normal().string();
	string tail = original + ".ast.json";
	if (!path.ends_with(tail)) return nullopt;
	return path.substr(0, path.size() - tail.size());
}

void PlnSemanticAnalyzer::setLibraries(map<string, string> libraries)
{
	program_->libraries = move(libraries);
}

void PlnSemanticAnalyzer::analysis(const json &ast, const string& astPath)
{
	if (ast["original"].get<string>().ends_with(".pai")) {
		cerr << PlnSaMessage::getMessage(E_InterfaceAsProgram, ast["original"]) << endl;
		exit(1);
	}
	program_->workRoot = workRootOf(astPath, ast["original"]);
	beginModule(ast);
	if (ast["ast"].contains("statements")) {
		prescanTypes(ast["ast"]["statements"], ast["ast"].value("functions", json::array()));
		noteImplicitArgs(ast["ast"]["statements"]);
	}
	// 1. Pre-register Palan functions so calls can resolve them
	if (ast["ast"].contains("functions"))
		for (auto& f : ast["ast"]["functions"]) {
			preregisterFunc(f, symbolScope_);
			if (f.value("func-type", "") != "syscall")
				topFuncSymbols_[f["name"].get<string>()].push_back((*findPlnFuncDef(f))["symbol"].get<string>());
		}
	// 2. Process top-level statements (cinclude/import registered here,
	//    visible in Palan function bodies processed next).
	sa["statements"] = sa_statements(ast["ast"]["statements"]);
	// The end belongs to the last statement, whose '#allow' covers it.
	if (!ast["ast"]["statements"].empty()) {
		const json& last = ast["ast"]["statements"].back();
		auto allow = safety_.allowing(last);
		safety_.checkFilledAtExit(last, W_LeftEmptyAtEnd);
	}
	if (argsUsed_) {
		json stmts = implicitArgsDecl();
		for (auto& s : sa["statements"]) stmts.push_back(move(s));
		sa["statements"] = move(stmts);
	}
	if (pendingAliases_) {
		resolvePending(sa["statements"]);
		resolvePending(initBody_);
	}
	// 3. Process each function body
	if (ast["ast"].contains("functions"))
		sa_functions(ast["ast"]["functions"]);
	emitReleaseFuncs();
	emitFieldInitFuncs();
	emitVariantMakers();
	emitInitFunc();
	if (!staticBindings_.empty())
		sa["main"]["globals"] = staticBindings_;
	// 4. Emit the libraries collected from cinclude `link` clauses, after
	//    steps 2-3 since a cinclude may sit inside a block or function body.
	for (auto& lib : linkLibs_) sa["libs"].push_back(lib);
	for (auto& obj : linkObjs_) sa["objs"].push_back(obj);
	// A library's interface leaves the contents out, so it tells this instead.
	for (auto& written : opaquesHoldingBorrow_) sa["opaque-holds-borrow"].push_back(written);
	leaveScope();
	// What a call keeps for the analysis (keepResultOrigins, makeCallNode), and the places of
	// locations and of what '@' borrows, are not for codegen.
	function<void(json&)> strip = [&](json& j) {
		if (j.is_object()) {
			j.erase("_origins");
			j.erase("_noreturn");
			j.erase("_place");
			j.erase("_object-place");
		}
		if (j.is_structured())
			for (auto& v : j) strip(v);
	};
	strip(sa);
}

const json& PlnSemanticAnalyzer::result()
{
	return sa;
}

// Registers a typedef name as an alias, same first-wins/conflict-diagnosed
// policy as a native "type X = ...;" alias.
void PlnSemanticAnalyzer::registerTypeAliasChecked(const json& locNode, const string& aliasName, const json& resolved)
{
	requireNotPalanType(aliasName, locNode);
	auto it = typeAliases_.find(aliasName);
	if (it == typeAliases_.end()) {
		typeAliases_[aliasName] = resolved;
	} else if (it->second != resolved) {
		cerr << locPrefix(locNode) << PlnSaMessage::getMessage(E_ConflictingTypedef, aliasName) << endl;
		exit(1);
	}
}

// Recursively find "typedef-name" hints (added by c2ast for scalar typedefs
// like size_t) inside a type node, register the underlying primitive as a
// type alias so Palan code can reference the typedef name, and strip the
// hint so it doesn't leak into sa.json (e.g. via sa_expr_call copying a C
// function's ret-type into a call's value-type).
void PlnSemanticAnalyzer::registerTypedefAliasInType(const json& locNode, json& vtype)
{
	string tk = vtype.value("type-kind", "");
	if (tk == "prim" && vtype.contains("typedef-name")) {
		string aliasName = vtype["typedef-name"].get<string>();
		registerTypeAliasChecked(locNode, aliasName, {{"type-kind", "prim"}, {"type-name", vtype["type-name"]}}); // LCOV_EXCL_BR_LINE
		vtype.erase("typedef-name");
	} else if (isCRecordTag(vtype) && vtype.contains("typedef-name")) {
		// typedef struct/union Tag X (e.g. "typedef struct _IO_FILE FILE;"): register X
		// as a type alias for the tag, same prim(Tag) representation a native
		// "type A = SomeStruct;" alias uses.
		string aliasName = vtype["typedef-name"].get<string>();
		registerTypeAliasChecked(locNode, aliasName, {{"type-kind", "prim"}, {"type-name", vtype["type-name"]}}); // LCOV_EXCL_BR_LINE
		vtype.erase("typedef-name");
	} else if (tk == "pntr" && vtype.contains("base-type")) {
		registerTypedefAliasInType(locNode, vtype["base-type"]);
	} else if (tk == "func") {
		if (vtype.contains("ret-type"))
			registerTypedefAliasInType(locNode, vtype["ret-type"]);
		if (vtype.contains("parameters"))
			for (auto& p : vtype["parameters"])
				if (p.contains("var-type"))
					registerTypedefAliasInType(locNode, p["var-type"]);
	}
} // LCOV_EXCL_BR_LINE -- closing brace of a function with many local json/string temporaries; the branch coverpoints here are compiler-generated destructor dispatch, not source-level conditionals

void PlnSemanticAnalyzer::registerCFuncTypedefAliases(const json& locNode, json& funcEntry)
{
	if (funcEntry.contains("ret-type"))
		registerTypedefAliasInType(locNode, funcEntry["ret-type"]);
	if (funcEntry.contains("parameters"))
		for (auto& p : funcEntry["parameters"])
			if (p.contains("var-type"))
				registerTypedefAliasInType(locNode, p["var-type"]);
}

// A `link` library name is concatenated onto "-l" with no separator, so this
// checks it's something `ld -l` can actually consume, diagnosed here rather
// than as an obscure linker failure.
static bool isValidLinkLibName(const string& name)
{
	if (name.empty()) return false;
	for (char c : name) {
		bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')
		       || (c >= '0' && c <= '9')
		       || c == '_' || c == '.' || c == '+' || c == '-';
		if (!ok) return false;
	}
	return true;
}

void PlnSemanticAnalyzer::registerCIncludeTypes(const json& stmt)
{
	// Before structs, whose fields can be of an enum type.
	if (stmt.contains("enums"))
		for (auto& e : stmt["enums"])
			registerCEnum(stmt, e);

	if (stmt.contains("structs"))
		for (auto& s : stmt["structs"])
			registerCStruct(stmt, s);

	// Covers a typedef no C function/global actually references, which
	// registerTypedefAliasInType's per-reference-site calls wouldn't reach.
	if (stmt.contains("typedefs"))
		for (auto& td : stmt["typedefs"]) {
			json vt = td["var-type"];
			resolveCTypeRefs(vt);
			// Still "user"/"enum": its underlying type is unknown here too, so
			// there is nothing to alias. Keeping such entries out of cTypedefs_
			// also means a substitution never yields another one to resolve.
			string tk = vt.value("type-kind", "");
			if (tk == "user" || tk == "enum") continue;
			string name = td["name"].get<string>();
			cTypedefs_[name] = vt;
			// LCOV_EXCL_BR_START
			if (tk == "pntr") {
				// An unrepresentable pointee (e.g. a function) leaves the name unknown.
				json n = normalizeCType(vt);
				if (unrepresentableTypeName(n).empty())
					registerTypeAliasChecked(stmt, name, cTypeAsAlias(n));
			} else if (vt.contains("enum"))
				registerTypeAliasChecked(stmt, name, vt);
			else
				registerTypeAliasChecked(stmt, name, {{"type-kind", "prim"}, {"type-name", vt.value("type-name", "")}});
			// LCOV_EXCL_BR_STOP
		}
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::sa_cinclude(const json &stmt)
{
	if (stmt.contains("libs"))
		for (auto& l : stmt["libs"]) {
			string lib = l.get<string>();
			if (!isValidLinkLibName(lib)) {
				cerr << locPrefix(stmt)
				     << PlnSaMessage::getMessage(E_InvalidLinkLibName, lib) << endl;
				exit(1);
			}
			linkLibs_.insert(lib);
		}
	if (stmt.contains("objs"))
		for (auto& o : stmt["objs"]) {
			string obj = o.get<string>();
			if (!filesystem::is_regular_file(obj)) {
				cerr << locPrefix(stmt)
				     << PlnSaMessage::getMessage(E_LinkObjNotFound, obj) << endl;
				exit(1);
			}
			linkObjs_.insert(obj);
		}

	// Must run before functions: PlnTypeRegistry::fromJson needs structDefs_
	// entries to already exist for a struct-pointer parameter/return type.
	registerCIncludeTypes(stmt);
	registerExpandables(stmt);

	if (stmt.contains("globals"))
		for (auto& g : stmt["globals"]) {
			json entry = g;
			registerTypedefAliasInType(stmt, entry["var-type"]);
			resolveCTypeRefs(entry["var-type"]);
			normalizeCGlobal(entry);
			registerCGlobal(entry["name"].get<string>(), entry);
		}

	if (stmt.contains("functions")) {
		if (stmt.contains("alias")) {
			const string& alias = stmt["alias"].get<string>();
			qualifiedNames_ = true;
			auto& currentScope = importScopes.back();
			for (auto& f : stmt["functions"]) {
				string fname = f["name"].get<string>();
				json entry = f;
				registerCFuncTypedefAliases(stmt, entry);
				resolveCTypeRefs(entry);
				normalizeCFuncSig(entry);
				entry["_c-func"] = true;
				currentScope[alias][fname].push_back(entry);
			}
		} else {
			for (auto& f : stmt["functions"]) {
				json entry = f;
				registerCFuncTypedefAliases(stmt, entry);
				resolveCTypeRefs(entry);
				normalizeCFuncSig(entry);
				registerCFunc(entry["name"].get<string>(), entry);
			}
		}
	}

} // LCOV_EXCL_BR_LINE

// Null for an import of a non-Palan file.
PlnSemanticAnalyzer* PlnSemanticAnalyzer::importedContext(const json& stmt)
{
	string path = stmt["path"];
	bool isLibrary = stmt["path-type"] == "inc";
	if (!isLibrary && !path.ends_with(".pa")) return nullptr;
	string astPath = path;
	bool located = false;
	if (isLibrary) {
		auto library = program_->libraries.find(path);
		if ((located = library != program_->libraries.end())) astPath = library->second;
	} else {
		astPath = program_->workRoot.value_or("") + path + ".ast.json";
		located = program_->workRoot.has_value();
	}
	if (located) {
		auto known = program_->importedAsts.find(astPath);
		if (known != program_->importedAsts.end()) return known->second;
	}
	ifstream astfile;
	if (located) astfile.open(astPath);
	if (!astfile.is_open()) {
		cerr << locPrefix(stmt) << PlnSaMessage::getMessage(E_ImportFileNotFound, astPath) << endl;
		exit(1);
	}
	PlnSemanticAnalyzer& mod = importTypeContext(json::parse(astfile));
	program_->importedAsts[astPath] = &mod;
	return &mod;
}

PlnSemanticAnalyzer& PlnSemanticAnalyzer::importTypeContext(json impAst)
{
	auto known = program_->modules.find(impAst["module"].get<string>());
	if (known != program_->modules.end()) return *known->second;
	auto sub = make_unique<PlnSemanticAnalyzer>(c2astPath);
	sub->ownedProgram_.reset();
	sub->program_ = program_;
	sub->moduleAst_ = move(impAst);
	sub->beginModule(sub->moduleAst_);
	PlnSemanticAnalyzer& mod = *sub;
	program_->imported.push_back(move(sub));
	if (mod.moduleAst_["ast"].contains("statements"))
		mod.indexTopDecls(mod.moduleAst_["ast"]["statements"]);
	mod.indexCopyFuncs(mod.moduleAst_["ast"].value("functions", json::array()));
	return mod;
}

string PlnSemanticAnalyzer::ModuleExport::name() const
{
	return kind == Global ? (*decl)["vars"][0]["name"] : (*decl)["name"];
}

const vector<PlnSemanticAnalyzer::ModuleExport>& PlnSemanticAnalyzer::exports()
{
	if (!exports_) {
		vector<ModuleExport> out;
		set<const json*> seen;
		set<string> visiting;
		collectExports(out, seen, visiting);
		exports_ = move(out);
	}
	return *exports_;
}

// Two modules may re-export each other; `visiting` stops the cycle.
void PlnSemanticAnalyzer::collectExports(vector<ModuleExport>& out, set<const json*>& seen, set<string>& visiting)
{
	if (!visiting.insert(moduleId_).second) return;
	// Pointers into the module's own AST, which lives as long as the module.
	static const json none = json::array();
	const json& root = *moduleAstRoot_;
	auto add = [&](ModuleExport e) { if (seen.insert(e.decl).second) out.push_back(e); };
	const json& stmts = root["ast"].contains("statements") ? root["ast"]["statements"] : none; // LCOV_EXCL_BR_LINE
	for (auto& d : stmts) {
		if (!d.value("export", false)) continue;
		if (isTypeDecl(d["stmt-type"]) || d["stmt-type"] == "const-decl") add({ModuleExport::TypeOrConst, this, &d});
		else if (d.value("global", false)) add({ModuleExport::Global, this, &d});
	}
	for (auto& f : root.contains("export") ? root["export"] : none)
		add({ModuleExport::Func, this, &f});
	for (auto& s : stmts) {
		if (s.value("stmt-type", "") != "import" || !s.value("export", false)) continue;
		PlnSemanticAnalyzer* imported = importedContext(s);
		if (!imported) continue;
		PlnSemanticAnalyzer& inner = *imported;
		vector<ModuleExport> passed;
		inner.collectExports(passed, seen, visiting);
		for (auto& e : passed) {
			if (s.contains("targets")) {
				const json& tg = s["targets"];
				if (find(tg.begin(), tg.end(), e.name()) == tg.end()) { seen.erase(e.decl); continue; }
			}
			out.push_back(e);
		}
	}
	visiting.erase(moduleId_);
}

// The interface is imported by a module of nothing else, so it meets whatever
// a first user of the library would, private declarations included.
json PlnSemanticAnalyzer::interfaceSymbols(const json& ast)
{
	json probe = {{"original", ast["original"]}, {"module", "__interface_check"}, {"target", ast["target"]}, {"ast", json::object()}}; // LCOV_EXCL_BR_LINE
	beginModule(probe);
	json stmt = {{"stmt-type", "import"}}; // LCOV_EXCL_BR_LINE
	PlnSemanticAnalyzer& sub = importModule(stmt, importTypeContext(ast));
	if (ast["ast"].contains("statements"))
		for (auto& decl : ast["ast"]["statements"])
			if (decl.contains("name") && sub.topDecls_.count(decl["name"].get<string>()))
				sub.ensureTypeName(decl["name"].get<string>(), false);
	json symbols = json::array();
	for (auto& f : ast.value("export", json::array())) {
		json entry = sub.normalizeFuncSig(f, sub.moduleId_);
		if (entry.contains("symbol")) symbols.push_back(entry["symbol"]);
	}
	for (auto& f : ast["ast"].value("functions", json::array()))
		if (f["name"] == "->") symbols.push_back(sub.normalizeFuncSig(f, sub.moduleId_)["symbol"]);
	// Every owner of an opaque type the interface declares releases it through this.
	if (ast["ast"].contains("statements"))
		for (auto& decl : ast["ast"]["statements"])
			if (decl.value("stmt-type", "") == "opaque-def")
				symbols.push_back(sub.structDefs_.at(sub.topTypeIdentity(decl["name"])).releaseFunc);
	// The probe has imported each exported global, its type read back.
	for (auto& g : globals_)
		symbols.push_back(g.second.label);
	return symbols;
} // LCOV_EXCL_BR_LINE

void PlnSemanticAnalyzer::sa_import(const json& stmt)
{
	PlnSemanticAnalyzer* imported = importedContext(stmt);
	if (!imported) return;
	const string& id = importModule(stmt, *imported).moduleId_;
	if (id != moduleId_ && find(initImports_.begin(), initImports_.end(), id) == initImports_.end())
		initImports_.push_back(id);
}

PlnSemanticAnalyzer& PlnSemanticAnalyzer::importModule(const json& stmt, PlnSemanticAnalyzer& sub)
{
	adoptExportedTypes(stmt, sub);
	importGlobals(stmt, sub);

	string alias = stmt.value("alias", "");
	if (!alias.empty()) qualifiedNames_ = true;

	set<string> targets;
	bool selective = stmt.contains("targets");
	if (selective)
		for (auto& t : stmt["targets"])
			targets.insert(t.get<string>());

	auto& currentScope = importScopes.back();

	for (auto& e : sub.exports()) {
		if (e.kind != ModuleExport::Func) continue;
		string fname = e.name();
		if (selective && !targets.count(fname)) continue;

		// Resolved in the declaring module, where the type names it uses mean
		// what its author meant.
		PlnSemanticAnalyzer& owner = *e.module;
		json funcEntry = owner.normalizeFuncSig(*e.decl, owner.moduleId_);
		funcEntry["_module"] = owner.moduleId_;
		for (auto& p : funcEntry.value("parameters", json::array()))
			adoptTypeDeps(owner, p["var-type"], stmt);
		for (auto& r : funcEntry.value("rets", json::array()))
			adoptTypeDeps(owner, r["var-type"], stmt);
		if (funcEntry.contains("ret-type")) adoptTypeDeps(owner, funcEntry["ret-type"], stmt);

		// An operator cannot be written qualified, so an alias does not hide it.
		currentScope[operatorFuncNames().count(fname) ? "" : alias][fname].push_back(funcEntry);
	}
	return sub;
}

// A function reaches a global only through a top-level `global` statement,
// unless it imports the module itself.
void PlnSemanticAnalyzer::importGlobals(const json& stmt, PlnSemanticAnalyzer& sub)
{
	// LCOV_EXCL_BR_START
	if (sub.moduleId_ == moduleId_) return;
	string alias = stmt.value("alias", "");
	set<string> targets;
	bool selective = stmt.contains("targets");
	if (selective)
		for (auto& t : stmt["targets"]) targets.insert(t.get<string>());
	bool topLevel = !currentFunc_ && varScopes.size() == 1;

	for (auto& e : sub.exports()) {
		if (e.kind != ModuleExport::Global) continue;
		PlnSemanticAnalyzer& owner = *e.module;
		const json& d = *e.decl;
		string name = e.name();
		if (selective && !targets.count(name)) continue;
		string written = alias.empty() ? name : alias + "." + name;
		string label = owner.moduleId_ + "." + name;
		// The same module imported again into this scope.
		if (varScopes.back().count(written) && any_of(staticBindings_.begin(), staticBindings_.end(),
				[&](const json& b) { return b["name"] == written && b["label"] == label; }))
			continue;

		json type = owner.exportedGlobalType(d);
		json writtenType = owner.globalWrittenType(d);
		// What the owner's top level and its functions did to it is not seen here.
		bool maybe = writtenType.value("type-kind", "") == "pntr";
		adoptVarTypeDeps(owner, type, stmt);
		optional<ScopeVar> scopeVar;
		if (isOwnedBlock(type)) {
			json astType = d["vars"][0]["var-type"];
			bool heap = takeVarStorage(astType) == VarStorage::Heap;
			// Only `->>` into the global releases what it held.
			scopeVar = ScopeVar{written, heap ? makeOwnedFreeStmt(written, type) : json(), heap, true};
		}
		bool storage = isStorageGlobal(d);
		bindGlobal(written, label, type, writtenType, maybe, storage, scopeVar, &stmt);
		if (topLevel) {
			// The module's own globals initialized after the import may read it.
			swap(varScopes, initVarScopes_);
			swap(arrayScopeVars_, initScopeVars_);
			swap(staticBindings_, initBindings_);
			bindGlobal(written, label, type, writtenType, maybe, storage, scopeVar, &stmt);
			swap(varScopes, initVarScopes_);
			swap(arrayScopeVars_, initScopeVars_);
			swap(staticBindings_, initBindings_);
			registerGlobal(written, label, type, writtenType, &d);
		}
		if (!alias.empty()) importScopes.back()[alias];
	}
	// LCOV_EXCL_BR_STOP
}
