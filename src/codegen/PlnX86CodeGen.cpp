/// x86-64 code generation: VProg + RegMap -> AT&T assembly.
///
/// @file PlnX86CodeGen.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include "PlnX86CodeGen.h"
#include "PlnX86Internal.h"
#include "../common/PlnStrLit.h"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <set>

using namespace std;

// Whether some function negates a float of `type`, which takes a sign mask (emitInstrNeg).
static bool negatesFloat(const VProg& prog, VRegType type)
{
    for (auto& f : prog.funcs)
        for (auto& b : f.blocks)
            for (auto& instr : b.instrs)
                if (auto* n = std::get_if<Neg>(&instr); n && n->type == type)
                    return true;
    return false;
}

static const string* jumpTarget(const VInstr& instr)
{
    if (auto* j = std::get_if<Jmp>(&instr))     return &j->label;
    if (auto* j = std::get_if<CondJmp>(&instr)) return &j->label;
    if (auto* j = std::get_if<CmpJmp>(&instr))  return &j->label;
    if (auto* j = std::get_if<MaskJmp>(&instr)) return &j->label;
    return nullptr;
}

// The labels a jump from the same or a later block reaches: loop heads.
static std::set<string> backEdgeTargets(const VFunc& func)
{
    std::set<string> seen, targets;
    for (auto& b : func.blocks) {
        if (!b.label.empty()) seen.insert(b.label);
        if (b.instrs.empty()) continue;
        if (auto* t = jumpTarget(b.instrs.back()); t && seen.count(*t)) targets.insert(*t);
    }
    return targets;
}

void PlnX86CodeGen::emit(const VProg& prog, const vector<RegAllocResult>& allocs)
{
    bool needsF32Neg = negatesFloat(prog, VRegType::Float32);
    bool needsF64Neg = negatesFloat(prog, VRegType::Float64);
    {
        // xorps/xorpd read a 16-byte operand, which must be 16-byte aligned.
        if (needsF32Neg) {
            emitSectionOf(".rodata", ".neg_mask_f32");
            out << "\t.p2align 4\n.neg_mask_f32:\n\t.long 0x80000000, 0, 0, 0\n";
        }
        if (needsF64Neg) {
            emitSectionOf(".rodata", ".neg_mask_f64");
            out << "\t.p2align 4\n.neg_mask_f64:\n\t.quad 0x8000000000000000, 0\n";
        }
        for (auto& d : prog.data) {
            emitSectionOf(".rodata", d.label);
            emitStringLiteral(d.label, d.value);
        }
        for (auto& f : prog.floatData) {
            emitSectionOf(".rodata", f.label);
            // A flo80 is read as 16 bytes like any other copy of it.
            if (f.type == VRegType::Float80)
                out << "\t.p2align 4\n";
            emitLabel(f.label);
            if (f.type == VRegType::Float32)
                out << "\t.float " << f.value << "\n";
            else if (f.type == VRegType::Float64)
                out << "\t.double " << f.value << "\n";
            else
                out << "\t.tfloat " << f.value << "\n\t.zero 6\n";
        }
    }

    for (auto& b : prog.bss) {
        bool initialized = !b.data.empty();
        emitSectionOf(initialized ? ".data" : ".bss", b.label);
        out << "\t.align " << b.align << "\n";
        if (b.isExport) emitGlobal(b.label);
        emitLabel(b.label);
        if (initialized) emitStaticData(b);
        else out << "\t.zero " << b.size << "\n";
    }

    for (size_t idx = 0; idx < prog.funcs.size(); ++idx) {
        const VFunc& func = prog.funcs[idx];
        const RegAllocResult& ra = allocs[idx];
        const RegMap& rm  = ra.regMap;

        emitSectionOf(".text", func.name);
        out << "\t.p2align " << std::countr_zero((unsigned)codeAlign) << "\n";
        if (func.isExport)
            emitGlobal(func.name);
        emitLabel(func.name);

        emitFuncPrologue(func, ra);

        std::set<string> loopHeads = backEdgeTargets(func);
        for (size_t bi = 0; bi < func.blocks.size(); bi++) {
            const VBlock& block = func.blocks[bi];
            if (loopHeads.count(block.label)) out << "\t.p2align " << std::countr_zero((unsigned)codeAlign) << "\n";
            if (!block.label.empty()) out << block.label << ":\n";
            if (quickExitFrameless) {
                frame.built = bi != 0 && (int)bi != func.quickExit;
                if ((int)bi == func.framedFrom) emitFrameBuild(ra);
            }
            for (auto& instr : block.instrs) {
                if      (auto* i  = std::get_if<LeaLabel> (&instr)) emitInstrLeaLabel(*i, rm);
                else if (auto* i  = std::get_if<LoadGotAddr>(&instr)) emitInstrLoadGotAddr(*i, rm);
                else if (auto* i  = std::get_if<MovImm>   (&instr)) emitInstrMovImm(*i, rm);
                else if (auto* i  = std::get_if<InitVar>  (&instr)) emitInstrInitVar(*i, rm);
                else if (auto* i  = std::get_if<InitVarF> (&instr)) emitInstrInitVarF(*i, rm);
                else if (auto* a  = std::get_if<Add>      (&instr)) emitInstrAdd(*a, rm);
                else if (auto* s  = std::get_if<Sub>      (&instr)) emitBinArith(subInstrForType(s->type), s->dst, s->lhs, s->rhs, s->type, rm);
                else if (auto* m  = std::get_if<Mul>      (&instr)) emitInstrMul(*m, rm);
                else if (auto* i  = std::get_if<MulHigh>  (&instr)) emitInstrMulHigh(*i, rm);
                else if (auto* i  = std::get_if<Div>      (&instr)) emitInstrDiv(*i, rm);
                else if (auto* i  = std::get_if<Mod>      (&instr)) emitInstrMod(*i, rm);
                else if (auto* i  = std::get_if<Neg>      (&instr)) emitInstrNeg(*i, rm);
                else if (auto* a  = std::get_if<BitAnd>   (&instr)) emitBinArith(andInstrForType(a->type), a->dst, a->lhs, a->rhs, a->type, rm);
                else if (auto* o  = std::get_if<BitOr>    (&instr)) emitBinArith(orInstrForType(o->type),  o->dst, o->lhs, o->rhs, o->type, rm);
                else if (auto* x  = std::get_if<BitXor>   (&instr)) emitBinArith(xorInstrForType(x->type), x->dst, x->lhs, x->rhs, x->type, rm);
                else if (auto* i  = std::get_if<BitNot>   (&instr)) emitInstrBitNot(*i, rm);
                else if (auto* i  = std::get_if<Shift>    (&instr)) emitInstrShift(*i, rm);
                else if (auto* i  = std::get_if<ShiftImm> (&instr)) emitInstrShiftImm(*i, rm);
                else if (auto* i  = std::get_if<PackF32x2>(&instr)) emitInstrPackF32x2(*i, rm);
                else if (auto* i  = std::get_if<PackLoad> (&instr)) emitInstrPackLoad(*i, rm);
                else if (auto* i  = std::get_if<Abs>      (&instr)) emitInstrAbs(*i, rm);
                else if (auto* i  = std::get_if<Sqrt>     (&instr)) emitInstrSqrt(*i, rm);
                else if (auto* i  = std::get_if<Splat>    (&instr)) emitInstrSplat(*i, rm);
                else if (auto* i  = std::get_if<PackArith>(&instr)) emitInstrPackArith(*i, rm);
                else if (auto* i  = std::get_if<PackKeep> (&instr)) emitInstrPackKeep(*i, rm);
                else if (auto* i  = std::get_if<PackAndNot>(&instr)) emitPackLogic("pandn", i->dst, i->lhs, i->rhs, rm);
                else if (auto* i  = std::get_if<PackSelect>(&instr)) emitInstrPackSelect(*i, rm);
                else if (auto* i  = std::get_if<PackStore>(&instr)) emitInstrPackStore(*i, rm);
                else if (auto* i  = std::get_if<PackSum>  (&instr)) emitInstrPackSum(*i, rm);
                else if (auto* i  = std::get_if<PackCmp>  (&instr)) emitInstrPackCmp(*i, rm);
                else if (auto* i  = std::get_if<PackCmpImm>(&instr)) emitByteCmp(i->dst, i->src, byteSplat(i->imm), i->op, rm);
                else if (auto* i  = std::get_if<MaskBits>(&instr)) emitInstrMaskBits(*i, rm);
                else if (auto* i  = std::get_if<LowestBit>(&instr)) emitInstrLowestBit(*i, rm);
                else if (auto* i  = std::get_if<FindFirst>(&instr)) emitFirstSet(packReg(i->src, "%xmm8", rm), i->dst, i->len, i->size, rm);
                else if (auto* i  = std::get_if<FindInRanges>(&instr)) emitInstrFindInRanges(*i, rm);
                else if (auto* i  = std::get_if<Cmp>      (&instr)) emitInstrCmp(*i, rm);
                else if (auto* i  = std::get_if<Convert>  (&instr)) emitInstrConvert(*i, rm);
                else if (auto* i  = std::get_if<CallC>    (&instr)) emitInstrCallC(*i, rm);
                else if (auto* i  = std::get_if<CallPln>  (&instr)) emitInstrCallPln(*i, rm);
                else if (auto* i  = std::get_if<CallSys>  (&instr)) emitInstrCallSys(*i, rm);
                else if (auto* i  = std::get_if<RetPln>   (&instr)) emitInstrRetPln(*i, rm, ra);
                else if (auto* j  = std::get_if<Jmp>      (&instr)) out << "\tjmp " << j->label << "\n";
                else if (auto* i  = std::get_if<CondJmp>  (&instr)) emitInstrCondJmp(*i, rm);
                else if (auto* i  = std::get_if<CmpJmp>   (&instr)) emitInstrCmpJmp(*i, rm);
                else if (auto* i  = std::get_if<MaskJmp>  (&instr))
                    out << "\tpmovmskb " << packReg(i->src, "%xmm8", rm) << ", %eax\n\ttestl %eax, %eax\n\tje " << i->label << "\n";
                else if (auto* i  = std::get_if<CMov>     (&instr)) emitInstrCMov(*i, rm);
                else if (auto* i  = std::get_if<Mov>      (&instr)) emitInstrMov(*i, rm);
                else if (auto* i  = std::get_if<Copy>     (&instr)) emitInstrMov(Mov{i->dst, i->src, i->type}, rm);
                else if (auto* i  = std::get_if<DerefLoadIdx> (&instr)) emitInstrDerefLoadIdx(*i, rm);
                else if (auto* i  = std::get_if<DerefStoreIdx>(&instr)) emitInstrDerefStoreIdx(*i, rm);
                else if (auto* c  = std::get_if<CalcAddrIdx>  (&instr)) emitInstrCalcAddrIdx(*c, rm);
                else if (auto* u  = std::get_if<DerefUpdate>  (&instr)) emitInstrDerefUpdate(*u, rm);
                else if (auto* i  = std::get_if<DerefLoad>    (&instr)) emitInstrDerefLoad(*i,  rm);
                else if (auto* i  = std::get_if<DerefStore>   (&instr)) emitInstrDerefStore(*i, rm);
                else if (auto* i  = std::get_if<CalcAddr>     (&instr)) emitInstrCalcAddr(*i, rm);
                else if (auto* i  = std::get_if<LeaLocal>     (&instr)) emitInstrLeaLocal(*i, rm);
                else if (auto* i  = std::get_if<FrameAddr>    (&instr)) emitInstrFrameAddr(*i, rm);
                else if (auto* i  = std::get_if<SaveHome>     (&instr)) emitHomeMove(i->v, rm, true);
                else if (auto* i  = std::get_if<LoadHome>     (&instr)) emitHomeMove(i->v, rm, false);
                else if (auto* i  = std::get_if<ParamIn>      (&instr)) emitInstrParamIn(*i, rm);
                // DeclVar, BlockEnter and BlockLeave are no-ops
            }
        }
        out << cold.str();
        cold.str("");
    }

    // The SSE2 instructions read a 16-byte aligned operand.
    for (int b : byteSplats) {
        string label = ".LCbytes" + std::to_string(b);
        emitSectionOf(".rodata", label);
        out << "\t.p2align 4\n" << label << ":\n\t.fill 16, 1, " << b << "\n";
    }
    for (int wide : {0, 1}) {
        if (!signBits[wide]) continue;
        string label = wide ? ".LCsign64" : ".LCsign32";
        emitSectionOf(".rodata", label);
        out << "\t.p2align 4\n" << label << ":\n";
        out << (wide ? "\t.quad 0x8000000000000000, 0x8000000000000000\n" : "\t.fill 4, 4, 0x80000000\n");
    }
    if (firstBytes) {
        emitSectionOf(".rodata", ".LCfirst");
        out << "\t.p2align 5\n.LCfirst:\n\t.fill 16, 1, 255\n\t.fill 16, 1, 0\n";
    }
    for (auto& [ranges, label] : rangeLabels) {
        emitSectionOf(".rodata", label);
        out << "\t.p2align 4\n" << label << ":\n";
        for (auto [lo, hi] : ranges) out << "\t.byte " << lo << ", " << hi << "\n";
        out << "\t.fill " << 16 - 2 * ranges.size() << ", 1, 0\n";
    }
    // andps/andpd read a 16-byte aligned operand.
    if (absMask[0]) {
        emitSectionOf(".rodata", ".LCabs32");
        out << "\t.p2align 4\n.LCabs32:\n\t.long 0x7fffffff, 0, 0, 0\n";
    }
    if (absMask[1]) {
        emitSectionOf(".rodata", ".LCabs64");
        out << "\t.p2align 4\n.LCabs64:\n\t.quad 0x7fffffffffffffff, 0\n";
    }
    emitNoteGnuStack();
}

void PlnX86CodeGen::emitHomeMove(VReg v, const RegMap& rm, bool store)
{
    const PhysLoc& loc = rm.at(v);
    string home = frame.slot(loc.homeOffset);
    out << "\t" << movInstrForType(loc.type) << " "
        << (store ? x86RegName(loc.reg) : home) << ", " << (store ? home : x86RegName(loc.reg)) << "\n";
}

void PlnX86CodeGen::emitInstrParamIn(const ParamIn& i, const RegMap& rm)
{
    const PhysLoc& loc = rm.at(i.dst);
    string src = sizedRegName(i.src, i.type);
    string dst = srcOperand(i.toHome ? PhysLoc{NoReg, i.type, loc.homeOffset} : PhysLoc{loc.reg, i.type, loc.stackOffset});
    // movl clears a uint32's upper half, which a C caller leaves undefined.
    if (src != dst || i.type == VRegType::Uint32)
        out << "\t" << movInstr(i.type, src, dst) << " " << src << ", " << dst << "\n";
}

string PlnX86CodeGen::srcOperand(const PhysLoc& loc) const { return ::srcOperand(loc, frame); }

// A function that calls nothing keeps %rsp where it is, and its frame in the
// 128-byte red zone below it when it fits. The x87 conversions use the red
// zone themselves.
static bool usesX87(const VFunc& func)
{
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (auto* c = get_if<Convert>(&instr); c && (isX87(c->from) || isX87(c->to))) return true;
    return false;
}

static bool needsFramePointer(const VFunc& func)
{
    for (auto& b : func.blocks)
        for (auto& instr : b.instrs)
            if (holds_alternative<CallC>(instr) || holds_alternative<CallPln>(instr)) return true;
    return usesX87(func);
}

// Whether the entry and the quick exit read and write only registers the
// frame does not save, so they run before it is built.
static bool frameless(const VFunc& func, const RegAllocResult& ra, const vector<PhysReg>& calleeSaved)
{
    if (func.framedFrom < 0) return false;
    auto saved = [&](PhysReg r) { return std::find(calleeSaved.begin(), calleeSaved.end(), r) != calleeSaved.end(); };
    for (int b : {0, func.quickExit})
        for (auto& instr : func.blocks[b].instrs) {
            if (holds_alternative<SaveHome>(instr) || holds_alternative<LoadHome>(instr) || holds_alternative<Sqrt>(instr)
                    || holds_alternative<FrameAddr>(instr) || holds_alternative<LeaLocal>(instr))
                return false;
            if (auto* c = get_if<Convert>(&instr); c && (isX87(c->from) || isX87(c->to))) return false;
            VOperands ops = operandsOf(instr);
            vector<VReg> regs = ops.reads;
            for (auto& [v, t] : ops.writes) regs.push_back(v);
            if (auto* p = get_if<ParamIn>(&instr)) regs.push_back(p->dst);
            for (VReg v : regs) {
                auto it = ra.regMap.find(v);
                if (it == ra.regMap.end()) continue;
                const PhysLoc& loc = it->second;
                if (loc.memBase != NoReg) {
                    if (saved(loc.memBase) || (loc.memIndex != NoReg && saved(loc.memIndex))) return false;
                } else if (loc.isStack()) {
                    if (!loc.inPlace()) return false;
                } else if (saved(loc.reg)) {
                    return false;
                }
            }
        }
    return true;
}

void PlnX86CodeGen::emitFuncPrologue(const VFunc& func, const RegAllocResult& ra)
{
    frame = {needsFramePointer(func), 0};
    blockOffsets = ra.frameBlockOffsets;
    quickExitFrameless = frame.hasFramePointer && frameless(func, ra, x86Target.calleeSaved);
    // A frame of the saved registers alone needs no frame pointer: %rsp
    // reaches what the caller passed on the stack past them.
    int saved = ra.usedCalleeSaved.size();
    bool slots = !ra.frameBlockOffsets.empty();
    for (auto& [v, loc] : ra.regMap)
        if ((loc.isStack() && !loc.inPlace() && loc.stackOffset < 0) || loc.homeOffset < 0) slots = true;
    if (release && frame.hasFramePointer && !usesX87(func) && !slots) {
        frame.hasFramePointer = false;
        frame.reserved = saved * 8 + (saved % 2 ? 0 : 8);
        frame.pushed = true;
    }
    if (quickExitFrameless) {
        frame.built = false;
        return;
    }
    emitFrameBuild(ra);
}

void PlnX86CodeGen::emitFrameBuild(const RegAllocResult& ra)
{
    int saved = ra.usedCalleeSaved.size();
    if (frame.pushed) {
        for (PhysReg r : ra.usedCalleeSaved)
            out << "\tpushq " << x86RegName(r) << "\n";
        if (frame.reserved > saved * 8)
            out << "\tsubq $" << frame.reserved - saved * 8 << ", %rsp\n";
        return;
    }
    if (frame.hasFramePointer) {
        out << "\tpushq %rbp\n";
        out << "\tmovq %rsp, %rbp\n";
        if (ra.frameSize > 0)
            out << "\tsubq $" << ra.frameSize << ", %rsp\n";
    } else if (ra.frameSize + 8 <= 128) {
        frame.redZone = ra.frameSize + 8;
    } else {
        // The frame starts 8 below %rsp, where a frame pointer would be pushed.
        frame.reserved = ra.frameSize + 8;
        out << "\tsubq $" << frame.reserved << ", %rsp\n";
    }
    // Save callee-saved registers into reserved frame slots (top of frame)
    for (int i = 0; i < (int)ra.usedCalleeSaved.size(); i++)
        out << "\tmovq " << x86RegName(ra.usedCalleeSaved[i]) << ", " << frame.slot(-(i + 1) * 8) << "\n";
}

void PlnX86CodeGen::emitInstrLeaLabel(const LeaLabel& i, const RegMap& rm)
{
    if (!rm.count(i.dst)) return;  // dead: result never used
    const PhysLoc& loc = rm.at(i.dst);
    if (!loc.isStack()) {
        emitLeaLabel(sizedRegName(loc.reg, loc.type), i.label);
    } else {
        // Spilled dst: load address into scratch %rax then store to stack.
        out << "\tleaq " << i.label << "(%rip), %rax\n";
        out << "\tmovq %rax, " << srcOperand(loc) << "\n";
    }
}

void PlnX86CodeGen::emitInstrLoadGotAddr(const LoadGotAddr& i, const RegMap& rm)
{
    if (!rm.count(i.dst)) return;  // LCOV_EXCL_BR_LINE -- dead: result never used
    const PhysLoc& loc = rm.at(i.dst);
    string src = i.label + "@GOTPCREL(%rip)";
    if (!loc.isStack()) {
        out << "\tmovq " << src << ", " << sizedRegName(loc.reg, VRegType::Ptr64) << "\n";
    } else {
        out << "\tmovq " << src << ", %rax\n";
        out << "\tmovq %rax, " << srcOperand(loc) << "\n";
    }
}

void PlnX86CodeGen::emitInstrMovImm(const MovImm& i, const RegMap& rm)
{
    if (!rm.count(i.dst)) return;  // dead: result never used
    const PhysLoc& loc = rm.at(i.dst);
    if (loc.inPlace()) return;  // its readers take the immediate
    string dst = loc.isStack() ? srcOperand(loc) : sizedRegName(loc.reg, i.type);
    emitMovImm(dst, loc.isStack(), i.type, i.value);
}

void PlnX86CodeGen::emitInstrInitVar(const InitVar& i, const RegMap& rm)
{
    if (!rm.count(i.dst)) return;  // dead: never read
    const PhysLoc& loc = rm.at(i.dst);
    if (loc.inPlace()) return;  // its readers take the immediate
    string dst = loc.isStack() ? srcOperand(loc) : sizedRegName(loc.reg, i.type);
    emitMovImm(dst, loc.isStack(), i.type, i.imm);
}

void PlnX86CodeGen::emitInstrInitVarF(const InitVarF& i, const RegMap& rm)
{
    const PhysLoc& loc = rm.at(i.dst);
    if (loc.inPlace()) return;  // its readers read the label
    const char* mov = movInstrForType(i.type);
    if (loc.isStack()) {
        out << "\t" << mov << " " << i.label << "(%rip), %xmm8\n";
        out << "\t" << mov << " %xmm8, " << frame.slot(loc.stackOffset) << "\n";
    } else {
        out << "\t" << mov << " " << i.label << "(%rip), " << x86RegName(loc.reg) << "\n";
    }
}

void PlnX86CodeGen::emitInstrCondJmp(const CondJmp& cj, const RegMap& rm)
{
    // Test exactly the value's width: bits above a sub-32-bit value are not
    // guaranteed clean (a caller passes a uint8 argument with movb), and an
    // int64 may be nonzero only above bit 31.
    const PhysLoc& loc = rm.at(cj.cond);
    const char* sfx = widthSuffix(intWidth(loc.type));
    string cond = srcOperand(loc);
    if (loc.isStack())
        out << "\tcmp" << sfx << " $0, " << cond << "\n";
    else
        out << "\ttest" << sfx << " " << cond << ", " << cond << "\n";
    out << (cj.jumpIfZero ? "\tje " : "\tjne ") << cj.label << "\n";
}

void PlnX86CodeGen::emitInstrMov(const Mov& mv, const RegMap& rm)
{
    // Copy src into dst (variable's canonical stack slot or register).
    if (!rm.count(mv.dst) || !rm.count(mv.src)) return;
    const PhysLoc& dst_loc = rm.at(mv.dst);
    const PhysLoc& src_loc = rm.at(mv.src);
    string s = srcOperand(src_loc);
    string d = srcOperand(dst_loc);
    if (s == d) return;  // same location: no-op
    if (!dst_loc.isStack()) {
        string dst_reg = sizedRegName(dst_loc.reg, mv.type);
        out << "\t" << movInstr(mv.type, s, dst_reg) << " " << s << ", " << dst_reg << "\n";
    } else if (!src_loc.isStack() || src_loc.isImm) {
        out << "\t" << movInstrForType(mv.type) << " " << s << ", " << d << "\n";
    } else {
        // Both on stack: route through scratch register.
        string scratch = movedViaXmm(mv.type) ? "%xmm8" : sizedRegName("%rax", mv.type);
        out << "\t" << movInstrForType(mv.type) << " " << s << ", " << scratch << "\n";
        out << "\t" << movInstrForType(mv.type) << " " << scratch << ", " << d << "\n";
    }
}

void PlnX86CodeGen::emitSection(const string& name)
{
    out << "\t.section " << name << "\n";
}

void PlnX86CodeGen::emitSectionOf(const string& kind, const string& label)
{
    const char* flags = kind == ".text" ? ",\"ax\",@progbits"
                      : kind == ".rodata" ? ",\"a\",@progbits"
                      : kind == ".bss" ? ",\"aw\",@nobits" : ",\"aw\",@progbits";
    out << "\t.section " << kind << "." << label << flags << "\n";
}

void PlnX86CodeGen::emitGlobal(const string& name)
{
    out << "\t.globl " << name << "\n";
}

void PlnX86CodeGen::emitLabel(const string& name)
{
    out << name << ":\n";
}

// The values are literal texts, which as encodes; a flo80 takes 16 bytes.
void PlnX86CodeGen::emitStaticData(const StaticBlock& b)
{
    const char* dir;
    switch (b.dataType) {
        case VRegType::Int8:  case VRegType::Uint8:  dir = ".byte";  break;
        case VRegType::Int16: case VRegType::Uint16: dir = ".short"; break;
        case VRegType::Int32: case VRegType::Uint32: dir = ".long";  break;
        case VRegType::Float32: dir = ".float";  break;
        case VRegType::Float64: dir = ".double"; break;
        case VRegType::Float80:
            for (auto& v : b.data) out << "\t.tfloat " << v << "\n\t.zero 6\n";
            return;
        default: dir = ".quad"; break;
    }
    const size_t perLine = 16;
    for (size_t i = 0; i < b.data.size(); i += perLine) {
        out << "\t" << dir << " ";
        for (size_t k = i; k < std::min(i + perLine, b.data.size()); k++)
            out << (k > i ? ", " : "") << b.data[k];
        out << "\n";
    }
}

void PlnX86CodeGen::emitStringLiteral(const string& label, const string& value)
{
    out << label << ":\n";
    out << "\t.string \"";
    // as reads every hex digit after \x, so other bytes go out as three-digit octal escapes.
    for (char ch : strLitBytes(value)) {
        unsigned char c = ch;
        switch (c) {
            case '\n': out << "\\n"; break;
            case '\t': out << "\\t"; break;
            case '"':  out << "\\\""; break;
            case '\\': out << "\\\\"; break;
            default:
                if (c >= 0x20 && c < 0x7F) out << ch;
                else out << '\\' << char('0' + (c >> 6)) << char('0' + ((c >> 3) & 7)) << char('0' + (c & 7));
        }
    }
    out << "\"\n";
}

// ELF/System V target glue that a C program's crt startup objects would supply.
// Palan owns its own program entry -- the entry object holds the _start
// emitted here and the build manager links `ld <objs> -lc` with no
// crt1.o/crti.o/crtbegin.o -- so it must supply these itself. A non-ELF backend
// must not inherit these methods; see the ticket for the deferred VProg-level
// VGlobal promotion if a second backend or a second compiler-emitted global
// ever appears.
void PlnX86CodeGen::emitEntry(const vector<string>& symbols)
{
    // The kernel enters _start with %rsp 16-byte aligned and argc, argv[0..]
    // on the stack, so a plain call keeps the callee's alignment standard.
    emitSection(".text");
    emitGlobal("_start");
    emitLabel("_start");
    for (auto& symbol : symbols) {
        out << "\tmovq (%rsp), %rdi\n";
        out << "\tleaq 8(%rsp), %rsi\n";
        out << "\tcall " << symbol << "\n";
    }
    out << "\tmovl $0, %edi\n";
    out << "\tcall exit\n";

    // Mirrors crtbegin.o's definition for an executable (gcc crtstuff.c's
    // `void *__dso_handle = 0;`): GLOBAL, HIDDEN, 8-byte aligned, in .data, and
    // with no .size directive -- crtbegin's own symbol has size 0. glibc's
    // atexit forwards to __cxa_atexit(func, arg, __dso_handle) from
    // libc_nonshared.a, whose hidden reference has nothing to bind to
    // otherwise. Emitted whether or not this program calls atexit: the compiler
    // models no "which libc symbols will this link pull in" fact, and
    // at_quick_exit/pthread_atfork reference it too, so a use-site gate would
    // grow into a whitelist of C function names.
    emitSection(".data");
    emitGlobal("__dso_handle");
    out << "\t.hidden __dso_handle\n";
    out << "\t.type __dso_handle, @object\n";
    out << "\t.align 8\n";
    emitLabel("__dso_handle");
    out << "\t.quad 0\n";

    emitNoteGnuStack();
}

// Every object, the entry one or not: ld takes the union of its inputs, so a
// single note-less object marks the whole output's stack executable -- and since
// binutils 2.39 also warns on stderr. Without it, a program linking
// libc_nonshared.a gets PT_GNU_STACK RWE, and one that does not gets no
// PT_GNU_STACK at all (kernel default: READ_IMPLIES_EXEC).
void PlnX86CodeGen::emitNoteGnuStack()
{
    out << "\t.section .note.GNU-stack,\"\",@progbits\n";
}

void PlnX86CodeGen::emitLeaLabel(const string& reg, const string& label)
{
    out << "\tleaq " << label << "(%rip), " << reg << "\n";
}

void PlnX86CodeGen::emitMovImm(const string& dst, bool dst_is_mem, VRegType type, long long value)
{
    // mov to memory only takes a sign-extended imm32; a wider 64-bit value
    // must be materialized in a register first.
    if (intWidth(type) == 8 && (value < INT32_MIN || value > INT32_MAX)) {
        if (!dst_is_mem) {
            out << "\tmovabsq $" << value << ", " << dst << "\n";
            return;
        }
        out << "\tmovabsq $" << value << ", %r11\n";
        out << "\tmovq %r11, " << dst << "\n";
        return;
    }
    out << "\t" << movInstrForType(type) << " $" << value << ", " << dst << "\n";
}

