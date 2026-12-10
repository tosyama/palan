/// Classification of a struct passed or returned by value (x86-64 System V).
///
/// @file PlnSaTarget.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <functional>
#include "PlnSaInternal.h"

// Recursively marks the eightbytes covered by one field as INTEGER; SSE is
// each eightbyte's initial class, so an all-float field simply leaves it unmarked
// (mixing within one eightbyte follows the "any INTEGER wins" merge rule).
// A flo64 is 8-byte aligned (or the struct is MEMORY class), so it takes up
// exactly one eightbyte, which is marked as such.
// `base` is the field's struct-relative offset already shifted by every
// enclosing embed/embed-arr, so recursion always marks against the same
// top-level `ebs` vector.
static void classifySysVWalk(const StructDef& d, int base, int nEightbytes,
                             const map<string, StructDef>& defs,
                             vector<Eightbyte>& ebs)
{
	auto markInt = [&](int offset, int size) {
		for (int b = offset; b < offset + size; b++) {
			int eb = b / 8;
			if (eb < nEightbytes) ebs[eb].cls = EightbyteClass::Integer;
		}
	};
	auto markPrim = [&](int offset, const string& name, int size) {
		if (name == "flo64") ebs[offset / 8].flo64 = true;
		else if (name == "flo80") ebs[offset / 8].flo80 = true;
		else if (name != "flo32") markInt(offset, size);  // Sse is the default
	};
	for (auto& f : d.fields) {
		int off = base + f.offset;
		if (f.typeKind == "prim") {
			markPrim(off, f.typeName, f.size);
		} else if (f.typeKind == "raw-ptr" || f.typeKind == "owned" || f.typeKind == "embed-varr") {
			markInt(off, f.size);
		} else if (f.typeKind == "embed") {
			classifySysVWalk(defs.at(f.typeName), off, nEightbytes, defs, ebs);
		} else if (f.typeKind == "embed-arr") {
			// Each element laid out in place, down to primitives, structs and pointers.
			function<void(const json&, int)> walk = [&](const json& t, int at) {
				string kind = t.value("type-kind", "");
				if (kind == "struct") {
					classifySysVWalk(defs.at(t["type-name"].get<string>()), at, nEightbytes, defs, ebs);
				} else if (kind == "prim") {
					string name = t["type-name"].get<string>();
					markPrim(at, name, elemSizeBytes(name));
				} else if (isArrLevel(t)) {
					const json& elem = t["base-type"];
					int64_t size = inPlaceBytes(elem, defs);
					for (int64_t i = 0; i < t["arr-size"].get<int64_t>(); i++) walk(elem, at + (int)(i * size));
				} else {
					markInt(at, 8);
				}
			};
			walk(f.type, off);
		}
	}
}

vector<Eightbyte> classifySysVStruct(const StructDef& def, const map<string, StructDef>& defs, bool forReturn)
{
	if (def.totalSize > 16 || def.hasUnalignedField) return {};  // MEMORY class

	int nEightbytes = (def.totalSize + 7) / 8;
	int tailWidth = def.totalSize - 8 * (nEightbytes - 1);

	vector<Eightbyte> result;
	for (int i = 0; i < nEightbytes; i++)
		result.push_back({EightbyteClass::Sse, (i == nEightbytes - 1) ? tailWidth : 8});
	classifySysVWalk(def, 0, nEightbytes, defs, result);
	for (auto& eb : result)
		if (eb.flo80)
			return forReturn && def.totalSize == 16 ? vector<Eightbyte>{{EightbyteClass::X87, 16}} : vector<Eightbyte>{};
	return result;
}

json eightbytesJson(const StructDef& def, const map<string, StructDef>& defs, bool forReturn)
{
	json ebs = json::array();
	for (auto& eb : classifySysVStruct(def, defs, forReturn)) {
		const char* cls = eb.cls == EightbyteClass::Integer ? "int" : eb.cls == EightbyteClass::Sse ? "sse" : "x87";
		json j = {{"class", cls}, {"size", eb.size}}; // LCOV_EXCL_BR_LINE
		if (eb.flo64) j["flo64"] = true; // LCOV_EXCL_BR_LINE
		ebs.push_back(move(j));
	}
	return ebs;
} // LCOV_EXCL_BR_LINE
