# Type System

## Built-in Types

| Type    | Size    | Signedness |
|---------|---------|------------|
| `int8`  | 8-bit   | signed     |
| `int16` | 16-bit  | signed     |
| `int32` | 32-bit  | signed     |
| `int64` | 64-bit  | signed     |
| `uint8` | 8-bit   | unsigned   |
| `uint16`| 16-bit  | unsigned   |
| `uint32`| 32-bit  | unsigned   |
| `uint64`| 64-bit  | unsigned   |
| `flo32` | 32-bit  | float      |
| `flo64` | 64-bit  | float      |
| `flo80` | 80-bit (16 bytes) | float |
| `bool`  | 8-bit   | holds 0 or 1 |

## bool

- `true` and `false` are the `bool` literals (reserved words), with the values 1 and 0. They are
  always `bool`, so `int32 x = true;` is a widening and `true + 1` is 2.
- An integer literal converts to `bool` implicitly only when it is `0` or `1`. Any other integer
  or float value needs `bool(x)`, which yields 1 for every nonzero value rather than truncating.
- `bool` widens implicitly to every integer and float type.
- An operator promotes a `bool` operand to `int32`, as C does, so `b + 1` is 2. Storing such a
  result back into a `bool` needs `bool(...)`.
- A `bool` can be an `if`/`while` condition. Comparisons and logical operators yield `bool`.
- A C `_Bool` parameter or field (e.g. ncurses' `keypad`) is a `bool`.

## null

`null` (a reserved word) is the empty value. A pointer or borrow can be given `null`, to point to
nothing, and any of them can be compared with it (`==`/`!=`), C function results and struct
pointer fields included. An owned array or struct given away holds `null`, which a comparison
tells (see [Using a Variable After It Is Given Away](11-ownership.md#using-a-variable-after-it-is-given-away)).
It needs no `cinclude`; C's `NULL` is the same value.

```palan
type P { int32 x; };
@P p = null;
if p == null { }
```

## enum

```palan
type Color enum {
    RED,          // 0
    GREEN = 5,
    BLUE          // 6
};

Color c = Color.GREEN;
int32 n = c;            // an enum widens implicitly
Color d = Color(n + 1); // an integer needs Name(x)
```

- An enumerator without `=` is the previous value + 1, starting at 0. `=` takes an integer
  constant expression (`= A + 1`).
- Enumerators are referenced as `Name.X`. A type alias of the enum works the same way
  (`type Shade = Color;` then `Shade.RED`).
- An enum's base type is the type C gives its enumerators: `int32` when every value fits, which
  covers almost every enum. Otherwise it is `uint32` (no negative value, all fit), else `int64` or
  `uint64`. An enum is passed to and from C as its base type.
- An enum is its own type, like `bool`. It widens implicitly to its base type and to anything its
  base type widens to. An integer, a `bool`, or a different enum becomes an enum only through
  `Name(x)`; an integer literal is no exception (`Color c = 5;` is an error).
- An operator computes an enum operand as its base type, so `Color.RED + 1` is an `int32`.
  Storing the result back into a `Color` needs `Color(...)`.

## Implicit Widening

Within the same signedness group, narrower types widen automatically to wider types:

- `int8` → `int16` → `int32` → `int64`
- `uint8` → `uint16` → `uint32` → `uint64`

## Explicit Cast

An explicit cast is written `expr as T`, where `T` is any type as a declaration writes it. A
type with a name — a primitive, an enum, or a type alias — can also be written `T(expr)`; the
two forms mean the same thing:

```palan
int64 x = 100;
printf("%d\n", x as int32);   // explicit narrowing cast
printf("%d\n", int32(x));     // the same cast
```

A cast can convert:

- Between primitive and enum types — narrowing, a signed↔unsigned change, float↔integer, or
  into `bool` (any nonzero value becomes 1) or an enum.
- From a pointer to another pointer type, with any pointee type and either permission —
  `@T as @!T` drops the read-only restriction, for a C function whose parameter is not
  `const` but which doesn't write through it. No bits change; reading or writing through the
  result as the new type is the programmer's responsibility, as in C.
- From a function pointer to another function pointer type. Writing `_` for a parameter or
  return type keeps the one the source has there, so `free as @func(Q)` and
  `memmove as @func([4]int8, _, _) -> _` change only what they name. This is how a C function
  takes or returns ownership (see [Giving Values Away](11-ownership.md#giving-values-away--and-taking-them-over-)).
- Between a pointer and `int64`/`uint64`, in either direction. A narrower integer is rejected
  rather than dropping the upper half of the address.
- From a pointer or an array to a borrowed array (`@[n]T`/`@![n]T`, including `@[n]$[m]T`),
  which views the memory with sizes known at compile time — to pass it where a sized borrowed
  array is expected, copy it into an array with `->`, or index it in two dimensions. As with
  `p[i]`, nothing checks that the memory really holds that many elements.

```palan
cinclude <stdlib.h>;

@!uint8 pix = calloc(uint64(640 * 480), uint64(1));
@![480]$[640]uint8 img = pix as @![480]$[640]uint8;
255 -> img[10][20];
```

- From a pointer (`@!X`) to an owned struct or array (`T`, `[n]T`, `[+]T`), which views what it
  points to as that type's owner, as C hands such a thing back. It is copied like an owned
  variable when assigned or passed, and moved by `<<=`, `->>` or `>>`; a move leaves the pointer
  as it is. A `@X` pointer can be viewed this way only to copy from it, and a string literal not
  at all: it is a value, not a location (`T("...")` converts one). A `@!X` location is
  viewed this way to be given a value: `v ->> loc as T` (see
  [Ownership Across C Functions](11-ownership.md#ownership-across-c-functions)).
- From an owned array to the same array of other sizes (`a as [m]T`), only where it is given
  away (see [Sizes Known Only at Run Time](08-arrays.md#sizes-known-only-at-run-time)).

A value is never cast into an owned type — a cast never creates ownership — and a struct value
can't be cast into a pointer: take its address first (`@!s as @!uint8`).

`as` binds tighter than every binary operator and looser than a unary one: `p as @!int32 == null`
compares the cast pointer, `a + b as int64` casts only `b`, and `-x as uint32` casts `-x`.
Indexing binds tighter than `as`, so index a cast pointer as `(p as @!int32)[0]`. A cast result
can be indexed, have its fields accessed, and be written through like a variable of that type:
`5 -> (p as @!int32)[0]`, `(v as @P).a`.

## Usual Arithmetic Conversions (Binary Operators and Comparisons)

A binary arithmetic operator (`+ - * / % & | ^`) or a comparison (`< <= > >= == !=`) first
converts its two operands to one common type, then evaluates. The common type is chosen by
these rules, in order:

1. Either operand is a floating-point type → the float side wins (both float → the wider of
   the two; float paired with an integer → the float type — an integer is always widened to a
   float type it's compared or combined with, regardless of the integer's own width).
2. Both operands have the same signedness (both signed or both unsigned) → the wider
   (higher-ranked) type wins.
3. Signedness differs, and the signed operand is strictly wider than the unsigned operand →
   the signed type wins (e.g. `int64 & uint32` → `int64`).
4. Signedness differs, otherwise (including equal width) → the **unsigned** type wins (e.g.
   `int32 & uint32` → `uint32`).

Unlike C, there is **no integer promotion to a machine word**: `int8 + int8` stays `int8`,
preserving that width's own wraparound rather than promoting to a wider type first.
To compute in a wider type, widen the first operand: with `[3]uint8 a`, `int32(a[0]) + a[1] + a[2]`
is computed in `int32`, while `int32(a[0] + a[1] + a[2])` only widens a result already computed
in `uint8`.

So that a result which may have wrapped is not widened unnoticed, an integer `+`, `-`, `*` or `<<`
never widens implicitly: storing it, passing it (to a C variadic parameter too) or combining it
with a wider operand, into a wider integer or, below 64 bits, into a float, is a compile error
that says to widen the first operand. A literal operand takes the other operand's type, so
`x + 1` is computed in `x`'s type; an expression of constants only is a literal itself and widens
freely, as does an operation compared with a literal (`i + 1 < n`, the literal being `int64` only
by default). To keep the wrapped result, cast the whole expression:

```palan
int8 x = 100;
int32 n = x + 100;          // error: computed in 'int8'
int32 m = int32(x) + 100;   // 200
int32 w = int32(x + 100);   // -56
```

This rule governs binary arithmetic, bitwise operators ([Expressions](05-expressions.md)), and comparisons only — it is
**more permissive** than the rule for a binding site (a variable initializer, a plain or array
assignment, `return`, or a struct field assignment): all five of those always require an
explicit cast for a narrowing or a signedness change, with no exception for same-width
sign reinterpretation (see Explicit Cast above). A function call argument sits in between: it
accepts everything a binding site would, plus a same-width signedness reinterpretation (e.g. an
`int32` value passed where a `uint32` parameter is declared, or vice versa) — an argument only
needs to fit the callee's declared width, not match a variable's exact declared type. An integer
*literal* argument or initializer is the one further exception at any of these sites: it simply
adopts the destination's type instead of being checked for narrowing (this is what lets
`add(1, 2)` bind to `int32` parameters without a cast).

A pointer or struct operand has no common type with anything under this rule: using one with
`+ - * / % & | ^` is a compile error (Palan has no pointer arithmetic). A comparison of pointers
is valid and leaves both operands unconverted (`p == null`); a comparison with a struct operand is
a call of the type's comparison function (see [Operator Functions](07-functions.md#operator-functions)). A
comparison's result is always `bool` regardless of operand type.

## Variadic Argument Promotion

When passing to variadic C functions (e.g., `printf`), small integer types are promoted:
- `int8`, `int16` → `int32`
- `uint8`, `uint16` → `uint32`
- `bool` → `int32`

## Floating-Point Types

Palan supports 32-bit and 64-bit IEEE 754 floating-point types, and the x87 80-bit extended
precision type:

| Type    | Width  | C equivalent  |
|---------|--------|---------------|
| `flo32` | 32-bit | `float`       |
| `flo64` | 64-bit | `double`      |
| `flo80` | 80-bit | `long double` |

A `flo80` takes 16 bytes in memory, 16-byte aligned, as C's `long double` does on x86-64, and
works everywhere `flo32` and `flo64` do. It is computed on the x87 unit, so it is slower than the
other two.

### Declaration and Initialization

Float variables are declared like integer variables. A float literal has digits on both sides of the decimal point, an exponent, or both. A number followed directly by other letters (`1.5f`, `100px`) is an error.

```palan
flo64 pi = 3.14159;
flo32 half = 0.5;
flo64 big = 1e10;
flo64 small = 2.5e-3;
flo64 f;              // uninitialized
```

Float literals adopt the declared variable's type. A `flo32` variable initialized with `1.5` stores the value as a 32-bit float; a `flo64` variable stores it as a 64-bit double.

Integer literals can also initialize float variables:

```palan
flo64 n = 5;    // stored as 5.0
```

### Arithmetic Operators

`+`, `-`, `*`, `/` work on float operands and produce a float result.

```palan
flo64 a = 3.0, b = 2.0;
flo64 sum = a + b;    // 5.0
flo64 diff = a - b;   // 1.0
flo64 prod = a * b;   // 6.0
flo64 quot = a / b;   // 1.5
```

The `%` (modulo) operator is **not** supported on float types; using it is a compile error.

### Comparison Operators

All six comparison operators (`<`, `<=`, `>`, `>=`, `==`, `!=`) work on float operands and produce `bool` (1 if true, 0 if false), the same as integer comparisons.

```palan
flo64 x = 1.5;
if x > 1.0 { printf("big\n"); }
```

### Unary Minus

`-expr` negates a float value.

```palan
flo64 v = 3.14;
-v -> v;   // v is now -3.14
```

### Type Promotion

Float operand conversion for binary operators and comparisons follows the same Usual Arithmetic
Conversions rule as integer operands — see [Type System](#): the wider float wins
between two floats, and a float always wins over a paired integer regardless of the integer's
width (`flo32 op flo64` → `flo64`; `int op flo32` → `flo32`; `int op flo64` → `flo64`).

### Explicit Cast to Integer

Use `int64(x)` or `int32(x)` to convert a float to an integer (truncation toward zero):

```palan
cinclude <stdio.h>;
flo64 pi = 3.14159;
printf("%ld\n", int64(pi));   // prints 3
```

### Float Parameters and Return Values

Palan functions take and return float values like any other type, and may mix them with
integer parameters and return values:

```palan
func scale(flo64 x, int32 n) -> flo64 {
    return x * n;
}
flo64 r = scale(1.5, 4);   // 6.0
```

### Example — Newton's Method

```palan
cinclude <stdio.h>;

flo64 x = 2.0;
flo64 guess = 1.0;
flo64 eps = 0.000001;
flo64 diff = guess * guess - x;
if diff < 0.0 { -diff -> diff; }
while diff > eps {
    (guess + x / guess) / 2.0 -> guess;
    guess * guess - x -> diff;
    if diff < 0.0 { -diff -> diff; }
}
printf("sqrt(2) = %f\n", guess);
```

Expected output: `sqrt(2) = 1.414214`

---

[← Lexical Rules](02-lexical-rules.md) · [Contents](README.md) · [Variables, Constants and Type Aliases →](04-variables.md)
