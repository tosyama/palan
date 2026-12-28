# Arrays

A 1D array is declared with `[size-expr]type name`. The element count is given as an integer expression before the type.

```palan
[64]uint8 buf;
```

## Heap Allocation and Automatic Cleanup

Array variables are heap-allocated (via `malloc`) when the declaration is reached. At the end of the enclosing scope, the array is automatically freed (via `free`). No manual memory management is required.

```palan
cinclude <stdio.h>;

{
    [64]uint8 buf;            // malloc(64) called here
    sprintf(buf, "hello\n");
    printf("%s", buf);
}                             // free(buf) called here automatically
```

## Sizes Known Only at Run Time

An array variable whose size is known only at run time (`[n]int32 a;` for a variable `n`) keeps
that size from its declaration, and the rows of `[3][m]int32 mm;` share the one `mm` keeps. An
array does not carry its size with it:

```palan
int64 n = 2;
int64 m = 4;
[n]int32 a;
[m]int32 b;
a ->> b;                    // b takes a's size: len(@b) is 2, and a is now null
[m]int32 c;
b -> c;                     // copies 2 elements, the shorter of the two
[3][m]int32 mm;
[n]int32 d;
d as [m]int32 ->> mm[1];    // a row's size cannot change: the cast says d has it
```

- A variable given an array (`->>`, `<<=`) takes over its size: `[m]int32 e <<= a;` has `a`'s.
- A row, a field, a parameter, a return value and a variable of constant size keep theirs. An
  array is given to one only if both sizes are known at compile time and are equal, or through
  a cast to the receiver's size, which is not checked.
- `a as [m]T` gives the array `a` owns other sizes, with the same element type and layout. It is
  written only where the array is given away (`->>`, `<<=`, `>>`, `return`), and `a` becomes
  null as usual.
- `->` copies each level as far as the shorter of the two goes; the receiving array keeps its
  size. Sizes known at compile time on both sides must still be equal.
- `len` and `for` read the size kept, as for a row of the variable (`len(@m[0])`,
  `for copy x in m[0]`).
- A `[]T` parameter keeps no size, so it cannot be copied from into an array.
- A parameter's or return value's sizes are known at compile time.

## Stack Arrays (`$[n]T`)

`$` in front of an array type places the array in the function's stack frame: nothing is
allocated or freed for it, and its elements are not initialized, as with `malloc`. The size must
be a compile-time constant (a literal, a `const`, or an expression of them).

```palan
const N = 4;
$[N]int32 a;          // 16 bytes in the frame
$[3]$[4]int16 g;      // 3 rows of 4 in one block
$[2]$Point pts;       // structs laid out in place ($T: Point must own no fields)
$[]int32 b = [1, 2, 3];
```

Only the outermost block goes into the frame; the rest of the type keeps its meaning. In `$[n]T`
with `T` a struct, `$[m][n]T`, and `$[m][n]$T`, the frame holds the array of pointers, and the
elements or rows are allocated on the heap and freed at scope exit as for the heap array. They
are owned by the array like the heap array's, so they can be moved with `->>`.

A stack array is used like a heap one — indexed, copied with `->`, borrowed with `@`/`@!`, and
passed to a `[]T` parameter or a C function — with these differences:

- It does not own its storage, so it cannot be the source of `->>`.
- It cannot be returned: its storage ends with the function.
- `$` is not allowed on a parameter or a named return.

A large array can overflow the stack (typically 8 MiB for the main thread); a pointer borrowed
from a stack array must not outlive it (see [Address-Of](10-address-of.md)).

## Passing to C Functions

An array variable is passed to C functions as a pointer to its first element, matching the C `uint8 *` / `char *` convention.

```palan
cinclude <stdio.h>;

[64]uint8 buf;
sprintf(buf, "Hello, array! %d\n", 2025);
printf("%s", buf);
```

Expected output:
```
Hello, array! 2025
```

## Element Access

Individual elements are read with `arr[i]` and written with `val -> arr[i]`. The index must be an integer type.

```palan
cinclude <stdio.h>;

[10]int64 fib;
1 -> fib[0];
1 -> fib[1];
int64 i = 2;
while i < 10 {
    fib[i-1] + fib[i-2] -> fib[i];
    i + 1 -> i;
}
0 -> i;
while i < 10 {
    printf("%lld\n", fib[i]);
    i + 1 -> i;
}
```

Expected output:
```
1
1
2
3
5
8
13
21
34
55
```

## Unsized Array Types in Function Signatures

`[]T` and `[][]T` can be used as parameter types and return types in function declarations.
The semantic analyzer resolves them to plain pointer types with no ownership tracking —
`[]T` becomes a pointer to `T`, and `[][]T` becomes a pointer to a pointer to `T`. The caller
is responsible for managing the lifetime of the returned pointer. A struct element is laid out
as in a sized array: `[]T` takes the elements of a `[n]T` array, and `[]$T` those of a `[n]$T`
array. `[][m]T` takes the rows of a `[n][m]T` array (and `[][m]$T` those of a `[n][m]$T` struct
array); `m` must be a constant, and an array whose rows have another size is a compile error.
`[]@![]T` takes the slots of a `[n]@![]T` array.

Only the outermost size may be left out: the elements must match exactly, including what a pointer
element points to. The rows of a `[n]$[m]T` array are in one block, so it is taken as `[]$[m]T`
and never as `[][]T` or `[][m]T`, whose elements are pointers to rows, or the other way around. An
element owned by
the array (a row, or a struct of `[n]T`) cannot be given as a `@!T` pointer slot, or the
other way around, since one side would free or overwrite what the other one owns. For example,
a `[n]@![]int32` array is returned as `[]@![]int32`, not as `[][]int32`, and a `[n]P` array
cannot be passed as `[]@!P`. The same holds for storing an array into a `[n]@![]T` slot.
This does not depend on whether the sizes are known at compile time.

An owned element can be lent as a read-only `@T` slot when the slots are read-only too
(`@[n]@P`, or a C `const T * const *`): the callee can neither replace it nor free a borrow.
For the same reason a `@T` element can be read as an owned one (`[n]@P` given to `@[n]P`). A
`[+]T` and a `[""]T` follow the same rules: a `[+]@P` can be given to `@[+]P` but not to `@![+]P`.
A C function that declares `T **` without `const` but does not write the slots takes the owned
rows through a cast, which states that the C declaration is looser than its use:

```palan
[1][width*3]JSAMPLE row;
cinfo.jpeg_write_scanlines(@!row as JSAMPARRAY, 1);   // JSAMPARRAY is JSAMPLE **
```

```palan
func sum_arr([]int32 a, int64 n) -> int64 {
    int64 s = 0;
    int64 i = 0;
    while i < n {
        s + a[i] -> s;
        i + 1 -> i;
    }
    return s;
}
```

Using `[]T` in a variable declaration is a compile error.

## Sized Arrays in Function Signatures

A `[n]T` parameter receives a copy of the argument, which it owns. A `[n]T` return, named or
not, gives the caller an array it owns, as a struct return does; returning a borrow returns a
copy. `n` must be a constant.

```palan
func bumped([3]int32 a) -> [3]int32 {
    a[0] + 1 -> a[0];        // a is the caller's array copied in
    return a;
}
func same(@[3]int32 a) -> [3]int32 { return a; }   // returns a copy

[3]int32 x = [1, 2, 3];
[3]int32 y = bumped(x);
[3]int32 z = same(@x);
printf("%d %d %d\n", x[0], y[0], z[0]);   // 1 2 1
```

## Borrowing Arrays

`@[n]T` borrows an array read-only and `@![n]T` borrows it writable. Pass the array with
`@arr` / `@!arr`: the callee asks for a borrow, so the caller writes one. Nothing is copied or
freed; the array keeps its owner.

```palan
const H = 3;
const W = 4;

[H][W]int32 grid;
fill(@!grid, 7);
printf("%d\n", sum(@grid));

func sum(@[H][W]int32 g) -> int32 {
    return g[0][0] + g[H-1][W-1];
}

func fill(@![H][W]int32 g, int32 x) {
    x -> g[0][0];
    x -> g[H-1][W-1];
}
```

- The forms are `@[n]T`, `@[n][m]T`, `@[n]$[m]T`, `@[n]$T`, and `@[n][m]$T`, each with the `@!` variant. `T`
  must be a primitive type, or a struct type in `@[n]T` and `@[n][m]T` (an array of owned structs,
  `[n]T` / `[n][m]T`) and in `@[n]$T` / `@[n][m]$T` (contiguous struct arrays, `[n]$T` / `[n][m]$T`). Every size must be a constant: an integer literal or a `const`.
- An array of pointer slots (`[n]@T` / `[n]@!T`) is borrowed as `@[n]@T`, `@![n]@!T`, and so on.
  The borrow's `@`/`@!` controls writing the slots (`@q -> g[i]`); the element's `@T`/`@!T`
  controls writing through a pointer (`1 -> g[i].x`). The element permission must match the
  array's, except that a `@` borrow may take `[n]@!T` as `@[n]@T`.
- The array's shape must match exactly: the number of dimensions, contiguous (`$`) or not, and
  every size. An array whose size is only known at run time cannot be borrowed as `@[n]T`.
- `@[]T` / `@![]T` leaves out the outer size and borrows the elements of an array of any length
  (`func greet(@[]uint8 name)`, `greet(args[0])`, `greet(@buf)`). It is the same type as a
  `@T` / `@!T` pointer: its elements are read with `p[i]` unchecked, and `len` does not apply.
- Through `@`, no element can be written, including elements reached through a row
  (`g[i][j]`) and the fields of a struct element (`g[i].x`). A `@` borrow cannot be passed
  where `@!` is expected.
- A struct element is still passed to a `@T`/`@!T` parameter as `@g[i]` / `@!g[i]`.
- A row of a multi-dimensional array is borrowed the same way: `@g[i]` / `@!g[i]` gives the row of
  `[n][m]T`, `[n]$[m]T`, `[n][m]$T` or `[n][m]T` (struct `T`) as `@[m]T`, `@[m]$T` and so on, also
  when `g` is itself a borrowed array.
- An array field is borrowed the same way: `@s.v` / `@!s.v` gives a `[n]T`, `$[n]$T` or `$[n]@T`
  field as `@[n]T`, `@[n]$T` or `@[n]@T`.
- A borrowed array can also be a local variable (`@[4]int64 p = @v;`) or a struct field (see
  [Array Fields](09-structs.md#array-fields)).
- A borrowed array is already a borrow, like a `@T`/`@!T` pointer: pass it on, bind it, and
  rebind it by name (`sum(g)`, `len(g)`, `@[4]int64 q = p;`, `q -> p`). `@g` on it is a compile
  error. A `@!` borrow may be given where `@` is expected. A row (`g[i]`) is part of the borrowed
  storage, not a borrow of its own, and cannot be given by name.
- An array given to a `@T`/`@!T` pointer (a parameter, a variable, a pointer field or slot) is
  written with `@`/`@!` too (`f(@!v)`, `@!v -> slots[0]`), and so is a row (`@!m[i]`) or an array
  field (`@!s.v`). Only a `[]T` parameter and a C function take an array by name, as in C, and a
  `[]T` parameter, which owns nothing, is passed on by name.
- `@!arr` also works where a C function takes a pointer to the elements (`memset(@!v, 0, 32)`).
- A function may return a borrowed array (`-> @[]T`, `@[n]T`, `@[+]T`, or `@!`), such as one
  reached through a borrowed parameter. The call is itself a borrow, passed and bound by name
  (`@[]uint8 p = name(@s);`). As with a returned `@T`, nothing checks that it does not outlive
  what it borrows (see [Address-Of Operator](10-address-of.md)).

  ```palan
  type Text { $[+]uint8 bytes = [0]; };
  func cstr(@Text t) -> @[]uint8 { return @t.bytes; }

  Text t;
  printf("[%s]\n", t -> cstr());     // []
  ```

## Parts of Arrays (`@[:]T`)

`@a[s:e]` borrows the elements of `a` from index `s` up to `e`, `e` not included; `@!a[s:e]`
borrows them writable. Either bound may be left out: `@a[:e]` starts at 0, and `@a[s:]` ends at
the end of `a`, which needs `a`'s length (an unsized `@[]T` has none, so it needs `e`). The type of
a part is `@[:]T` (or `@![:]T`), which keeps the count of its elements: `len`, `for` and indexes
work on it as on an array, the indexes counting from the part's first element. Nothing is copied.

```palan
func count(@[:]uint8 s, uint8 c) -> int64 {
    int64 n = 0;
    for copy x in s { if x == c { n + 1 -> n; } }
    return n;
}

[+]uint8 text = "banana";
@[:]uint8 tail = @text[2:];               // "nana" and the NUL
printf("%ld %ld\n", count(@text, 'a'), count(tail, 'n'));   // 3 2
printf("%ld %d\n", len(tail), tail[0]);   // 5 110
```

- A part can be taken of an array, a `[+]T`, a borrowed array, a `@[]T` (with `e`) and another
  part, whose own part then counts from its first element too (`@tail[1:]`). The array is named as
  it is for `@a`: a variable, a field or an element of another array.
- An array whose length is known (`[n]T`, `[+]T`, `@[n]T`, a part) is given to a `@[:]T` as the
  part of all its elements (`count(@text, 'a')`), written with `@`/`@!` as for any borrow. A
  `@[]T` has no length to give, so it is given as a part of it (`@p[0:n]`).
- A part is given to a `@[]T` parameter and a C function as where its elements start
  (`strlen(tail)`).
- A part is bound, passed on and rebound by name, as a borrowed array is (`@[:]uint8 t = tail;`,
  `@text[1:3] -> tail`).
- A function may return a part, and a struct field may hold one (see
  [Array Fields](09-structs.md#array-fields)). The call is itself a part, used as any other
  (`len(rest(s))`, `rest(s)[0]`, `for copy c in rest(s)`).

  ```palan
  type Header { @[:]uint8 name; @[:]uint8 value; };
  func rest(@[:]uint8 s) -> @[:]uint8 { return @s[1:]; }

  [+]uint8 line = "Host: a";
  Header h = {name: @line[0:4], value: @line[6:7]};
  printf("%ld %ld %c\n", len(h.name), len(rest(h.name)), h.value[0]);   // 4 3 a
  ```
- The bounds are integers, each evaluated once. A debug build checks `0 <= s <= e <= len(a)`
  where the part is taken (`runtime error: a part outside its array`); without `a`'s length
  (`@[]T`), only `0 <= s <= e`. An index into a part is not checked, as an array's is not.
- A part points into `a` as a borrow of an element `@a[i]` does, and ends when that would (see
  [Borrow Lifetimes](11-ownership.md#borrow-lifetimes)); a part of a part points into `a` too.

## Array of Pointer Slots (`[n]@![]T`)

`[n]@![]T` declares an array of `n` writable pointer slots, each capable of holding a `[]T`
pointer. The outer array is heap-allocated (`malloc(n * 8)`) and automatically freed at scope
exit. A slot borrows what it points to and never owns it: store into it with `->` (for example
memory from C `malloc`, or an array as `@!arr`) and free that memory yourself. `->>` into a slot is a compile error.
`[n]@![]$[m]T` and `[n]@![]$T` are slots the same way, pointing at contiguous rows or structs.
`[n]@[]T` declares read-only slots the same way: they take `@arr` as well as `@!arr`, and
nothing can be written through them. Slots can be the elements of rows as other elements can
(`[n][m]@T`, `[n]$[m]@T`, `[+][m]@T`, a `[n][m]@T` field, a `[][m]@T` parameter).
`[n]@[+]T` and `[n]@[""]T` hold borrows of variable-length arrays and dictionaries: a slot takes
`@v` / `@!v`, and `a[i]` is used as a borrow variable is (`len(a[i])`, `a[i][j]`).
`[n]@[m]T` and `[n]@![m]T` hold borrows of arrays of length `m` the same way: a slot takes `@a`,
`@!a` or a row (`@g[i]`) whose shape matches, and `a[i]` is used as a `@[m]T` variable is
(`sum(a[i])`, `a[i][j]`). So do `[+]@[m]T`, `[""]@[m]T`, a field, and a pointer to such a borrow
(`@@[m]T`). `$` under `@` (`@$T`) is a compile error.

```palan
int64 rows = 4;
[rows]@![]int32 ptrs;   // malloc(rows * 8) — outer array
malloc(3 * 4) -> ptrs[0];
// ...
free(ptrs[0]);
// free(ptrs) emitted automatically at scope exit
```

## Two-Dimensional Arrays (`[m][n]T`)

`[m][n]T` declares a two-dimensional array with `m` rows and `n` columns. The outer array is
heap-allocated; each row is independently heap-allocated by the auto-generated allocator.
`T` can also be a struct type; see [Struct Arrays](#struct-arrays).

```palan
int64 rows = 2;
int64 cols = 3;
[rows][cols]int32 mat;
```

**Element access:**
- Read:  `mat[i][j]`
- Write: `val -> mat[i][j]`

Both row and column indices must be integer types.

**Memory management:** The compiler allocates the outer array and each row at declaration and
frees them at scope exit. No manual memory management is required.

## Contiguous Two-Dimensional Arrays (`[n]$[m]T`)

`[n]$[m]T` declares a contiguous 2D array where all `n × m` elements occupy a single
heap-allocated block (`malloc(n * m * sizeof(T))`). Unlike `[n][n]T`, only one allocation and
one free are needed. The inner dimension `m` can be a compile-time constant or a runtime
variable expression.

```palan
int64 rows = 3;
[rows]$[4]int32 mat;   // malloc(rows * 4 * sizeof(int32)) = malloc(rows * 16)
```

**Element access:**
- Read:  `mat[i][j]`
- Write: `val -> mat[i][j]`

Both indices must be integer types.

**Row access:** `mat[i]` yields a transient `[]T` pointer to the start of row `i`. This
pointer is non-owning and must not be freed.

```palan
func row_sum([]$[4]int32 mat, int64 r) -> int32 {
    return mat[r][0] + mat[r][1] + mat[r][2] + mat[r][3];
}
```

**Function parameters:** Declare as `[]$[m]T` with a constant inner dimension `m`, which a
borrow (`@[]$[m]T`) needs too: without it the rows cannot be located. The compiler rejects calls where the argument's inner dimension is variable or does not match `m`.

**Memory management:** A single `malloc` is called at declaration and a single `free` is
inserted at scope exit. No helper functions are generated.

## Arrays of More Levels

The levels combine in any order and number: `[2][3][4]int32` has rows of rows, each in its own
block; `[2]$[3]$[4]int32` lays all 24 elements out in one block; `[2]$[3][4]int32` lays out
the 6 rows' slots in one block. They are indexed, copied, moved and borrowed like 2D arrays, and
any level may have a length known only at run time. A function parameter or a borrow needs the
lengths of the levels laid out in place to be constants.

```palan
[2][3][4]int32 a;
5 -> a[1][2][3];
[2][3][4]int32 b = a;   // copies every level
int64 k = 3;
[2]$[k]$[4]int32 c;     // one block of 2 * k * 4 elements
```

## Variable-Length Arrays (`[+]T`)

`[+]T` is an array whose length changes at run time. It starts empty; `[+n]T` starts empty
with room for `n` elements, and an array literal sets its length. `v[i]` reads and writes an
element as in other arrays, without bounds checking. Four built-in functions work on it:

| Function | Meaning |
|----------|---------|
| `len(@v)` | the number of elements, an `int64` |
| `push(@!v, x)` | appends `x`, a copy of it unless it is moved (`x>>`) |
| `resize(@!v, n)` | sets the length to `n` (an `int64`); new elements are undefined, as an array variable's are |
| `pop(@!v)` | removes the last element and returns it |

They are ordinary functions, so they can be called in method form (`v.push(x)`) or after `->`
(`x -> v.push()`, `v -> len()`; see [Chained Calls](07-functions.md#chained-calls)).

```palan
cinclude <stdio.h>;

[+]int32 v;                  // empty
v.push(10);
20 -> v.push();
push(@!v, 30);
printf("%ld %d\n", len(@v), v[2]);      // 3 30
v.resize(4);                 // v[3] is undefined until written
40 -> v[3];
int32 last = v.pop();
printf("%ld %d\n", v -> len(), last);   // 3 40

[+16]int32 w;                // room for 16, length 0
[+]int32 u = [1, 2, 3];      // length 3
printf("%ld %ld\n", len(@w), len(@u));  // 0 3

int64 i = 0;
while i < u -> len() {
    printf("%d ", u[i]);
    i + 1 -> i;
}
printf("\n");                // 1 2 3
```

- Growing past the room it has reallocates the elements, at least doubling the room, so adding
  one element at a time reallocates only now and then. Shrinking keeps the room.
- `pop` on an empty array and `resize` to a negative length abort the program, in a debug build
  (see [Command-Line Usage](01-command-line.md)), as a negative size known only at run time
  does for any array.
- `[+n]T v = [...]` takes `n` elements, the literal's first and the rest undefined; `n` must be
  a constant no less than the literal's length.
- `$[+]T v` keeps the array's header in the stack frame; its elements are on the heap either way.
- `len` also takes an array of constant size (`len(@a)` for `[4]int32 a` is 4), and is then a
  constant: `const N = len(@a);`. For an array whose size is known only at run time it reads the
  size the variable keeps (see [Sizes Known Only at Run Time](#sizes-known-only-at-run-time)),
  which is not a constant. A `[]T` has no length to give and is a compile error.
- A function with the same parameter types as a built-in one is a compile error.

**Borrowing and passing.** `@[+]T` and `@![+]T` borrow the array, as for other arrays (see
[Borrowing Arrays](#borrowing-arrays)); only `@!` can change its length. Passed to a `[]T`
parameter, such as a C function's pointer, the array gives its elements, and so does `@v`/`@!v`
(or a `@[+]T` borrow) given to a `@[]T`/`@![]T`. A `[+]T` parameter, a
`[+]T` return and copying follow the rules of other arrays and structs:

```palan
cinclude <stdio.h>;

func total([]int32 a, int64 n) -> int64 s {
    int64 i = 0;
    while i < n { s + a[i] -> s; i + 1 -> i; }
}
func sum(@[+]int32 v) -> int64 s {
    int64 i = 0;
    while i < v -> len() { s + v[i] -> s; i + 1 -> i; }
}
func addTo(@![+]int32 v, int32 x) { x -> v.push(); }
func evens(int64 n) -> [+]int32 r {
    int64 i = 0;
    while i < n { r.push(int32(i * 2)); i + 1 -> i; }
}
func grown([+]int32 v) -> [+]int32 {
    v.push(99);
    return v;
}

[+]int32 v = evens(4);       // 0 2 4 6
addTo(@!v, 8);
printf("%ld %ld\n", sum(@v), total(v, len(@v)));   // 20 20
[+]int32 c = v;              // a copy
1 -> c[0];
[3]int32 a = [7, 8, 9];
[+]int32 d;
a -> d;                      // d has 3 elements
[+]int32 g = grown(v);       // v is copied in, so it keeps its length
printf("%d %d %ld %ld %ld\n", v[0], c[0], len(@d), len(@v), len(@g));  // 0 1 3 5 6
[+]int32 m;
v ->> m;                     // m takes v's array; v is left null
printf("%ld\n", len(@m));    // 5
```

- A `[+]T` parameter receives a copy of the argument. Returning a borrow (`return v;` for a
  `@[+]T v`) returns a copy, as for a struct.
- Copying into a `[+]T` takes any number of elements and sets the length to it. Copying a `[+]T`
  into a `[n]T` copies as many as both have; the `[n]T` keeps its size.
- Changing the length can move the elements, so a borrow of an element (`@!v[i]`) or the
  elements given to a `[]T` must not be kept across a `push` or `resize`. This is not checked.

**Elements.** An element can be a struct, a row or another variable-length array, nested to
any depth:

```palan
cinclude <stdio.h>;

type Point { int64 x; int64 y; };

[+]Point ps;                 // each element is its own block
Point p;
3 -> p.x;
ps.push(p);                  // copies p in
ps.push({x: 5, y: 6});
ps.resize(3);                // ps[2] is a new Point
9 -> ps[2].y;
Point q = ps.pop();          // q owns the last element
printf("%ld %ld %ld\n", len(@ps), ps[1].x, q.y);   // 2 5 9

[+]$Point qs;                // elements laid out in the array's data
qs.push(p);
printf("%ld\n", qs[0].x);    // 3

[+][+]int32 m;               // a row of its own length per element
m.resize(2);
7 -> m[1].push();
printf("%ld %ld\n", len(@m[0]), len(@m[1]));      // 0 1

[+][3]int32 rows;            // rows of 3
[3]int32 r = [1, 2, 3];
rows.push(r);                // copies r in
rows.push([4, 5, 6]);
rows.resize(3);
printf("%ld %d\n", len(@rows), rows[1][2]);       // 3 6

[2][+]int32 two;             // two variable-length arrays
4 -> two[1].push();
printf("%d\n", two[1][0]);   // 4
```

- `push` takes a struct or a row as a parameter of its type does: a copy, or the value itself
  when it is moved (`rows.push(r>>)`); `pop` returns an element the caller then owns.
- `$` cannot lay out something that owns storage: `[+]$[+]T` and `$[+]T` as an element are
  compile errors.
- A `[+]T` struct field is described in [Array Fields](09-structs.md#array-fields).
- `[+]@T` / `[+]@!T` holds pointer slots, as `[n]@T` does (see [Array of Pointer
  Slots](#array-of-pointer-slots-nt)): each element borrows what it points to, so it takes
  `@x` / `@!x` (`ps.push(@!p)`, `@!q -> ps[0]`) and nothing it points to is freed. `[+]@[]T`
  holds pointers to arrays of any length, `[+]@[+]T` and `[+]@[""]T` borrows of those; the program's arguments, `args`, are a
  `@[+]@[]uint8` (see [Program Structure](12-modules.md#program-structure)).

## Dictionaries (`[""]T`)

`[""]T` is a dictionary: it maps C strings, its keys, to values of type `T`. It starts empty.

```palan
cinclude <stdio.h>;

[""]int32 stock = {"apple": 3, "pear": 5};
7 -> stock["fig"];                  // adds a key
stock["apple"] + 1 -> stock["apple"];
printf("%d %ld\n", stock["apple"], len(@stock));    // 4 3
if stock.remove("pear") && !has(@stock, "pear") { printf("sold out\n"); }

for copy n, k in stock { printf("%s=%d ", k, n); }  // apple=4 fig=7
printf("\n");
```

| Function | Meaning |
|----------|---------|
| `len(@d)` | the number of keys, an `int64` |
| `has(@d, k)` | whether `k` is there, a `bool` |
| `remove(@!d, k)` | removes `k` and its value; `false` if it was not there |
| `clear(@!d)` | removes every key, keeping the room |

They are ordinary functions, so those taking `@!d` can be called in method form (`d.remove(k)`) and
all of them after `->`. A function with the same parameter types as one of them is a compile error.

- A key is the bytes up to the first NUL. The dictionary keeps a copy of them, so what `k` was read
  from may change or be freed afterwards.
- `k` is what a `@[]uint8` parameter takes: a string literal, a string constant, `args[i]`, a C
  function's string. In `d[k]` an array is written by name (`d[buf]`), since it is only read; given
  to a function it is `@buf`, as always (`has(@d, @buf)`).
- Only `x -> d[k]` (and `x ->> d[k]`) adds a key, or replaces the value of one that is there. Every
  other use of `d[k]` (reading it, `1 -> d[k].x`, `@!d[k]`) stops the program with a run-time error
  if `k` is not there, also in a release build; ask with `has` first. `x` is evaluated before `k` is
  added: `len(@d) -> d["n"]` stores the count without `"n"`.
- Adding or removing a key can move or free the values, so a borrow of one (`@!d[k]`) must not be
  kept across it (see [Borrow Lifetimes](11-ownership.md#borrow-lifetimes)).

**Literals.** `{"a": 1, K: 2}` gives keys and values. A key is a string literal or a string
[constant](04-variables.md#constant-declarations), whose value is the key; any other key is added with `x -> d[k]`.
A repeated key is a compile error. `{}` is the empty dictionary. It is written only where a value goes
(an initializer, an argument, a return value, an item of a literal), since at the start of a
statement it is an empty block: an existing dictionary is emptied with `clear`. `{..} -> d` replaces
what `d` holds. An argument to a `@[""]T` is written `@{..}`.

**Iteration.** `for copy v, k in d` visits the keys in the order they were added (replacing a value
keeps its key's place). `v` is `copy`, `@` or `@!`, as for an array, and `k`, which may be left out, is
the dictionary's own copy of the key: a read-only `@[]uint8`, valid only for the iteration and
written without a type. The body cannot add or remove a key of `d`, nor store whole into it
(`x -> d[k]`, as it may add a key): that is a compile error, checked as for a `[+]T`'s length.
Writing through `@!v` or into a field (`1 -> d[k].x`) is fine.

`for k in keys(@d)` (or `for k in d -> keys()`) visits the keys alone, in the same order, without
taking the values: `k` is written without `copy` or `@` and is the key as above. Nothing is copied or
allocated, and the body cannot add or remove a key of `d`. `keys` here is not a function: it names
the loop's range only, and `d` must be a dictionary.

```palan
for k in keys(@d) { printf("%s\n", k); }
```

**Ownership and values.** A dictionary is owned, copied, moved with `->>`, passed, returned and
borrowed (`@[""]T`, `@![""]T`) as a `[+]T` is. A value can be anything a `[+]T`'s element can, and a
dictionary can be a struct's field or another array's or dictionary's element:

```palan
cinclude <stdio.h>;

type Point { int64 x; int64 y; };
type Map { [""]Point places; };

func add(@![""][+]int64 groups, @[]uint8 k, int64 x)
{
    if !has(groups, k) { [] -> groups[k]; }
    groups[k].push(x);
}

Map m = {places: {"home": {x: 1, y: 2}}};
[3, 4] -> m.places["work"];
5 -> m.places["home"].y;
[""]Point c = m.places;             // a copy
printf("%ld %ld\n", c["home"].y, c["work"].x);      // 5 3

[""][+]int64 g;
add(@!g, "a", 1); add(@!g, "a", 2); add(@!g, "b", 3);
printf("%ld %ld\n", len(@g), len(@g["a"]));         // 2 2
```

- `[""]$T` lays its values out next to each other, as `[+]$T` does; `T` cannot own storage.
- `$` cannot lay out a dictionary itself: `$[""]T` is a compile error.

## Array Literals

An array variable can be initialized with an array literal `[a, b, c]` in its declaration.
When the size is omitted (`[]T`), it is taken from the number of elements.

```palan
cinclude <stdio.h>;
int32 n = 10;
[3]int32 a = [1, -2, 3];
[]flo64 f = [1.5, 2, n];
printf("%d %d %d\n", a[0], a[1], a[2]);
printf("%.1f %.1f %.1f\n", f[0], f[1], f[2]);
```

Expected output:
```
1 -2 3
1.5 2.0 10.0
```

A two-dimensional literal can be written either as a sequence of rows (`[1,2,3][4,5,6]`) or as
nested rows (`[[1,2,3],[4,5,6]]`); both mean the same. It initializes both `[m][n]T` and
`[n]$[m]T` arrays, and omitted dimensions (`[][]T`, `[]$[]T`) are taken from the literal.

```palan
cinclude <stdio.h>;
[2][3]int32 a = [1,2,3][4,5,-6];
[]$[3]int32 d = [[1,2,3],[4,5,6]];
printf("%d %d %d %d\n", a[0][0], a[0][2], a[1][1], a[1][2]);
printf("%d %d %d\n", d[0][2], d[1][0], d[1][2]);
```

Expected output:
```
1 3 5 -6
3 4 6
```

Elements may be any expressions, converted to the element type by the same rules as a scalar
variable's initializer: implicit narrowing is an error (use an explicit cast such as `uint8(n)`),
and integer literals are range-checked against the element type. The elements are evaluated
before the array variable is declared, so they cannot refer to the variable itself.

A trailing comma after the last element of a row is allowed (`[1, 2, 3,]`), which is convenient
when a literal is written over several lines.

An array of structs (`[n]T`, `[n]$T`, `[m][n]T`, `[m][n]$T`) is initialized the same way, with each element
written either as its field values in declaration order (`[1, 2]`) or by field name
(`{y: 2, x: 1}`). Every field must be given exactly once. A struct field (`T` or `$T`) is written
as a nested struct value, an array field as an array literal, and a pointer field as a pointer
value, checked as `->` to the field checks it; an array of pointers cannot be given by a literal.
Since a struct element is itself written in brackets, `[0,1][2,3]` is one row of two `Point`s.

```palan
cinclude <stdio.h>;
type Point { int32 x; int32 y; };
type Line { Point a; $Point b; };
[2][2]Point m = [[0,1][2,3], [4,5][6,7]];
[]$Point e = [{y: 5, x: 6}, [7, 8]];
[1]Line l = [[{x: 1, y: 2}, [3, 4]]];
printf("%d %d %d %d\n", m[1][0].y, e[0].x, l[0].a.y, l[0].b.x);
```

Expected output:
```
5 6 2 3
```

In a comma-separated declaration, each initializer belongs to its own variable:
`[2]int16 r, s = [7, 8];` initializes only `s`.

**Restrictions:**
- An array literal can only be used as an array variable's initializer, the source of `->` to
  an array (a variable, a field, or a row), or an argument for a [borrowed array](#borrowing-arrays)
  parameter, written `@[..]` / `@![..]` as for an array variable (`sum(@[1, 2, 3])`). The argument
  is a temporary array of the parameter's type, freed as a struct returned by a call and given as
  an argument is (see [Struct types in function signatures](09-structs.md#struct-types-in-function-signatures)).
  A struct value can also be used where a struct is expected; see [Struct literals](09-structs.md#struct-literals). A struct element
  may also be a struct expression, which is copied (`[os[1], os[0]] -> os` swaps).
- As with a struct literal, `[a[1], a[0]] -> a` reads every value before writing any element, and
  the target of `->` must be the array itself: giving a literal to a borrowed array variable is an
  error, since `->` to a borrow rebinds it.
- A given dimension, or every size of the target of `->`, must be a compile-time constant that
  matches the literal's element or row count, and every row of a 2D literal must have the same length.
- A string can be given for a `uint8` array or row (see [String literals](02-lexical-rules.md)).
- The elements may be numbers, structs or borrows (`[2]@P a = [@x, @y];`, `null` included).
  Arrays of three or more dimensions cannot be initialized with a literal.
- A `{name: value}` literal can only be used as a struct value (an element of an array literal, or
  a [struct literal](09-structs.md#struct-literals)).
- Omitting only the inner dimension (`[2][]T`, `[2]$[]T`) is not supported.

## Filling with One Value

An array declared with one value of its element type, in place of an array literal, starts with
every element set to that value:

```palan
cinclude <stdio.h>;
int64 n = 3;
[1000]uint32 counts = 0;
[n][4]flo64 m = 1.5;
[+8]int32 v = -1;
printf("%d %.1f %ld %d\n", counts[999], m[2][3], len(@v), v[7]);
```

Expected output:
```
0 1.5 8 -1
```

- Every element of every level is set, whatever the shape (`$[n]T`, `[m][n]T`, `[n]$[m]T`), and
  `[+n]T` gets the length `n`. The sizes may be known only at run time. `[]T` and `[+]T`, and an
  array whose rows are `[+]T`, have no length to fill and are errors.
- The value is converted to the element type as a scalar variable's initializer is, and is
  evaluated once, before the array is declared.
- The elements may be numbers, `bool`s, pointers (`[n]@T p = null;`) or structs. A struct value
  (a struct literal, a variable or a call) is evaluated once and copied into every element, as
  `[p, p, p]` would be: what its fields own is copied for each.
- A zero (`0`, `0.0`, `false` or `null`) allocates a heap array with `calloc`.
- A declaration, a field's [initializer](09-structs.md#field-initializers) and a struct literal's
  field value fill an array, and so does a store where an array literal could be stored:
  `0 -> a`, `0 -> s.buf`, `0 -> m[i]`. An existing `[+]T` keeps its length, and a struct element
  already there is copied into as an assignment does. `->>` cannot give one value to every
  element. Elements `resize` adds later are undefined.

```palan
type P { int32 x; [+]int32 v; };
P p = {x: 1, v: [2, 3]};
[3]P a = p;           // three copies of p
[+]int32 w = [1, 2, 3];
0 -> w;               // [0, 0, 0]
```

## Struct Arrays

Palan supports four forms of struct array declarations. All are heap-allocated and automatically freed at scope exit,
or placed in the stack frame with `$` (see [Stack Arrays](#stack-arrays-nt)).

| Form | Memory | Element type |
|---|---|---|
| `[n]$T pts` | `malloc(n * T.totalSize)` / `free(pts)` | contiguous inline elements |
| `[n]T pts` | `__pln_alloc_arr_T(n)` / `__pln_free_arr_T(pts, n)` | owned pointers, each element allocated separately |
| `[n]@T pts` | `malloc(n * 8)` / `free(pts)` | non-owning read-only pointers |
| `[n]@!T pts` | `malloc(n * 8)` / `free(pts)` | non-owning mutable pointers |

`pts[i]` yields a `T` pointer for all four forms. Fields are accessed with `pts[i].field`.

The pointer-slot forms also take a primitive element type: `[n]@int32` / `[n]@!int32` hold
`@int32` / `@!int32` pointers, and `pts[i][0]` reads or writes the value one points to. The
element may be any pointer type: `[n]@!@int32` holds pointers to `@int32` pointers, and
`[n]@func(...)` holds function pointers.

```palan
cinclude <stdio.h>;
type Point { int64 x; int64 y; };

// [n]$T — contiguous inline struct array
[3]$Point pts;
10 -> pts[0].x;  20 -> pts[0].y;
printf("%ld %ld\n", pts[0].x, pts[0].y);  // 10 20

// [n]T — owned pointer array (each element separately allocated)
[2]Point pts2;
5 -> pts2[0].x;
printf("%ld\n", pts2[0].x);  // 5

// [n]@T / [n]@!T — non-owning pointer arrays
Point p;
99 -> p.x;
[4]@Point rpts;    // read-only slots
@p -> rpts[0];
printf("%ld\n", rpts[0].x);   // 99

[4]@!Point wpts;   // writable slots
@!p -> wpts[0];
42 -> wpts[0].x;
printf("%ld\n", p.x);         // 42 (write-through via pointer)
```

A two-dimensional struct array is declared as `[m][n]T`: each of the `m` rows is an `[n]T` owned
pointer array. `pts[i][j]` yields a `T` pointer, and `pts[i][j].field` accesses a field.

```palan
cinclude <stdio.h>;
type Point { int64 x; int64 y; };
[2][3]Point grid;
7 -> grid[1][2].y;
printf("%ld\n", grid[1][2].y);  // 7
```

`[m][n]$T` instead makes each row an `[n]$T` contiguous array, so the structs sit in the rows
themselves. It is accessed the same way.

```palan
[2][3]$Point tiles;
7 -> tiles[1][2].y;
printf("%ld\n", tiles[1][2].y);  // 7
```

**Restrictions:**
- `[n]$T` and `[m][n]$T` require that `T` owns no fields (no `U field` or `[k]U field`). Use `[n]T` / `[m][n]T` instead when it does.
- `[m]$[n]T` lays out the `m × n` struct slots in one block; `[m]$[n]$T`, the structs themselves (`T` owning no fields).

Array **fields** (declared inside `type { ... }`, see [Array Fields](09-structs.md#array-fields)) use the same four forms but
require `n` to be a compile-time integer literal, since struct layout must be statically known.
Array **variables** (this section) allow non-constant `n`, except a stack array (`$[n]T`).

## Limitations (current version)

- An array declared at the top level (outside any block) is not freed when the top-level statements end; the OS reclaims the memory at process exit.
- Boundary checking is not performed.
- `[n]$T` is not supported when `T` owns fields.
- A `[][+]T` parameter is not supported; borrow the array as `@[n][+]T` or `@[+][+]T` instead.
- A part (`@[:]T`) cannot be an element of another type (`[n]@[:]T`) yet.

---

[← Function Definitions](07-functions.md) · [Contents](README.md) · [Struct Types →](09-structs.md)
