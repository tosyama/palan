# Expressions

| Expression | Syntax | Example |
|-----------|--------|---------|
| Integer literal | `[0-9]+` | `42` |
| String literal | `"..."` | `"hello\n"` |
| Identifier | `name` | `x` |
| Addition | `expr + expr` | `a + b` |
| Subtraction | `expr - expr` | `a - b` |
| Multiplication | `expr * expr` | `a * b` |
| Division | `expr / expr` | `a / b` |
| Modulo | `expr % expr` | `a % b` |
| Unary minus | `-expr` | `-x` |
| Bitwise AND | `expr & expr` | `a & b` |
| Bitwise OR | `expr \| expr` | `a \| b` |
| Bitwise XOR | `expr ^ expr` | `a ^ b` |
| Bitwise NOT | `~expr` | `~a` |
| Left shift | `expr <<< expr` | `a <<< 3` |
| Logical right shift | `expr >>> expr` | `a >>> 3` |
| Rotation | `__rotl(expr, expr)`, `__rotr(expr, expr)` | `__rotr(x, 7)` |
| Append | `expr << expr` (a struct defines it, see [Operator Functions](07-functions.md#operator-functions)) | `s << "abc" << t` |
| Grouping | `(expr)` | `-(a + b)` |
| Comparison | `expr < expr`, `<=`, `>`, `>=`, `==`, `!=` | `x < 10` |
| Function call | `name(args)` | `add(3, 4)` |
| Explicit cast | `expr as type`, `type(expr)` | `p as @!int32`, `int32(x)`, `Color(n)` |
| Enumerator | `Name.X` | `Color.RED` |
| Type size | `sizeof(type)` | `sizeof(Vec3f)` |
| Logical AND | `expr && expr` | `a && b` |
| Logical OR | `expr \|\| expr` | `a \|\| b` |
| Logical NOT | `!expr` | `!x` |
| Assignment expression | `expr -> var` | `x + 1 -> x` |

Operator precedence (high to low): unary minus / `!` / `~`, `as`, `* / % & | ^`, `+ -`,
`<<< >>> <<`, `->` / `->>`, comparisons, `&&`, `||`. All binary operators are left-associative.

`->` sits below arithmetic, so `x + 1 -> x` stores the sum, and above comparisons, so a chained
call can be compared: `i < a -> len()` is `i < (a -> len())`. To store a comparison or a logical
result, parenthesize it: `(x < y) -> b`. Without the parentheses, `x < y -> b` puts an assignment
inside the comparison, which is a compile error.

Note the bitwise operators `&`/`|`/`^` share a precedence class with `*`/`/`/`%` — one level
**above** `+`/`-` — rather than C's much lower placement below comparisons. This is a deliberate
simplification, not an oversight, and it changes how mixed expressions parse relative to C:

- `a & b == c` parses as `(a & b) == c` — this actually *avoids* a well-known C pitfall, where
  the same expression parses as `a & (b == c)` because C's `&` sits below `==`.
- `a + b | c` parses as `a + (b | c)` — this is **different from C**, where `|`'s low precedence
  would instead parse it as `(a + b) | c`. Parenthesize explicitly when porting C expressions
  that mix `+`/`-` with `&`/`|`/`^`.

Bitwise operators require integer operands; using one with a float operand is a compile error.

The shift operators are `<<<` (left) and `>>>` (logical right); `>>` stays the mark that moves
ownership into a call. As in C, a shift sits between `+`/`-` and the comparisons, so
`a + 1 <<< 2` is `(a + 1) <<< 2`; since `|` binds tighter than a shift in Palan, `x <<< 3 | y`
is `x <<< (3 | y)`.

- The result has the left operand's type, and the count may be any integer type.
- `>>>` fills with zeros even for a signed operand: for `int32 a = -8;`, `a >>> 1` is
  `2147483644`.
- The count is taken modulo the left operand's width in bits, so `int32` shifted by `33` is
  shifted by `1`, as in Java and JavaScript.
- There is no arithmetic (sign-filling) right shift; divide by a power of two instead. A
  multiplication, division or `%` by a power-of-two constant compiles to shifts.

The built-in functions `__rotl(x, n)` and `__rotr(x, n)` rotate `x` left (toward its high bits)
or right by `n` bits: the bits shifted out at one end come back at the other. Each is one
instruction. As for a shift, the result has `x`'s type, `n` may be any integer type and is taken
modulo the width, and a literal `x` takes the type its context gives.

```palan
uint32 x = 0x12345678;
printf("%x %x\n", __rotl(x, 8), __rotr(x, 8));   // 34567812 78123456
printf("%x\n", x -> __rotr(4));                  // 81234567
uint8 b = 0x81;
printf("%x\n", __rotl(b, 1));                    // 3
```

- `x` may be signed; its bits are rotated as they are: for `int8 s = -128;`, `__rotl(s, 1)` is `1`.
- A rotation is not a constant expression (`const K = __rotl(1, 3);` is an error): constants are
  computed without a width, and a rotation depends on it.
- `x.__rotl(n)` is an error, since a method form passes its object as `@!` (see
  [Chained Calls](07-functions.md#chained-calls)); `x -> __rotl(n)` passes `x`.

Comparison operators produce `bool` (1 if true, 0 if false). Both operands are converted to a
common type first — see [Usual Arithmetic Conversions](03-types.md) in Type System.

Logical operators `&&` and `||` use **short-circuit evaluation**: the right operand is not
evaluated if the result is already determined by the left operand. Both operands must be
integer types (float operands are a compile error). The result is always `bool` (1 if true,
0 if false).

The assignment expression `expr -> var` evaluates `expr`, stores it in `var`, and the result is the stored value.

Assignments chain as a statement: `v -> a -> b;` is `v -> a; a -> b;`, and the same holds
for `->>` (`x ->> s.p ->> t.p;` moves ownership from `x` to `s.p`, then from `s.p` to `t.p`).
A target followed by another `->` is read back as the next value from the same location
(`v -> arr[f()] -> x` calls `f` once). Evaluation goes left to right: the value first, then
each target as it is stored, so in `g() -> arr[f()]` `g` is called before `f`, and in
`n -> i -> arr[i]` `arr[i]` uses the `i` just stored. A call in the target that changes the
value through a pointer it was given does not change what is stored: `q[0] -> q[bump(@!q)]`
stores `q[0]` as it was before `bump`. A `->>` gives its value away when the value is
evaluated, so such a call already sees the source empty. An assignment used inside any other
expression is not supported.
A call can follow `->` too; see [Chained Calls](07-functions.md#chained-calls).

`sizeof(type)` is the byte size of a type, as C's `sizeof` gives it, and is typed like an
unsigned integer literal (`uint64` unless the context is another unsigned type). Its operand is
a type, not an expression. A struct, including a `cinclude`d one, has its C layout size; an
incomplete struct such as `DIR` is an error. An array is the total size of its elements, and
every size must be a compile-time constant. Only a `$` element is stored in the array itself:
a struct or row element without `$` is a pointer, so `sizeof([3]Vec3f)` is `3 * 8` while
`sizeof([3]$Vec3f)` is `3 * sizeof(Vec3f)`.

```palan
jpeg_compress_struct cinfo;
jpeg_CreateCompress(@!cinfo, JPEG_LIB_VERSION, sizeof(jpeg_compress_struct));
```

---

[← Variables, Constants and Type Aliases](04-variables.md) · [Contents](README.md) · [Statements →](06-statements.md)
