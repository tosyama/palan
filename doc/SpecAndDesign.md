# Specification and Design of Palan

## 1. Purpose
This document holds the design of the Palan toolchain and why the language is as it is: what the
Language Reference (doc/reference/), ASTSpec.md and SASpec.md do not state. The rules of the
language are the Reference's.

## 2. Goals
- Palan aims to be a simpler, safer, and more enjoyable programming language alternative to C.

### 2.1 Iteration Goal (2026-12-29)
version: 0.3.10 — arithmetic on packs, and HTTP responses

- The HTTP parser sample parses responses too, for a client, without copying as it does requests.
- A program declares packs and computes with them: arithmetic, sums over a loop, packs of other
  elements than `uint8`, and storing the result in an array.
- All the places a mask marks can be gone over, not only the first.
- `toUpper` and `toLower` of std convert ASCII text a pack at a time.
- Loops of the benchmark suite written with packs, among them those gcc -O2 makes SIMD instructions of
  (SHA-256, the rasterizer), are compared with C.

## 3. Command-line Tools' Responsibilities and Design

### 3.1 Build Manager (palan)

Orchestrates the pipeline. It generates the AST of the given source with palan-gen-ast, follows its
`import`s of Palan sources, unions every module's `libpath`s and finds each `import <...>`'s
interface (3.7). It runs palan-sa for every source module, then palan-codegen and `as` for each, as
inlining reads the imports' sa.json (Optimization.md 3), skipping every step whose result is still valid (5.1); the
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
- **`x++`, `x--`.** A statement only, postfix only, so no order of evaluation inside an expression
  comes with them. `++` and `--` are tokens, so `5 --a` and `--a`, which negated before, are syntax
  errors (`5 - -a` is not). Emitted as a statement `step` naming its target once.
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
- **Joined strings.** A `+` of string literals and string constants folds to one `lit-str` in
  `foldConstExpr`, so every place that takes a string literal through it takes them too. The bytes
  are joined, not the JSON text: a code point split over two literals joins to the text one literal
  of it has. Not taken: C's joining of adjacent literals, a second form that cannot join a named
  constant.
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
- **`step`.** `x++` is lowered to the store `x + 1 -> x`, once the calls in its target are evaluated
  into temps, so each runs once. Only a number steps: an operator function `+` is not called.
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
  callee-saved registers given to a value are saved. In a release build, a function
  whose frame holds nothing but them has no frame pointer either, and pushes and pops them.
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

- Liveness is backward data-flow over the blocks. A live range is one interval in block order.
- A loop is found from a back edge.
- What allocation adds (a float's store to its home slot, its reload after a call, a parameter's
  move at entry) is inserted into the blocks, so the emitter writes the blocks and nothing else.

**Optimizations** are in [Optimization.md](Optimization.md): the transforms in the order they run,
inlining, register allocation, instruction forms and alignment, with the conditions and
measurements of each and what was not taken. Those that keep gdb from following the program, or
lengthen a build, are done in a release build only.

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

**Exported consts.** An importer takes a const as it takes a type: resolved in its own module when
first named, so its value may use what that module keeps private, and entered under the name the
importer writes (`X` or `V.X`). `V.X` stays one name, as a type's does, since only palan-sa knows `V`
is an alias. Its value must be known from declarations alone, as an importer runs nothing. Before:
a const could not be exported, so a module's users repeated its values.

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
(Optimization.md 3; a release build only, as only its codegen writes them). A module two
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

**Reaching the end.** The same flow tells whether a function returning an unnamed value can reach its
end without a return, an error in every mode. A `while` on a true literal is left only by a `break`,
and nothing follows a call of a C function declared `noreturn`. A Palan function is not known to never
return: a caller sees only its declaration, which has no way to say it.

**Origins.** A borrow, and a struct holding one, carries the set of storages it may point into,
recorded by its holder's path in the flow that follows gives, so branches and loops join them as they
join gives and a loop is analyzed once. A store at an index known only at run time, or by a call, adds
to what is below rather than replacing it. What a borrow points into has a path apart from the
borrow's. Not taken: lifetimes written in the program, or Rust's ban on changes while a borrow lives.

- A struct copied from a location takes the records of its fields one by one, so replacing a borrow in
  the copy ends what that field held.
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
  no argument shows, whether a C pointer is NULL beyond `@&T` or the caller's to free.
- `#unsafe` leaves out every check `PlnSaSafety` makes, but inside it the flow is still followed, so a
  `&` emptied inside and not filled outside is an error outside. Not taken: trusting what `#unsafe`
  code leaves, which would hide errors far from it.

### 3.14 Parts of Arrays

The Language Reference's Arrays states the rules; this section keeps the design.

- **What a part is.** `@buf[pos:n]` borrows `buf`'s elements from `pos` up to `n`, as `@!v[0]`
  borrows one: the safety checks follow it into `buf`'s elements, so `push` or the end of `buf`'s
  scope ends it. The AST writes it as `@` of the location `buf[pos:n]` (`arr-range`), an element
  at an index not known, so whatever handles `@` of a location handles it. Not taken: a borrow of
  the array itself, which would outlive a `push` that moves the elements; a node of its own, which
  each use of `@` would have to be taught.
- **Two values.** A part's value is where it starts and its length, two 64-bit values. palan-sa
  keeps the length as an array sized at run time keeps its own, in a variable `__<name>_d0`, and
  gives it to a function as an argument of its own, as a variadic parameter's count: palan-codegen
  sees two variables, two VRegs, and two registers as C passes `struct { const T *p; size_t n; }`
  (but split when only one argument register is left). A function returns it as two return values,
  in `rax` and `rcx` as any two are, and a field holds it in 16 bytes, the count 8 bytes after
  where it starts. Not taken: a two-word value in palan-codegen, a second representation of an
  array whose length is kept at run time; an internal struct in sa.json, kept in memory and read
  at each use.
- An array whose length is known (`[n]T`, `[+]T`, `@[n]T`, a part) is given to a `@[:]T` with its
  length; a part is given to a `@[]T` (a C function's pointer too) as where it starts.
- **Checks.** A debug build checks `0 <= pos <= n <= length` (`0 <= pos <= n` from a `@[]T`, whose
  length is not known) where the part is made, as the other checks of the writer's errors: palan-sa
  compares, and a function of rt reports and aborts. A release build checks nothing, as an index is
  not checked.

### 3.15 Packs

- **The loop.** `pack for copy s, i in a` is SIMD the programmer writes: the compiler does not turn a
  `for` into it, nor say when it cannot. How many elements a pack has is the target's, so a program
  reads it as `len(s)` and `i` is the index of its first. `pack` is a word only before `for`, as
  `copy` is only in one.
- **What a pack is.** Its type is `simd_` and the element's type: `uint8`, `int32`, `uint32`, `int64`,
  `uint64`, `flo32` or `flo64`. A pack is a local variable's value alone: it is not passed, returned,
  or stored in a field, and is written to an array only through the loop's `@!d`. A
  built-in function is chosen by an argument of these types, so its name needs no `__` and hides no
  function of the program's.
- **Writing to the array.** With `@!d` in place of `copy s`, as in a `for`, `d` is the array's own
  elements: `d + 1 -> d` writes them, `len(d)` of them, and nothing outside the array. A value
  assigned is any the elements' type has: a counted pack, a whole one, or a number. `copy s` stays a
  copy, whose assignment leaves the array alone. The elements are loaded once, at the start of the
  iteration, and only if the body reads `d`; an assignment changes `d` and the array at once. So `d`
  does not see its elements changed under another name in the same iteration. Not taken: a load
  wherever `d` is read, which would load a condition's elements several times over. `@s` is an error:
  reading is what `copy` does.
- **Several arrays.** `pack for @!d in a, copy s in b, copy t in c { s + K * t -> d; }` goes over
  all of them at one position. The index is written after the first variable only, and is
  everyone's; so is the count, so the elements must be of one width, though not of one type. The
  arrays must be of one length: an error where two constant lengths differ, and otherwise checked by
  a debug build before the first iteration; a release build goes by the first array's. Elements at
  an offset are those of a part, `copy r in @a[1:]`. The arrays are evaluated in the order written,
  once, and the rules of `for` on changing its array in the body hold for each. Not taken: a
  function that loads a pack at an index, whose bounds would have to be checked at every load; the
  shortest length, which would hide a mistake in one.
- **An array written and read at an offset.** All of an iteration's loads come before its body. So
  where `d` and `s` are parts of one array that overlap at an offset, whether `s` has what an earlier
  iteration wrote depends on the size of a pack, and so does the result. It is not an error, as
  palan-sa cannot tell the parts that overlap from those that do not; the Reference says so.
- **Arithmetic.** `+` and `-` take packs of every type; `*` those of 32-bit integers and floats; `/`
  those of floats. Each element's result is what the operator gives for two numbers of the type, an
  integer wrapping. Not taken: `*` of 64-bit integers, which has no instruction up to SSE4.2 and takes
  about ten for two elements, more than two multiplications of one; `/` of integers, which has none
  either.
- **A pack outside the loop.** A sum over an array keeps one partial sum for each element of a pack,
  in a variable that outlives the iterations:

  ```
  simd_int32 t = 0;
  pack for copy s in a { t + s -> t; }
  return sum(t);
  ```

  It is declared anywhere a local variable is, with its first value; a number there, or beside a pack
  in an operator, is every element's. Both sides of an operator have one element type: nothing is
  widened.
- **Whole and counted packs.** A variable declared from numbers and whole packs is whole: it has all
  the elements a pack can have, and `len(t)` is their number. The loop's `s`, and whatever is computed
  from it, has `len(s)`, `t + s` too. Which one a value is follows from the program's text, not from
  the iteration. Assigned to a whole variable, a counted pack replaces the elements it has, and the
  others keep the variable's values: `t + s - 1 -> t` neither adds nor subtracts for an element the
  array does not have. Not taken: zeros in place of the missing elements, right for `t + s` only; a
  whole result of `t + s`, from which `- 1` would then subtract for the missing elements too.
- **`sum(t)`** adds the elements of a pack, those it has, into one value. That of integers is of 64
  bits, an `int64` for a signed type and a `uint64` for an unsigned one, so that in
  `total + sum(s) -> total` no pack's sum wraps before it is added; that of floats is of the element's
  type. What wrapped in `t`, as in `t + s -> t`, stays so. `n + sum(select(s == ' ', one, 0)) -> n`,
  with `simd_uint8 one = 1`, counts. Not taken: the element's type, in which a pack of bytes wraps
  after a few elements; `sum32` and `sum64`, as `int32(sum(s))` says the first, and has the same low
  32 bits however wide the additions are, so palan-codegen adds in 32 bits there; `t + s -> t` of a
  `simd_uint64` and a `simd_uint8`, a fifth to a third faster in C, as `t` has 2 elements and `s` 16,
  and an operator goes element by element and widens nothing; `sum(@a)` of an array, which neither
  counts nor adds what is computed.
- **Adding up a pack.** Bytes take one `psadbw`, which gives two 64-bit sums. 32-bit integers are
  widened into two packs, added. The upper half is then added to the lower until one is left. A sum
  of floats made this way adds in another order than a `for` does, so its last digits may differ,
  also between processors with packs of different sizes: `pack for` is where the program accepts that.
- **Two values.** As a part of an array, a pack is two variables: its elements, and their count in
  `__<name>_d0`; a whole one is its elements alone. An operator works on all of them, whatever
  the count. Assigning a counted pack to a whole variable is a choice between the two by the count: one
  VProg instruction, which goes where the count is a constant. The loop is an ordinary `while`
  stepping by the pack's size, with one copy of the body in sa.json. palan-codegen makes a second one
  in a release build, for the whole packs, where the count is a constant (Optimization.md 4). Not
  taken: two bodies from palan-sa, which cannot choose by the size of the machine code, and which
  every later stage would read twice.
- **Storing a short pack** writes its bytes in pieces of 8, 4, 2 and 1, those its count has, so no
  byte past it is written, not even with the value it had: another thread may be writing there. Not
  taken: loading 16 bytes, replacing the first and storing them back.
- **The last pack** has the elements left, whose bytes are loaded whatever their type. Nothing outside
  the array is read: two loads that may overlap, of 8, 4 or 2 bytes, are shifted into place in integer
  registers, which make the pack. Not taken: copying the elements to 16 bytes of the frame and loading
  those, which takes 3 times as long, as the load has to wait for the smaller stores; reading past the
  end where the page allows it, which memory checkers report; loading the array's last 16 bytes, which
  an array shorter than that does not have.
- **`firstPosInRanges(s, ranges)`** is the index in `s` of its first element in one of the ranges, or
  `len(s)`: no test and no `-1` to turn into a length. The ranges are a constant, up to 8 pairs of a
  lowest and a highest byte, as one `pcmpestri` takes. It stands for that instruction: a target
  without one compares each range instead, but none chooses by the number of ranges. A search that
  is faster as comparisons is written as them.
- **Comparisons and masks.** `s == '\r'` compares every element with the value and gives a mask: a
  yes or no for each element, as the comparison of one element gives a `bool`. `==`, `!=`, `<`, `<=`,
  `>` and `>=` take a pack and a number, or two packs of one type. One side at least is counted, as a
  mask is of `len(s)` elements. `&&`, `||` and `!` take masks, element by element. So that a condition
  on an element is one on a pack, they are the operators and the precedence of `bool`, and a NaN
  compares as it does there; unlike there, the right side is always computed, as no one element
  decides it. A mask is not a `bool`: an `if` on one is an error, as it could mean any element or all.
- **A mask's type** is `simd_mask8`, `simd_mask32` or `simd_mask64`, by the width of the elements
  compared: every bit of an element's place is set for a yes, so masks of one width combine whatever
  was compared, an `int32` with a `flo32`. Those of two widths do not, having different numbers of
  elements. Not taken: a type for each element type, whose masks could not be combined; one type for
  all, with which the width would be found out only by looking for where a mask came from.
- **`firstPos(m)`** is the index of the first yes in a mask of any width, or `len(s)`, as
  `firstPosInRanges` gives.
- **`for n in allPos(m)`** goes over the positions of all the yeses in a mask, in order: `n`, an
  `int64`, counts from the pack's first element as `firstPos(m)` does, so an element's index in the
  array is `i + n`. It has the form of `for k in keys(@d)`: neither `n` nor `k` is an element, so
  neither takes `copy` or `@`, and `allPos` is no function but names what the loop goes over.
  `for copy x in allPos(...)` therefore still calls a program's function of the name. `n` cannot be
  assigned to, as an index cannot, and `break` and `continue` are the inner loop's.
- **How the positions are taken.** The mask is computed once and turned into an integer with a bit
  for each element, those past `len(s)` cleared, so an assignment to the mask in the body changes
  nothing in the loop. Each iteration takes the lowest bit's position and clears the bit before the
  body, so that `continue` finds it done; the loop ends at 0. It is lowered to a `while` over that
  integer, for which sa.json has two expressions of its own: a mask as bits, and the position of the
  lowest bit. Not taken: `for n in m`, which does not say whether `n` is a position or a yes or no;
  a function giving the position after a given one, with which every loop repeats the test for the
  end and the `+ 1`; a function returning the positions as an array, which needs memory; a loop over
  the whole array's indices, `for j in allPos(a == ',')`, which would hide the pack and the work
  done once for each.
- **`select(m, x, y)`** has the element of `x` where the mask `m` has a yes, and that of `y`
  elsewhere: `select(d >= 'a' && d <= 'z', d - 32, d) -> d`. `x` and `y` are packs of one type, of
  the mask's width, or one of them a number; two numbers would not say the type. Both are always
  computed. The result is counted, as the mask is. It is chosen by its first argument, a mask, as
  `firstPos` is. Not taken: an `if` on a mask, whose body would have to run for some elements and
  not for others, calls and `return` included.
- **Holding a mask.** A variable may be declared of a mask, `simd_mask8 m = s == '\r';` or `m = ...`,
  in the body of a `pack for`, whose pack's count is also the mask's. It is not passed, returned,
  stored in a field or an element, or declared outside the loop in this version: a mask is of one
  pack's elements, and there is none outside.
- **To the target whole.** Loading a pack, storing one, a search, an operator, a comparison and a
  `select` are each one expression or statement of sa.json and one VProg instruction, and become
  machine instructions only in the x86-64 emitter. The short load stands after the function's code
  and takes no registers from it. With SSE2 each range is compared with the 16 bytes at once and the
  results are joined in a bit mask, where the bit at `len(s)` is set before the lowest is looked
  for: that gives `len(s)` when none is found, and what lies past a short pack is never seen. With
  SSE4.2 the search is `pcmpestri`, given `len(s)` as the length; it gives 16 when none is found,
  which a conditional move on its carry flag makes `len(s)`. Its three fixed registers are clobbers
  of the target description for that level.
- **Operations without an instruction** are made of several in the emitter, by the level: an order of
  unsigned integers is that of signed ones with the highest bit of both flipped; `*` of 32-bit
  integers is `pmulld` with SSE4.1, and two `pmuludq` joined without it; a comparison of 64-bit
  integers is `pcmpeqq` or `pcmpgtq` with x86-64-v2, and with SSE2 is made of one of their halves or,
  for an order, of the sign of their difference. sa.json and VProg say only what is computed, so neither depends on the level.
- **Which instructions** may be used is `palan --cpu`: a level of x86-64 processors, `x86-64` (SSE2)
  or `x86-64-v2` (up to SSE4.2), named as gcc's `-march` names them. Not taken: an option for each
  instruction set, whose combinations would each need work files. The default, `native`, is the
  newer one of the machine compiling. Only `palan` looks at the machine: palan-codegen is given a
  level, `x86-64` if none, so its output does not depend on where it runs. Up to palan-sa nothing
  depends on the level. An executable does not check the processor it runs on.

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
  home/user/proj/util.pa.<mode>.sa.json                      a module's, reused by every entry
  home/user/proj/util.pa.<mode>.<cpu>.{s,o,inline.json}      a module's, reused by every entry
  home/user/proj/main.pa.<mode>.d/{__allocators.*,entry.*,out}  an entry's own
  home/user/proj/utf8.pa.<mode>.alloc/__allocators.*         a library module's allocators (3.6)
  home/user/proj/utf8.pa.<mode>.lib/{utf8.pai*,*.o}          what `--lib` builds from a main source
  home/user/libs/foo/bar.pai.ast.json                        the AST of a library's interface
```

`<mode>` is `debug` or `release`, and `<cpu>` the level of `--cpu` (3.15). The AST, the slowest step
with `cinclude`s, is shared by both modes.

A module's files mirror its source's absolute path and do not depend on the entry, so `palan util.pa`
(its tests) and `palan main.pa` share them. As with `make`, a step is skipped if its result is newer
than everything it depends on (an equal time counts as older):

- the AST: the source or `.pai`, the C headers it read, the tools;
- the sa.json: its AST, the ASTs of every module and `.pai` its imports reach, the tools;
- the object: its sa.json and, in a release build, those of the source modules its imports reach
  and the `.inline/` files of the libraries they reach (Optimization.md 3), the tools.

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
  `PALAN_WORK`. `std` is built with `--cpu=x86-64`, as a package runs on other machines than it is
  built on; its functions a release build expands are compiled for the program's level.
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
