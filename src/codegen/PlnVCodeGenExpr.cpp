/// Virtual code generation of expressions, array elements and bit-fields.
///
/// @file PlnVCodeGenExpr.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnVCodeGen.h"
#include <boost/assert.hpp>
#include <climits>
#include <optional>

using namespace std;

// An integer literal's text is parsed per the type SA gave it: a uint64 value
// above INT64_MAX would make stoll throw.
long long PlnVCodeGen::intLitImm(const string& value, VRegType type)
{
    if (type == VRegType::Uint8 || type == VRegType::Uint16
     || type == VRegType::Uint32 || type == VRegType::Uint64)
        return (long long)stoull(value);
    return stoll(value);
}

// k when `e` is an integer literal 2^k with 0 < k < width, else 0.
static int pow2Literal(const Expr& e, VRegType type)
{
    if (isFloat(type) || (e.kind != ExprKind::IntLit && e.kind != ExprKind::UintLit)) return 0;
    const string& text = e.kind == ExprKind::IntLit ? static_cast<const IntLitExpr&>(e).value
                                                    : static_cast<const UintLitExpr&>(e).value;
    if (text[0] == '-') return 0;
    unsigned long long v = stoull(text);
    if (v < 2 || (v & (v - 1))) return 0;
    int k = __builtin_ctzll(v);
    return k < intWidth(type) * 8 ? k : 0;
}

// A conversion between integers keeps the low bits, which are all a shift count uses.
static optional<uint64_t> shiftCountBits(const Expr& e)
{
    if (e.kind == ExprKind::Convert) {
        auto& c = static_cast<const ConvertExpr&>(e);
        return isFloat(c.from) || isFloat(c.to) ? nullopt : shiftCountBits(*c.src);
    }
    if (e.kind != ExprKind::IntLit && e.kind != ExprKind::UintLit) return nullopt;
    const string& text = e.kind == ExprKind::IntLit ? static_cast<const IntLitExpr&>(e).value
                                                    : static_cast<const UintLitExpr&>(e).value;
    return text[0] == '-' ? uint64_t(stoll(text)) : uint64_t(stoull(text));
}

VReg PlnVCodeGen::lowerExpr(const Expr& expr, VFunc& func)
{
    switch (expr.kind) {
        case ExprKind::StrLit: {
            auto& e = static_cast<const StrLitExpr&>(expr);
            VReg r = allocVReg();
            func.emit(LeaLabel{r, VRegType::Ptr64, e.label});
            return r;
        }
        case ExprKind::FuncRef: {
            auto& e = static_cast<const FuncRefExpr&>(expr);
            VReg r = allocVReg();
            if (e.isC) func.emit(LoadGotAddr{r, e.name});
            else       func.emit(LeaLabel{r, VRegType::Ptr64, e.name});
            return r;
        }
        case ExprKind::IntLit: {
            auto& e = static_cast<const IntLitExpr&>(expr);
            VReg r = allocVReg();
            func.emit(MovImm{r, e.type, intLitImm(e.value, e.type)});
            return r;
        }
        case ExprKind::UintLit: {
            auto& e = static_cast<const UintLitExpr&>(expr);
            VReg r = allocVReg();
            func.emit(MovImm{r, e.type, intLitImm(e.value, e.type)});
            return r;
        }
        case ExprKind::Convert: {
            auto& e = static_cast<const ConvertExpr&>(expr);
            // The low bits of a sum are the same however wide it is added.
            if (e.src->kind == ExprKind::PackSum && !isFloat(e.to) && !isX87(e.to) && sizeOf(e.to) <= 4) {
                auto& sum = static_cast<const PackSumExpr&>(*e.src);
                if (!isFloat(sum.elemType) && sizeOf(sum.elemType) == 4) {
                    VReg src = lowerPackSum(sum, sum.elemType, func);
                    if (e.to == sum.elemType) return src;
                    VReg dst = allocVReg();
                    func.emit(Convert{dst, src, sum.elemType, e.to});
                    return dst;
                }
            }
            VReg src = lowerExpr(*e.src, func);
            // The x87 unit reads a uint64 exactly itself (PlnX86CodeGen).
            bool fromF = isFloat(e.from) || isX87(e.from);
            if ((e.from == VRegType::Uint64 && isFloat(e.to)) || (fromF && e.to == VRegType::Uint64))
                return lowerU64FloatConvert(src, e.from, e.to, func);
            VReg dst = allocVReg();
            func.emit(Convert{dst, src, e.from, e.to});
            return dst;
        }
        case ExprKind::Id: {
            auto& e = static_cast<const IdExpr&>(expr);
            return findVar(e.name, func);
        }
        case ExprKind::FrameAlloc: {
            auto& e = static_cast<const FrameAllocExpr&>(expr);
            func.frameBlocks.push_back({e.size, e.align});
            VReg dst = allocVReg();
            func.emit(FrameAddr{dst, (int)func.frameBlocks.size() - 1});
            return dst;
        }
        case ExprKind::AddrOf: {
            auto& e = static_cast<const AddrOfExpr&>(expr);
            const VarBinding& b = findBinding(e.name);
            BOOST_ASSERT(!b.storage);
            VReg dst = allocVReg();
            if (b.label.empty())
                func.emit(LeaLocal{dst, b.reg});
            else
                func.emit(LeaLabel{dst, VRegType::Ptr64, b.label});
            return dst;
        }
        case ExprKind::Add: {
            auto& e  = static_cast<const AddExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(Add{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::Sub: {
            auto& e  = static_cast<const SubExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(Sub{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::Mul: {
            auto& e  = static_cast<const MulExpr&>(expr);
            if (int k = pow2Literal(*e.right, e.type))
                return shiftImm(lowerExpr(*e.left, func), k, ShiftOp::Shl, e.type, func);
            if (int k = pow2Literal(*e.left, e.type))
                return shiftImm(lowerExpr(*e.right, func), k, ShiftOp::Shl, e.type, func);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(Mul{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::Div: {
            auto& e  = static_cast<const DivExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(Div{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::Mod: {
            auto& e  = static_cast<const ModExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(Mod{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::Neg: {
            auto& e  = static_cast<const NegExpr&>(expr);
            VReg src = lowerExpr(*e.operand, func);
            VReg dst = allocVReg();
            func.emit(Neg{dst, src, e.type});
            return dst;
        }
        case ExprKind::BitAnd: {
            auto& e  = static_cast<const BitAndExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(BitAnd{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::BitOr: {
            auto& e  = static_cast<const BitOrExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(BitOr{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::BitXor: {
            auto& e  = static_cast<const BitXorExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(BitXor{dst, l, r, e.type});
            return dst;
        }
        case ExprKind::Shift: {
            auto& e  = static_cast<const ShiftExpr&>(expr);
            ShiftOp op = e.op;
            VReg l   = lowerExpr(*e.left, func);
            if (auto n = shiftCountBits(*e.right)) {
                int count = *n & (intWidth(e.type) * 8 - 1);
                return count ? shiftImm(l, count, op, e.type, func) : l;
            }
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(Shift{dst, l, r, op, e.type});
            return dst;
        }
        case ExprKind::BitNot: {
            auto& e  = static_cast<const BitNotExpr&>(expr);
            VReg src = lowerExpr(*e.operand, func);
            VReg dst = allocVReg();
            func.emit(BitNot{dst, src, e.type});
            return dst;
        }
        case ExprKind::Cmp: {
            auto& e  = static_cast<const CmpExpr&>(expr);
            VReg l   = lowerExpr(*e.left, func);
            VReg r   = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(Cmp{dst, e.op, l, r, e.operandType}); // LCOV_EXCL_BR_LINE
            return dst;
        }
        case ExprKind::FloLit: {
            auto& e = static_cast<const FloLitExpr&>(expr);
            string label = addFloatLiteral(e.value, e.type);
            VReg r = allocVReg();
            func.emit(InitVarF{r, e.type, label});
            return r;
        }
        case ExprKind::CCCall:
            return lowerCCCall(static_cast<const CCCallExpr&>(expr), true, func);
        case ExprKind::PlnCall:
            return lowerPlnCall(static_cast<const PlnCallExpr&>(expr), true, func);
        case ExprKind::PtrCall:
            return lowerPtrCall(static_cast<const PtrCallExpr&>(expr), true, func);
        case ExprKind::SysCall:
            return lowerSysCall(static_cast<const SysCallExpr&>(expr), true, func);
        case ExprKind::LogicalNot:
        case ExprKind::LogicalAnd:
        case ExprKind::LogicalOr: {
            // Short-circuited by lowerBranchCond, as a condition is.
            string endLabel = ".Lbool" + to_string(labelCounter_++) + "_end";
            VReg dst = allocVReg();
            func.emit(InitVar{dst, VRegType::Uint8, 0});
            lowerBranchCond(expr, func, endLabel);
            VReg one = allocVReg();
            func.emit(MovImm{one, VRegType::Uint8, 1});
            func.emit(Mov{dst, one, VRegType::Uint8});
            func.label(endLabel);
            return dst;
        }
        case ExprKind::Temp:
            return lowerTempExpr(static_cast<const TempExpr&>(expr), func);
        case ExprKind::PackLoad: {
            auto& e = static_cast<const PackLoadExpr&>(expr);
            VReg array = lowerExpr(*e.array, func);
            VReg index = lowerExpr(*e.index, func);
            VReg count = lowerExpr(*e.count, func);
            VReg dst = allocVReg();
            func.emit(PackLoad{dst, array, index, count, sizeOf(e.elemType)});
            return dst;
        }
        case ExprKind::PackFill: {
            auto& e = static_cast<const PackFillExpr&>(expr);
            VReg value = lowerExpr(*e.value, func);
            VReg dst = allocVReg();
            func.emit(Splat{dst, value, e.elemType});
            return dst;
        }
        case ExprKind::PackArith: {
            auto& e = static_cast<const PackArithExpr&>(expr);
            VReg left = lowerExpr(*e.left, func);
            VReg right = lowerExpr(*e.right, func);
            VReg dst = allocVReg();
            func.emit(PackArith{dst, left, right, e.op, e.elemType});
            return dst;
        }
        case ExprKind::PackKeep: {
            auto& e = static_cast<const PackKeepExpr&>(expr);
            VReg value = lowerExpr(*e.value, func);
            VReg whole = lowerExpr(*e.whole, func);
            VReg count = lowerExpr(*e.count, func);
            VReg dst = allocVReg();
            func.emit(PackKeep{dst, value, whole, count, sizeOf(e.elemType)});
            return dst;
        }
        case ExprKind::PackSelect: {
            auto& e = static_cast<const PackSelectExpr&>(expr);
            VReg mask = lowerExpr(*e.mask, func);
            VReg yes = lowerExpr(*e.yes, func);
            VReg no = lowerExpr(*e.no, func);
            VReg dst = allocVReg();
            func.emit(PackSelect{dst, mask, yes, no});
            return dst;
        }
        case ExprKind::PackSum: {
            auto& e = static_cast<const PackSumExpr&>(expr);
            return lowerPackSum(e, e.sumType, func);
        }
        case ExprKind::PackCmp:
            return lowerPackCmpExpr(static_cast<const PackCmpExpr&>(expr), func);
        case ExprKind::FindFirst: {
            auto& e = static_cast<const FindFirstExpr&>(expr);
            VReg mask = lowerExpr(*e.mask, func);
            VReg count = lowerExpr(*e.count, func);
            VReg dst = allocVReg();
            func.emit(FindFirst{dst, mask, count, e.elemSize});
            return dst;
        }
        case ExprKind::MaskBits: {
            auto& e = static_cast<const MaskBitsExpr&>(expr);
            VReg mask = lowerExpr(*e.mask, func);
            VReg count = lowerExpr(*e.count, func);
            VReg dst = allocVReg();
            func.emit(MaskBits{dst, mask, count, e.elemSize});
            return dst;
        }
        case ExprKind::LowestBit: {
            VReg bits = lowerExpr(*static_cast<const LowestBitExpr&>(expr).operand, func);
            VReg dst = allocVReg();
            func.emit(LowestBit{dst, bits});
            return dst;
        }
        case ExprKind::FindInRanges: {
            auto& e = static_cast<const FindInRangesExpr&>(expr);
            VReg pack = lowerExpr(*e.pack, func);
            VReg count = lowerExpr(*e.count, func);
            VReg dst = allocVReg();
            func.emit(FindInRanges{dst, pack, count, e.ranges});
            return dst;
        }
        case ExprKind::ArrIndex:
            return lowerArrIndexExpr(static_cast<const ArrIndexExpr&>(expr), func);
        case ExprKind::FieldAccess: {
            auto& e   = static_cast<const FieldAccessExpr&>(expr);
            VReg  ptr = e.ptrExpr ? lowerExpr(*e.ptrExpr, func) : findVar(e.varName, func);
            if (e.bitWidth) return loadBitField(ptr, e, func);
            VReg  dst = allocVReg();
            if (e.addrOnly)
                func.emit(CalcAddr{dst, ptr, e.offset});
            else
                func.emit(DerefLoad{dst, ptr, e.offset, e.type});
            return dst;
        }
        default:
            BOOST_ASSERT(false);
            return -1;
    }
} // LCOV_EXCL_BR_LINE

// idx * scale when the index is an integer literal and that fits a displacement.
static std::optional<int> literalOffset(const Expr& idx, int scale)
{
    if (idx.kind != ExprKind::IntLit && idx.kind != ExprKind::UintLit) return std::nullopt;
    const string& text = idx.kind == ExprKind::IntLit ? static_cast<const IntLitExpr&>(idx).value
                                                      : static_cast<const UintLitExpr&>(idx).value;
    long double off = stold(text) * scale;
    if (off < INT32_MIN || off > INT32_MAX) return std::nullopt;
    return (int)off;
}

VReg PlnVCodeGen::lowerPackSum(const PackSumExpr& e, VRegType sumType, VFunc& func)
{
    VReg pack = lowerExpr(*e.pack, func);
    if (e.count) {
        VReg count = lowerExpr(*e.count, func);
        VReg zero = allocVReg(), zeros = allocVReg(), kept = allocVReg();
        func.emit(MovImm{zero, VRegType::Int32, 0});
        func.emit(Splat{zeros, zero, VRegType::Int32});
        func.emit(PackKeep{kept, pack, zeros, count, sizeOf(e.elemType)});
        pack = kept;
    }
    VReg dst = allocVReg();
    func.emit(PackSum{dst, pack, e.elemType, sumType});
    return dst;
}

// A target compares bytes for equality and for the lower or the higher of two,
// so '<', '>' and '!=' are the opposite of another comparison, but for a
// constant next to which there is one more. It compares other integers for
// equality and for the higher, and floats, where a NaN fails the opposite of a
// comparison too, for these, '<' and '<='.
VReg PlnVCodeGen::lowerPackCmpExpr(const PackCmpExpr& e, VFunc& func)
{
    VReg pack = lowerExpr(*e.pack, func);
    auto packValue = [&] {
        VReg value = lowerExpr(*e.value, func);
        if (e.valueIsPack) return value;
        VReg splat = allocVReg();
        func.emit(Splat{splat, value, e.elemType});
        return splat;
    };
    auto opposed = [&](VReg mask) {
        VReg flipped = allocVReg();
        func.emit(BitNot{flipped, mask, VRegType::Vec128});
        return flipped;
    };
    if (e.elemType != VRegType::Uint8) {
        VReg lhs = pack, rhs = packValue();
        PackCmpOp op = e.op == "==" ? PackCmpOp::Eq : PackCmpOp::Ne;
        bool opposite = false;
        if (isFloat(e.elemType)) {
            if (e.op[0] == '>') swap(lhs, rhs);
            if (e.op == "<" || e.op == ">") op = PackCmpOp::Lt;
            if (e.op == "<=" || e.op == ">=") op = PackCmpOp::Le;
        } else {
            opposite = e.op == "!=" || e.op == "<=" || e.op == ">=";
            if (e.op == "<" || e.op == ">=") swap(lhs, rhs);
            op = e.op == "==" || e.op == "!=" ? PackCmpOp::Eq : PackCmpOp::Gt;
        }
        VReg dst = allocVReg();
        func.emit(PackCmp{dst, lhs, rhs, op, e.elemType});
        return opposite ? opposed(dst) : dst;
    }
    bool less = e.op == "<", more = e.op == ">";
    PackCmpOp op = e.op == "==" || e.op == "!=" ? PackCmpOp::Eq
                 : e.op == "<=" || more ? PackCmpOp::Le : PackCmpOp::Ge;
    bool opposite = less || more || e.op == "!=";
    VReg dst = allocVReg();
    if (auto literal = e.valueIsPack ? std::nullopt : literalOffset(*e.value, 1)) {
        int imm = *literal;
        if ((less && imm > 0) || (more && imm < 255)) {
            op = less ? PackCmpOp::Le : PackCmpOp::Ge;
            imm += less ? -1 : 1;
            opposite = false;
        }
        func.emit(PackCmpImm{dst, pack, imm, op});
    } else {
        func.emit(PackCmp{dst, pack, packValue(), op});
    }
    return opposite ? opposed(dst) : dst;
}

VReg PlnVCodeGen::lowerArrIndexExpr(const ArrIndexExpr& e, VFunc& func)
{
    VReg base = lowerExpr(*e.array, func);
    if (auto off = e.scale_expr ? std::nullopt : literalOffset(*e.index, e.scale)) {
        if (e.addrOnly && *off == 0) return base;
        VReg dst = allocVReg();
        if (e.addrOnly) func.emit(CalcAddr{dst, base, *off});
        else            func.emit(DerefLoad{dst, base, *off, e.type});
        return dst;
    }
    VReg idx  = lowerExpr(*e.index, func);
    VReg dst  = allocVReg();

    if (e.scale_expr) {
        // Variable inner dim: runtime stride = scale_expr (e.g. __mat_d1 * sizeof(T))
        VReg stride = lowerExpr(*e.scale_expr, func);
        VReg offset = allocVReg();
        func.emit(Mul{offset, widenIndex(idx, e.idx_type, func), stride, VRegType::Uint64});
        // A size known only at run time is a row's, laid out in place: an address.
        BOOST_ASSERT(e.addrOnly);
        func.emit(Add{dst, base, offset, VRegType::Ptr64});
    } else if (e.addrOnly) {
        // Constant-stride row access on embedded 2D array: compute address without dereference.
        func.emit(CalcAddrIdx{dst, base, widenIndex(idx, e.idx_type, func), e.scale, 0});
    } else {
        // Ordinary element access (1D or 2D element via row pointer).
        func.emit(DerefLoadIdx{dst, base, widenIndex(idx, e.idx_type, func), e.scale, 0, e.type});
    }
    return dst;
}

void PlnVCodeGen::lowerArrAssignStmt(const ArrAssignStmt& s, VFunc& func)
{
    VReg base = lowerExpr(*s.array, func);
    if (auto off = literalOffset(*s.index, s.scale)) {
        VReg src = lowerExpr(*s.value, func);
        func.emit(DerefStore{base, *off, src, s.type});
        return;
    }
    VReg idx  = widenIndex(lowerExpr(*s.index, func), s.idx_type, func);
    VReg src  = lowerExpr(*s.value, func);
    func.emit(DerefStoreIdx{base, idx, s.scale, 0, src, s.type});
}

// A uint32's register holds it zero-extended, as a 64-bit index.
VReg PlnVCodeGen::widenIndex(VReg idx, VRegType type, VFunc& func)
{
    if (intWidth(type) == 8 || type == VRegType::Uint32) return idx;
    VReg wide = allocVReg();
    func.emit(Convert{wide, idx, type, isSignedInt(type) ? VRegType::Int64 : VRegType::Uint64});
    return wide;
}

VReg PlnVCodeGen::shiftImm(VReg src, int count, ShiftOp op, VRegType type, VFunc& func)
{
    VReg dst = allocVReg();
    func.emit(ShiftImm{dst, src, count, op, type});
    return dst;
}

static VRegType unsignedOfWidth(int bytes)
{
    return bytes == 1 ? VRegType::Uint8 : bytes == 2 ? VRegType::Uint16
         : bytes == 4 ? VRegType::Uint32 : VRegType::Uint64;
}

// Widens (or narrows) between `from` and `to`; nothing when both are 8 bytes.
VReg PlnVCodeGen::convertWidth(VReg src, VRegType from, VRegType to, VFunc& func)
{
    if (intWidth(from) == 8 && intWidth(to) == 8) return src;
    VReg dst = allocVReg();
    func.emit(Convert{dst, src, from, to});
    return dst;
}

// The unit is moved to the top of 64 bits so that one more shift both
// extends the sign (or zero) and drops the other fields' bits.
VReg PlnVCodeGen::loadBitField(VReg ptr, const FieldAccessExpr& e, VFunc& func)
{
    VRegType unitType = unsignedOfWidth(intWidth(e.type));
    VReg unit = allocVReg();
    func.emit(DerefLoad{unit, ptr, e.offset, unitType});
    VReg v = convertWidth(unit, unitType, VRegType::Uint64, func);
    bool isSigned = isSignedInt(e.type);
    VRegType wide = isSigned ? VRegType::Int64 : VRegType::Uint64;
    int up = 64 - e.bitShift - e.bitWidth, down = 64 - e.bitWidth;
    if (up) v = shiftImm(v, up, ShiftOp::Shl, wide, func);
    if (down) v = shiftImm(v, down, isSigned ? ShiftOp::Sar : ShiftOp::Shr, wide, func);
    return convertWidth(v, wide, e.type, func);
}

void PlnVCodeGen::storeBitField(VReg ptr, const FieldAssignStmt& s, VReg src, VFunc& func)
{
    VRegType unitType = unsignedOfWidth(intWidth(s.type));
    VReg bits = convertWidth(src, s.type, VRegType::Uint64, func);
    int up = 64 - s.bitWidth, down = 64 - s.bitWidth - s.bitShift;
    if (up) bits = shiftImm(bits, up, ShiftOp::Shl, VRegType::Uint64, func);
    if (down) bits = shiftImm(bits, down, ShiftOp::Shr, VRegType::Uint64, func);
    VReg unit = allocVReg();
    func.emit(DerefLoad{unit, ptr, s.offset, unitType});
    VReg u = convertWidth(unit, unitType, VRegType::Uint64, func);
    uint64_t mask = (s.bitWidth == 64 ? ~uint64_t(0) : (uint64_t(1) << s.bitWidth) - 1) << s.bitShift;
    VReg keep = allocVReg(), kept = allocVReg(), merged = allocVReg();
    func.emit(MovImm{keep, VRegType::Uint64, (long long)~mask});
    func.emit(BitAnd{kept, u, keep, VRegType::Uint64});
    func.emit(BitOr{merged, kept, bits, VRegType::Uint64});
    VReg out = convertWidth(merged, VRegType::Uint64, unitType, func);
    func.emit(DerefStore{ptr, s.offset, out, unitType});
}

// SSE converts only cover the signed int64 range, so values with the top bit
// set need a branch; emitConvert emits straight-line code only.
VReg PlnVCodeGen::lowerU64FloatConvert(VReg src, VRegType from, VRegType to, VFunc& func)
{
    auto imm = [&](VRegType t, long long v) {
        VReg r = allocVReg();
        func.emit(MovImm{r, t, v});
        return r;
    };
    auto op = [&](auto instr) {
        func.emit(instr);
        return instr.dst;
    };

    bool toFloat = from == VRegType::Uint64;
    string prefix   = (toFloat ? ".Lu2f" : ".Lf2u") + to_string(labelCounter_++);
    string hiLabel  = prefix + "_hi";
    string endLabel = prefix + "_end";
    VReg dst = allocVReg();

    if (toFloat) {
        func.emit(InitVarF{dst, to, addFloatLiteral("0.0", to)});

        VReg neg = op(Cmp{allocVReg(), "<", src, imm(VRegType::Int64, 0), VRegType::Int64}); // LCOV_EXCL_BR_LINE
        func.emit(CondJmp{hiLabel, neg, false}); // LCOV_EXCL_BR_LINE
        VReg lo = op(Convert{allocVReg(), src, VRegType::Int64, to});
        func.emit(Mov{dst, lo, to});
        func.emit(Jmp{endLabel});

        // Halve, keeping the dropped low bit as a sticky bit so the
        // int64->float rounding of the halved value matches that of x.
        func.label(hiLabel);
        VReg half = op(Div{allocVReg(), src, imm(VRegType::Uint64, 2), VRegType::Uint64});
        VReg bit  = op(BitAnd{allocVReg(), src, imm(VRegType::Int64, 1), VRegType::Int64});
        VReg h    = op(BitOr{allocVReg(), half, bit, VRegType::Int64});
        VReg hf   = op(Convert{allocVReg(), h, VRegType::Int64, to});
        VReg hi   = op(Add{allocVReg(), hf, hf, to});
        func.emit(Mov{dst, hi, to});
    } else {
        func.emit(InitVar{dst, VRegType::Uint64, 0});

        VReg lim = allocVReg();
        func.emit(InitVarF{lim, from, addFloatLiteral("9223372036854775808.0", from)});
        VReg ge = op(Cmp{allocVReg(), ">=", src, lim, from}); // LCOV_EXCL_BR_LINE
        func.emit(CondJmp{hiLabel, ge, false}); // LCOV_EXCL_BR_LINE
        VReg lo = op(Convert{allocVReg(), src, from, VRegType::Int64});
        func.emit(Mov{dst, lo, VRegType::Uint64});
        func.emit(Jmp{endLabel});

        func.label(hiLabel);
        VReg biased = op(Sub{allocVReg(), src, lim, from});
        VReg bi     = op(Convert{allocVReg(), biased, from, VRegType::Int64});
        VReg hi     = op(BitXor{allocVReg(), bi, imm(VRegType::Int64, INT64_MIN), VRegType::Int64});
        func.emit(Mov{dst, hi, VRegType::Uint64});
    }
    func.label(endLabel);
    return dst;
}

// Return a float literal label, adding the literal to prog_.floatData.
string PlnVCodeGen::addFloatLiteral(const string& value, VRegType type)
{
    string label = ".LF" + to_string(floatLabelCounter_++);
    prog_->floatData.push_back(VFloatLiteral{label, value, type}); // LCOV_EXCL_BR_LINE
    return label;
}
