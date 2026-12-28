/// The x86-64 target description.
///
/// @file PlnX86Target.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <string>
#include "PlnTarget.h"

enum X86Reg : PhysReg {
    RAX, RCX, RDX, RBX, RSP, RBP, RSI, RDI, R8, R9, R10, R11, R12, R13, R14, R15,
    XMM0, XMM1, XMM2, XMM3, XMM4, XMM5, XMM6, XMM7,
    XMM8, XMM9, XMM10, XMM11, XMM12, XMM13, XMM14, XMM15,
};

// The register's 64-bit name, e.g. "%rax".
const std::string& x86RegName(PhysReg reg);

vector<PhysReg> x86Clobbers(const VInstr& instr);
vector<PhysReg> x86RetRegs(const vector<VRegType>& types, bool sysv);

// For every x86-64, and for a level of --cpu (PlnCpu.h).
extern const PlnTarget x86Target;
const PlnTarget& x86TargetFor(const std::string& cpu);
