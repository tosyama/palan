# Optimizations of Palan

What the toolchain does to make a program faster or smaller, when each step applies, and why.
The stages themselves, the target description and the calling convention are in
[SpecAndDesign.md](SpecAndDesign.md) 3.5.

## 1. Overview

Almost all of it is in palan-codegen, between the intermediate representation (VProg) and assembly:

```
sa.json → VProg → inlining → transforms → register allocation → instruction selection → .s
```

- **VProg generation** already avoids some work ([2](#2-vprog-generation)).
- **Inlining** replaces calls with the callees' bodies ([3](#3-inlining)).
- **Transforms** rewrite one function at a time, in a fixed order ([4](#4-transforms)).
- **Register allocation** decides where each value lives ([5](#5-register-allocation)).
- **Instruction selection and alignment** pick instruction forms and place the code
  ([6](#6-instruction-selection-and-code-alignment)).

palan-sa does one of its own: a struct literal lent to a call, and a struct a multi-value store
holds, are built in the frame, not on the heap.

**Debug and release.** Most optimizations are done in both. Only in a release build:

| Only in a release build | Why not in a debug build |
|---|---|
| Inlining | gdb keeps every function, and a build reads no other module |
| `hoistInvariants`, `carryStoredElements`, a loop's stack values in free registers (5.1) | in a large function the values kept across loops crowd the registers, and allocation is often done twice: longer builds |
| `splitPackLoops`, `unrollLoops`, `deferMaskSearch` | larger code |
| `mergeCopies` | the copies come mostly from inlining |
| `deferFrame` | gdb walks the frame pointers; a frame not built yet would hide the caller |
| No frame pointer where the frame holds only saved registers (4.7) | the same |
| Alignment to the cache line (16 bytes in a debug build) | larger code |

What is done follows from the code alone, with no written request and no profile. What was tried or
counted and gained nothing is in [7](#7-not-taken).

**Measurements.** A time such as "editdist: 1.16 s to 0.82 s" is one benchmark of bench.pa (a port
of MariuzM/bench's C program) before and after that change. The changes were made one after
another, so numbers of different sections do not compare.

## 2. VProg generation

- An element at a literal index is at a constant offset.
- A signed index narrower than 64 bits, or an unsigned one narrower than 32, is widened by a
  conversion of its own, so a repeated or invariant widening is shared or hoisted like any other
  computation.
- A `uint32` is an index as it is: a register holds a `uint32` zero-extended, so widening one in
  place takes no instruction. x86's 32-bit writes clear the upper half. Where that is not certain it
  is made so: a parameter at entry, when an index or a widening reads it (a C caller leaves the
  upper half undefined), and a C function's value by a 32-bit move out of its return register.
- An `int32` known not to be negative is an index as it is too (`useNonNegIndexes`): it is made
  only of constants at least 0, copies of such values and sums of them, so its register holds it
  zero-extended. A sum is taken not to wrap, as in 4.3. life: 1.83 s to 1.69 s; sha256: 0.62 s to
  0.58 s.
- A shift by a literal count, and a multiplication by a literal power of two, are a shift by an
  immediate.
- A rotation is an operation of its own (`rol`/`ror` on x86; a target without one would expand it to
  two shifts and an or in a transform).
- A while loop is entered at its test, which follows the body, so an iteration takes one jump. It is
  entered at its body when palan-sa has already tested the condition (`enter-at-body`).

## 3. Inlining

*Release builds only. `PlnVInline.cpp`.*

A call to a Palan function is replaced by a copy of the callee's VProg, before the transforms.
Registers and labels are renamed, parameters are bound to the arguments, each return becomes moves
and a jump, and the callee's frame blocks join the caller's. The callee's entry goes on from the
call, and what follows the call from a return ending the callee, so a body without branches stays
in the caller's basic block, where the stores of its result reach the loads.

### Which calls are expanded

| Function | Expanded |
|---|---|
| Recursive, directly or through others | never |
| With a frame block sized at run time | never |
| In another module, naming what that module does not export | never |
| At most 20 virtual instructions | at every call; from what runs once, only in a loop |
| Called once in its module | there, whatever its size; from what runs once, only in a loop |
| Neither exported nor address-taken, called once in its module | there in any case, and not emitted: the code does not grow |

- The size is measured after expanding what the function calls (bottom-up in the call graph) and
  after the transforms that follow. Copies are not counted: a struct returned through a frame block
  goes there, and a copy mostly goes in allocation.
- What runs once is a module's top level, and a function only that calls, once. It holds the
  module's tests: expanding there everywhere grew std and the samples' code by a third, in loops
  only by 0.5% (raster: 1.72 s to 1.40 s).
- Not taken: a limit of 40, which took an HTTP request of 37 bytes from 76 ns to 70, one of 587 bytes
  nowhere, and made std 9% larger.
- An exported function stays beside its one copy, as another module may call it; the linker drops it from a
  program where none does.
- A literal the callee names is copied with its body.
- Every return of a function that returns a value has one, also the end of the function no path
  reaches, so an expanded call's result is always set.

### Functions of other modules

- **Source modules.** The build manager gives codegen the sa.json of every source module the imports
  reach (`--inline-from <module>=<path>`). Codegen opens one only when a call reaches it, and
  expands its VProg as its own compilation does before choosing, so what a function calls in its
  module counts. Of modules importing each other, one being opened is not at hand. The object
  depends on those sa.json (SpecAndDesign 5.1).
- **Libraries.** A release build's codegen also writes the part of sa.json its candidates need: them,
  what they call in the module, and the literals these name (`--inline-out`). `--lib` ships it per
  module in `<identity>.inline/<module>.json`, given to the library's users as a source module's
  sa.json is.

## 4. Transforms

`transformFunc` (`PlnVTransform.cpp`) runs these in this order. A transform relies on the shapes the
earlier ones leave, so the order matters.

| # | Transform | What it does | Build | File |
|---|---|---|---|---|
| 1 | `dropUnreachableBlocks` | drops code nothing reaches | both | PlnVTransform |
| 2 | `splitPackLoops` | a loop over packs goes over the whole ones first, their count a constant | release | PlnVPack |
| 3 | `unrollLoops` | a loop of a few iterations is a copy of its body for each | release | PlnVUnroll |
| 4 | `expandMathCalls` | `fabs`, `sqrt` become instructions | both | PlnVTransform |
| 5 | `expandCopies` | a small copy becomes loads and stores | both | PlnVTransform |
| 6 | `foldAddrOffsets` | adds constant offsets of addresses together | both | PlnVTransform |
| 7 | `forwardFrameStores` | a value stored to the frame goes straight to its load | both | PlnVTransform |
| 8 | `foldConstants` | computes what constants alone decide | both | PlnVTransform |
| 9 | `expandConstDivs` | a division by a constant becomes a multiplication or shifts | both | PlnVDivide |
| 10 | `foldIndexOffsets` | the constant in `a[j - 1]` goes into the displacement | both | PlnVIndex |
| 11 | `threadJumps` | skips a test whose outcome is known on the way | both | PlnVBranch |
| 12 | `removeDeadDefs` | drops values nothing reads | both | PlnVTransform |
| 13 | `hoistInvariants` | computes before a loop what the loop does not change | release | PlnVTransform, PlnVIndex |
| 14 | `carryStoredElements` | keeps an element stored for the next iteration in a register | release | PlnVIndex |
| 15 | `eliminateCommonExprs` | does a repeated computation once | both | PlnVTransform |
| 16 | `narrowCompares` | compares without widening first | both | PlnVTransform |
| 17 | `fuseCmpJmps` | joins a comparison and the jump on it | both | PlnVBranch |
| 18 | `selectMoves` | an if that only picks a value becomes a conditional move | both | PlnVBranch |
| 19 | `straightenJumps` | removes jumps to jumps and to the next block | both | PlnVBranch |
| 20 | `duplicateLoopTails` | copies a loop's test into the branch that jumped to it | both | PlnVBranch |
| 21 | `deferMaskSearch` | takes the place in a mask only where one is found | release | PlnVPack |
| 22 | `mergeCopies` | variables copied to each other and never live together become one | release | PlnVCopy |
| 23 | `fuseMaskNots` | a mask and the opposite of another take one instruction, not two | both | PlnVPack |
| 24 | `fuseMemUpdates` | load, change and store become one update in memory | both | PlnVTransform |
| 25 | `rematFrameAddrs` | recomputes frame addresses instead of keeping them | both | PlnVTransform |
| 26 | `deferFrame` | a quick return runs before the frame is built | release | PlnVTransform |

Assembly in the examples is what a release build gives, shortened.

### 4.1 Calls that become instructions

**Math functions** (`expandMathCalls`). C reserves these names for the standard library.

- `fabsf` and `fabs` become an absolute value.
- `sqrtf` and `sqrt` become a square root, with an out-of-line call on NaN, so `errno` is set as C
  sets it.
- `fmaxf` and `fminf` stay calls: the target's max and min treat NaN and -0 differently.

**Copies** (`expandCopies`). A `memcpy` of a constant size up to 256 bytes becomes loads and stores,
16-byte ones first, as gcc -O1 does.

### 4.2 Constants and arithmetic

**Folding** (`foldConstants`). An integer computed from constants alone is a constant; an expanded
call's literal argument, bound to its parameter, counts as one. A shift by a constant count shifts by an
immediate, an element at a constant index is at a constant offset, `0 - x` is a negation, two
constants are compared, and a branch on a constant (`while true`) goes one way.

**Doubling** (`addForDoubling`). A float multiplied by the constant 2.0 is added to itself, which
gives the same result, rounding, infinities, NaNs and -0.0 included, and takes 3 cycles instead of 5
on the chain a loop carries: mandelbrot's `2.0 * x * y`, 0.74 s to 0.71 s.

**Division and remainder by a constant** (`expandConstDivs`). Shifts for a power of two, else a
multiplication by the divisor's scaled reciprocal and shifts, exact for every dividend
(Granlund–Montgomery, as gcc does). The remainder is `x - (x / d) * d`. At 64 bits it takes a
high-half multiplication.

```
x / 10  (uint32)        movabsq $3435973837, %rsi
                        imulq   %rsi, %rdi
                        shrq    $35, %rdi
```

- Not for a divisor of 0 or -1: the division stays, to trap where one by an unknown does.
- inputlat: 2.53 s to 2.18 s.

**Division and remainder of values at least 0** (`useUnsignedDivs`, before the above). A signed one
whose operands are both known to be at least 0 is done unsigned: the result is the same, and x86's
`div` takes fewer cycles than `idiv`. What a value lies in is found from constants, a widening of an
unsigned type, `&` with a value at least 0, and `+` and `-` that cannot wrap; a variable lies in
what the definitions reaching where it is read do. A count loop's step gives its range (SASpec
`for-count`): its index does not wrap, which the loop's `!=` test would not show. ptrchase's
`% (i + 1)`, `i` counting down to 1: 1.73 s to 1.48 s.

### 4.3 Element addresses

**Constant offsets** (`foldAddrOffsets`, `foldIndexOffsets`). A constant offset from a pointer made
once goes into its loads, stores and addresses. A constant added to an index goes into the
element's displacement: `a[j - 1]` of an `int32` array is `-4(a, j, 4)`.

- **Assumption**: an index computed in a signed type narrower than 64 bits is taken to stay in that
  type's range. `a[j - 1]` reads the element before `a[j]` even when `j - 1` would wrap, which
  differs only for an index outside the array or arrays of more than 2^31 elements (as gcc takes
  signed overflow to be undefined). An `int32` index made of sums of values at least 0 is
  likewise taken not to wrap to a negative value (section 2).
- An unsigned index narrower than 64 bits keeps its arithmetic, as its wrapping is defined.

**The part a loop does not change** is made into a base before the loop: see 4.4.

Together: life 3.07 s to 1.91 s, matmul 0.19 s to 0.12 s, sha256 0.73 s to 0.65 s. raster went from
1.16 s to 1.30 s with 19% fewer instructions: it exposed a conversion's wait, removed since (6.1).

### 4.4 Loops

**Loop invariants** (`hoistInvariants`). A computation a loop repeats with operands the loop does not
change, or a constant, is done once before it. So is the part of an element's address made from
such an index:

```
for int64 j < n {               imulq %rdx, %rsi              # i * n, before the loop
	r + c[i * n + j] -> r;      leaq  (%rdi, %rsi, 4), %rbx   # c + i * n
}                               ...
                                addl  (%rbx, %r9, 4), %r8d    # in the loop
```

- Not a division, which may trap on a path the loop never takes.
- Not a load (section 7), nor a float constant, which is one and would keep a register through the
  loop. One that is only made a pack of goes with the pack: `s * 1.5 + 0.5` on 4096 `flo32` 1404 ns to 779.
- The address is split only when nothing else reads the index, which would keep both across the
  loop.
- Release only: doing it in a debug build took bench.pa's codegen from 0.08 s to 0.10 s.

**An element carried to the next iteration** (`carryStoredElements`). In
`cur[j - 1] + ... -> cur[j]`, an iteration loads what the one before stored, and waits for the store
to be forwarded. The value is kept in a register instead, and loaded from memory only once, before
the loop:

```
for int64 j = 1 < n {               movl -4(%rdi, %r9, 4), %ecx    # s[0], before the loop
	s[j - 1] * 3 -> s[j];           .body:
}                                       ...
                                        movl %r9d, (%rdi, %r8, 4)  # s[j]
                                        movl %r9d, %ecx            # for the next iteration
```

It applies when all of these hold:

- The loop has no inner loop and calls nothing, and this store is its only one.
- Every iteration runs the load and then the store.
- The loop cannot be left (`break`, `return`) before the load. The first iteration might not have
  read the element, which may not exist.
- The array's base does not change in the loop.
- The index is `j`, or `j` widened from a signed integer, plus a constant; `j` is stepped by a
  constant once an iteration, and the load's element is the one the previous iteration stored.

editdist: 1.16 s to 0.82 s. bench.pa's release codegen went from 0.16 s to 0.17 s.

**The loop's tail** (`duplicateLoopTails`). An if/else at the end of a loop body leaves one branch
jumping to the loop's test, which then jumps back: two jumps an iteration. That branch gets its own
copy of the tail (at most four instructions falling to the conditional jump back) and a jump to
what follows the loop, as gcc's tail duplication does. The jump a loop is entered with is
treated alike. A loop then has a back edge for each copy. collatz: 1.30 s to 0.96 s.

A loop with another inside, entered this way with its head right after, is left on the opposite
condition instead and fallen into, one jump, with little padding (6.2). fib, whose expanded recursion
is loops in loops: 2.06 s to 1.82 s (gcc -O2 1.94 s). An innermost loop keeps the two jumps and its alignment:
entered with one jump and little padding too, fib took 1.65 s, but collatz lost 5% and sha256 3%.

**Whole packs** (`splitPackLoops`). Only the last pack of a `pack for` can be short, yet each iteration
of the one loop computes its count and limits it to that of a whole pack, 16 bytes'. A copy of the loop placed before it
goes on while a whole pack is left; there `len(s)` is a constant, which the later transforms and the
emitter use, and the loop as it was takes what is left. Keeping a variable's values for the elements a
pack lacks (`PackKeep`) is a copy there, so a sum is one load and one addition.

- For a body of at most 40 virtual instructions. With one search in it the loop takes 25% less time, with four 8%,
  and with eight (about 60) nothing is gained.
- The code grows by the copy: 1,287 to 1,669 bytes for the three loops of the HTTP parser's scans.

**Short loops** (`unrollLoops`). A loop that runs a constant number of times, 8 at most, is a copy of its
body for each, in which its variable is a constant:

```
$[3]uint8 name = ['a', 'b', 'c'];       cmpb $97, (%rdi)
for copy c, i in name {                 jne  .no
	if s[i] != c { return false; }      cmpb $98, 1(%rdi)
}                                       ...
```

- The variable's values are found by running its step and the loop's test from the constant it starts at,
  so a `while` that counts is one too, as long as only the loop reads the variable.
- The body has no loop, calls nothing, and is at most 128 virtual instructions for all its copies
  together, those becoming constants not counted.
- Most of the gain is from elements at constant places: a frame array of constants only the loop read is then
  not built (4.5). Without that, reading the seven characters of `HTTP/1.` gained nothing.
- Status line of an HTTP response: 51 ns to 46 ns; a response of 38 bytes: 74 ns to 67 ns; a request of
  37 bytes: 76 ns to 73 ns; nbody: 1.15 s to 1.12 s. bench.pa's code grows by 1%, std's by nothing.

**A mask's place** (`deferMaskSearch`). `n = firstPos(m); if n < len(s) { ... }` on a whole pack first
tests whether any byte of the mask is set, and computes `n` only inside the `if`, when nothing else
reads it.

HTTP requests of 587 bytes: 393 ns to 354 ns with the first, 346 ns with both; of 3427 bytes: 905,
766 and 695 ns.

**A mask and the opposite of another** (`fuseMaskNots`). The processor compares packs for equality and
for one of the orders, so `!=` flips every bit of a mask, as `!` does. In `x != 0 && m`, `pandn` takes
the bits out of `m` without the flip. Life in packs: 146 ms to 131 ms.

### 4.5 Repeated and unneeded work

**Common expressions** (`eliminateCommonExprs`). A computation a basic block repeats with the same
operands is done once. So is one a later block repeats that is only reached from the block that did it, as
a loop's body from its test: `while x * x + y * y <= 4.0` leaves `x * x` to the body, while `x` is
unchanged. gcc does so from -O1. Not where paths join (7.2), nor the widening of an integer: an index does without
one only in its own block, and sha256 lost 7%.

- mandelbrot: 0.72 s to 0.67 s, gcc -O2's time, together with the resting register of 5.3; either alone gained
  1 to 2%. The other 23 programs of the benchmark took the same time.

**Dead values** (`removeDeadDefs`, `dropUnreachableBlocks`). A copy, a packing, a setting to a
constant or a computation that no path reads afterwards is dropped, a division aside, which may
trap. A variable's initialization stays as its declaration, which places its home. A block no
path reaches is dropped too: what follows a return, or a branch a constant decides.

**Copies** (`mergeCopies`). Integer variables one of which is copied to the other become one, unless
both are live somewhere holding different values. `f(buf, pos) -> pos`, expanded, else has a variable for
the argument, for the parameter `f` changes, and for its result: more than there are registers,
so a loop took `pos` through memory at each step. A constant is left alone, as an operand in place, and
so is a parameter on the caller's stack, whose place the other would get. Two definitions are
not joined, only a definition and updates, as a variable has.

- HTTP requests of 587 bytes: inlining more gained nothing without it (334 ns to 342 ns), and 334 ns to
  289 ns together with it and `threadJumps`.

**Frame blocks** (`forwardFrameStores`, `rematFrameAddrs`). A frame block holds a struct or an array
built in the frame.

- When its address does not escape, a stored value goes straight to a later load of the same place in the
  basic block, and a constant also to one in a block reached only from there. Two floats stored
  packed, as a struct's eightbyte, reach loads of each half.
- A block nothing loads from is not built.
- The address of a remaining block is recomputed before each use rather than kept across calls,
  and a load or store names the frame directly, an element's too (`-3032(%rbp, %rsi, 4)`): many
  arrays in the frame would take a register, or a slot to reload from, each.

**Updates in memory** (`fuseMemUpdates`). An integer loaded, changed and stored back to the same place,
with nothing writing memory between, is changed in memory. The change is an addition, a subtraction
from it, or a bit operation.

```
a[i] + d -> a[i];       addq %rdx, (%rdi, %rsi, 8)
```

### 4.6 Branches

**Comparisons** (`narrowCompares`, `fuseCmpJmps`). A comparison read only by the next conditional jump
becomes compare-and-jump, and one of `x & y` with 0 a test of `x` by `y`. An integer widened only to be
compared with a constant its narrow type holds is compared narrow.

**Conditional moves** (`selectMoves`). An if on an integer comparison whose sides only compute and move
integer values into variables becomes conditional moves, as a branch on data it cannot predict costs
more. The computation goes before the comparison, so it may not read memory, divide or call, its values
are read on its side alone, and a side has a few instructions at most. An if with one side may move
into several variables, one the comparison reads only last; with both sides, they move into the same
one, which the side that goes second computes nothing from.

```
a -> m;                         movl  %edi, %r8d
if b > a { b -> m; }            cmpl  %edi, %esi
                                cmovg %esi, %r8d
```

- editdist: 2.32 s to 1.66 s. life, whose such branch is almost never taken: 3.64 s to 3.73 s.
- With a side that computes: inputlat, which counts events that come at random, 1.96 s to 1.86 s.
- Which of the two a branch is needs run-time weights, which the rules do not take.

**Jumps** (`threadJumps`, `straightenJumps`).

- A way to a conditional jump on values known on the way goes on to where that one leads: an
  unconditional jump, a conditional one, or falling into it. The copies, integer comparisons and
  updates of variables before the conditional jump are followed too. A value is known when set in the same basic
  block, or in those it is reached only by falling from. An expanded `bool` function used as a
  condition so branches itself, and a caller's `if pos < 0` is not run after `return BAD`.
- A jump to a block that only jumps goes where that one does.
- A conditional jump over such a block goes there itself, with its condition negated.
- A jump to the next block is dropped.

### 4.7 Frames

**A quick return** (`deferFrame`, release only). A function whose entry branches to a return that calls
nothing builds its frame on the other path, which copies the parameters it reads where it starts.
The entry and the return run before the frame when they use no callee-saved register and no slot.
fib: 6.76 s to 5.30 s.

**Saved registers alone** (release only). A function whose frame holds nothing but the callee-saved
registers builds no frame pointer and pushes and pops them, as gcc does: a `movq` to and from the
frame per register, with `leave`, costs more at each call. fib: 2.27 s to 2.00 s. Where a value is
also kept in the frame, the frame pointer and the `movq` stay: pushing after the frame pointer made
nqueens' search 0.40 s to 0.42 s, and addressing the frame from %rsp instead gained nothing (0.41 s).

## 5. Register allocation

*`PlnRegAlloc.cpp`, per function, on the live ranges.*

Each instruction declares the registers it clobbers, from the target's table. A value takes a
register only if nothing in its live range clobbers it: the one check every placement uses.

### 5.1 Integers

1. A caller-saved register, if one is free and not clobbered. Not rax, the emitter's scratch, nor rdx,
   a C call's second return register, except as below.
2. Else a callee-saved one, which costs a save and a restore.
3. When none is free, the values accessed most per instruction of their live range keep registers
   of either kind, and the rest take stack slots.

- An access counts 10 times as much for each loop around it.
- Dividing by the range's length keeps a value a loop never reads from holding a register through it
  (life: 6.7 s to 3.7 s), and one living long from keeping a register from the short values of a loop
  it is read little in (sha256: 2.33 s to 0.89 s).
- An argument is not bound to its register beforehand: it would hold it from its definition to the
  call, through loops never reading it.
- A parameter moved off its register at entry goes to a callee-saved one, as those moves are not
  ordered.
- A local whose address is taken stays on the stack.

**Free registers in a loop** (release only, `PlnRegReload.cpp`). An integer that went to the stack, as
an array's address used all through a function does, would be loaded in each iteration of a loop
using it. After the allocation, the loop gets it in a register no value holds and no instruction
overwrites from before the loop to its end:

- It is loaded once before the loop. If the loop writes it, it is stored where the loop is left,
  unless it is not read after that.
- A written value stays on the stack when a block reading it is reached both from the loop and from
  elsewhere, where a store would have no place.
- A value on the stack that is only moved into it is computed in its register, on the conditions of
  Variables in 5.3, so `i + 1 -> i` does not go through the stack. Only the value right before the
  move: one before that, which shared the variable's register until the variable went to the stack
  and went there with it, has by then been kept in a register of its own, costing a move.
- The registers go first where a value is used most: each use counts 10 times as much for each loop
  around it, and twice for a value the loop hands to its next iteration, which waits there for the
  store it loads from. So a position an outer loop advances may come before an address an inner one
  only reads. In lz written with `pack for`, 1.37 s to 1.26 s; counting it 4 times cost sha256 4%.
- No other value loses its register, and a callee-saved register is used only if the function saves it
  already: saving one more for this gained no time.

lz: 3.51 s to 3.22 s, inputlat: 2.06 s to 1.98 s.

### 5.2 Floats

- A float takes xmm0-xmm7 where not clobbered.
- Else one of xmm10-xmm15 (xmm8 and xmm9 are scratch), with a home slot stored after each write and
  reloaded after each call, only when estimated cheaper than the stack.
- When none is free, the values accessed most per instruction of their live range keep registers of
  either kind, as with integers (5.1), packs included. The most in all kept them before, and those
  in xmm0-xmm7 were never moved out: values the inner loop did not read held registers through it,
  and its own went to the stack. raster with its pixels in packs: 747 ms to 670 ms; the scalar
  benchmarks did not change.
- A `flo80` always takes a 16-byte slot.

### 5.3 Moves that go away

- **Preferred registers.** A value prefers the register a move to or from it would use: the one a call
  returns it in, an operand's it may share, or the argument register a call takes it in (rdx
  included).
- **Variables.** A value moved into a variable and read by nothing else takes the variable's register
  when the variable is not read from the value's definition to the move, so `i + 1 -> i` adds in place. A
  parameter's register too. So does a value read only by the next step towards it, as an operand that
  step may share, so `(g + d2 / g) * 0.5 -> g` adds and multiplies in g's register. A float does so
  unless a call lies between, which would leave the register to the variable's reload. A
  register-to-register move takes a cycle on the chain a loop carries: nbody took 1.26 s to 1.18 s.
- **Resting registers.** A live range is one interval, so a float written at a loop's end and read last at
  its start holds its register in between. A value computed from it by the last read takes the
  register, and so does the next one computed from that, if they end before the float is written, in the same
  block. Integers do not: it saved 15 moves in the benchmark's 24 programs and no time.
- **Call results.** A call's integer value that only the arithmetic right after it reads is read there
  from its return register (`addq %rax, %r12`), which the emitter reads before it uses that register
  as its scratch.
- **Returns.** A return does not count as overwriting the registers it returns in for values whose range
  spans it: it reads its own first, and nothing after it reads the others.

### 5.4 Values that take no register

- A value loaded and read only by the next instruction is read in place, from memory. When its pointer
  goes to the stack anyway and is not kept in a register over its loop (5.1), the function is allocated
  again without that fold. Deciding this only after the loop gets its registers keeps sha256's byte
  loads, which an extension reads, as one `movzbl` each: 0.58 s to 0.55 s. A function allocated again
  looks for its loops' free registers twice: bench2's codegen took 0.187 s to 0.202 s.
- A constant every reader takes in place takes none: an immediate, a float label, a frame slot.

## 6. Instruction selection and code alignment

*`PlnX86Arith.cpp`, `PlnX86CodeGen.cpp`.*

### 6.1 Instruction forms

- A comparison with 0 is a `test`, which sets the same flags.
- An addition into a register neither operand is in is a `lea`, as is a multiplication by 3, 5 or 9
  (`leaq (%rdi, %rdi, 2)`).
- A conversion to a float and a square root, which write only the low element of their register,
  zero it first (`xorps`, as gcc does `pxor`). They would otherwise wait for its last writer: in raster's
  pixel loop, the previous iteration's division (1.35 s to 1.12 s).
- A float copied between registers is copied whole (`movaps`). `movss` and `movsd` there write the low
  part only and wait for the register's last value, a dependence a loop carries across iterations
  (the raytracer: 0.78 s to 0.67 s).
- An integer of 1 or 2 bytes is loaded into the whole register, with zeros above it (`movzbl`, `movzwl`).
  `movb` and `movw` write the low part only and wait for the register's last value.

The first two, with 5.3's variables, call results and returns: collatz took 27% fewer instructions and
3% less time, and bench.pa's total was the same (32.39 s to 32.36 s), the cut instructions mostly
overlapping others.

### 6.2 Code alignment

A function, and a loop head (a block a back edge jumps to), start at a boundary: 16 bytes in a debug
build, the target's cache line in a release build (64 bytes on x86-64).

- **Why at all.** Unaligned, where a hot loop crosses a boundary follows from the size of the code
  before it: N-Queen's identical machine code took 1.62 s to 1.93 s by where the function landed. A
  debug build is aligned too, so its time compares with a release build's.
- **Why the cache line.** Four 16-byte functions an indirect call chose among ran 4.5 times slower
  when they shared one 64-byte line, as gcc -O2's did (dispatch: 0.40 s to 1.85 s, by where they
  landed).
- **Why loops too.** With functions alone aligned to it, the loops inside them moved, and collatz lost 5 to
  10%.
- **Result.** bench.pa's total was 32.13 s to 30.16 s, its code 15% larger.
- **Where.** `.p2align` aligns its own section, so ld keeps each function at its boundary. The emitter
  finds loop heads from the blocks, so a loop of any statement or expanded call is aligned alike.
- **Padding.** A loop entered by a jump never runs its padding; one fallen into runs it on each entry.
  An outer loop fallen into past its test is padded only up to 10 bytes (`.p2align 4,,10`), as gcc
  pads. A counted loop is fallen into too, after what sets its counter up, and keeps the boundary:
  with little padding for outer ones, lz took 7% longer and rle 4%.
- **Placement still counts.** fib's same calculation took 1.63 s to 2.28 s by the jumps and the
  alignment alone; which part of the processor decides it was not found.
- The line's size is a constant of the target description: the machine compiling need not be the
  one running.

## 7. Not taken

What was considered, and why it is not done.

| Optimization | Why not |
|---|---|
| Loads through a pointer out of a loop | gained no time (7.1) |
| Common expressions where paths join | little to gain (7.2) |
| Updating a spilled variable in place | gained no time (7.3) |
| Splitting a live range at a loop's bounds | the weighting of accesses is used instead, and a register left free in the loop (5.1) |
| A register for a parameter passed on the stack | costs a save and a restore where a loop could have it in a free register (7.4) |
| A division's multiplier kept in fewer instructions or places | gained no time (7.5) |
| The emitter's scratch registers for values kept over a loop | gained no time, and codegen took 27% longer (7.6) |
| Clearing the register `bsf` writes, on whose old value it waits | gained no time (lz 1.32 s to 1.33 s): the search's branch decides |
| One pack for the same constant used several times | gained no time (raster's three packs of 0.0: 628 ms to 634 ms) |
| Scheduling instructions by their latencies | gcc's gains nothing here (7.7) |
| Whole packs apart in a loop of more than 40 instructions | gains in one loop what it loses in another (7.8) |
| A loop writing several arrays made one for each | the source can say it, and it needs to know the arrays apart (7.9) |
| Live ranges with holes | until measuring shows the need |
| The callee's codegen writing its VProg for importers | needs a format of its own, and codegen run in import order, which a cycle breaks |
| Shipping a library's whole sa.json for inlining | every user's build reads it: std/json's 1.3 MB added 0.07 s to each importing module; the part it needs is 38 KB |

### 7.1 Loads out of a loop

A function's return storage is not where its arguments point (SASpec `ret-dest`), so a loop storing
only there leaves the loads through a pointer unchanged, and they could be done before it.

- In the raytracer it cut the loads by 15% and the time not at all: L1 hits overlap the arithmetic.
- Hoisted by hand: editdist's `A[i - 1]` 1.16 s to 1.15 s, inputlat's `gstart[c]` 2.09 s to 2.10 s, raster's
  vertex coordinates 1.32 s to 1.35 s (six more floats kept across the loop).
- With a store in the loop, the arrays would also have to be told apart.

### 7.2 Common expressions where paths join

A block only one other leads to takes what that one computed (4.5). Left is a computation repeated
after paths have joined, its operands unchanged on each of them, and an integer's widening.

- Before 4.5 did its part, bench.pa's loops had 48 repeats in later blocks, nine in ten a widening of
  an `int32` index: one instruction. 24 were in raster's pixel loop, whose element loads they precede
  are L1 hits. The raytracer had none.
- lz's `p + len`, the case that raised it, went with the invariant part of an index (`buf + p` before
  the loop).

### 7.3 A spilled variable's update

Where a variable and the value computed for it both went to the stack, the value moves through a
slot of its own to the variable's. bench.pa's main, every benchmark expanded into it, keeps five values across
raster's and dispatch's inner loops, all the callee-saved registers, so outer counters spill. Made
one `addl $1` in place by hand at 20 places, raster and dispatch took the same time.

### 7.4 A parameter passed on the stack

Such a parameter is read where the caller put it, a loop using it loading it into a register left
free (5.1). Given a register at entry like any value, it lives through the whole function, where the
argument registers are taken, so it gets a callee-saved one: a function with a short loop then pays a
save and a restore at each call for a load the loop did without cost. In inputlat's `il_hit`, which has no
register left free, it gained 1.94 s to 1.92 s, within the noise.

### 7.5 A division's multiplier

In inputlat's event loop, the multipliers of thirteen divisions went to the stack, the multiplications
reading them from there. Three changes were measured there, with 1.86 s to 1.90 s before each:

- Made again at each use (`movabsq`) instead of read from the stack: no change.
- One value for the same multiplier, hoisted seven times before the loop: no change.
- A uint32 divided by an even divisor shifted first, as gcc does, so the multiplier fits 32 bits and
  `mulq` with its moves through `%rax` and `%rdx` is not needed: no change.

Each is off the chain of values the loop waits for.

### 7.6 Scratch registers over a loop

A loop out of registers could keep its values in `%r10`, `%r11` and `%rax`, which the emitter keeps for
itself, where no instruction of the loop uses them. Every use of them in the emitter went through one
function that records it; the reload emitted the loop's instructions into nothing with the values
placed to see which it used, and the emitter checked each block against those values hold.

- Allowed without that check, bst gained 1.84 s to 1.80 s and ptrchase 1.75 s to 1.72 s, but matmul,
  life and inputlat came out wrong: in matmul two arrays' addresses went to `%r10` and `%r11` while a
  third array's load overwrote `%r10` in each iteration.
- With the check, no program gained beyond the noise (bst 1.97 s to 1.98 s, ptrchase 1.96 s to
  1.95 s, sha256 0.55 s both).
- sha256's round loop leaves three of its eight variables on the stack not for want of registers: the
  loop's exit is also reached when it runs zero times, where a store has no place (5.1). Allowing that
  path when it comes only from the block before the loop, which loads them, put two of them in
  registers; sha256 still took 0.55 s.
- codegen took 0.191 s to 0.243 s for bench2, the emitter being run again for each instruction of a loop.

### 7.7 Scheduling

Ordering the instructions of a block by a graph of what each waits for, and by latencies, was judged by
what it does for gcc 13 on the C versions of bench2's 24 programs, on a Sandy Bridge Xeon. Their total:

| gcc | Total |
|---|---|
| `-O2`, which schedules after register allocation | 25.01 s |
| `-O2 -fno-schedule-insns2`, no scheduling | 24.86 s |
| `-O2 -fschedule-insns`, before allocation too | 25.03 s |
| the same with `-fsched-pressure` | 25.13 s |

Measured again, only collatz was slower without it, 1.11 s to 1.17 s; Palan's takes 1.02 s. The
processor orders what it executes itself. It was not tried in palan-codegen.

### 7.8 Whole packs in a larger loop

`splitPackLoops` (4.4) leaves a loop of more than 40 instructions as it is. With the limit at 80:

- raster's vertex and pixel loops in packs, of 73 and 76 instructions: 0.65 s to 0.63 s and, measured
  again, 0.67 s to 0.62 s.
- lz's match loop, of 50: 1.26 s to 1.34 s, and 1.28 s to 1.34 s. In the loop of whole packs the
  position itself is on the stack.
- The code of the program with both grew by 7%. The HTTP parser and std's utf8 have no such loop.

### 7.9 A loop for each array written

raster cleared its two arrays, of `uint8` and `flo64`, in one `for`, 73.7 million elements in all: 162 ms
against gcc's 46 ms, the largest part of what it lost to gcc `-O2`. gcc makes a loop for each array
(`-ftree-loop-distribute-patterns`) and the first a `memset`; without that it takes 164 ms.

| raster's clearing | Time |
|---|---|
| one `for` | 162 ms |
| the same, the constant out of the loop or the index not widened, by hand | 163 ms |
| a `for` for each | 97 ms |
| a `pack for` for each | 50 ms |

Moving one store past the others is right only where the arrays do not overlap, which palan-codegen does
not know, and the source says the same in one more line.
