/// Definitions palan-sa's analysis passes between its parts.
///
/// @file PlnSaDefs.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <string>
#include <map>
#include <vector>
#include <cstdint>
#include <nlohmann/json.hpp>
#include "PlnType.h"
#include "PlnSaMessage.h"

using namespace std;
using json = nlohmann::json;

struct FieldLayout {
	string name;
	string typeKind;   // "prim" | "embed" | "owned" | "raw-ptr" | "embed-arr" | "embed-varr"
	string typeName;   // prim type name, embed struct name
	int    offset;     // byte offset from struct start (C ABI aligned)
	int    size;       // prim: type size, embed: sub-struct totalSize, owned/raw-ptr: 8,
	                    // embed-arr: the array's bytes
	string  enumName = "";  // enum a primitive is typed as, if any
	// A C type this version cannot represent (e.g. "function pointer"): the
	// field keeps its place in the layout but cannot be accessed.
	string  unsupported = "";
	// An owned field (a struct `T` or an array `[n]...`) is a slot holding the
	// block it owns, typed as a variable holding that block is; an embed-arr
	// field (`$[n]...`) is the array laid out in the struct, typed as a
	// variable whose array is laid out in a frame. A raw-ptr field is typed as
	// a variable of its pointer or borrow type is.
	json    type;
	json    written;   // the type as written and resolved, which alone keeps its '&' marks
	json    initAst;   // the field's initializer as a literal of typed constants; null when it has none
	// An owned struct field initialized with `null`: not allocated with the
	// struct, so its type may be one still being laid out (a cycle).
	bool    startsNull = false;
	// "private" or "readonly" toward code outside the module defining the
	// struct; empty = public.
	string  access;
	// A C bit-field: `width` bits from bit `shift` of the unit of its type at
	// `offset`; width 0 is not a bit-field.
	int     bitShift = 0;
	int     bitWidth = 0;
};

// Where an aggregate variable's outermost storage block lives: `$T v;` puts it
// in the function's stack frame.
enum class VarStorage { Heap, Frame };
// A copy makes a new value whole, or writes into one that exists, which a
// type's '->' does for the parts of its type (SpecAndDesign.md 3.8).
enum class CopyInto { New, Existing };

// The allocator helpers build-mgr generates (SpecAndDesign.md 3.6), one
// family per shape: __pln_<op>_<struct>, and for an array of any element E,
// __pln_<op>_arr_<E>, __pln_<op>_varr_<E> and __pln_<op>_evarr_<E> (`[+]$T`),
// E written as the symbol of its layout.
enum class AllocFamily { Struct, Arr, Varr, EVarr, Dict, EDict };
// elem is the struct for Struct, and otherwise the element as the array's
// storage lays it out (layoutElem).
struct AllocShapeRef { AllocFamily family; json elem; };

// A declared array's storage type, and the lengths of its own levels as SA
// expressions, outermost first; a length known only at run time is absent from
// the type.
struct Storage { json type; vector<json> lens; };
// How an aggregate variable's own block is obtained and released on the heap,
// and what it takes in a stack frame (see placeAggregateVar).
struct AggregatePlace {
	json heapInit;
	json release;
	int64_t frameBytes;
	int frameAlign;
	optional<AllocShapeRef> shape;
	json build;   // what builds structs with initializers laid out in the block, once obtained
};

struct StructDef {
	string name;
	vector<FieldLayout> fields;
	int  totalSize = -1;
	int  maxAlign  = 0;
	bool ownsFields = false;  // has an owned field
	// Has a field initializer, its own or one of a struct laid out in it, so it
	// is built wherever it comes to exist.
	bool hasInits = false;
	bool built() const { return ownsFields || hasInits; }
	// The symbol of its own '->', which it carries to every module it reaches.
	string copyFunc;
	// An opaque type: owned through one pointer like a struct, laid out as its
	// contents, which are null where they are not known (a `.pai`). It is
	// released through releaseFunc, which its module defines.
	bool   isOpaque = false;
	json   contents;       // as a declaration's resolved var-type
	json   contentsOwned;  // as its owner holds it
	// Whether the contents may hold a borrow: found where the type is declared,
	// and carried to every module it reaches, which may not see the contents.
	bool   holdsBorrow = false;
	// What may hold a borrow of anything, as far as a reader knows: an opaque
	// type's contents, or what C does not show of a struct.
	bool unshown() const { return isOpaque ? holdsBorrow : !isComplete; }
	string releaseFunc;
	// false = tag is known but its layout isn't (C incomplete-type equivalent, e.g. FILE).
	// Only usable through a pointer (@T/@!T); buildStructDef sets this true on success.
	bool   isComplete = false;
	string incompleteReason;  // "unsupported-field" or "forward-declared" when !isComplete; empty otherwise
	// A C union: every field sits at offset 0. Only layout (buildStructDef) and
	// diagnostics consult this; every other consumer sees offsets/totalSize.
	bool   isUnion = false;
	// A field (or one nested in an embedded struct) sits off its type's own
	// alignment, as only a C packed struct allows; passed by value as MEMORY class.
	bool   hasUnalignedField = false;
	// A Palan union: a uint32 tag at offset 0 (an unnamed field) and each
	// variant's contents, overlaid as a C union's fields are, so that what reads
	// the layout sees every byte any variant may hold. What builds, releases or
	// copies one acts on the variant the tag names. `variants` lists every
	// variant in tag order, those without contents too.
	bool   isTagged = false;
	vector<string> variants;
	const char* keyword() const { return isUnion || isTagged ? "union" : "struct"; }
};

struct FieldChain {
	bool   isPointerBased;  // false = var+offset (inline chain), true = ptr-expr needed
	string varName;         // base variable name when !isPointerBased
	int    offset;          // accumulated byte offset
	json   ptrExpr;         // partial SA json when isPointerBased
	string structName;      // struct type currently being resolved
	json   place;           // the object's place, as PlnSaSafety takes it
};

// A function a call can name: from a cinclude (isC) or a Palan definition.
struct Callee {
	const json* def;
	bool        isC;
};

// A call argument before the callee's parameter is known. A pending one gets
// its type only from the parameter (see takesExpectedType), so it is analyzed
// once the callee is chosen.
// A chained value (`v -> f()`) becomes `v` or `@v` by the parameter, so it is
// pending too. probe is what a pending argument is matched by: a literal's
// default type, or a chained value's analysis.
struct CallArg {
	json ast;
	bool pending;
	json sa;
	bool chained = false;
	json probe;
	bool spread = false;  // `...a`: ast is a
};

// The outcome of choosing among overloads: the function chosen, or else the
// ones tied for it (none when no function fits).
struct CalleeChoice {
	optional<Callee> chosen;
	vector<Callee>   tied;
};

// Narrowed: exact but for a writable outermost pointer given as read-only.
// Converted: fits only once a literal is converted to the parameter's struct.
enum class ArgFit { None, Converted, Viable, Narrowed, Exact };

// A diagnostic decided without exiting, so a check can also just test a fit.
struct SaDiag {
	PlnSaMessageCode code;
	string arg1 = "\x01";
	string arg2 = "\x01";
};

// The value of a constant expression under evaluation.
struct ConstVal {
	enum class Kind { Int, Uint, Flo } kind;
	int64_t  i = 0;
	uint64_t u = 0;
	long double f = 0;  // the widest float, flo80, so a flo80 constant keeps its precision
	bool hex = false;  // an Int that is a bit pattern, as a hexadecimal literal is
};
