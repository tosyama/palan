# Specification and Design of Palan

## 1. Purpose
This document holds the design of the Palan toolchain and why the language is as it is: what the
Language Reference (doc/reference/), ASTSpec.md and SASpec.md do not state. The rules of the
language are the Reference's.

## 2. Goals
- Palan aims to be a simpler, safer, and more enjoyable programming language alternative to C.

### 2.1 Iteration Goal (2026-12-20)
version: 0.3.8 — the open issues resolved

- Every item of doc/Issues.md is resolved:
  - A borrow of a sized array (`@[n]T`) can be an array's or a dictionary's element and what a
    pointer points to, as `@[]T` can.
  - A borrow a C function keeps where no argument shows it is either followed, or the reason it
    cannot be is settled and stated.
  - In palan-codegen: the loop's test copied into the branches of an if/else ending a loop, a
    computation repeated in a later basic block done once, and a value stored in one iteration of
    a loop and loaded in the next kept in a register.

## 3. Command-line Tools' Responsibilities and Design

### 3.1 Build Manager (palan)

Orchestrates the pipeline. It generates the AST of the given source with palan-gen-ast, follows its
`import`s of Palan sources, unions every module's `libpath`s and finds each `import <...>`'s
interface (3.7). It runs palan-sa for every source module, then palan-codegen and `as` for each, as
inlining reads the imports' sa.json (3.5), skipping every step whose result is still valid (5.1); the
allocators the modules need are one more module (3.6).

- A module compiles the same whichever module is the entry. The entry is chosen only at link time:
  `palan-codegen --entry` emits a `_start` calling its initialization and top-level functions, and
  everything is linked with `ld -pie`, as distributions build. Two modules with one identity are
  reported here, before `ld`.
- The target is decided here once, passed to palan-gen-ast (recorded in ast.json for the rest of the
  pipeline) and to `palan-codegen --entry`, which has no such file.
- Without `-o`, the executable is linked in the entry's work directory (5.1) and run, so palan works
  as a script runner without leaving files in the current directory, and several sources in one
  directory can run at once.
- `ld` gets the union of every module's `libs` and `objs` (SASpec.md's Root) and every library's
  `link` statements; Palan archives go in one `--start-group`/`--end-group`, as the union keeps no
  order.
- A release build leaves out the checks of the writer's errors (`palan-sa --release` and the
  generated allocators). A failed allocation is checked in either mode, as no debug run finds it.
- Generated code allocates and fails a check through `std/rt` (`__pln_malloc`, ...), a Palan library
  built with std and given to every `ld`, so it is written once for any target rather than emitted by
  palan-codegen.

### 3.2 AST Generator (palan-gen-ast)

Generates ast.json from Palan source with a Flex/Bison parser, running palan-c2ast for each
`cinclude` and embedding its output.

- **C state.** Each palan-c2ast run gets the `c-state` the previous one output (`--state`), so every
  header is read with the macros, typedefs, tags and enums in effect at its `cinclude`, as one C
  translation unit would be. The state follows block scope: at `}` it returns to what it was at `{`,
  so a later `cinclude` outside reads the header again. It is restored from a history of
  (location, state) at the block's reduction, since a mid-rule action at `{` adds GLR conflicts.
- **GLR.** The parser is Bison's `glr2.cc`, which passes `$N` as `const` references shared by split
  stacks, so actions never move from or modify them. A growing list is a persistent list (`PList`),
  nested blocks are held by handle (`LazyNode`), converted to JSON once at the end, and a JSON value
  is shared (`JVal`), copied only where a node built from it takes it in, so passing a value through
  rules and stack states copies nothing. The grammar stays GLR rather than LALR(1) so its conflicts (`.` after a term,
  `ID = expr` in a declaration list, `[expr]` as a type or a literal) are resolved by reading on,
  without rules made for the parser; the cost is a depth limit (`YYMAXDEPTH`), since `glr2.cc` frees
  a value twice when its stack grows.
- The grammar parses forms reserved for a planned feature, for palan-sa to reject as not
  implemented, but no form without a plan: a parsed form nothing uses has let code be ignored silently.
- **`null`.** The empty value of a pointer, a borrow and an owned value is the keyword `null`, so a
  file needs no `cinclude` for it. It is emitted as the node C's `NULL` folds to, a `void` pointer
  `0`, so palan-sa sees one form of either and C's `NULL` still means the same. Before, Palan code
  borrowed C's `NULL` from a header.
- **Several consts in one.** `const W = 640, H = 480;` is emitted as one `const-decl` per name, as
  if each had its own `const`, so palan-sa sees the one form it already checks (order within a block
  does not matter, a repeated name is the same error). Before: one constant per `const`.
- **Counting loop.** In `for [T] i = start <op> bound`, what follows `=` is parsed as one expression,
  whose outermost comparison is split into the start, the direction and the bound (a comparison
  binds looser than arithmetic, so `n - 1 >= 0` splits as written); anything else after `=` is a
  syntax error. It is the statement `for-count`, apart from `for … in`, with which it shares only
  the keyword: GLR tells `for T i <` from `for copy a in` by reading on.
- A `.pai` is read as an interface (3.7). `--interface` writes a module's own declarations in that
  form. `libpath` is recorded as an absolute path.
- **`missing ';'`.** On a syntax error the file is parsed again with a `;` before the first token of
  the error's line; if that gets past the error's token, the error is `missing ';'`. The parser's
  tables cannot tell this themselves (a statement may end without `;` at the end of its list, and LALR
  shares an expression's states across contexts), and only a failing parse pays for it.

### 3.3 C-to-AST Translator (palan-c2ast)

Translates C headers into AST nodes.

- The output's `c-state` is where the header leaves off: the macro table as `#define` lines (plus a
  `#pragma palan_once_included` per `#pragma once` file) and the parser's tables, including entries
  the AST leaves out. `--state` loads it in place of predefined.h, so an `#undef` stays and a header
  skipped by its guard still has its types and enumerators. Nothing loaded is exported again unless
  the header changes it.
- `__GNUC__` is not predefined, so headers take their non-GNU paths, but `__attribute__` is parsed so
  `packed` and `aligned` reach the layout.
- One C expression parser builds trees in the AST's form, and a constant is folded by evaluating its
  tree. A function-like macro becomes an expandable definition (3.4) whose body is that tree with
  parameters marked; type names and enumerators are resolved here, functions and globals left to
  palan-sa. A body with a form Palan has no expression for is not exported.

### 3.4 Semantic Analyzer (palan-sa)

Reads ast.json, checks types and scopes, and writes sa.json, carrying over the target.

- **Safety checks as a component.** The memory safety checks (3.13) are `PlnSaSafety`: it keeps the
  flow they follow, the `#allow` stack and the warnings, and makes every decision of 3.13. The
  analysis tells it what each statement does and it asks back only through a narrow query
  interface, so what is checked (a mode, `#unsafe`) changes in one place.
- **Places.** The checks see a location as a place: its variable, then a step per field or index with
  the value type there and whether it is reached through a borrow. The analysis makes it once, as it
  analyzes the location, and keeps it on the expression (`_place`, not written to sa.json). Not
  taken: asking the analysis for each step's type, which analyzed the step again (17% of palan-sa on
  std/json).
- **Imports.** An imported module's AST is found in the same work tree (5.1); an `import <...>` is
  looked up in the `--library` table, as finding it is the build manager's. An AST made from a `.pai`
  can only be imported.
- A const naming a top-level variable is evaluated from the variable's declared shape, so it is known
  before the initializer is analyzed.
- A `$T` or fixed-size array `global` is static rather than in the top level's frame, so a function C
  calls after the top level returns (`atexit`) still finds it. An all-constant numeric array literal
  starts in `.data`; with any element not constant, every element is stored in `..init`, since
  storing the constant ones first would change what the initializer's calls see.
- **Type inference.** palan-sa writes the inferred type into the declaration, so the safety checks
  and codegen see only typed declarations. An exported global must have its type written, as an
  importer and the `.pai` take it from the exporter's AST, which has no types. Not taken: inferring
  from later uses.
- A C bit-field is a field of its declared type at the unit holding it, with shift and width;
  codegen reads and writes the unit. Not in palan-sa as shifts and masks: a write must evaluate the
  unit's address once, and Palan has no arithmetic shift for the sign.
- A string literal where a `uint8` array is expected becomes the array literal of its bytes where it
  meets its target, so the rest of the analysis sees only array literals. A call argument stays a
  borrow of the bytes, so overload resolution does not change.
- An array initialized with one value of its element type (`[n]uint32 k = 0;`, and a field's
  initializer) is told from a copy by the value's type. palan-sa evaluates the value once, allocates
  the array, and fills every leaf element with a loop it writes, so sa.json gains no node. A zero on
  one heap block allocates it with `__pln_calloc` instead, and a one-level byte array is filled by
  `memset`. Before: an error.
- A struct element is filled as `[p, p, p]` would be: the value is copied once into a temp and from
  there into each element, owned fields deeply. An existing array (`0 -> a`, `0 -> s.buf`,
  `0 -> m[i]`) is filled where an array literal could be stored, told by the value's type in the same
  way; a `[+]T` keeps its length, and an element already there is copied into as an assignment does.
  It goes straight to the literal's store rather than through a temp array, which a `[+]T`'s length
  could not size. Before: both were errors.
- An owned struct field initialized with `null` (`T f = null;`) starts empty instead of being
  allocated with its parent, so it may close a cycle (its own type, or types owning each other), as an
  empty `[+]T` does; its shape entry says `starts-null`. In a struct just declared or written as a
  literal, such a field is known empty, as one given away is, until `->>` fills it or a comparison with
  `null` shows it filled. Before: an owned field was always allocated, and a cycle through one was an
  error.
- **Narrow arithmetic results.** An integer `+ - * <<` computed in a narrow type (Palan has no
  integer promotion) is an error wherever it would widen implicitly: into a wider integer, or into a
  float from below 64 bits, at a binding, an argument (C variadic promotion included) or an operand
  of a wider binary operator or comparison. The message says to widen the first operand; casting the
  whole expression accepts the wrap. Each place that converts implicitly asks one predicate, not
  `wrapConvert`, which explicit casts and generated code share. A literal operand takes the other
  operand's type, so `x + 1` counts; an all-constant expression folds to a literal and does not.
  Before: only a binding that also changed signedness was an error; the rest wrapped silently. Not
  taken: integer promotion, and a warning instead of an error.
- A float constant expression is folded in flo80 before its context types it, and a flo32 or flo64
  context rounds again, as a C compiler evaluating in x87 does.
- **Counting loop.** `for-count` is lowered as `for … in` is, so sa.json gains no statement: a block
  with `i` from the start, the bound evaluated once, and, if `i <op> bound` holds, the last value
  (`bound - 1`, `bound`, `bound + 1` or `bound` for `<`, `<=`, `>`, `>=`, computed only once the
  test held, so it does not overflow), `i` stepped back by one, then a `while` on `i != last` whose
  body steps `i` first. All four directions are one form; `continue` reaches the test with the step
  already done; `i` never steps past the last value, so `>= 0` over an unsigned type and `<=` to a
  type's maximum end as written (stepping back may wrap and the first step undoes it). The `while`
  is entered at its body (`enter-at-body`), so the test is not repeated on entry. `i` is read-only,
  and its type, when not written, is the comparison's common type of start and bound (a literal
  takes the other's); it must be an integer. A constant bound, and the last value from it, are
  literals rather than variables, which codegen does not fold and which would take a register through
  the loop (rle: 0.43 s to 0.45 s). Not taken: stepping after the body (C's `for`), which
  overflows at a type's end and needs the step before each `continue`.
- **Rotation.** A call of the built-in `__rotl(x, n)` or `__rotr(x, n)` becomes a `rotl`/`rotr`
  node typed as a shift is (the result is `x`'s type, `n` is converted to it, a literal `x` takes the
  context's type), the count taken modulo the width. A function, not an operator: no language writes
  a rotation as one, and a mark beside `<<<`/`>>>` would not say what it does; the `__` marks the
  name as the language's. Not a constant expression: constants are folded untyped, and a rotation
  depends on the width (sha256: 0.87 s to 0.70 s).
- **Expandable definitions.** A call to one (ASTSpec.md) is analyzed as its body copied at the call,
  its parameters bound to the arguments, so the result is ordinary sa.json. A C macro binds by
  substitution (untyped, evaluated as often as it appears); an inline function would bind each
  argument once to a typed parameter, sharing the copying and the name resolution. Not in
  palan-gen-ast, which has no overloads, types or temporaries. The body's C names resolve among the C
  declarations visible at the call, never a Palan name. A macro that cannot be expanded calls the C
  function of its name, or is an error naming the macro.

### 3.5 Code Generator (palan-codegen)

Reads sa.json and emits x86-64 AT&T assembly for `as`. A module's top level is the exported function
`<module>..main(argc, argv)`; `_start` calls each symbol `--entry` names in order (`..init`, then
`..main`), then `exit(0)`.

**Calling convention.** System V for C and Palan alike, with these Palan choices:

- Two or more return values take each class's argument registers in order (rdi/rsi/..., xmm0/...),
  read right after the call. A flo80 among them takes the next float register whole, so a call
  whose values are dropped leaves the x87 stack empty.
- A struct is returned as System V returns it; each struct among two or more return values is
  written through a hidden pointer, one per struct, ahead of the arguments. palan-sa only says where
  the value goes (`ret-dest`); the hidden arguments and stores are codegen's. An array is returned
  as a pointer to a heap block.
- A function calling nothing has no frame pointer: its slots are addressed from %rsp, in the red
  zone when they fit. An x87 conversion keeps the frame pointer, as it uses the red zone. Only the
  callee-saved registers given to a value are saved. In a release build, a function whose entry
  branches to a return that calls nothing builds its frame on the other path, which copies the
  parameters it reads where it starts; the entry and the return run before the frame when they use
  no callee-saved register and no slot (bench.pa's fib: 6.76 s to 5.30 s). Not in a debug build: gdb
  walks the frame pointers, and a frame not built yet would hide the caller.
- Only `_start`, module top levels and `export func` are `.globl`.

**Stages.** sa.json → VProg (PlnVCodeGen) → transforms → register allocation (PlnRegAlloc) → the
emitter (PlnX86CodeGen). The transforms change what is computed and know no target but by asking
its description; allocation decides where values live; only the emitter picks instruction forms.

**Target description** (`PlnTarget`; x86-64's `PlnX86Target`): what is specific to a target, grown as
a stage comes to ask it something.

- Registers are numbers; only the emitter knows their names. It lists the argument, return,
  callee-saved, system call and scratch registers, those the allocator may give, what each virtual
  instruction clobbers, and what the target has (float absolute value and square root, widest move).
- The frame's shape is the allocator's (slots relative to where a frame pointer points); %rbp or
  %rsp is the emitter's.
- Type layout and the System V classification of structs by value are palan-sa's part
  (`PlnSaTarget`); sa.json carries the results. Not in codegen, which would need the layouts in
  sa.json and palan-sa's return lowering rebuilt.
- A pointer is 8 bytes everywhere (run-time structures, std/rt, the allocators, Ptr64), so only a
  64-bit target can be added.

**Control-flow graph.** A VFunc is a sequence of basic blocks, its only form.

- Liveness is backward data-flow over the blocks. A live range is one interval in block order. Not
  taken: intervals with holes, until measuring shows the need.
- A loop is found from a back edge; its instructions are weighted by 10 per enclosing loop.
- What allocation adds (a float's store to its home slot, its reload after a call, a parameter's
  move at entry) is inserted into the blocks, so the emitter writes the blocks and nothing else.

**Code alignment.** A function starts at a 16-byte boundary (`.p2align 4`, which aligns its own
section, so ld places each function at one), and so does a block a back edge jumps to. The emitter
finds these from the blocks, so a loop of any statement or expanded call is aligned alike. A loop
is entered by a jump, so its padding never runs; a loop head reached by falling would run it on
each entry (gcc pads that only up to 10 bytes, `.p2align 4,,10`). Unaligned, where a hot loop crosses
a 16-byte boundary follows from the size of the code before it: N-Queen's identical machine code
took 1.62 s to 1.93 s by where the function landed. A debug build is aligned too, so its time
compares with a release build's. A release build aligns both to the target's cache line (64 bytes
on x86-64, a constant of the target description: the machine compiling need not be the one
running): four 16-byte functions an indirect call chose among ran 4.5 times slower when they shared
one 64-byte line, as gcc -O2's did (bench.pa's dispatch, 0.40 s to 1.85 s, by where the functions
landed); with functions alone aligned, the loops inside them moved and collatz lost 5 to 10%.
Aligned both, bench.pa's total was 32.13 s to 30.16 s, its code 15% larger.

**Optimizations.**

- VProg generation: an element at a literal index is a constant offset, and a signed index narrower
  than 64 bits, or one narrower than 32, is widened by a conversion of its own, so a repeated or
  invariant widening is shared or hoisted like any other. A uint32 is an index as it is: a register
  holds a uint32 zero-extended (x86's 32-bit writes clear the upper half; a parameter, whose upper
  half a C caller leaves undefined, is made so at entry when an index or a widening reads it, and a C function's value comes out of its
  return register by a 32-bit move), so widening one in place takes no instruction; a shift by a literal count,
  and a multiplication by a literal power of two, are a shift by an immediate; a rotation is a shift
  operation of its own (`rol`/`ror` on x86; a target without one would expand it to two shifts and an
  or in a transform); a while loop is
  entered at its test, which follows the body, so an iteration takes one jump (at its body, when
  palan-sa has already tested it: `enter-at-body`).
- Transforms: a block nothing reaches (what follows a return) is dropped; an integer computed from
  constants alone (an expanded call's argument bound to its parameter, too) is a constant, and a
  shift by a constant count shifts by an immediate; `0 - x` is a negation, and a branch on a
  constant (`while true`) goes one way; an integer division or remainder by a constant
  is shifts for a power of two, else a multiplication by the divisor's reciprocal scaled to an
  integer and shifts, exact for every dividend (Granlund–Montgomery, as gcc does; the remainder is
  `x - (x / d) * d`), with a high-half multiplication at 64 bits; a divisor of 0 or -1 keeps the
  division, to trap where a division by an unknown does (inputlat: 2.53 s to 2.18 s); a constant offset from a
  pointer made once is folded into its loads, stores and
  addresses, and one added to an index (`a[j - 1]`) into the element's displacement; a frame block's address is recomputed before each use rather than kept across calls; a
  comparison read only by the next conditional jump becomes compare-and-jump (of `x & y` with 0, a
  test of x by y), and one of an integer
  widened only for it with a constant the narrow type holds is made narrow; an if on an integer
  comparison whose sides only move a value into one integer variable (one side, or both) becomes a
  conditional move, as a branch on data it cannot predict costs more (editdist: 2.32 s to 1.66 s;
  life, whose such branch is almost never taken: 3.64 s to 3.73 s; which one a branch is needs run-time
  weight, which the rules do not take); a frame block whose
  address does not escape forwards a stored value to a later load in the basic block (two floats
  stored packed, as a struct's eightbyte, to loads of each half), and a block nothing loads from is
  not built; a jump to a conditional jump on a value known on the way (within the basic blocks
  reached only by falling) goes on to where that one leads; a copy, a packing, a setting to a
  constant or a computation (a division, which may trap, aside) that no path reads afterwards is dropped (a variable's initialization stays its
  declaration, which places its home); a computation a basic block repeats with the same operands
  is done once; in a release build, one a loop repeats with operands the loop does not change (a
  division, which may trap, aside; a constant too) is done once before it, as is the part of an
  element's address from an index the loop does not change (`c[i * N + j]` in a loop on j is
  `(c + i * N)[j]`), when nothing else reads the index, which would keep both across the loop (not in a debug build: a large
  function's values kept across loops crowd the registers, and its allocation is then often done
  twice; bench.pa's codegen 0.08 s to 0.10 s); in a release build too, an element a loop stores
  each iteration and loads in the next (`cur[j - 1]` after `-> cur[j]`, j stepped by a constant
  once an iteration, the array's base unchanged, its index j or j widened from a signed integer)
  is carried in a register instead, loaded once before the loop: when the loop has no inner loop,
  stores nothing else and calls nothing, and every iteration runs the load and then the store,
  with no way out of the loop before the load (the first iteration might not have read the
  element, which may not exist), nothing else can write the element between them, and the
  load waited for the store's value to be forwarded (editdist: 1.16 s to 0.82 s; bench.pa's
  release codegen 0.16 s to 0.17 s); a copy of a known size up to 256 bytes becomes 16-byte moves;
  `fabsf`/`fabs` become an absolute value, and `sqrtf`/`sqrt` a square root with an out-of-line call
  on NaN, so errno is set as C sets it. `fmaxf`/`fminf` stay calls: the target's max and min treat NaN
  and -0 differently.
- An index computed in 32 bits or fewer is taken to stay in its type's range for the displacement
  and the invariant part: `a[j - 1]` reads the element before `a[j]` even when `j - 1` would wrap,
  which differs only for an index outside the array or arrays of more than 2^31 elements (as gcc
  takes signed overflow to be undefined). An unsigned index, whose wrapping is defined, keeps its
  arithmetic. (life: 3.07 s to 1.91 s; matmul: 0.19 s to 0.12 s; sha256: 0.73 s to 0.65 s; raster:
  1.16 s to 1.30 s with 19% fewer instructions, a conversion's wait, below, exposed.)
- Late transforms, after the others: a jump to a block that only jumps goes where that one does, a
  conditional jump over such a block goes there itself with its condition negated, and a jump to
  the next block is dropped; a jump to a loop's tail, a few instructions falling to the
  conditional jump back to the loop's head (what follows an if/else at the end of a loop body, or
  the test a loop is entered at), is
  a copy of the tail and a jump to what follows the loop, so the branch that jumped takes only the
  conditional jump, as gcc's tail duplication does (collatz: 1.30 s to 0.96 s); a loop then
  has a back edge for each copy; an integer loaded, changed by an addition, a subtraction from it or a
  bit operation, and stored back to the same place with nothing writing memory between is changed
  in memory (`addq %r12, (%r9, %rbx, 8)`).
- Emission: a comparison with 0 is a test (the same flags), an addition into a register neither
  operand is in a lea, as is a multiplication by 3, 5 or 9 (`leaq (%rdi, %rdi, 2)`). (These with the
  allocation's below: collatz 27% fewer instructions and 3% less time; bench.pa's total the same,
  32.39 s to 32.36 s, the cut instructions mostly overlapping others.) A conversion to a float and a
  square root, which write only the low element of their register, zero it first (`xorps`, as gcc
  does `pxor`): they would otherwise wait for its last writer, in raster's pixel loop the previous
  iteration's division (1.35 s to 1.12 s).
- Not taken: hoisting loads through a pointer out of a loop (a function's return storage is not
  where its arguments point, SASpec `ret-dest`, so a loop storing only there leaves them): it cut
  the raytracer's loads by 15% and its time not at all, L1 hits overlapping the arithmetic. Hoisted
  by hand, editdist's `A[i - 1]` (1.16 s to 1.15 s), inputlat's `gstart[c]` (2.09 s to 2.10 s) and
  raster's vertex coordinates (1.32 s to 1.35 s, six more floats kept across the loop) gained nothing
  either; a store in the loop would also need the arrays told apart. Nor a computation repeated in
  a later basic block its first one always reaches, its operands unchanged on the way: counted in
  loops, bench.pa had 48, nine in ten a widening of an int32 index (one instruction), 24 of them in
  raster's pixel loop, whose element loads they precede are L1 hits; the raytracer none. lz's
  `p + len`, the case that raised it, went with the invariant part of an index (`buf + p` before
  the loop). Nor a variable's value moved through a slot of its own to the variable's slot, where
  both went to the stack (bench.pa's main, every benchmark expanded into it, keeps five values
  across raster's and dispatch's inner loops, the callee-saved registers, so outer counters spill):
  made one `addl $1` in place by hand at 20 places, raster and dispatch took the same time.
- Allocation: a value prefers the register a move to or from it would use, where free and not
  clobbered, and the move goes away. A value moved into a variable and read by nothing else takes
  the variable's register when the variable is not read from the value's definition to the move
  (`i + 1 -> i` adds in place), a parameter's register too. A call's integer value that only the
  arithmetic right after it reads is read there from its return register (`addq %rax, %r12`),
  which the emitter reads before it uses that register as its scratch. A value loaded and read only by the next instruction is read in
  place; when its pointer goes to the stack anyway, the function is allocated again without that fold.
  A return does not count as overwriting the registers it returns in for values whose range spans it:
  it reads its own first, and nothing after it reads the others.
  A constant every reader takes in place (an immediate, a float label, a frame slot) takes no register.
- palan-sa: a struct literal lent to a call, and a struct a multi-value store holds, are built in the
  frame, not on the heap.

**Inlining** (release builds only, so a debug build reads no other module and keeps every function for
gdb). A call to a Palan function is replaced by a copy of the callee's VProg, before the other
transforms: registers and labels renamed, parameters bound to the arguments, each return becoming
moves and a jump, frame blocks added to the caller's. The callee's entry goes on from the call, and
what follows the call from a return ending the callee, so a body without branches stays in the
caller's basic block, where the stores of its result reach the loads. Which calls are expanded is decided by rules
alone, with no written request and no run-time weight (loop depth, call counts).

- Never expanded: a recursive function, directly or through others; one with a frame block sized at
  run time; in another module, one naming what that module cannot reach (a function or static
  variable it does not export). A literal is copied with the body.
- Expanded at every call: a function of at most 20 virtual instructions, measured after expanding
  what it calls (bottom-up in the call graph) and after the transforms that follow, copies not
  counted (a struct returned through a frame block goes there, a copy mostly in allocation). In
  what runs once (a module's top level, and a function only that calls, once), which holds the
  module's tests, only in a loop: expanding there everywhere grew std and the samples' code by a
  third; in loops it grew it by 0.5% (bench.pa's raster 1.72 s to 1.40 s).
- Expanded and not emitted: a function neither exported nor address-taken, called once in its module,
  whatever its size, as the code does not grow.
- Another source module's functions: the build manager gives codegen the sa.json of every source
  module the imports reach (`--inline-from <module>=<path>`); codegen opens one only when a call
  reaches it, and expands its VProg as its own compilation does before choosing, so what a function
  calls in its module counts. Of modules importing each other, one being opened is not at hand.
  The object depends on those sa.json (5.1). Not taken: the callee's codegen writing its VProg for
  importers, which needs a format of its own and codegen run in import order, which a cycle breaks.
- A library's functions: a release build's codegen also writes the part of sa.json its candidates
  need (them, what they call in the module, the literals these name; `--inline-out`), which `--lib`
  ships per module in `<identity>.inline/<module>.json`, given to its users as a source module's
  sa.json is. Not taken: shipping whole sa.json, read by every user's build (std/json's 1.3 MB
  added 0.07 s to each importing module; its part is 38 KB).

**Register allocation** (per function, on the live ranges):

- Each instruction declares the registers it clobbers, from the target's table, and a value takes a
  register only if nothing in its live range clobbers it: the one check every placement uses.
- An integer value takes a caller-saved register (not rax, the emitter's scratch, nor rdx, a C call's
  second return register), else a callee-saved one, preferring one that saves a move: the register a
  call returns it in, an operand's it may share, or the argument register a call takes it in (rdx
  included). When none is free, the values accessed most per instruction of their live range
  (accesses weighted by loop depth) keep registers of either kind, so a value a loop never reads does
  not hold one through it (life: 6.7 s to 3.7 s), and one living long does not keep one from the
  short values of a loop it is read little in (sha256: 2.33 s to 0.89 s); the rest take stack slots.
  An argument is not bound to its register beforehand: it would hold it from its definition to the
  call, through loops never reading it. Not taken: splitting a live range at a loop's bounds. A
  parameter moved off its register at entry goes to a callee-saved one, as those moves are not
  ordered.
- A float takes xmm0-xmm7 where not clobbered, else xmm10-xmm15 (xmm8/9 are scratch) with a home slot
  stored after each write and reloaded after each call, only when estimated cheaper than the stack.
- A local whose address is taken stays on the stack. A flo80 always takes a 16-byte slot.
- A float copied between registers is copied whole (`movaps`): `movss`/`movsd` there write the low
  part only and wait for the register's last value, a dependence a loop carries across iterations
  (the raytracer: 0.78 s to 0.67 s).

**Other.**

- Static variables are local `.bss`/`.data`; a C global is the C library's symbol. Every access goes
  to memory, since a call may change it. A `$` global is its storage, not a slot holding its
  address (SASpec Static variables), so `..init`, run by every program, does not keep its table.
- The code is position-independent as `gcc -fPIE`'s: C functions through the PLT, a C function's
  address from the GOT, C globals in place (copied by `ld`). Not taken: C globals through the GOT,
  which adds a load to every access.
- A string literal travels through ast.json, sa.json and interfaces as one escaped text
  (`src/common/PlnStrLit.h`), since JSON holds only valid UTF-8; only palan-codegen turns it into bytes.
- Each function and static variable has a section of its own, as `gcc -ffunction-sections
  -fdata-sections` gives, and `ld` gets `--gc-sections`, so a program holds only what it reaches: a
  module is one object, and std/utf8's Unicode tables are most of it.
- Palan links with `ld` and no crt objects, so the toolchain needs no C compiler; codegen supplies
  their glue: `__dso_handle` in the entry object (for `atexit` and the like) and `.note.GNU-stack` in
  every object (else the stack is executable).

### 3.6 Allocator Generation

An owned aggregate of more than one heap block (a struct owning fields, an array of structs, a
`[m][n]T`), and a struct with field initializers, are allocated, released and copied by generated
functions; the rest use `malloc` and `free`.

- palan-sa records each shape in sa.json's `alloc-shapes`. The build manager deduplicates them by
  key across modules (one copy each would collide at link time) and writes `__allocators.pa`, compiled
  as one more module. A struct is declared there with only its owned fields, so a C struct or another
  module's type needs no Palan declaration, and a struct owning nothing is bytes (`__pln_B<n>`).
- A key names how elements are stored, moved and passed, not their type, so elements laid out alike
  share functions (a narrow integer passes as its width; a float has its own key). Lengths are
  arguments for the same reason. Arrays of any element come from one description (`ElemOps`).
- Field initializers are stored by a function of the struct's module (`__pln_fi_<T>`), which
  `__pln_init_T` calls: the generated module knows only the owned fields.
- A struct owning a field of its own type releases and copies along the last such field in a loop, so
  a long chain (a list) does not grow the stack; other fields, and types owning each other, recurse.
- A struct with initializers or holding a type with its own `->` (3.8) is never reduced to bytes, and
  the latter laid out in another is kept whole (`runs`) so copying around it leaves it alone.
- A `library` module has allocators of its own (`std.utf8.__allocators`), from its own shapes, so its
  object is the same in any program or archive. Two modules' allocators may hold one key under
  different symbols; they agree, as a key names a layout.

### 3.7 Modules and Libraries

The Language Reference's Modules and Program Structure states the rules.

**Module identity.** The module part of its symbols (SASpec.md's Symbol names), from its source alone,
never from the entry or the location: `utf8.pa` declaring `library std;` is `std.utf8`. palan-gen-ast
records it in ast.json; a leading digit gets a `_` in front, as `as` needs.

**Type identity.** A Palan struct or enum is identified by its module and name,
`__pln_L<len><module>_<Name>` (`.` written `_2e`), used by sa.json, symbols and the allocators' keys;
messages show the written name. A C type keeps its C name.

- The identity itself, not a hash, so it reads in assembly. The written name cannot be used, since the
  generated allocators are C.
- Not taken: identifying by package, which lets two modules of one package collide.

**Finding a library.** Only the build manager sees every module, so only it looks a library up; it
generates the `.pai`'s AST and passes it with `--library`. A package found under two `libpath`s is an
error. palan-gen-ast makes an `import "..."` absolute with links resolved, so one file reached two ways
is one module.

**Interface (`.pai`).** Palan source a person reads and palan-gen-ast reads like any source, so
palan-sa has one kind of input.

- It holds only the main source's declarations, so how the library is divided is never published.
  Consts of internal modules it needs are written as the main's (renamed on a clash). A struct of an
  internal module is not written: its reader would identify it by the main's module.
- `built` and `target` record the tools' version and target; reading another's is an error.
- A top-level variable appears only if a const uses it, with sizes filled in, so changing a value
  leaves the interface as it was.
- `cinclude ... export` only puts the `cinclude` in the `.pai`. A local header's types are not
  exported, as installing it would need rules for where its headers go.

**Opaque types.** A type of its own, not an alias, since an alias stands for its type in a function's
symbol and would name the internal module.

- The contents are owned through one pointer, so a user holds it without knowing its size. Owned
  fields start empty wherever created, so every module allocates it alike.
- It is released through `__pln_rl_<len><identity>`, generated in its module and carried with the type
  as `->` is (3.8), so the `.pai` needs nothing more. It does nothing for an empty value.

**Module initialization.** `<module>..init` (no written function's symbol can be this) calls the
`..init` of each import, then initializes its globals in order, once. `_start` calls the entry's
`..init`, then `..main`.

- An initializer cannot name an ordinary top-level variable, which does not exist when the module is
  imported, so a module compiles the same whichever is the entry.
- Not taken: initializing on first use, which checks every access.

**Exported globals.** Used in an importer through its own `global` statements, so a function's access
to module state is stated where the function is. The type comes from the declaration alone; a size
only running gives is an error, as the importer cannot read `..init`. `M.count` becomes the id `M.count`
in palan-sa, since whether `M` is an alias depends on the scope.

**Re-exporting.** The library's author decides what is re-exported, so a reader can tell where a
function comes from. The exports are gathered once where palan-sa reads an imported module, and one
declaration reached twice is one. A library's main cannot re-export an internal module, whose types
the `.pai` cannot state.

**C-named functions.** `cexport` gives the function one symbol, used by Palan too. A C declaration of
the same name is not checked against it, as a library reading its own header is the expected use.

**Building a library.** `--lib` builds one main into `<dir>/<identity>.pai`, `.a` and `.inline/`
(3.5; a release build only, as only its codegen writes them). A module two
mains reach is in both archives under one symbol, so every main reaching it must be rebuilt after it
changes. `--lib` then reads the interface back and compares its symbols with the objects', so an
interface that lacks something fails here, not at the first user; nothing is written until it passes.
Archive members are named by module identity, as modules may share a file name.

### 3.8 Type-Defined Behavior, Default and Variadic Arguments

The Language Reference states the rules; this section keeps why.

- A new value is made whole; an existing value is written by its type. Initialization, a move, a `T`
  argument and a returned value never call a function of the type; only `x -> v` into an existing
  value calls its `->`, as C++'s copy constructor versus assignment.
- An operand is evaluated in the order written, also when the function takes it in another position.

**Literal conversion.** Only a value that folds to a literal converts implicitly, so an allocation is
never hidden. The conversion is found by visibility, as an operator function is. A candidate needing a
conversion is considered only when none fits without one, so adding a conversion never changes a call
that resolves without one. An array or dictionary literal fits only a parameter it can be made into,
its elements not looked at. Not taken: ranking by the elements, or priorities on functions.

**Comparison functions.** Only `==` and `<` are defined, so the others agree by construction. Not
taken: a three-way comparison, which cannot answer `==` from different lengths alone. Structs get no
default `==`, as how deep it goes differs by type. A comparison with `null` stays a pointer one, as the
allocators test borrows so.

**Append `<<`.** It returns `@!T` of its own `T`, so it always chains. `[+]T` gets none:
`[+]uint8 << "abc"` would not say whether it adds one element or the bytes.

**Copy function `->`.** Part of the type, not an operator function: `->` is also called where nothing
is written (a field copied into), in modules that see none of the type's functions, so finding it by
visibility would make one copy behave differently by module. It is defined only in the type's module,
and the StructDef carries its symbol (`copyFunc`, named by the type's identity alone, as the allocators
call it).

**Default arguments.** A constant, since an expression could name what a library does not publish.
palan-sa fills it in at the call, so the symbol does not change. One candidate needing a default among
several is ambiguous rather than ranked.

**Variadic arguments.** The caller lays them out in a temporary array and passes its address and
count, which serve a spread array (`...a`) as well; `...a` passes a copy, as a by-value array does.
Defaults and a variadic parameter together are an error, as `f(1, 2)` could bind either way.

**Iteration with `for`.** An iterator type rather than an `int64` position lets the state be anything,
and indexing `utf8` by character would scan each time. `next` is chosen by the iterator, so unrelated
types do not compete. What the range's call was given is held until the loop ends.

**Literals.** A hexadecimal literal is the bits of the type it adopts, also in a comparison. A
character literal of 128 or more adopts only an integer of 32 bits or more, since UTF-8 text never
holds it as a byte.

**Hidden and read-only fields.** The boundary is the module, as for `export`. `readonly` covers a
borrowed pointee too, else any module could change what the type exposes read only. A `.pai` keeps
`private` fields, as the layout needs them.

### 3.9 std/utf8

The reference's Standard Library chapter states what it does; this section keeps why.

- `utf8` is an ordinary library type, built only on 3.8. Positions count characters, reached by a scan.
- `x -> s` takes `x` in by `s`'s mode, so no function making a text valid is needed. `hadInvalid` is
  kept rather than judged from the bytes, which would lose that a part was replaced or deleted.
- `+`, `<<`, `append` and the comparisons take a literal or `@[]uint8` as it is: converting made
  `s == "abc"` about 15 times slower.
- Left out: functions a shorter form does (`isEmpty`), conversion with numbers (a formatting
  module's), `[]` indexing.
- **Grapheme clusters.** `graphemes` returns an iterator, so a long text is not held twice; positions
  still count code points, as making clusters the characters would scan every position. The property
  tables are code point ranges searched by bisection, generated by a script in `tools/` from one pinned
  Unicode version and committed, so a build needs neither. The Unicode License is kept in `src/std/`.
  `GraphemeBreakTest.txt` is committed as test data and checked case by case.
- **Case and normalization.** Left out: the rules of one language (Turkish `i`), which would need the
  language given, and title case, which needs word boundaries; a caseless comparison of its own, as
  `foldCase` and `==` do it. The compatibility forms only add a table, so all four are there; the
  quick check only skips work. The tables come from the grapheme tables' script and Unicode version;
  `NormalizationTest.txt` is committed and checked line by line, with every code point it does not list.

### 3.10 Dictionaries

A built-in type, as `[+]T` is, since Palan has no generic types: it is made of functions generated per
value shape (3.6).

- Written `[""]` rather than with a key type, as a key is neither the `@[]uint8` given nor a `[]uint8`
  the caller owns.
- A read does not create the element: a read through `@d` could not, and a mistyped key would pass.
- gen-ast cannot tell `{x: 1}` for a struct from one for a dictionary, so palan-sa decides by the type
  it is given to.
- `for k in keys(@d)` runs as `for @v, k in d` with `v` hidden, so nothing is copied or allocated.

**Layout.** An owned slot pointing to a header from `std/rt`: counts, the entries `{hash, key}` in
order of addition, an index table (power of two, FNV-1a, linear probing, grown at three quarters), and
the values as a `[+]T` header at its end. A removed entry leaves its key NULL; entries are compacted
when the removed outnumber the live, never during a `for`. Everything on keys is `T`-independent, so it
is written once in `std/rt` (`__pln_dict_*`); the values use `[+]T`'s generated functions.

### 3.11 Tagged Unions

The Language Reference states what a union does; this section keeps why.

- A struct holding every kind's fields allocates them all; an interface suits open kinds and fixed
  operations, JSON the reverse; C's union cannot own anything.
- Variants are named fields, so any field type can be one. Only a `[+]T` or `[""]T` closes a cycle,
  being empty when declared.
- `j.s` on another variant is checked in a debug build. Allowing it only after a test was not taken:
  whether the value changed between cannot be followed through an index or a borrow.
- `is` is the only keyword taken: `match` is a name libraries want, and `switch` promises C's
  fall-through.
- Literals convert by functions named as the type (3.8), so the type's author decides which variant
  `1` is.
- Layout: the tag, then space for the largest contents. Generated functions (3.6) branch on the tag.
- **Type-defined `[]`.** A type with a `[]` is indexed only through it, also through `@T p`, since
  falling back to the pointer's subscript would read past `p`.

### 3.12 std/json

- No accessor functions: `is`, `j.i` and `j[k]` are them. `parseJson` returns a union of the value and
  the error, so a failure has no value to be mistaken for `null`.
- `maxDepth` bounds parsing, as parsing, copying and releasing recurse.
- `\u0000` is an error, and NaN or infinity a runtime error when written: anything else changes the
  data silently.
- JSONTestSuite is run as test data.

### 3.13 Memory Safety Checks

The Language Reference's Ownership and Memory Safety states the rules; this section keeps the design.

**Errors and warnings.** What goes wrong on a path the analysis follows is an error; what it cannot
decide is a warning and the program builds, so what C allows is not taken away. Run-time checks were
not taken. `#allow(<kind>)` silences one kind; `#` reserves no word.

**Guaranteed values (`&`).** Without `&` a value may be empty, as before. Not taken: every value
non-empty with a mark on those that may be, which would make every C pointer one to compare first.
`&` is a promise about what holds a value, so palan-sa keeps the levels marked `&` beside each
declaration's type (`given_.written`, `FieldLayout::written`) rather than in its types, which every
comparison would then have to ignore.

**Paths.** A give is followed per path (a variable is a path of length 0), so one analysis serves
variables, fields and elements. In a statement, what it gives takes effect before what it stores, and
that before what a call lent `@!X` may fill.

**Origins.** A borrow, and a struct holding one, carries the set of storages it may point into,
recorded by its holder's path in the flow that follows gives, so branches and loops join them as they
join gives and a loop is analyzed once. A store at an index known only at run time, or by a call, adds
to what is below rather than replacing it. What a borrow points into has a path apart from the
borrow's. Not taken: lifetimes written in the program, or Rust's ban on changes while a borrow lives.

- An ended origin is kept as ended, so a later variable of the same name is not taken for it.
- A copy into storage that can move ends what is below it; giving storage away does not move it.

**Across calls.** A caller sees only declarations (an imported body is not analyzed with it, a `.pai`
has none), so a function returning a parameter declares it (`-> a`); any other returned borrow is a
candidate of every borrowed argument. Not taken: inferring it from the body.

- A call's result origins are found as its arguments are bound, kept on the call while analyzed and
  not written to sa.json.
- A call given `@!h` may store in it a borrow given to the same call, and any call one in a global: a
  borrow below whose type can hold the argument takes its origins as candidates. Not taken: naming the
  target on the parameter (`@P p -> h.p`), which reads as a statement.
- What is below a borrow parameter must be filled when the function returns, or a warning at that
  function; the caller assumes it filled.
- What the caller sees on return (globals, what is below a writable borrow parameter) holds no borrow
  into what ends with the function, judged at each `return`. Storage given to a call also lent `@!h`
  is taken as still there, as libuv's `uv_accept` keeps it.
- A global is, seen from a function, a borrow parameter, and must be filled at every call, a C
  function's too, as C may call back Palan (`qsort`, `atexit`). The top level is one such function
  over the module's globals.

**Stored writable borrows.** A give or fill through one is a give or fill of the storage its origin
names when exact, and makes what is below each candidate unknown when not. A call lent storage may read
the borrows it holds.

**Borrows never null (`@&T`).** Given where declared, since a borrow has no value to start from and
checking a later fill would leave every declaration unchecked until seen. A `@T` global may be null in a
function, as code it does not see may change it.

**Modes.** The default holds every check above: 3–9% of palan-sa, warning nowhere in std or the samples.

- `#strict` is an attribute of the module, its writer promising it passes, which a command-line
  switch could not say. It adds the checks of C calls that would warn in ordinary C use. A pointer
  a C call returns pointing into none of its arguments has an origin of its own, storage C gave, so
  freeing it does not warn.
- A C global is followed from where the top level or a function first names it or is permitted to
  write it, since only those can store in it. It may be empty only in `#strict`.
- In every mode: a borrow of a local stored in a C global; a borrow of Palan's storage given to `free`
  or `realloc`.
- Not checked in any mode, as a C declaration gives nothing to check by: a C function keeping a borrow
  no argument shows (doc/Issues.md #1), whether a C pointer is NULL beyond `@&T` or the caller's to
  free.
- `#unsafe` leaves out every check `PlnSaSafety` makes, but inside it the flow is still followed, so a
  `&` emptied inside and not filled outside is an error outside. Not taken: trusting what `#unsafe`
  code leaves, which would hide errors far from it.

## 4. Expression Value Categories

palan-sa marks an expression whose value has, or needs, an owner with a `category` (SASpec.md).

- A returned struct is written into storage its receiver provides, so it is not copied; elsewhere it
  goes to a frame temp.
- `v>>` sets `v` to null only after all the call's arguments are evaluated, so a later argument can
  borrow from it, as C passes a request and a part of it.
- A use after a give is found in the one pass: a use is recorded for each loop it reaches from the
  head without a fill, and checked when the loop ends. A give takes effect when its statement ends.
- Ownership is part of a function pointer type; only a C function named in a cast may change it.
- An array does not carry its lengths: a variable keeps those its type leaves to run time, and a row
  shares its parent's. So a move into a row, field or parameter needs sizes known on both sides, or a
  cast saying they agree, allowed only on what is given away. A copy goes as far as the shorter.

## 5. Working Directory and Output Files
### 5.1 Working Directory
The work directory is `<work>/<target>/`, `<work>` being `$PALAN_WORK` or `~/.palan/work`.

```
~/.palan/work/<target>/
  home/user/proj/util.pa.ast.json                            a module's AST, for both modes
  home/user/proj/util.pa.<mode>.{sa.json,s,o,inline.json}    a module's, reused by every entry
  home/user/proj/main.pa.<mode>.d/{__allocators.*,entry.*,out}  an entry's own
  home/user/proj/utf8.pa.<mode>.alloc/__allocators.*         a library module's allocators (3.6)
  home/user/proj/utf8.pa.<mode>.lib/{utf8.pai*,*.o}          what `--lib` builds from a main source
  home/user/libs/foo/bar.pai.ast.json                        the AST of a library's interface
```

`<mode>` is `debug` or `release`. The AST, the slowest step with `cinclude`s, is shared by both.

A module's files mirror its source's absolute path and do not depend on the entry, so `palan util.pa`
(its tests) and `palan main.pa` share them. As with `make`, a step is skipped if its result is newer
than everything it depends on (an equal time counts as older):

- the AST: the source or `.pai`, the C headers it read, the tools;
- the sa.json: its AST, the ASTs of every module and `.pai` its imports reach, the tools;
- the object: its sa.json and, in a release build, those of the source modules its imports reach
  and the `.inline/` files of the libraries they reach (3.5), the tools.

Any change to an imported source compiles its importers again. A step that fails leaves its result
older, so the error is reported on every run. The generated allocators are written only when their
content changed, as a newer file would be compiled again. The entry stub and `ld`
always run.
Not detected, and cleared by `palan --clean`: a file whose time went back, a header newly placed
earlier on the search path, a moved symbolic link, older tools, a module whose `libpath`s differ by
program. Files are written under a temporary name and renamed, so racing builds are safe.

### 5.2 Error Output Format

All tools write errors to **stderr** and exit with **1**. palan-sa writes a warning as
`<source_file>:<line>:<col>: warning: <message> [<kind>]` and exits with 0 if nothing else fails.

| Tool | Error format |
|------|-------------|
| palan-gen-ast | `<source_file>:<line>:<col>: error: <message>` (parse errors); `<message>` (CLI errors) |
| palan-sa | `<source_file>:<line>:<col>: error: <message>` |
| palan-codegen | `<message>` |
| palan (build-mgr) | `<message>` |
| palan-c2ast | `<source_file>:<line>:<col>: error: <message>` (preprocessor errors); `<message>` (CLI errors) |

## 6. Layout

### 6.1 One Layout
```
<root>/
  bin/palan -> ../lib/palan/<version>/tools/palan
  lib/palan/<version>/
    tools/palan, palan-gen-ast, palan-c2ast, palan-sa, palan-codegen
    <target>/c2ast/predefined.h
    <target>/std/utf8.pai, utf8.a, utf8.inline/
    <target>/std/rt.pai, rt.a         linked into every program (3.1)
    src/std/*.pa, LICENSE-Unicode.txt  for reference; not read when compiling
    uninstall
  share/doc/palan/<version>/
  share/vim/vimfiles/syntax/palan.vim, ftdetect/palan.vim
```
Every tool finds the others in its own directory, the link resolved, so versions install side by side
and the root can move. `bin/palan` selects one version, and so do the vim files (`*.pa` as filetype
`palan`, from `editor/vim/`; Debian's vim reads them under `/usr`, elsewhere they are added to
`runtimepath`). `lib/palan/<version>/<target>` is where `std` is found. A target is named
`<arch>-<os>-<abi>`; only `x86_64-linux-gnu` is supported. ast.json and sa.json record it, as C
declarations and the ABI information in them depend on it.

### 6.2 Build Tree, Installation and Release
- Build tree: `build/` has this layout with `dev` as `<version>`, so paths stay the same when the
  version changes; testers are in `build/bin/`. CMake builds the tools, then `std` with them (all
  public mains in one `--lib` step, rerun when a tool or any `src/std/` source changes, as `--lib`
  does not detect a stale shared module), then the testers. Its work files go in the build tree through
  `PALAN_WORK`.
- Installation: `cmake --install`, every destination relative to the prefix; `uninstall`, the
  documents and the vim files are separate components a package can leave out.
- Uninstallation: `lib/palan/<version>/uninstall` removes the version and repoints or removes
  `bin/palan`, and with the last version the vim files; `~/.palan/work/` stays.
- Release: a tag `v<version>` (`v<version>-<suffix>` for a trial) runs a CI job that checks
  `PALAN_VERSION`, tests, packs `palan-<version>-<target>.tar.gz` and tests it unpacked
  (`.github/scripts/release.sh`). Run by hand with `publish`, it builds again and attaches the archive
  to a GitHub Release, so a release can be published after the artifact expires.
- Dependencies: googletest and nlohmann/json are the system's, so a build needs no network, as on
  Launchpad.
- Package: `debian/` builds `palan` for amd64 with prefix `/usr`, without `uninstall`, running every
  tester with `HOME` in the build tree. It depends on `gcc` for the GCC headers palan-c2ast reads.
- PPA: run by hand with `ppa`, the release job uploads a signed source package per supported Ubuntu
  release (`.github/scripts/ppa.sh`): `release` to the PPA, only for a non-trial tag; `test` to a
  second PPA with `~test<run>` added, since a version can be uploaded only once. The orig archive
  leaves out `debian/`. `debian/changelog`'s first entry is checked as the tag is.
