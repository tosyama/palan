# Struct Types

Define a struct type with `type`:

```palan
type Point { int64 x; int64 y; };
```

Declare a variable, assign fields, and read fields:

```palan
Point p;
10 -> p.x;
20 -> p.y;
printf("%ld %ld\n", p.x, p.y);   // 10 20
```

A field access or an index can start from any expression that gives a struct or array reference,
not only a variable: a cast, a parenthesized expression, or a call returning a `@T`/`@!T` (a C
function returning a pointer, too). Writing through it follows that reference's permission.

```palan
3 -> view(@!p).x;                       // view returns @!Point
printf("%d\n", gmtime(@t).tm_year);     // gmtime returns @!tm
```

A call returning an owned struct (`T`) or a C struct by value has nothing that would free the
result, so `mk().x` and `div(7, 2).quot` are compile errors: receive the result into a variable
with `->` first.

- **Memory management**: heap-allocated, with undefined contents but for fields with
  [initializers](#field-initializers) (see
  [Initial contents](04-variables.md)); automatically freed at scope exit.
  With `$` (`$Point p;`) the struct is placed in the stack frame instead; see
  [Stack Structs](#stack-structs-t).
- **Layout**: C ABI-compatible (natural alignment, padding, total size rounded up to max-field alignment). Matches System V AMD64 ABI struct layout.
- **Visibility**: every field is public; an exported struct may hide fields from other files
  (see [Hidden and Read-only Fields](12-modules.md#hidden-and-read-only-fields)).

## Stack Structs (`$T`)

`$Point p;` places the struct in the function's stack frame, its contents undefined like a heap struct's.
What it owns (`U field`, `[k]U field`) is still allocated when the declaration is reached and freed
at scope exit; only the struct's own storage is in the frame. Initializers work as for a heap
struct, copying the value: `$Point p = q;`, `$Point p = {x: 1, y: 2};`, and
`$Point p = makePoint(1, 2);`, where the returned struct's contents, owned fields included, move
into `p` and the returned storage is freed. A struct returned by value from a C function is
received directly into the frame.

A stack struct is used like a heap one, including `@p`/`@!p` and passing it by value to a C
function, with these differences:

- It does not own its storage, so it cannot be the source of `->>`.
- Returning it returns a copy, as for a struct the function doesn't own.
- `$` is not allowed on a parameter or a named return.

## Struct Literals

A struct value written as in an array literal's struct element (`[1, 2]` or `{y: 2, x: 1}`) can
initialize a struct variable, be the source of `->` to a struct, be returned from a function
returning a struct, and be passed as an argument:

```palan
type Point { int64 x; int64 y; };
Point p = {x: 10, y: 20};
[p.y, p.x] -> p;              // every value is read before any field is written: swaps
func reset(@!Point q) { [0, 0] -> q[0]; }
func sub(@Point a, @Point b) -> Point { return [a.x - b.x, a.y - b.y]; }
reset(@![1, 2]);
```

- As an argument, the literal is a temporary struct, written as a struct variable would be:
  `@[..]` / `@![..]` (`@{..}` / `@!{..}`) for a `@T`/`@!T` parameter, and without `@` for a `T`
  parameter. It is freed as a struct returned by a call and given as an argument is (see
  [Struct types in function signatures](#struct-types-in-function-signatures)). Of a C function's
  parameters, only one taking a struct by value can take a literal (see
  [Structs Passed By Value](13-c-libraries.md#structs-passed-by-value)).

- The target of `->` must be the struct itself: a struct variable, a `$T`/`T` field, a struct
  array element, or `q[0]` for what a borrow `q` points to. Giving a literal to the borrow `q`
  itself is an error, since `->` to a borrow rebinds it.
- The field rules are those of an array literal's struct element: every field exactly once,
  except that `{name: value}` may leave out a field with an [initializer](#field-initializers),
  which then takes it; struct fields as nested values, array fields as array literals (`[[1, 2, 3], 4]`),
  pointer fields as pointer values; no arrays of pointers. An array field may also be given one value
  that fills it (`{f: 0}`).
- A struct field's value may also be a struct expression of that type — a struct variable, a
  `T` field, an array element, a `@T`/`@!T`, or a call result: `Q q = [p, mk(3)];` copies it. With `->`
  it is read before any write too, so `[q.b, @q.a] -> q` swaps.

## Field Initializers

A field can be given an initial value in the type, written as a variable's initializer is:

```palan
const N = 4;
type Point { int32 x; int32 y = 9; };
type Counter { int32 step = N / 2; bool on = true; $[+]uint8 name = [0]; $Point at = {x: 1}; @Point p = null; int32 n; };

Counter c;                    // c.step is 2, c.on is true, c.name holds one 0; c.n is undefined
Counter d = {n: 5};           // the fields left out take their initializers
printf("%d %d %ld %d\n", c.step, d.on, len(@c.name), c.at.y);   // 2 1 1 9
```

- The value must be a compile-time constant: literals, [consts](04-variables.md#constant-declarations) and
  operators on them, an enum member, or a struct or array literal of such values. A pointer
  field's is `null`.
- Any field can have one: a struct field (`T`, `$T`) takes a struct value, whose fields left out
  take their own initializers, and an array of any dimensions an array literal or one value of
  its element type, which sets every element (`$[4]int32 f = 0;`, see
  [Filling with One Value](08-arrays.md#filling-with-one-value)). An array of pointers takes only
  `null`, as one value.
- An owned struct field (`T`) may take `null`: it then starts empty instead of being allocated
  with the struct, and `->>` fills it (`n ->> t.left`). Such a field may be of the struct's own
  type (see [Declaration Order](#declaration-order)). A `&T` field cannot start empty. A struct
  literal may also give `null` to a `T` field, leaving it empty.
- The initializers are in place wherever a struct comes to exist: a variable, heap or `$`; a
  struct field, whose own type's initializers apply; an element of an array, laid out in place
  (`[n]$T`, `[+]$T`) or not, including those `resize` adds. A struct taken over with `<<=` or
  `->>`, or written by a C function, keeps what it holds.
- A `{name: value}` literal may leave out a field with an initializer; a `[...]` literal still gives
  every field.

## Field Types

Integer and float primitives (`int8`–`int64`, `uint8`–`uint64`, `flo32`–`flo80`) are declared without a prefix:

```palan
type Point { int64 x; int64 y; };
```

Struct-type fields are written with a prefix that controls ownership and memory layout:

| Syntax     | Meaning                              | Memory          |
|------------|--------------------------------------|-----------------|
| `$T field` | Inline embedding — T's bytes are part of the parent struct's allocation; what T owns is allocated, copied and freed with the parent | parent's block  |
| `T field`  | Owned pointer — 8-byte pointer; T is auto-allocated/freed with parent | `__pln_alloc_T` |
| `@T field` | Non-owning read-only pointer — 8-byte pointer; lifecycle is user-managed; pointer value may be set but field write-through is not allowed | none            |
| `@!T field`| Non-owning mutable pointer — same as `@T` but field write-through is also allowed | none            |

The pointee of `@T`/`@!T` may itself be a pointer, each level with its own permission
(`@!@int32 pp;` is a mutable pointer to a read-only pointer to `int32`).

`@T`/`@!T` are general pointer-type expressions, not exclusive to struct fields — they may
also be used as a plain local variable's declared type, as a non-owning alias into existing
storage (no allocation, no automatic freeing at scope exit). Field access on such a variable
works the same as on a struct-field pointer of the same kind:

```palan
type Point { int64 x; int64 y; };

Point original;
5 -> original.x;  10 -> original.y;

@!Point view = @!original;   // non-owning alias — view and original share the same storage
20 -> view.x;               // write-through
printf("%ld %ld\n", original.x, original.y);   // 20 10
```

## Array Fields

An array field takes the type an array variable can, with the same meaning. Where a variable's
`$` puts the array in the stack frame, a field's `$` puts it in the struct's own block.

| Syntax        | Meaning                                  | Memory                          |
|---------------|-------------------------------------------|----------------------------------|
| `[n]T field`, `[n]$T field`, `[n][m]T field`, `[n][+]T field`, `[+]T field`, ... | Owned array, as an array variable of that type | cascaded alloc/free with parent |
| `$[n]T field` (primitive `T`), `$[n]$T field` (struct `T`), `$[n]$[m]T field`, ... | Array laid out in the struct | parent's block |
| `$[n]T field` (struct `T`), `$[n][m]T field`, `$[n][+]T field`, ... | Array laid out in the struct, holding elements that own storage | parent's block (slots); elements cascade with parent's alloc/free |
| `$[+]T field` | Variable-length array whose header is laid out in the struct | parent's block (header); elements cascade with parent's alloc/free |
| `$[n]@T field` / `$[n]@!T field` | Non-owning pointer slots laid out in the struct | parent's block (slots only) |
| `@[n]T field`, `@[]T field`, `@[+]T field`, `@[""]T field`, ... (or `@!`) | Non-owning borrow of an array or a dictionary | none |
| `@[:]T field` (or `@!`) | Non-owning [part of an array](08-arrays.md#parts-of-arrays), where it starts and its count (16 bytes) | none |

`n` (and each `m`) must be a compile-time integer: a literal, a [const](04-variables.md#constant-declarations),
or `sizeof(T)`. An owned array field is allocated, copied and freed with its struct; its
primitive elements start undefined, as an array variable's do. An array laid out in the struct
is copied with it. When its elements own storage (`$[n]T` with a struct `T`, `$[n][m]T`,
`$[n][+]T`), their slots lie in the struct and the elements are allocated, copied and freed
with it, as those of an array variable in the stack frame are with the variable; a struct
with such a field owns storage itself. `$` on an element that owns storage is rejected as for
a variable. A `$[+]T` field starts empty and is used as a `[+]T` field is, but, like a `$[+]T`
variable, it cannot be given away or taken over with `->>`.
A borrow field is used as a borrow variable of its type is: `@!v -> s.f` binds it, it is passed on
and measured by name (`len(s.f)`), and copying the struct copies the borrow. Any borrow can be
`null`: given to a variable, a field or an argument, or returned (a `null` part has no elements). It is not an empty array or
dictionary, and using one (`len`, `for`, an index) is not checked, as reading through a `null`
`@T` is not; compare it with `null` first.
`field[i]` accesses an element; for struct-leaf forms, `field[i].sub` continues the field
chain.

```palan
type Point { int64 x; int64 y; };

// $[n]$T -- structs laid out in the struct
type Polygon { $[4]$Point pts; };
Polygon poly;
10 -> poly.pts[0].x;  20 -> poly.pts[0].y;
printf("%ld %ld\n", poly.pts[0].x, poly.pts[0].y);  // 10 20

// [n]T -- owned array of owned structs (cascades with parent's alloc/free)
type Cluster { [4]Point pts; };
Cluster c;
5 -> c.pts[0].x;
printf("%ld\n", c.pts[0].x);  // 5

// $[n]@!T -- non-owning pointer slots laid out in the struct
type Ring { $[4]@!Point nodes; };
Point p;  99 -> p.x;
Ring r;
@!p -> r.nodes[0];
printf("%ld\n", r.nodes[0].x);   // 99
42 -> r.nodes[0].x;              // write-through (mutable only)
printf("%ld\n", p.x);            // 42
```

**`$T` — inline embedding**

```palan
type Point { int64 x; int64 y; };
type Line  { $Point a; $Point b; };

Line l;
10 -> l.a.x;  20 -> l.a.y;
printf("%ld %ld\n", l.a.x, l.a.y);   // 10 20
```

`$Point` fields are stored directly inside `Line`'s memory block. No separate allocation.
Because nothing allocates on its behalf, a `$T` field (and a `$[n]$T` field) requires that `T`
owns no fields (no `U field` or `[k]U field`); use `T field` instead.
A `$T` field can be read as a struct value (`l.a -> p;`, `Point p = l.a;`), which copies it.

**`T` — owned struct pointer**

```palan
type Point { int64 x; int64 y; };
type Rect  { Point tl; Point br; };

Rect r;
10 -> r.tl.x;  20 -> r.tl.y;
printf("%ld %ld\n", r.tl.x, r.tl.y);   // 10 20
```

`r` and its `tl`/`br` sub-structs are all automatically freed at scope exit.

**`@T` — non-owning read-only pointer**

```palan
type Node { int64 val; @Node next; };

Node n1;  Node n2;
42 -> n1.val;  100 -> n2.val;
@n2 -> n1.next;                         // set pointer value: OK
printf("%ld %ld\n", n1.val, n1.next.val);   // 42 100
```

`@T` allows reading through the pointer but not writing. Use `@!T` for write-through:

```palan
type Node { int64 val; @!Node next; };

Node n1;  Node n2;
@!n2 -> n1.next;
42 -> n1.next.val;                      // write through mutable pointer: OK
printf("%ld\n", n2.val);               // 42
```

## Struct Types in Function Signatures

A struct-type parameter owns its argument, as a `[n]T` parameter does: the caller passes a copy
(a struct a call returns is handed over without one), and the function frees it when it returns,
unless it returns it or gives it away with `->>`. Writing to it does not change the caller's
struct:

```palan
func shifted(Point p) -> Point {
    p.x + 1 -> p.x;
    return p;
}

Point pt;
Point q = shifted(pt);       // pt.x stays 0; q.x is 1
```

A `@T`/`@!T` parameter borrows a struct, and the caller writes `@s` (read-only) or `@!s`
(mutable), as with a [borrowed array](08-arrays.md#borrowing-arrays):

```palan
func moveX(@!Point p, int64 dx) {
    p.x + dx -> p.x;
}

Point pt;
moveX(@!pt, 3);
```

A struct given by name where a `@T`/`@!T` is expected — a parameter, a variable's initializer, an
assignment, or a pointer field or slot — is a compile error. `@`/`@!` works on a struct variable
(including a struct-type parameter), an owned (`T`) or embedded (`$T`) struct field, and a struct
array element (`@!pts[1]`). A `@T`/`@!T` pointer itself is already a borrow and is passed by name; `@` on it is a compile error.

`q -> p` copies struct `q` into `p`, including what `q` owns; see [Copying](11-ownership.md#copying--).

A named return of struct type transfers ownership to the caller:

```palan
func makePoint(int64 x, int64 y) -> Point p {
    x -> p.x;  y -> p.y;
}
```

The caller receives the returned struct with `->` (`Point pt; makePoint(1, 2) -> pt;`), or as a
variable's initializer (`Point pt = makePoint(1, 2);`), where the variable takes it over without a
copy. Passed
directly as an argument (`getX(makePoint(1, 2))`, or `moveX(@!makePoint(1, 2), 3)` for a `@T`/`@!T`
parameter, written with `@`/`@!` as for a variable), it is freed when the statement has been
evaluated — in an `if`/`while` condition or a `&&`/`||` operand, when that operand has; called as a
statement on its own, it is freed at once. Binding it to a `@T`/`@!T` — a variable's initializer,
an assignment, a pointer field or slot, or a return — is a compile error, since nothing would
own it. So is binding a pointer returned by a call that was given such a struct
(`@vec3 p = scale(@!sub(@a, @b), 2);`), since that pointer may point to it.

Returning a struct the function doesn't own — a parameter, a field, or an array element — returns
a copy of it (including what it owns), which the caller owns.

## Conversion from a Literal

A function named like a struct type, returning it and callable with a literal alone (its other
parameters have [defaults](07-functions.md#default-arguments) or are [variadic](07-functions.md#variadic-arguments)), converts a
string, integer, floating-point or `bool` literal to that type wherever a value of the type, or a
`@T` of it, is expected. For a [union](#tagged-unions), it converts an array or dictionary literal
too:

```palan
type name { [+]uint8 bytes; };
func name(@[]uint8 cs) -> name n { ... }
func greet(@name who) { ... }

name a = "Ann";          // name a = name("Ann");
"Bob" -> a;              // name("Bob") -> a;
greet("Cy");             // greet(@name("Cy"));

type big { [+]uint32 digits; };
func big(int64 n) -> big b { ... }
func big(flo64 f) -> big b { ... }

big x = 12;              // big x = big(12);
big y = 1.5;             // big y = big(1.5);

type json union { Null; bool b; int64 i; [+]json items; [""]json members; };
func json(bool v) -> json { return json.b(v); }
func json(int64 v) -> json { return json.i(v); }
func json([+]json v) -> json { return json.items(v>>); }
func json([""]json v) -> json { return json.members(v>>); }

json j = [1, true, {"k": []}];   // json([json(1), json(true), json({"k": json([])})])
```

- It happens in a variable's initializer, the source of `->`, an argument (a variadic one too),
  `return`, an element of an array literal, a field of a struct literal, and an operand of an
  [operator function](07-functions.md#operator-functions) (`"Ann" == a`). It is the call written there: `T`
  receives the returned struct as from any call, and a `@T` argument or operand borrows it until
  the statement has been evaluated. Binding it to a `@T` variable, field or return is a compile
  error, since nothing would own it: declare a `T` variable initialized with the literal and
  borrow that.
- A [const](04-variables.md#constant-declarations) or a constant expression converts as the literal it folds to,
  computed in the literal's default type (`int64`, `uint64` or `flo64`): `big x = 12 * 3;` is
  `big(36)`. Any other value is converted by calling the function (`name(getenv("HOME"))`,
  `big(n * 3)`), and so is an enum value or a character literal, which have types of their own.
  `true` and `false` convert only by a function taking `bool`: with `big(int64)` alone,
  `big x = true;` is a compile error. Nothing converts for a `@!T`, and `"Ann" as name` is a compile
  error.
- An array or dictionary literal converts only to a union: for a struct it gives the fields. Its
  elements convert by the parameter's type, so nested literals convert too. With no function to
  convert it, it is a compile error. A dictionary literal naming a variant (`{i: 5}`) is not
  converted: it makes that variant, as described in [Tagged Unions](#tagged-unions).
- The functions are those of the name visible at the literal, including those of a module
  imported with an alias (`import "names.pa" as N;` converts for `N.name`). Among those callable
  with the literal alone, one is chosen as for an [overloaded](07-functions.md#overloading) call: `big(int64)` for
  `12` and `big(flo64)` for `1.5` above. If none ranks first, it is a compile error.
- In an [overloaded](07-functions.md#overloading) call, a candidate needing a conversion is considered only when
  no other fits.

## Declaration Order

A struct, enum, type alias, or const may be used anywhere in the scope that declares it, before
its declaration too, and so may the C types of a top-level `cinclude`. One declared in a block or
function body is not visible outside it; neither are the types an `import` inside a block brings
in.

Declaring a type or const with the name of one visible from an outer scope, or twice in the same
block, is a compile error; separate blocks may reuse a name. So is declaring a type with the name
of a type a cincluded header introduces (a struct, union, or enum tag, or a typedef name).

```palan
type Shape { $Pos at; @Shape next; };   // Pos is declared below
type Pos { flo64 x; flo64 y; };
```

A type must not contain itself. Embedding or owning in a cycle (`type A { $B b; };` with
`type B { $A a; };`, possibly across files that import each other) or an alias cycle is a
compile error. A pointer (`@T`/`@!T`) may close a cycle, as a field, as an element of an array or
a dictionary, or in the signature of a function pointer (`[2]@T`, `@func(@T)`). The type itself in
a signature, or a borrow of a sized array of the type (`@[3]T`), may not.

What a `[+]T` or `[""]T` holds may close a cycle too, as both start empty, but not `[+]$T`, nor one
with an initializer that has elements:

```palan
type Tree { int32 v; [+]Tree kids; [""]Tree named; };
```

Copying or releasing such a value calls itself for each level of nesting, so a very deep one
overflows the stack.

An owned field starting empty (`T f = null`) closes a cycle the same way, so a list or a tree owns
its nodes:

```palan
type Node { uint32 key; Node left = null; Node right = null; };

Node root = {key: 5, right: {key: 8}};   // a literal makes the node it gives
Node n = {key: 3};
n ->> root.left;              // root owns n's node; n is now null
@!Node cur = @!root;
if cur.left != null { @!cur.left -> cur; }
```

- Releasing or copying a struct follows the last field of its own type in a loop, so a chain of
  them as long as a list does not overflow the stack; the other such fields (`left` above), and
  types owning each other, are followed by calls, one level of nesting each.
- In a struct just declared, or written as a literal that leaves it out or gives it `null`, such
  a field is known to be empty: using it before `->>` fills it, or outside `if f != null { }`, is
  a compile error, as using one given away is (see [Using a Variable After It Is Given Away](11-ownership.md#using-a-variable-after-it-is-given-away)).
  One reached through a borrow or a parameter is not checked.

## Restrictions

- An unsized array (`[]T field`) is not supported as a field.
- Recursive embedding (`type A { $A a; }`) is a compile error.
- An [incomplete struct type](13-c-libraries.md#incomplete-struct-types-opaque-handles) — a tag whose layout
  isn't known, e.g. a cincluded `DIR` — cannot be used as a by-value variable (`DIR d;`), an
  owned or embedded array (`[n]DIR`/`[n]$DIR`), an embedded field (`$DIR field;`), or an
  array-of-struct element (`arr[i]`/`p[i]` subscripting). It is usable only through a pointer
  (`@T`/`@!T`) — as a local variable, function parameter, or return type.

## Tagged Unions

A union holds one of its variants at a time, and knows which:

```palan
type json union { Null; bool b; int64 i; flo64 f; [+]json items; [""]json members; };
```

A variant is written as a field is, with any field type; one without contents is a bare name.
Variants are told apart by name, not type. A union may appear wherever a struct may, and may
contain itself through a `[+]T` or `[""]T` as a struct may.

- **Declared**, a union holds its first variant, with the value a variable of that type has when
  declared (`json j;` is `Null`).
- **`j.i`** reads, borrows (`@!j.items`), or writes a part of (`3 -> j.p.x`) the contents. Naming a
  variant the union does not hold is the writer's error: a debug build stops with
  `runtime error: a union read as a variant it does not hold`; a release build does not check.
- **`x -> j.i`** (or `x ->> j.items`) makes `j` that variant, releasing what another variant held.
  The value is evaluated first, so `j.items[0] -> j` and `len(@j.items) -> j.i` read `j` before it
  changes.
- **`j.items ->> v`** gives the contents away and leaves `j` its first variant.
- **`j is i`** is `true` when `j` holds `i`. In the condition of an `if` or `while` it may bind the
  contents, as a `for` binds an element: `j is @items` borrows them, `@!items` borrows them for
  writing, `copy i` copies them, and `@t = items` (`@!t = items`, `copy t = i`) names them
  otherwise. The name is visible in the body, and to the right of a `&&` the test is an operand of;
  binding anywhere else (under `||` or `!`, outside a condition) is an error.

  ```palan
  if j is @items && len(@items) > 0 && items[0] is copy i { printf("%d\n", i); }
  while k < len(@xs) && xs[k] is @!t = items { t.push(json.Null); k + 1 -> k; }
  ```

  The union is located once, when tested: changing an index used to reach it does not move the
  binding. While its contents are borrowed, the body may not change its variant through the union
  or what holds it (`x -> j`, `x -> j.f`, `j.items ->> v`, `@!j`), nor give the binding's
  contents away; storing to the same variant is allowed. Through another borrow it is not
  detected. A copy is made each time the test holds, so a `while` body may give it away. A
  union a call returns is kept until the statement ends.
- **`if j is { }`** runs the one arm for the variant `j` holds. An arm binds as above, or lists
  variants without binding (`b, f`); `else` takes the variants no arm lists.

  ```palan
  if j is {
      Null { printf("null"); }
      b, f { printf("other"); }
      copy i { printf("%d", i); }
      @xs = items { printf("%d items", len(@xs)); }
      else { printf("members"); }
  }
  ```

  Every variant needs an arm unless there is an `else`; a variant in two arms, and an `else` no
  variant is left for, are errors. `j` is evaluated once, before the arms. Only one arm runs, and
  `break` and `continue` in it act on the enclosing loop.
- **`json.i(5)`** is a value holding a variant, its argument given as to a `T` parameter;
  `json.Null` is the value of a variant without contents. Literals, arrays and dictionaries too,
  [convert](#conversion-from-a-literal) by functions named like the union.
- **`{i: 5}`**, a struct literal naming one variant, is `json.i(5)` wherever a struct literal may
  be written: `json j = {i: 5};`, `{s: "x"} -> j;`, an argument, a field or an element. The name is
  the variant's even where a string constant has it too; `{"i": 5}` is a dictionary. Naming two
  variants, or one without contents (`{Null: 0}`), is a compile error.
- Copying, `->`, `->>` and release work as for a struct, on the variant held. `func ->` may be
  defined as for a struct; comparisons are not generated.
- **Layout**: a `uint32` tag (the variant's index in declaration order), then the contents of every
  variant at one offset, aligned to the largest of them; owned contents are a pointer, as in a
  struct. `json` is 16 bytes.
- An exported union's variants are all public; `opaque` hides them.

---

[← Arrays](08-arrays.md) · [Contents](README.md) · [Address-Of Operator →](10-address-of.md)
