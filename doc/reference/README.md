# Palan Language Reference

**Version:** v0.3.3

Palan is a compiled systems programming language designed as a simpler, safer, and more enjoyable alternative to C. It targets developers who want low-level control and direct access to C libraries, without the sharp edges of C syntax. Palan code compiles to native x86-64 binaries via AT&T assembly, with no runtime overhead.

---

## Hello World

```palan
cinclude <stdio.h>;
printf("Hello World!\n");
```

---

## Quick Look

```palan
cinclude <stdio.h>;

// Define a function with multiple named return values
func sumsOf(int64 a, int64 b, int64 c) -> int64 ab, int64 bc {
    a + b -> ab;
    b + c -> bc;
    return;
}

// Top-level statements are the program entry point
int64 x = 1, y = 2, z = 3;
(int64 ab, bc) = sumsOf(x, y, z);
printf("%ld %ld\n", ab, bc);   // 3 5
```

---

## Contents

1. [Command-Line Usage](01-command-line.md)
2. [Lexical Rules](02-lexical-rules.md)
3. [Type System](03-types.md)
4. [Variables, Constants and Type Aliases](04-variables.md)
5. [Expressions](05-expressions.md)
6. [Statements](06-statements.md)
7. [Function Definitions](07-functions.md)
8. [Arrays](08-arrays.md)
9. [Struct Types](09-structs.md)
10. [Address-Of Operator](10-address-of.md)
11. [Ownership and Memory Safety](11-ownership.md)
12. [Modules and Program Structure](12-modules.md)
13. [C Library Integration](13-c-libraries.md)
14. [Raw Syscalls](14-syscalls.md)

The [Standard Library Reference](../PalanStdLibReference.md) describes the library `std`.
