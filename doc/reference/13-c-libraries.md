# C Library Integration

```palan
cinclude <stdio.h>;          // system header — functions visible as unqualified calls
cinclude "myheader.h";       // local header
printf("%ld\n", x);          // call C function directly

cinclude <stdio.h> as S;     // alias — functions accessible only as S.xxx()
S.printf("%d\n", 42);        // qualified call

cinclude <math.h> link "m";  // link against libm (-lm) when building
```

## Function Calls

- `cinclude` makes C functions visible from the declaration point to the end of the enclosing scope.
- A C function whose signature uses a C type Palan cannot represent (`va_list`, `__int128`, a
  `_Complex` type) can be cincluded, but calling it is a compile error. For a `v` function taking
  a `va_list` (`vprintf`), call the one without the `v` (`printf`). `tgmath.h` cannot be
  cincluded: it requires a GNU compiler.
- With an alias, functions are accessible only via the qualified form `alias.funcName(...)`.
- The number of arguments must match the number of parameters; a variadic C function takes at least
  its fixed parameters. A C function declared with empty parentheses `f()` takes no arguments, the
  same as `f(void)`.
- A macro that names another declared function (glibc's `#define sscanf __isoc99_sscanf`) makes
  its name call that function, as in C. So `sscanf` has the C99 behavior, and `strerror_r` and
  `libgen.h`'s `basename` are the XPG versions.

## Link Libraries

- Some C headers declare functions that live outside libc, in a separate shared library — `math.h`'s
  `sqrt`/`pow`/`sin`/etc, for instance, are only in libm. A `link` clause on `cinclude` names the
  library to add to the final link step: `cinclude <math.h> link "m";` appends `-lm` to the `ld`
  invocation, the same as passing `-lm` on a C compiler's command line. Palan does not keep a
  built-in header-to-library lookup table — every third-party library must be named explicitly with
  `link`, since a lookup table covering every header a program might ever cinclude would itself need
  ongoing maintenance.
- Multiple libraries in one clause are comma-separated: `cinclude <stdio.h> link "rt", "m";`. The
  `link` clause comes last, after an optional `as` alias.
- A library name may contain only letters, digits, `_`, `.`, `+` and `-`, and may not be empty — it
  is appended directly after `-l` when invoking the linker, so this is checked at compile time
  rather than left to fail at the `ld` step.
- Library names are collected across the whole program, not scoped to the file or block where
  `link` appears: a `link` clause inside a function body or `{ }` block, or one that reaches the
  final binary only through an `import`ed module, still ends up on the final `ld` command line. The
  same library named more than once (in one `link` clause, in different clauses, or across
  different modules) is deduplicated.
- A header may be cincluded with `link` in one place and without it elsewhere in the same program —
  the library is added to the link step regardless of which cincluding site names it.
- A name ending in `.o` is an object file to link instead of a library, such as one compiled from
  your own C source: `cinclude "util.h" link "util.o";`. A relative path is relative to the
  directory of the source file, as a local `cinclude` header is. A missing file is a compile error.
  Object files and libraries can be mixed in one clause (`link "m", "lib/util.o"`), and object
  files are collected and deduplicated across the whole program in the same way.
- `link` is not a reserved word — it is only recognized as introducing this clause immediately after
  a `cinclude` path (and optional `as` alias). `unistd.h`'s `link()` function, for example, remains
  callable as an ordinary C function.

## Exporting C Types

`cinclude <stdio.h> export FILE, fpos_t;` names the C types a module's public declarations use, for
building it as a library (see [Building a Library](12-modules.md#building-a-library)).

- The module still uses the whole header, so `printf` works as it does without the clause.
- A program using the library needs the header too. A `cinclude` without the clause, used only in
  function bodies, asks nothing of it.
- The program can write `FILE` only after a `cinclude` of its own.
- The clause comes before `link`: `cinclude <uv.h> export uv_loop_t link "uv";`.
- It is accepted only on a top-level `cinclude`; in a block or a function it is a compile error.
- An ordinary `import` of a source file does not read the clause.
- The public declarations of a library can use C types of system headers only: a local header
  (`cinclude "x.h" export T;`) would not be found by the library's reader, so `--lib` reports an
  error. Wrap such a type in an [opaque type](12-modules.md#opaque-types) to publish it.

## Typedefs

- A `typedef` a cincluded C header defines is registered as soon as the header is cincluded,
  whether or not any C function or global in that same header references it. For example,
  `cinclude <stdint.h>; int32_t x = 5;` works even though `stdint.h` declares no C functions at
  all — every typedef is registered, not only those a function signature uses. `size_t n = strlen(s);` after `cinclude <string.h>;` works the same way, just less
  visibly, since `string.h` also declares functions.
- Typedefs that resolve to a primitive type are registered as a Palan type alias (see
  [Type Aliases](04-variables.md#type-aliases)). Typedefs that resolve to a struct (e.g. `FILE`, `typedef struct
  _IO_FILE FILE;`, including a multi-level chain) are registered and usable the same way as a
  native struct type — see [Incomplete Struct Types](#incomplete-struct-types-opaque-handles) below
  for the case where the struct's own layout isn't known. This includes a struct body
  with no tag of its own (`typedef struct { int quot; int rem; } div_t;`) — the typedef's own name
  is used as the struct's tag, so `div_t`/`ldiv_t`/`lldiv_t` (from `stdlib.h`'s `div`/`ldiv`/`lldiv`)
  are usable struct types exactly like a tagged one.
- Typedefs that bottom out in a pointer type are usable as a pointer type alias: `@!T` when the
  pointee is not `const`, `@T` when it is (`typedef void *timer_t;` is `@!void`, `typedef const
  char *CS;` is `@int8`). A typedef of a function pointer is a [function pointer
  type](07-functions.md#function-pointers) (`__compar_fn_t` is `@func(@void, @void) -> int32`).
- Typedefs that bottom out in a union are usable the same way as struct typedefs (see
  [Union Types](#union-types) below). A typedef of an enum is another name for it (see
  [C Enum Types](#c-enum-types) below).
- A header may use a typedef from a header cincluded before it, as in C where both are included
  into one translation unit: `cinclude <stdio.h>; cinclude <jpeglib.h>;` lets `jpeglib.h`'s
  declarations use `size_t` and `FILE`. Typedefs that bottom out in a pointer type are not carried
  over this way.
- Macros carry over the same way: a header sees every macro the headers cincluded before it in the
  same or an enclosing scope defined or `#undef`ed, so its `#ifdef`s and macro uses work as in C.
  A header that such a cinclude already read is skipped by its include guard, as in C, and its
  declarations come from that earlier cinclude. What a block's cincludes carry over ends with the
  block: a later `cinclude` of the same header outside it reads the header again.
- If multiple cincluded headers introduce the same typedef name resolving to the *same* underlying
  type, the first registration silently wins. If they resolve to *different* underlying types, this
  is a compile error.
- Aliased cinclude (`cinclude <x.h> as X;`) does not namespace imported typedefs — they are
  always registered globally. Only C function calls require the `X.` qualifier.
- Headers are read as by a C compiler that is not GNU's, which keeps the C library's ABI except
  for `sys/types.h`'s `register_t`: it is an `int32` rather than 64 bits. No C library function
  uses it.

## Macro Constants

- An object-like `#define` macro whose body folds down to a single compile-time integer value is
  usable by name from Palan the moment the header is cincluded — not as an imported symbol, but
  as a compile-time text substitution: every later reference to the name is replaced with the
  folded literal value, the same way the C preprocessor itself would substitute it. This covers a
  bare integer literal, a pointer-cast of one (e.g. `#define NULL ((void *)0)`), and an
  arithmetic or bitwise expression built from `| & ^ << >> + - * / %` over such forms (e.g.
  `sys/stat.h`'s `S_IRWXU`, defined as `(S_IREAD|S_IWRITE|S_IEXEC)`) — including one that
  references another already-defined macro (`#define S_IFDIR __S_IFDIR`). An operand may be
  C's `sizeof(type)`, which folds to the type's size as `size_t` when its layout is known (e.g.
  `sys/select.h`'s `__NFDBITS`, `(8 * (int) sizeof (__fd_mask))`). The same folding sizes a C
  struct's array fields, so `fd_set` is a complete struct and `select` can be called with it.
- A macro whose body doesn't fold this way — a string literal, a relational/equality/logical/
  ternary expression, or a reference to an identifier that never resolves — is left untouched.
  Referencing such a name from Palan is a compile error naming the macro. A function-like macro
  is called instead (see [Function-Like Macros](#function-like-macros)).

  ```palan
  cinclude <string.h>;
  if (strchr(s, 'x') == NULL) {
      // not found
  }
  ```

  `NULL` is a generic pointer value: it is compatible with and can be compared (`==`/`!=`)
  against any pointer-typed value, including C function return values, `[]T` array
  pointers, and struct pointer fields.
- A macro constant whose type C leaves open — a plain number such as `#define COLOR_RED 1` or
  `#define ERR (-1)`, or arithmetic over plain numbers like `S_IRWXU` — behaves exactly like an
  integer literal written in Palan: it takes the type its context expects and must fit in it. So
  `st.st_mode & S_IFMT` is `uint32` because `S_IFMT` takes `st_mode`'s type, and ncurses'
  `init_pair(1, COLOR_RED, COLOR_BLACK)` passes the constants to `short` parameters without a
  cast.
- A macro constant whose type C fixes — an unsigned or long suffix (`1U`, `5L`), `sizeof`, or an
  integer cast, as in ncurses' `A_REVERSE` (`unsigned int`) — keeps that type, and meets other operands
  through the [usual arithmetic conversions](03-types.md) like any typed value.
- A reference resolves against the last cincluded header that defines the name, textually
  before that reference, up to the end of the block the `cinclude` appears in. A reference that
  textually precedes every cincluding `cinclude` is left unresolved (`Undefined function`/`Undefined
  variable`), even if a later `cinclude` in the same file would otherwise define it.
- A later cincluded header may redefine or `#undef` a macro, as in C. References after that
  `cinclude` see the new value, or no macro at all.
- A macro constant silently takes priority over any same-named variable, parameter, or `const` in
  scope at the reference site, undiagnosed.
- Aliased cinclude (`cinclude <x.h> as X;`) does not namespace macro constants — they fold the
  same regardless of alias. Only C function calls require the `X.` qualifier.
- A macro constant is not visible across an `import`/`export` boundary — it is purely a
  same-file, parse-time substitution. A value built from one (e.g. an `export syscall`'s number,
  see [Raw Syscalls](14-syscalls.md)) is already a plain literal by the time it could be
  exported, so the folded *value* does cross that boundary even though the macro *name* never
  does.

## Function-Like Macros

A function-like `#define` macro is called like a function, and the call is replaced by the
macro's body with each parameter replaced by its argument, as the C preprocessor does:

```palan
cinclude <sys/stat.h>;
cinclude <sys/wait.h>;
stat st;
stat("/etc", @!st);
if (S_ISDIR(st.st_mode)) { ... }   // ((st.st_mode & S_IFMT) == S_IFDIR)
if (WIFEXITED(status)) { code = WEXITSTATUS(status); }
```

- The result is typed by the expression the body becomes, so the macro takes an argument of any
  type its body can use.
- An argument is evaluated each time its parameter appears in the body: `TWICE(f())` for
  `#define TWICE(x) ((x) + (x))` calls `f` twice.
- The body may use integer and character literals, arithmetic, bitwise, shift, comparison and
  logical operators, casts, member access (`.` and `->` are both `.`), subscripts, `*p` (as
  `p[0]`), `sizeof` of a type, calls of C functions, C global variables, enumerators and other
  macros. A body with any other form — `?:`, an assignment, a comma, a string, `sizeof` of an
  expression, `&`, `#`/`##`, `__VA_ARGS__` — can't be called; the error names the form:

  ```palan
  cinclude <sys/select.h>;
  FD_SET(0, @!fds);   // error: C macro 'FD_SET' uses an assignment, which Palan cannot translate.
  ```

- The names in the body mean the C functions and C global variables declared by the
  `cinclude`s before the call, never a Palan variable or function of the same name. A name with
  no such declaration makes the macro uncallable, as an untranslatable form does.
- A macro is called rather than a C function of the same name, as in C (ncurses' `COLOR_PAIR`,
  `timeout`). When the macro can't be called, the function is; with no function the call is an
  error.
- The arithmetic follows Palan's rules, not C's, so two results differ from C: `>>` is Palan's
  `>>>`, which fills a negative signed value with zeros, and operands narrower than 32 bits are
  not promoted to `int` first, so a result that overflows their type wraps there.
- A macro is visible from its `cinclude` to the end of the enclosing block, and a later header
  that redefines or `#undef`s it ends it there. Under an aliased cinclude
  (`cinclude <x.h> as X;`) a macro is called as `X.NAME(...)`, like a C function.

## C Global Variables

- A file-scope `extern` object declared in a cincluded header, whose type is a primitive, an enum
  or a pointer (e.g. `extern FILE *stdout;`), is captured as a readable Palan variable of the same
  name, visible from the cinclude point to the end of the enclosing scope — the same rule as a
  cincluded function. `static` declarations, block-scope declarations, and arrays or by-value
  struct/union globals are not captured.

  ```palan
  cinclude <stdio.h>;
  fprintf(stderr, "starting up\n");   // stderr resolves to the C global
  ```

- **Written only with permission**: a C global can be read anywhere it is visible, but writing
  it needs a `global` statement, the same one that lists the functions of a
  [global variable](12-modules.md#global-variables): `global optind;` lets the top-level statements after it
  write `optind`, and `global optind for parse!;` lets `parse` write it too. Without one,
  assigning to it (`x -> stdout`) or taking a writable address (`@!optind`) is a compile error.
  This restricts the variable itself, not what it points to — the *pointee* keeps its own
  C-declared mutability, so `fwrite(data, 1, n, stdout)` (writing through the `FILE *` value
  `stdout` holds) works normally. A borrow stored in it is checked as one stored in a Palan
  global ([Borrow Lifetimes](11-ownership.md#borrow-lifetimes)).
- Aliased cinclude (`cinclude <x.h> as X;`) does not namespace C globals either — like typedefs
  and constants, they are always registered globally; only a function call needs the `X.`
  qualifier.

## Struct Types

- A C `struct Name { ... }` defined (with a full field list, not just forward-declared) in a
  cincluded header becomes a usable [struct type](09-structs.md) under that same name — field
  access, embedded struct-typed fields, and struct-typed function parameters all work identically
  to a struct declared natively with `type Name { ... }`. A tag that is only forward-declared, or
  whose full definition can't be captured, is still usable under its name — see [Incomplete
  Struct Types](#incomplete-struct-types-opaque-handles) below.
- A C pointer field (`T *f;`, or a pointer array `T *f[n];`) is `@!T` when its pointee is not
  `const` and `@T` when it is (`const T *f;`), the same rule as a C function's pointer parameters.
- A function pointer field (or an array of them) is a [function pointer](07-functions.md#function-pointers)
  field, and `s.f(args)` calls through it. One whose signature can't be expressed as `@func(...)`
  (a variadic one, for example) keeps its place in the layout but cannot be read, written, or have
  its address taken.
- A struct pointer *returned* by a C function should be bound to a non-owning `@T`/`@!T`-typed
  local variable, not a named return — the pointer may be owned by C (e.g. a static internal
  buffer), so no automatic freeing is registered for it:

  ```palan
  cinclude <time.h>;
  cinclude <stdio.h>;

  time_t t = int64(0);
  @!tm p = gmtime(@t);                        // non-owning: gmtime owns the storage, not Palan
  printf("%d\n", int32(p.tm_year) + 1900);    // 1970
  ```

  A struct passed *into* a C call's struct pointer parameter is borrowed the same way as for a
  native `@T`/`@!T` parameter: write `@s` for a `const` pointer parameter and `@!s` otherwise
  (`mktime(@!t)`, `asctime(@t)`; see
  [Struct types in function signatures](09-structs.md#struct-types-in-function-signatures)).

## Structs Returned By Value

A C function that returns a struct **by value** (not by pointer) can be received directly into a
struct-typed local variable's initializer, the same syntax as a native call:

```palan
cinclude <stdlib.h>;
cinclude <stdio.h>;

div_t d = div(7, 2);
printf("%d %d\n", d.quot, d.rem);   // 3 1
```

- The variable's own storage is what the C call writes into — this is an ordinary owning struct
  local, freed automatically at scope exit like any other, not a `@T`/`@!T`-typed handle to
  something C owns (contrast with the pointer-returning case above).
- This is implemented as a general System V AMD64 return-value classification, not a
  `div_t`-specific special case: a struct of 16 bytes or less comes back in registers (`%rax`/
  `%rdx` for integer-classified eightbytes, `%xmm0`/`%xmm1` for floating-point ones, mixed if the
  struct has both), and a struct larger than 16 bytes comes back through a hidden destination
  pointer, the same ABI a C caller would use.
- Writing a call that returns a struct by value anywhere other than a struct variable's
  initializer — as a bare statement, discarding the result — is a compile error: the call still
  has to happen, but there is nowhere to write the result, so the compiler rejects it instead of
  silently dropping the call.
- Native Palan functions do not gain a struct-by-value return syntax from this — this feature is
  about receiving a C function's by-value return, not a Palan-side language addition.

## Structs Passed By Value

A C function that takes a struct **by value** is called with the struct written by name, as for a
native struct-type parameter; the function receives a copy:

```palan
cinclude <stdio.h>;

func cwrite(@!void cookie, @int8 buf, uint64 size) -> int64 n {
    printf("[%.*s]", int32(size), buf);
    int64(size) -> n;
}

cookie_io_functions_t io;
cwrite -> io.write;
@!FILE f = fopencookie(NULL, "w", io);
fprintf(f, "hello");                 // [hello]
fclose(f);
```

- The argument can be a struct variable, a struct field or array element, a struct returned by a
  call, a struct literal (`{x: 1, y: 2}`), or a `@T`/`@!T` pointer to the struct — a read-only
  `@T` is fine, since only a copy is passed. Changes the C function makes to its copy are not
  seen by the caller.
- The struct is passed the way a C caller would pass it under the System V AMD64 ABI: in
  registers when it is 16 bytes or less and its parts fit in the remaining argument registers,
  on the stack otherwise. A union is passed the same way.
- A C function that takes a struct by value cannot be used as a function pointer.

## Passing a Palan Function as a Callback

A bare Palan function name, written in a C function's argument position, is passed as that
function's address — the common C idiom of handing a callback to a library function like
`qsort`:

```palan
cinclude <stdlib.h>;
cinclude <stdio.h>;

func cmp(@int32 a, @int32 b) -> int32 { return a[0] - b[0]; }

[4]int32 arr;
5 -> arr[0];  3 -> arr[1];  1 -> arr[2];  4 -> arr[3];
qsort(arr, uint64(4), uint64(4), cmp);
printf("%d %d %d %d\n", arr[0], arr[1], arr[2], arr[3]);   // 1 3 4 5
```

- The C parameter is a [function pointer](07-functions.md#function-pointers) (`int (*)(const void *, const
  void *)` is `@func(@void, @void) -> int32`), and the function name is a value of that type. The
  rules for which functions match are in that section; in short, the parameter and return types
  must be the same, with no widening, since the C library calls the Palan function directly.
- `@void`/`@!void` — a pointer whose pointee type is `void` — exists to write the callback
  signatures C itself uses generically, such as `qsort`'s and `bsearch`'s `const void *`
  comparator arguments:

  ```palan
  cinclude <stdlib.h>;
  cinclude <stdio.h>;

  func cmp(@void a, @void b) -> int32 {
      @int32 x = a;   // give the void pointer a concrete type before reading through it
      @int32 y = b;
      return x[0] - y[0];
  }

  [4]int32 arr;
  1 -> arr[0];  3 -> arr[1];  4 -> arr[2];  5 -> arr[3];
  int32 key = 4;
  @!int32 found = bsearch(@key, arr, uint64(4), uint64(4), cmp);
  printf("%d\n", found[0]);   // 4

  int32 miss = 2;
  @!int32 none = bsearch(@miss, arr, uint64(4), uint64(4), cmp);
  printf("%d\n", none == NULL);   // 1 -- not found
  ```

  `void` can only appear as a pointer's pointee (`@void`/`@!void`) — a bare `void x;` variable is
  still rejected. A `@void`/`@!void` value is compatible with any other pointer type in both
  directions, so assigning it to a concretely-typed pointer variable (as `@int32 x = a;` does
  above) gives it a type to read or write through, as does a cast (`(a as @int32)[0]`). Indexing
  or dereferencing a void pointer directly (`a[0]`) is a compile error.
- A function registered with `atexit`/`at_quick_exit` must not read or write any of the calling
  scope's Palan-owned local variables: program exit frees all still-live owned locals before
  invoking the registered handlers, so by the time the handler runs, that storage is gone.

  ```palan
  cinclude <stdlib.h>;
  cinclude <stdio.h>;

  func say_bye()  { printf("bye\n"); }
  func say_last() { printf("last\n"); }

  atexit(say_bye);
  atexit(say_last);
  printf("hello\n");
  // output: hello / last / bye -- exit handlers run in LIFO order, same as C's atexit
  ```

## C Array Fields

- A fixed-size C array field (`char name[16];`) becomes an [array field](09-structs.md#array-fields) laid out
  in the struct, exactly like a native `$[16]int8 name;` field — element access and taking the
  address of an element both work. A field with more dimensions (`int cells[2][3];`) is the
  same as `$[2]$[3]int32 cells;`, an array of structs (`struct pt p[4];`) as `$[4]$pt p;`, and an
  array of pointers (`char *argv[4];`) as `$[4]@!int8 argv;`. A C function parameter declared
  as an array (`void take(char buf[32])`) decays to a plain pointer, same as in C — only the
  outermost dimension decays, so `char buf[2][3]` becomes a pointer to a 3-element row.

## Union Types

A C `union Name { ... }` (or `typedef union { ... } Name;`) from a cincluded header is usable under
its name everywhere a C struct is: a by-value variable declaration, `@`/`@!` address-of, field
read/write, a `$Name` field of a native struct, and passing it to a C function by pointer. All
members start at the same address, so writing one member changes what the others read, as in C;
the size is that of the largest member, rounded up to the largest member alignment.

`pthread.h`'s `pthread_mutex_t`, `pthread_cond_t` and `pthread_attr_t` are unions:

```palan
cinclude <pthread.h>;
cinclude <stdio.h>;

type Shared { int64 count; $pthread_mutex_t m; };

func worker(@!void arg) -> @!void {
    @!Shared sh = arg;
    pthread_mutex_lock(@!sh.m);
    sh.count + 1 -> sh.count;
    pthread_mutex_unlock(@!sh.m);
    return NULL;
}

Shared s;
pthread_mutex_init(@!s.m, NULL);
pthread_t t1;
pthread_t t2;
pthread_create(@!t1, NULL, worker, s);
pthread_create(@!t2, NULL, worker, s);
pthread_join(t1, NULL);
pthread_join(t2, NULL);
pthread_mutex_destroy(@!s.m);
printf("%ld\n", s.count);    // 2
```

`PTHREAD_MUTEX_INITIALIZER` and the other `*_INITIALIZER` macros expand to a brace initializer,
which Palan has no syntax for; call the matching `_init` function instead.

The fields of a C11 anonymous member, a struct or union body with no member name
(`struct S { int k; union { int a; float b; }; };`), are fields of the enclosing type:
`s.a` and `s.b` read and write the union directly. An anonymous body that has a member name
(`union { ... } u;`) is reached through that name (`s.u.a`).

## Packed and Aligned C Structs

A C struct or union declared with GCC's `__attribute__((packed))` or `__attribute__((aligned(N)))`,
on the type or on individual fields, has the same layout in Palan as in C: field offsets, size,
and the stride of an array of it all match. `sys/epoll.h`'s `struct epoll_event` is packed
(12 bytes, `data` at offset 4), so an array of it can be handed to `epoll_wait` directly:

```palan
cinclude <stdio.h>;
cinclude <unistd.h>;
cinclude <sys/epoll.h>;

[2]int32 fds;
pipe(@!fds[0]);
int32 ep = epoll_create1(0);
epoll_event ev;
EPOLLIN -> ev.events;
42 -> ev.data.u64;
epoll_ctl(ep, EPOLL_CTL_ADD, fds[0], @!ev);
write(fds[1], "x", 1);
[2]$epoll_event evs;
int32 n = epoll_wait(ep, @!evs[0], 2, 1000);
printf("%d %lu\n", n, evs[0].data.u64);    // 1 42
```

Attributes that change the type itself (`vector_size`, `mode`) are not supported: a typedef that
carries one is not imported, and on a struct field the header is rejected. A typedef that carries
`packed`/`aligned` after its own name (`typedef struct { ... } T __attribute__((aligned(16)));`)
is not imported either; the attribute on the struct itself (`typedef struct { ... }
__attribute__((aligned(16))) T;`) is fine.

## Bit-Fields

A C struct with bit-fields (`unsigned th_off:4;`) has the same layout in Palan as in C, so a
header such as `netinet/tcp.h` can be included and the struct passed to and from C. A bit-field
is read, written and given in a struct literal as a field of its declared type
(`unsigned flags:4` is a `uint32`):

```palan
cinclude <stdio.h>;
cinclude <netinet/tcp.h>;
tcphdr h;
5 -> h.th_off;
printf("%u\n", h.th_off);   // 5
```

- A value written keeps only its low bits, as in C, but an integer literal or constant that does
  not fit the width is a compile error (`16 -> h.th_off`).
- As in C, a bit-field has no address: `@h.th_off` is a compile error.
- A bit-field that a packed struct lays across two units of its type is not supported yet; using
  it is a compile error. The bit-fields of the C library and Linux headers are all inside one.

## C Enum Types

A C enum from a cincluded header is a Palan [enum](03-types.md#enum): its enumerators are referenced as
`Name.X`, and it follows the same type rules. `Name` is the tag (`enum Tag { ... }`) or the
typedef name (`typedef enum { ... } Name;`); when the enum has both, either name works. It can be
the type of a variable, a struct field, a C function's parameter or return value, and a C global.

```palan
cinclude <jpeglib.h>;

jpeg_compress_struct cinfo;
J_COLOR_SPACE.JCS_RGB -> cinfo.in_color_space;
JDCT_DEFAULT -> cinfo.dct_method;    // #define JDCT_DEFAULT JDCT_ISLOW
int32 cs = cinfo.in_color_space;     // widens to its base type
```

- A macro that is just one enumerator (`#define JDCT_DEFAULT JDCT_ISLOW`, or glibc's
  `#define SOCK_STREAM SOCK_STREAM`) has the enum's type. A macro computing with enumerators
  (`#define X (A + 1)`) is a plain integer constant, like any other [macro constant](#macro-constants).
- The enumerators of an enum with neither a tag nor a typedef name (`enum { A, B };`) are
  referenced without qualification (`A`), as plain integer constants.
- An enum with an enumerator whose value can't be computed at compile time (e.g. `= sizeof(struct
  Opaque)` for a forward-declared struct) is not available; a function or struct using it is treated as unsupported.

## Incomplete Struct Types (Opaque Handles)

A struct tag whose full layout isn't known to Palan — either because the header only
forward-declares it, or because one of its fields uses a shape [C Array Fields](#c-array-fields)
above doesn't support — is registered as an **incomplete struct**: its name resolves and it can
be used, but only through a pointer (`@T`/`@!T`), the same restriction C itself places on an
incomplete type. `DIR` (from `dirent.h`) is the running example: its underlying `struct
__dirstream` is only forward-declared, so `DIR` is incomplete, and `opendir`/`readdir`/`closedir`
all work with it purely as an opaque handle:

```palan
cinclude <dirent.h>;
@!DIR d = opendir(".");
closedir(d);
```

`@!DIR d = opendir(...)` is **not** automatically freed at scope exit — unlike an owning struct
pointer variable, the pointee here belongs to C (closed by `closedir`, not Palan's own allocator).

An incomplete struct cannot be used anywhere a full layout is required: a by-value variable
declaration (`DIR d;`), an owned or embedded array of it (`[n]DIR`/`[n]$DIR`), a field access
through it, subscripting an array of it, or embedding it in another struct. Each of these is a
compile error naming the struct and the reason (forward-declared in the header, or a field type
this version can't represent) — never a compiler crash.

---

[← Modules and Program Structure](12-modules.md) · [Contents](README.md) · [Raw Syscalls →](14-syscalls.md)
