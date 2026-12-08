# Variables, Constants and Type Aliases

```palan
int64 x = 10;
int32 a = 5, b = 10;   // type inheritance: b is also int32
```

**Type inheritance:** In a comma-separated declaration, all variables after the first inherit the type of the first variable.

**Type is required:** `x = 10;` is a declaration without a type, reserved for future type inference,
and is currently a compile error. It is not an assignment — assignment is written `10 -> x;`.

**Stack storage:** A struct or array variable is allocated on the heap; with `$` in front of its
type (`$Point p;`, `$[4]int32 a;`) it is placed in the function's stack frame instead. A
parameter or return value cannot have `$`. See [Stack Arrays](08-arrays.md#stack-arrays-nt) and
[Stack Structs](09-structs.md#stack-structs-t).

**Initial contents:** A new struct or array starts undefined, as memory from C's `malloc` does:
its primitive fields and elements, and its pointers (`@T`), hold whatever was there before, so
write them before reading them. Only what Palan itself releases is set up: an owned field or
element (`T`, `[n]U`) is allocated with it.

## Constant Declarations

Declare a compile-time constant with `const`:

```palan
const MaxLen = 256;

[MaxLen]uint8 buf;
type Msg { $[MaxLen]uint8 body; };
printf("%ld\n", MaxLen);   // 256
```

- The value is a literal or a constant expression: literals, consts and `sizeof(type)` combined
  with `+ - * / %`, `& | ^`, `<<< >>>`, unary `-` and `~` (`const W = N * 2 + 1;`). A cast, a variable, an
  enumerator or a call is not constant.
- A constant expression is folded wherever it is written, not only in a const: an array size
  (`[N + 1]int32 a;`, a struct field `[N * 2]$int32 v;`), an enumerator value, or an ordinary
  expression (`x * (N + 1)` folds `N + 1`).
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
- Like the literal it names, a const takes its type from where it is used: `const N = 20;` can be
  passed to an `int32` parameter, used in `N + 2` for an `int16` variable, or assigned to `flo64`.

### Restrictions

- Only a top-level const can size a borrowed array parameter (`@[N]T`). Its value may use the
  length of a top-level array declared before it (`[]Light lights = [...]; const LN =
  lights->len();`) when the array's declaration fixes its size, but not other variables: such a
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
