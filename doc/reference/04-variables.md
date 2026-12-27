# Variables, Constants and Type Aliases

```palan
int64 x = 10;
int32 a = 5, b = 10;   // type inheritance: b is also int32
```

**Type inheritance:** In a comma-separated declaration, all variables after the first inherit the type of the first variable.

**Type inference:** A variable declared without a type takes the type of its initializer. It is a
declaration, not an assignment — assignment is written `10 -> x;` — so the name must be new.

```palan
x = 10;          // int64
r = 1.5;         // flo64
s = "hello";     // @[]uint8
p = makePoint(); // Point, owned
q = @p;          // @Point
a = [1, 2, 3];   // [3]int64
i = 1, int32 j = 2, k = 3;   // i is int64; k inherits int32
```

- An expression gives its own type as it is, a borrow's `@`/`@!` and `&` included: `a8 + b8` of
  two `int8`s is `int8`.
- A struct or array value is owned and on the heap, as a declaration without `$` is; write the
  type for a `$` variable.
- A literal or a constant takes the type a constant expression is computed in: `int64`, `uint64`
  with a `u`, `flo64`. A string is the `@[]uint8` a parameter takes.
- An array literal of numbers, of one or two dimensions, is an array of their common type (`[2][2]int64`
  for `[[1, 2], [3, 4]]`); a dictionary literal of numbers is a `[""]T`.
- A name after a typed one inherits that type, as in any comma-separated declaration; only names
  before the first typed one are inferred.
- Without a type to take — `null`, a struct literal `{x: 1}`, an array literal of anything but
  numbers, a call returning nothing — the type must be written.
- `x <<= y`, `global x = expr` and a tapple declaration `(a, b) = f()` infer too. A parameter, and
  an `export global`, must have its type written.

**Stack storage:** A struct or array variable is allocated on the heap; with `$` in front of its
type (`$Point p;`, `$[4]int32 a;`) it is placed in the function's stack frame instead. A
parameter or return value cannot have `$`. See [Stack Arrays](08-arrays.md#stack-arrays-nt) and
[Stack Structs](09-structs.md#stack-structs-t).

**Initial contents:** A new struct or array starts undefined, as memory from C's `malloc` does:
its primitive fields and elements, and its pointers (`@T`), hold whatever was there before, so
write them before reading them. Only what Palan itself releases is set up: an owned field or
element (`T`, `[n]U`) is allocated with it. An array declared with one value (`[64]uint8 buf = 0;`)
starts with every element set to it (see [Filling with One Value](08-arrays.md#filling-with-one-value)).

## Constant Declarations

Declare a compile-time constant with `const`:

```palan
const MaxLen = 256;

[MaxLen]uint8 buf;
type Msg { $[MaxLen]uint8 body; };
printf("%ld\n", MaxLen);   // 256
```

- One `const` may declare several, separated by commas: `const W = 640, H = W * 3 / 4;` is the same
  as a `const` for each.
- The value is a literal or a constant expression: literals, consts and `sizeof(type)` combined
  with `+ - * / %`, `& | ^`, `<<< >>>`, unary `-` and `~` (`const W = N * 2 + 1;`). A cast, a variable, an
  enumerator or a call is not constant.
- A constant expression is folded wherever it is written, not only in a const: an array size
  (`[N + 1]int32 a;`, a struct field `[N * 2]$int32 v;`), an enumerator value, or an ordinary
  expression (`x * (N + 1)` folds `N + 1`).
- Strings joined with `+` are a constant too: `const Crlf = "\r\n"; const Line = "Host: a" + Crlf;`
  gives one string literal of the bytes of both, wherever a string literal can be written. A `+`
  with a value known only at run time joins two `utf8` (see [std/utf8](15-standard-library.md#stdutf8));
  one of a string and a number is an error.
- Integers are computed in `int64`, or in `uint64` once a `u` literal or `sizeof` is an operand. A
  value outside that range, a negative value in `uint64`, or a division by zero is a compile
  error. Division truncates toward zero, and `%` takes the sign of the dividend. A shift is
  computed at 64 bits: bits shifted out are not an error, and the count is taken modulo 64.
- A float operand makes the whole operation a float, computed at `flo80` precision; `%`, `&`, `|`,
  `^` and `~` on a float are errors.
- The result is untyped like a literal and must fit the type of the place it is used.
- A `cinclude`d macro constant inside a constant expression drops its C type and is computed like
  any other literal.
- Every reference to the constant is inlined with the literal value.
- A const may reference another const (`const B = A;`); this chains naturally through inlining.
- A const cannot share its name with another const, a type, or a variable (including a parameter)
  in the same or an enclosing scope. A const is visible from the top of its block, so a variable
  declared before it in the same block clashes too.
- `export const` lets other files import it (see
  [Exporting Constants](12-modules.md#exporting-constants)).
- Like the literal it names, a const takes its type from where it is used: `const N = 20;` can be
  passed to an `int32` parameter, used in `N + 2` for an `int16` variable, or assigned to `flo64`.

### Restrictions

- Only a top-level const can size a borrowed array parameter (`@[N]T`). Its value may use the
  length of a top-level array declared before it (`[]Light lights = [...]; const LN =
  lights->len();`) when the array's declaration fixes its size, but not other variables, nor an
  array whose type is inferred (its size is known only from its initializer): such a
  const is known only from its own statement on, so it cannot size a parameter or a top-level
  type.

## Type Aliases

Declare an alias for a type with `type`:

```palan
type MyInt = int64;

MyInt x = 42;

func addOne(MyInt n) -> MyInt result {
    n + 1 -> result;
}
```

- The target may be a primitive, struct, or array type (`type PT = Point;`, `type Row = [3]int32;`).
- The alias may be used wherever a type is written: variable declarations, function signatures,
  struct field types, and array element types (`[n]MyInt`).

---

[← Type System](03-types.md) · [Contents](README.md) · [Expressions →](05-expressions.md)
