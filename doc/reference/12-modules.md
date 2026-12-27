# Modules and Program Structure

Palan supports multi-file compilation. Functions and types declared with `export` are visible to other files that `import` the declaring file.

## Exporting a Function

```palan
// lib_add.pa
export func add(int32 a, int32 b) -> int32 {
    return a + b;
}
```

Functions without `export` are file-private and not accessible from other files.

## Exporting a Function to C

`cexport` exports a function as `export` does, and also lets C code linked into the program (see
[Link Libraries](13-c-libraries.md#link-libraries)) call it by its name:

```palan
// scale.pa
cinclude "scale.h" link "scale.o";   // scale.h: int32_t scaled(int32_t v); int32_t twice_scaled(int32_t v);
cexport func scaled(int32 v) -> int32 { return v * 10; }
```

```c
// scale.c
#include "scale.h"
int32_t twice_scaled(int32_t v) { return 2 * scaled(v); }
```

- The C name is the function's name, so it cannot be overloaded in its file. Its signature follows
  the rules of a [callback](13-c-libraries.md#passing-a-palan-function-as-a-callback): no several return values,
  no variadic parameter, no default arguments, and it cannot be an operator function.
- Other Palan files import it as any exported function, and a library's interface writes it as
  `cexport func scaled(int32 v) -> int32;`.
- A C declaration of the same name, such as one in the header the C code includes, is the same
  function: a call takes the Palan function's types. It is not checked against them.
- A name a C library already defines, such as `puts`, is not reported, and may replace that
  function for the whole program.
- `cexport` is a reserved word.

## Importing a File

```palan
// main.pa
cinclude <stdio.h>;
import "lib_add.pa";

printf("%d\n", add(3, 4));   // 7
```

- The path in `import` is relative to the importing file.
- Imported functions are visible from the `import` statement to the end of the enclosing scope.
- Block-scoped `import` (inside `{ }`) makes the imported functions visible only within that block.
- Circular imports (A imports B and B imports A) are supported.

## Selective Import

Import only named functions from a file:

```palan
cinclude <stdio.h>;
import square from "lib_math.pa";

printf("%ld\n", square(4));   // 16  (cube is not imported)
```

Multiple names can be listed with commas: `import square, cube from "lib_math.pa"`. An
[operator function](07-functions.md#operator-functions) is listed by its operator: `import vec3, +, - from "vec3.pa"`.

## Alias Import

Import all exports under a namespace prefix to avoid name conflicts:

```palan
cinclude <stdio.h>;
import "lib_math.pa" as L;

printf("%ld\n", L.square(3));  // 9
printf("%ld\n", L.cube(2));    // 8
```

- All calls must use the `L.f()` qualified form. Unqualified `square()` is a compile error.
- `L.f` without a call is the function as a [value](07-functions.md#function-pointers).
- Operator functions apply unqualified (`a + b`), since an operator cannot be written with `L.`.
- A variable named `L` hides the alias: `L.f()` is then a [method-form call](07-functions.md#method-form-calls) on the variable.

## Selective Alias Import

Import specific functions under a namespace prefix:

```palan
cinclude <stdio.h>;
import square from "lib_math.pa" as L;

printf("%ld\n", L.square(5));  // 25
```

## Exporting Types

A struct, enum, or type alias declared with `export type` can be imported like a function:

```palan
// vec3.pa
export type vec3 { flo32 x; flo32 y; flo32 z; };
export type Color enum { Red, Green };
export type Row = [3]vec3;
export func len2(@vec3 v) -> flo32 {
    return v.x * v.x + v.y * v.y + v.z * v.z;
}
```

```palan
// main.pa
import "vec3.pa";
vec3 p;
Color c = Color.Green;
flo32 l = len2(@p);
```

- An exported type is visible in the whole importing file, like a type declared in it. A
  type imported inside a block is visible from the `import` on.
- Under an alias import, write the type with the alias: `V.vec3`, `V.Color.Green`,
  `V.Color(1)`. The unqualified name is a compile error.
- A selective import lists types alongside functions: `import vec3, len2 from "vec3.pa";`.
- An exported type may use the declaring file's non-exported types, consts, and cincluded
  headers; those are not made nameable in the importing file.
- Two files may export types of the same name; a file importing both writes at least one of
  them with its alias (`import "b.pa" as B;` and `B.Point`).
- A file may declare a type with the name of an imported type it cannot write unqualified
  (one imported as `V.T`, or only brought along by another imported type). Declaring a type
  with a name an import makes writable is a compile error.
- Two files may import each other and use each other's types anywhere, including in type
  declarations, as long as no type contains itself (see [Declaration order](09-structs.md#declaration-order)).

## Exporting Constants

`export const` makes a top-level [constant](04-variables.md#constant-declarations) importable, by the
rules of an exported type (visible in the whole importing file, `V.X` under an alias, listed in a
selective import):

```palan
// parser.pa
const Unit = 1024;
export const Bad = -1, Incomplete = -2;
export const MaxHead = Unit * 8;
```

```palan
// main.pa
import "parser.pa";
import "parser.pa" as P;
[P.MaxHead]uint8 head;
int64 r = Bad;
```

- The importer writes the value in place of the name, as the declaring file does, so it may stand
  wherever a constant may: an array size, another constant, a default.
- The value may use what the file does not export, such as `Unit`. It must be known from the
  declarations: the length of an array whose size only its initializer gives is a compile error.
- Two files may export constants of the same name; a file importing both writes at least one of
  them with its alias. An imported constant's name cannot also be a constant, type or variable of
  the importing file, except under an alias.
- `export const` is written at the top level only.

## Re-exporting

`export import` imports a module and publishes what it publishes as this file's own, so a file
importing this one gets both:

```palan
// shapes.pa
export import "vec3.pa";
export func dot(@vec3 a, @vec3 b) -> flo32 { return a.x * b.x + a.y * b.y + a.z * b.z; }

// main.pa
import "shapes.pa";
vec3 p;                     // vec3 and len2 come from vec3.pa through shapes.pa
flo32 l = len2(@p);
```

- `export import f, T from "m.pa";` publishes only the names listed. A library's module is
  re-exported the same way (`export import <std/utf8>;`).
- An importer sees them as the file's own exports: bare, as `S.len2` under an alias
  (`import "shapes.pa" as S;`), or listed in a selective import. They keep their own module, so
  reaching one through two imports is not a clash. A chain of re-exports passes them on.
- `export import` is written at the top level only, and without an alias, which is a name of the
  importing file alone. Either is a compile error.
- A library's main cannot re-export one of its internal modules: `--lib` reports it, since the
  `.pai` could not state their types (see [Building a Library](#building-a-library)).

## Hidden and Read-only Fields

A field of an exported struct may start with `private` (not visible outside the file declaring the
struct) or `readonly` (read only outside it). Unmarked fields are public. Inside the file, every
field is used as usual.

```palan
// counter.pa
export type Counter {
    private [+]int64 log;
    readonly int64 count = 0;
};
export func add(@!Counter c, int64 v) { c.log.push(v); c.count + 1 -> c.count; }
```

```palan
// main.pa
import "counter.pa";
Counter c;
c.add(3);
int64 n = c.count;     // reading is fine
3 -> c.count;          // compile error: read-only outside counter.pa
int64 x = c.log[0];    // compile error: private
```

- Outside the file, a `readonly` field and whatever is reached through it are read only: `->`
  into it, `@!c.count`, a method-form call or `push` on it, `<<=` out of it, and writing an
  element, a field or a pointee through it are compile errors. A `readonly` pointer field is read
  as a read-only pointer (`@T`). To let other files change it, the declaring file provides a function.
- Operations on the whole value are allowed outside: copying, moving, `->`, passing `c` or `@!c`.
- A struct literal written outside sets only public fields, by name: naming a hidden field, or a
  positional literal of a struct having one, is a compile error. A hidden field without an
  [initializer](09-structs.md#field-initializers) thus makes such a literal impossible outside.
- `private` and `readonly` are not reserved words: they are names everywhere else. On a field of a
  struct that is not exported, they are a compile error.
- A library's interface lists hidden fields with their marks, since the struct's layout needs them.

## Opaque Types

`type Name = opaque T;` declares a type of its own holding a value of `T`, without letting other
files see what `T` is. Only a file that can write `T` reaches the contents:

```palan
// file.pa
cinclude <stdio.h>;
type Conn { int32 fd; [+]uint8 buf; };
export type Handle = opaque Conn;

export func open(int32 fd) -> Handle {
    Conn c;
    fd -> c.fd;
    return c as Handle;           // the owned value moves into the Handle
}
export func fd(@Handle h) -> int32 { return (h as @Conn).fd; }
export func close(Handle h) release { printf("closing %d\n", fd(@h)); }
```

```palan
// main.pa
import "file.pa";
Handle h = open(3);
int32 n = fd(@h);
Handle g <<= h;                   // moved, not copied
close(g>>);                       // released now, and not again
// h is released when its scope ends; close prints for it
```

- `T` is anything a variable owns: a struct (Palan's or C's), an array of constant sizes or a
  `[+]T`. A pointer, a `$T`, a primitive or an [incomplete C struct](13-c-libraries.md#incomplete-struct-types-opaque-handles) is a compile error.
- A value is owned, borrowed and moved as a struct is (`Handle`, `@Handle`, `@!Handle`, `<<=`,
  `->>`, `>>`), passed and returned, and released when its owner is.
- Where `T` cannot be written, what needs its layout is a compile error: a declaration without an
  initializer, a copy (`Handle b = a;`, `a -> b`, passing `a` to a `Handle` parameter), `sizeof`.
  Where it can, a declaration without an initializer allocates the contents and a copy copies
  them. A field access and `$Handle` are compile errors everywhere.
- `x as Handle` and `h as T` convert an owned value between the type and its contents, in a file
  that can write `T`, and only as a move: `<<=`, `->>`, `>>` or `return` (`T c <<= h as T;`). A
  borrow is cast as any pointer is (`@h as @T`).
- A field or an element of an opaque type (`type W { Handle h; };`, `[4]Handle`, `[+]Handle`)
  starts empty, as a variable is after `>>`, and is filled by `->>` (`open(3) ->> w.h;`).
  Releasing an empty one does nothing. Copying a value holding one is not supported in this
  version, nor is `push` of one that is not moved (`v.push(h>>)`, `v.push(open(3))`).
- A function marked `release`, in the file declaring the type, taking the owned type alone and
  returning nothing, is called whenever a value of the type is released. Called as an ordinary
  function, it takes the value over (`close(g>>)`), so it is not released twice. Its own
  parameter is released as the contents when it ends. A type has at most one; without one, the
  contents are released as they would be by themselves.
- A [library](#building-a-library) may publish an opaque type whose contents are a type of another
  of its files. Its interface writes `export type Handle = opaque;`, or `opaque @;` when the
  contents may hold a borrow, so that a borrow a call may store in one is followed (see
  [Borrow Lifetimes](11-ownership.md#borrow-lifetimes)) without the contents being known.
- `opaque` and `release` are reserved words.

## Module Names (`library`)

A module's name comes from its file alone, not from where it is or what imports it. It is the file
name without `.pa`, unless the file starts with a `library` declaration, which puts it in a
library:

```palan
// utf8.pa
library std;       // the module std.utf8
```

- `library std.io;` in `file.pa` names the module `std.io.file`.
- The declaration comes first in the file, at most once; `library` is a reserved word.
- Two modules of one name in a program are a compile error. Two `util.pa` in different
  directories meet unless they declare different libraries (`library proj.a;` and
  `library proj.b;`). A few different file names also give one name, such as `1x.pa` and `_1x.pa`.

## Building a Library

`palan --lib -o <dir> main.pa` builds a library from `main.pa` and the files it imports, each of
which must declare `library` with the same first name:

```palan
// utf8.pa
library std;
export func length([]uint8 s) -> int64 { ... }
```

This writes `<dir>/std/utf8.pai`, the interface a person reads to learn the library,
`<dir>/std/utf8.a`, the code, for the target being built for, and `<dir>/std/utf8.inline/`, the
small functions a release build of a program may expand where it calls them.

- The interface holds the main file's `export`s and whatever private types and constants those
  need, including the constants and type aliases of other files. Any `export` of an imported file
  is visible only inside the library: a constant the main file exports from another file's is
  declared there (`export const Max = L.Max;`).
- A type the library publishes is declared in the main file, which the other files may import. A
  public declaration using a struct or enum of another file, directly, through a type alias or
  through a field, is a compile error; an [opaque type](#opaque-types) of the main file may hold
  one.
- The global variables of every file are initialized when a program using the library starts,
  as an imported file's are (see [Global Variables](#global-variables)). The main file's
  [exported global variables](#exporting-global-variables) are published, without their
  initializers (`export global [3]int32 primes;`).
- The interface may rename a constant or type alias of another file to a name starting with `__`
  (see [Lexical Rules](02-lexical-rules.md)).

## Using a Library

`import <package/module>` imports a library's module, with the same forms as importing a file.
`libpath` says where to look, relative to the file writing it:

```palan
libpath "../libs";
import <geo/vec>;          // reads ../libs/geo/vec.pai, links ../libs/geo/vec.a

Vec a = vec(3.0, 4.0);
```

- The library's sources are not needed, only its `.pai` and `.a`. Its `.inline/`, when found next
  to them, lets a release build expand its small functions.
- A `libpath` may be written in any file and adds a place to look for the whole program.
- `std` is found with the compiler, and a `libpath` cannot replace it. Its modules are described
  in [Standard Library](15-standard-library.md).
- A package found under two `libpath`s is an error, as is a library built by another version of
  Palan or for another target.
- A library that imports another needs that one found too, through the program's `libpath`s.

## Program Structure

```palan
cinclude <stdio.h>;

int64 x = 10;
printf("%lld\n", x);
```

- Top-level statements run when the program starts, only in the file being built, after the
  [global variables](#global-variables) of every file are initialized. The top-level statements
  of an imported file are not executed, so a module can hold its own tests or usage examples.
- The top-level statements see the program's command-line arguments as `args`, a read-only
  borrowed variable-length array of C strings (`@[+]@[]uint8`). `args[0]` is the program's
  path, and `len(args)` counts it. `args` is a borrow, so it is used by name: `len(args)`,
  `args[i]`, `for copy a in args`, `f(args)` for a `@[+]@[]uint8` parameter. Functions do not see it
  unless it is passed, and declaring another `args` at the top level is a compile error.
  Every module has its own, so an imported module's top-level demo can read the arguments when
  it is the file being built.

  ```palan
  cinclude <stdio.h>;

  for copy a, i in args {
      if i > 0 { printf("%s\n", a); }
  }
  ```

  `palan echo.pa x y` prints `x` and `y`.
- A top-level variable is visible to the top-level statements after it, but not inside
  functions, unless it is a [global variable](#global-variables).
- User-defined functions can be placed before or after top-level statements.
- `return` is not valid at top-level. To exit early, call `exit()` from `<stdlib.h>`.

## Global Variables

```palan
cinclude <stdlib.h>;

global int32 calls = 0 for cmp!, report;
global int32 dir = 1;
global dir for cmp;

func cmp(@int32 a, @int32 b) -> int32 r {
    calls + 1 -> calls;
    (a[0] - b[0]) * dir -> r;
}
```

- A top-level variable declared with `global` can be used by the functions its `for` list
  names, an [operator function](07-functions.md#operator-functions) by its operator (`for +`). A function named
  alone may only read the variable; with `!` after its name it may also write it. A `global` statement without a type adds functions to the list later
  (`global dir for cmp;`). Functions not listed do not see the variable, so they may use its
  name for their own parameters and variables; a listed function may not.
- This is how a function C calls with fixed arguments, such as a `qsort` comparator or a libuv
  callback, gets at what it needs.
- `global` is a reserved word. It is written only at the top level of a file, declares one
  variable, and lists only functions defined at the top level of the same file (a name covers all
  its overloads).
- A listed function sees an array or struct variable as it would a `@` parameter (`@!` with `!`):
  it reads (or writes) the elements and fields, but cannot replace the variable itself. A
  number or pointer variable it can assign only with `!`; what a pointer points to keeps the
  pointer's own type (`@!T` stays writable through).
- Global variables are initialized when the program starts, before any top-level statement
  runs, in every file of the program: each file once, the files it imports first, then its own
  in declaration order. So a listed function works wherever it is called, even from a top-level
  statement before the declaration.
- An initializer cannot use an ordinary top-level variable or `args`, which do not exist yet
  (a compile error). It can use constants, functions and the global variables declared before it.
- When files import each other in a circle, they are initialized in import order, and a function
  reached from one may see another's global variables not yet initialized (zero, or an empty owner).
- To build the state when the user chooses, declare the variable without an initializer and
  export a function that sets it:

  ```palan
  type Config { int32 level; };
  global Config config for configure!;
  export func configure(int32 level) { level -> config.level; }
  ```

- What a global variable owns lives until the program ends; it is not freed at the end of the
  top level. A value it is reassigned away from at the top level is freed as usual.

## Exporting Global Variables

`export global` lets the files importing this one use the variable as their own global
variable:

```palan
// counter.pa
export global int64 count = 0 for inc!;
export func inc() { count + 1 -> count; }
```

```palan
// main.pa
cinclude <stdio.h>;
import "counter.pa";
global count for report;

func report() { printf("%ld\n", count); }

inc();
count + 10 -> count;   // the top-level statements read and write it freely
report();              // 11
```

- In the importing file, the top-level statements use it freely, and a `global` statement there
  lets its functions read it, or with `!` write it, as for its own global variables.
- Under an alias import, write it with the alias: `C.count`, and `global C.count for report;`.
  A variable named `C` hides the alias.
- A selective import names it like a function: `import count from "counter.pa";`.
- An `import` inside a function lets that function read and write it, without a `global`
  statement. Inside a block, it is visible only in the block.
- An imported variable whose name the file already declares, or which two unaliased imports both
  export, is a compile error; import one of them with an alias.
- The sizes of an exported array must be constants or come from its array literal
  (`export global []int32 primes = [2, 3, 5];`); a size known only at run time is a compile error.
- An exported variable's type is written (`export global n = 1;` is a compile error): the files
  importing it take its type from the declaration.
- To keep a variable from being written by other files, do not export it; export functions that
  read or change it.

---

[← Ownership and Memory Safety](11-ownership.md) · [Contents](README.md) · [C Library Integration →](13-c-libraries.md)
