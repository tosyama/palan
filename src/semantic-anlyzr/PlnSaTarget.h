/// palan-sa's part of the target: the layout of types and how a struct passed
/// or returned by value is classified (x86-64 System V).
///
/// @file PlnSaTarget.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <algorithm>
#include <cstdint>
#include <map>
#include <string>
#include <vector>
#include <nlohmann/json.hpp>
#include "../common/PlnCBitField.h"

struct StructDef;

// Returns element byte size for a primitive type name; -1 if unknown.
// A primitive aligns to its size.
inline int elemSizeBytes(const std::string& typeName)
{
	if (typeName == "int8"  || typeName == "uint8" || typeName == "bool") return 1;
	if (typeName == "int16" || typeName == "uint16") return 2;
	if (typeName == "int32" || typeName == "uint32" || typeName == "flo32") return 4;
	if (typeName == "int64" || typeName == "uint64" || typeName == "flo64") return 8;
	if (typeName == "flo80") return 16;
	return -1;
}

// Places a struct's fields one by one as the C ABI does. GCC's packed and
// aligned attributes (C structs only) override a field's alignment; a union
// overlays every field at 0 and sizes to its largest member.
class StructPlacer {
public:
	StructPlacer(bool isUnion, bool packed, int aligned)
		: isUnion_(isUnion), packed_(packed), maxAlign_(aligned) {}

	// Returns the offset of a field of `size` bytes aligning to `align`;
	// `unaligned` is set when the attributes leave it off that alignment.
	int place(int64_t size, int align, bool fieldPacked, int fieldAligned, bool& unaligned)
	{
		tailBits_ = 0;
		int naturalAlign = align;
		if (packed_ || fieldPacked) align = 1;
		align = std::max(align, fieldAligned);
		maxAlign_ = std::max(maxAlign_, align);
		if (isUnion_) {
			offset_ = std::max<int64_t>(offset_, size);
			return 0;
		}
		int at = alignUp(offset_, align);
		if (at % naturalAlign) unaligned = true;
		offset_ = at + size;
		return at;
	}

	// Returns the bit offset of a bit-field of `width` bits whose type aligns
	// to `typeAlign` bytes. An unnamed one does not align the struct.
	int64_t placeBits(int64_t width, int typeAlign, bool fieldPacked, bool named)
	{
		bool isPacked = packed_ || fieldPacked;
		if (named && !isPacked) maxAlign_ = std::max(maxAlign_, typeAlign);
		if (isUnion_) {
			offset_ = std::max<int64_t>(offset_, (width + 7) / 8);
			return 0;
		}
		int64_t at = placeCBitField(int64_t(offset_) * 8 - tailBits_, width, typeAlign, isPacked);
		offset_ = (at + width + 7) / 8;
		tailBits_ = int64_t(offset_) * 8 - (at + width);
		return at;
	}

	int totalSize() const { return alignUp(offset_, maxAlign_); }
	int maxAlign() const { return maxAlign_; }

	static int alignUp(int val, int align) { return (val + align - 1) & ~(align - 1); }

private:
	bool isUnion_, packed_;
	int offset_ = 0, maxAlign_;
	int64_t tailBits_ = 0;  // unused bits of offset_'s last byte, after a bit-field
};

// SysV AMD64 ABI (§3.2.3) eightbyte classes for a struct passed or returned by value.
enum class EightbyteClass { Integer, Sse, X87 };
struct Eightbyte {
	EightbyteClass cls;
	int size;            // only the last eightbyte may be <8
	bool flo64 = false;  // taken up by one flo64 (codegen loads it whole)
	bool flo80 = false;  // starts a flo80
};

// Classifies a struct passed or returned by value per the System V AMD64 ABI
// (§3.2.3): over 16 bytes or with an unaligned field is MEMORY class (an empty
// vector here); otherwise it travels in up to two eightbytes, each INTEGER or SSE.
// A flo80 makes it MEMORY class too, except a returned struct of 16 bytes,
// which is then that one flo80 alone and comes back in %st(0).
std::vector<Eightbyte> classifySysVStruct(const StructDef& def, const std::map<std::string, StructDef>& defs,
                                          bool forReturn);

// The "eightbytes" list of a "struct-ret" or "struct-arg" descriptor; empty
// for MEMORY class.
nlohmann::json eightbytesJson(const StructDef& def, const std::map<std::string, StructDef>& defs, bool forReturn);
