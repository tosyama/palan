# Lexical Rules

**Identifiers:** `[A-Za-z_][A-Za-z0-9_]*`

Names starting with `__` belong to the toolchain, which uses them in generated code and in a
library's interface. Do not declare one, nor name a source file so; this is not checked. A name
from a cincluded C header may start with `__` and is used as it is.

**Integer literals:**
- Signed: `[0-9]+` (e.g., `42`, `1000`)
- Unsigned: `[0-9]+u` (e.g., `42u`)
- Hexadecimal: `0x` or `0X`, then `[0-9a-fA-F]+`, up to 64 bits (e.g., `0x1F`); with `u`, unsigned

A literal must fit the type it adopts from its context (the declared variable, parameter, or the
other operand); otherwise it is a compile error — `int8 x = 300;` and `uint8 y = -1;` are both
rejected. A minus sign directly on an integer literal is part of the value, so `int8 x = -128;`
is accepted. A constant expression (see [Constant Declarations](04-variables.md#constant-declarations)) is
folded first, so its result is what must fit: `int8 x = 100 + 100;` is rejected.

A hexadecimal literal without `u` is the bits of the integer type it adopts, so it must fit that
type's width: `int32 x = 0xFFFFFFFF;` and `int8 y = 0xFF;` are -1, `int64 z = 0xFFFFFFFF;` is
4294967295, and `int8 w = 0x1FF;` is rejected.

- Compared with an integer whose width it fits, it adopts that integer's type, so
  `x == 0xFFFFFFFF` is true for the `x` above.
- Adopting the other operand's type, a mask does not widen: for an `int8 b` of -1, `b & 0xFF` is
  still -1. Write `uint8(b)` for the value 255.
- With a minus sign it is a number: `-0xFF` is -255.
- A const names the literal as it is (`const M = 0xFF000000; int32 x = M;`), but a constant
  expression is a number computed in `int64`: `int32 x = 0xFF000000 + 0xFF;` is rejected. Only
  `|`, `&` and `^` of hexadecimal operands give bits again: `int32 x = 0xFF000000 | 0xFF;`.

**Character literals:** `'a'` is an integer literal whose value is the character's Unicode code
point (`'a'` is 97, `'é'` is 233, `'😀'` is 128512), written as is or as `\u{X}` (`'\u{20AC}'` is
`'€'`). The escapes `\n` `\t` `\r` `\0` `\\` `\'` are also allowed.

- An ASCII character literal follows the rules of any other integer literal (`int8 c = 'a';`).
- One of 128 or more takes only an integer type of 32 bits or more: `uint8 b = 'é';` and
  `buf[i] == 'é'` for a `[]uint8 buf` are compile errors, since no byte of UTF-8 text holds it.
- With no type to take (a C variadic argument, a comparison of two literals), it is an `int32`.
- A literal holds one code point. An empty one, one of several code points (`e` followed by a
  combining accent, a flag), or one that is not valid UTF-8 is a compile error; write a string
  literal instead.

**String literals:** `"..."` with the following escape sequences:

| Escape | Meaning |
|--------|---------|
| `\n`   | newline |
| `\t`   | tab |
| `\r`   | carriage return |
| `\0`   | null byte |
| `\\`   | backslash |
| `\"`   | double quote |
| `\xHH` | hex byte |
| `\u{X}` | the UTF-8 bytes of code point `X` (1 to 6 hex digits; `"\u{20AC}"` is `E2 82 AC`) |

A string literal holds bytes, not checked as UTF-8: `\xHH` may give any byte, and a byte written
in the source is taken as it is. Its bytes are read-only: it is given as a `@[]uint8`, never to a
`@![]uint8` or a C `char *` parameter that is not `const`. `\u{X}` (in a character literal too) must name a code point up to
`10FFFF` that is not a surrogate (`D800` to `DFFF`).

A string literal, or a string constant, initializes a `uint8` array as the array literal of its
bytes, wherever an array literal can (a declaration, `->`, a struct literal's field, a row), sized
as C sizes it:

| Array | `"hello"` (5 bytes) gives |
|-------|---------------------------|
| `[]uint8`, `[+]uint8` | 6 elements, the NUL last |
| `[6]uint8` | the bytes and the NUL |
| `[5]uint8` | the bytes, without the NUL |
| `[8]uint8` | the bytes, then zeros |
| `[4]uint8` | a compile error |

```palan
[16]uint8 name = "palan";
[2][4]uint8 rows = ["ab", "cde"];
"pa" -> name;
```

A call argument is not converted: a `@[]uint8` parameter borrows the literal's bytes as they are.

String literals and string constants joined with `+` are one string literal, so a long one can be
written over several lines (see [Constant Declarations](04-variables.md#constant-declarations)):

```palan
const Crlf = "\r\n";
const Request = "GET / HTTP/1.1" + Crlf
              + "Host: example.com" + Crlf
              + Crlf;
```

**Comments:** `// line comment`

---

[← Command-Line Usage](01-command-line.md) · [Contents](README.md) · [Type System →](03-types.md)
