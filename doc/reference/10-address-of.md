# Address-Of Operator

Take the address of a local primitive-typed variable with `@` (read-only) or `@!` (mutable):

```palan
int64 x = 42;
@!int64 p = @!x;   // p now holds the address of x
```

- `@ID` yields a read-only pointer to `ID`'s storage; `@!ID` yields a mutable pointer. The
  compiler enforces this: writing through a `@ID` pointer, or assigning/passing one where a
  `@!`-typed (mutable) destination is expected, is a compile error.
- `ID` may itself already be a pointer to a primitive (`@T`/`@!T`); `@`/`@!` on it then yields a
  pointer to that pointer's own storage slot, matching the C `T **` out-param idiom used by
  functions like `strtol`:

  ```palan
  cinclude <stdlib.h>;

  @!int8 end;
  int64 v = strtol("42abc", @!end, 10);   // strtol writes end's own storage: end now points at "abc"
  printf("%ld %s\n", v, end);             // 42 abc
  ```
- `@` also takes the address of a primitive-typed struct field reached from a local variable
  (`@s.x`, including through a chain of fields — `@!s.inner.x` — and through pointer-typed
  fields — `@!p.next.val`):

  ```palan
  type Point { int64 x; int64 y; };
  Point s;
  memcpy(@!s.x, @src, 8);   // out-param write into s.x, same as memcpy(@!x, ...) on a plain variable
  ```

  The same read-only/mutable rule applies at every step of the chain: `@!` on a field reached
  through a read-only pointer (a `@T`-typed base variable, or a `@T`-typed pointer field along
  the way) is a compile error, not silently downgraded to a read-only address.
- `@` also takes the address of an embedded-struct field (`$T`) reached from a local variable
  (`@!s.inner`, C's `&st.st_atim` idiom) — the result is a plain pointer to the inner struct
  (`@!Inner`), the same shape a struct-typed local variable already has, not a pointer to a
  pointer:

  ```palan
  cinclude <sys/stat.h>;

  stat st;
  stat("/", @!st);
  @!timespec atim = @!st.st_atim;   // pointer to the embedded timespec field
  printf("%ld\n", atim.tv_sec);
  ```
- `@` also takes the address of a primitive-typed array element (`@arr[2]`, `@!arr[2]`),
  including an element of a fixed-size array field (`@!s.data[2]`) and the innermost element of a
  multi-dimensional array (`@!mat[0][1]`). A row (`@!mat[0]`) and an array field (`@!s.data`) are
  borrowed as an array (see Borrowing Arrays), which also works where a C function takes a pointer to its elements:

  ```palan
  [4]int64 arr;
  memcpy(@!arr[2], @src, 8);   // out-param write into arr[2]
  ```

  The same write-permission rule applies: `@!arr[i]` requires write permission on `arr` itself, so
  taking a mutable address through a read-only array (or a read-only array field reached through a
  `@T`-typed pointer) is a compile error.
- The resulting pointer can be handed to a cincluded C function that expects a pointer parameter
  — as an input the function reads through (`const T*`), or as an out-param it writes into:

  ```palan
  cinclude <time.h>;
  cinclude <stdio.h>;

  time_t t = int64(0);
  printf("%s", ctime(@t));                      // read-only: ctime takes const time_t*

  int32 clk_id = 0;
  @!int32 p = @!clk_id;
  int32 rc = clock_getcpuclockid(int32(0), p);   // mutable out-param
  printf("%d\n", rc == int32(0));
  printf("%d\n", p[0]);                          // read the C-written value back — see below
  ```

  The read-only/mutable rule extends to C parameters too: a `@T` (read-only) value may only be
  passed where the C parameter is `const`-qualified (as `ctime`'s `const time_t*` is above);
  passing `@T` to a non-`const` parameter — an out-param like `clock_getcpuclockid`'s second
  argument — is a compile error, same as passing `@T` where a Palan function expects `@!T`.
- For a pointer to a pointer, the rule applies at every level, and a level may narrow `@!` to
  `@` only while every level above it is `@`: `@!@!int32` binds to `@@int32` but not to
  `@!@int32` — through the latter, a read-only pointer could be stored where the original still
  treats it as mutable. This matches C, where `int **` converts to `const int * const *` but not
  to `const int **`.
- It can also be dereferenced from Palan code itself, using `p[i]` (unless its type defines
  [`[]`](07-functions.md#subscript)) — subscript notation, not a separate operator, since Palan already represents an array as a pointer plus attributes and a
  plain pointer as a bare pointer. `p[0]` reads or writes the pointee; `@T` (read-only) allows only
  the read, `@!T` (mutable) allows both — the same rule as writing a struct field through a
  pointer. `p[i]` for `i != 0` is ordinary C-style pointer arithmetic (the element at `i` element-
  widths past `p`) with no bounds check — as in C, staying within the bounds of what `p` actually
  points to is the programmer's responsibility, not something the compiler verifies.

  ```palan
  int64 x = 42;
  @!int64 p = @!x;
  99 -> p[0];        // writes through p — x is now 99
  int64 y = p[0];     // reads through p — y is 99
  ```

  When the pointee is itself a struct (`@T`/`@!T` where `T` is a struct type), Palan has no
  register-sized representation of a struct value — every struct-typed expression is already a
  pointer — so `p[i]` computes an address rather than loading a value. Access its fields with
  `p[i].field`, exactly as with `p.field`:

  ```palan
  cinclude <time.h>;

  time_t t = int64(0);
  @!tm p = gmtime(@t);
  1972 -> p[0].tm_year;
  printf("%d\n", p.tm_year);   // p[0] and p name the same pointee — prints 1972
  ```

  `p[i]` names the struct itself, like an element of an `[n]$T` array: `w -> p[0]` copies the
  struct `w` into the pointee (only through `@!T`), and `@p[i]`/`@!p[i]` borrows the element.
- The pointer returned by `@`/`@!` is a borrowed reference: taking it never allocates or frees
  anything, and the storage it points into keeps its own ownership and free timing unchanged.
  Using it after that storage is freed or moved is checked as [Borrow Lifetimes](11-ownership.md#borrow-lifetimes)
  describes.

## Restrictions

`@`/`@!` produces a pointer to one storage slot: a primitive value, or a pointer to a primitive
(pointer-to-pointer). A struct or array variable is the exception: it is already its own pointer
to its storage, so `@s`/`@!s` and `@arr`/`@!arr` borrow it as it is (see
[Struct types in function signatures](09-structs.md#struct-types-in-function-signatures) and
[Borrowing Arrays](08-arrays.md#borrowing-arrays)).

- Not usable on function parameters, except a struct-type parameter.
- Not usable on a borrow: a struct pointer (`@T`/`@!T` where `T` is a struct) or a borrowed array
  (`@[n]T`, `@[+]T`) is passed by name.
- On a local variable, usable only when the variable is primitive-typed, itself a pointer to a
  primitive (`@T`/`@!T`), a struct, or an array with primitive, struct, or `@T`/`@!T` pointer
  elements.
- On a struct field reached from a local variable, usable only when the leaf field is
  primitive-typed, an embedded struct (`$T`), or an owned struct (`T`) — a pointer-typed field
  (`@T`/`@!T`) or an array field is rejected.
- Not usable on a 2D array row (`@mat[i]`) or a pointer-slot array element (`[n]@T`/`[n]@!T`) —
  only a primitive-typed or struct array element.
- Not usable on a general expression (`@(a + b)`, etc.) — only a local variable, a
  field reached from one, or an array element reached from one. A call returning a struct is the
  exception, as a call argument only (`f(@g())`); see
  [Struct types in function signatures](09-structs.md#struct-types-in-function-signatures).
- `return @x` (or `@x.f`, `@x[i]`) of a function's own variable or by-value parameter is a compile error,
  as what it points to ends with the function; one reached through a borrow (`@p.f` for `@T p`, a
  `@T` field) or of a `global` is fine (see [Borrow Lifetimes](11-ownership.md#borrow-lifetimes)).

---

[← Struct Types](09-structs.md) · [Contents](README.md) · [Ownership and Memory Safety →](11-ownership.md)
