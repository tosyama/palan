# Ownership and Memory Safety

An array or struct variable owns its storage and frees it at the end of its scope; a borrow
(`@T`, `@!T`, `@[n]T`, see [Address-Of Operator](10-address-of.md) and
[Borrowing Arrays](08-arrays.md#borrowing-arrays)) points into storage another owns. This chapter
covers copying and moving values between owners, the compile-time checks of what has been given
away and of what a borrow points into, and how those checks are relaxed or tightened.

## Copying (`->`)

`src -> dst` where `dst` is an array or a struct copies the contents of `src` into the storage
`dst` already has; the two stay independent. The destination can be a variable, an array
element or row (`a[i]`, `m[i]`), or a field. Initializing a declaration from another array or
struct (`[4]$Point p = minos[1];`, `Point q = p;`) copies the same way.

```palan
[2][4]$Point minos = [[0,0][0,1][0,2][0,3], [0,0][0,1][1,1][2,1]];
[4]$Point mino = minos[1];   // copy row 1
minos[0][3] -> mino[0];      // copy one struct element
2 -> mino[1].x;              // minos is unchanged
```

- The source must have the same element type and layout as the destination, and the same sizes
  where both are known at compile time; otherwise it is a compile error. A source may be borrowed
  (`@[n]T`, `@T`). A size known only at run time is copied
  [up to the shorter one](08-arrays.md#sizes-known-only-at-run-time).
- What the destination owns is copied too: owned struct fields and arrays, and the structs of a
  `[n]T` array, get copies of the source's. A `@T`/`@!T` pointer is copied as a pointer.
- An element or a field taken out with `->>` is null, and stays null in the copy of what holds it. One
  copied into a slot that is null with what holds it is made there first, as a new value.
- A struct returned by a function is copied the same way, and then freed. A `[]T` return has
  no size known at compile time, so it cannot be copied into an array.

### A Type's Own Copy (`func ->`)

A struct type can define what copying into an existing value of it does:

```palan
cinclude <stdio.h>;

type Text { [+]uint8 bytes; int32 mode; };
// Keeps dst's mode: only the bytes are copied.
func ->(@Text src, @!Text dst) { src.bytes -> dst.bytes; }

Text a; 1 -> a.mode;
Text b; 2 -> b.mode;
a -> b;            // calls ->(@a, @!b): b.mode stays 2
Text c = a;        // a new value: copied whole, c.mode is 1
```

- The function is `func ->(@T src, @!T dst)`: two parameters of one struct type, no defaults and
  no return value. It is part of the type: it is defined at the top level of the module defining
  `T`, is not exported, and comes with `T` into every module `T` reaches, also one reaching `T`
  only as a field of another type. A C struct has none.
- It is called wherever a value of `T` that already exists is copied into, nested or not: `x -> v`,
  a field of `T` when the struct holding it is copied into (`p -> q` calls it for `q.name` when
  `name` is a `T`, `$T` or `[n]$T` field), each element of a `[n]T`, and each element a `[+]T`
  already has. So `p -> q` and `p.name -> q.name` agree. The rest of a copy is as without it.
- A new value is copied whole and never calls it: initializing a declaration (`T c = a;`), the
  elements a `[+]T` gains by a copy, `->>` and `<<=`, an argument for a `T` parameter, and a
  returned value.
- An array or struct literal written into an existing value (`[[1, 2], 0] -> a`) is made as a new
  value first, which is then copied in as above.
- `src` and `dst` may be the same value (`s -> s`); the function must handle that.

## Ownership Transfer (`->>`)

`val ->> arr[i]` transfers ownership of `val` into an owned element or row: a struct of a
`[n]T` array, or a row of an `[m][n]T` array. What the element or row held is freed first. `val`
is then set to null, so that the automatic `free(val)` at scope exit becomes `free(null)` — a
no-op by C standard.

```palan
[3]int32 inner;
[2][3]int32 outer;

inner ->> outer[0];      // outer's original row 0 is freed; inner is set to null
// free(inner) at scope exit → free(null) = no-op
```

A row must have the same element type as `val`, and the same size where both are known at
compile time.
A `@T`/`@!T` pointer slot (including `[n]@![]T`) cannot take ownership; `->>` into one is a
compile error.

`val ->> obj.field` transfers `val` into an owned struct field (`T` or `[n]T`). What the field
held is freed first, and `val` is set to null as above. Other fields are a compile error.

```palan
type W { Point pt; };
W w;
Point p;
p ->> w.pt;              // w's original Point is freed; p is set to null
```

`val ->> var` transfers `val` into a variable that owns its array or struct. What the variable
held is freed first, and `val` is set to null as above. An array must have the same element type
as the variable, and the same sizes where both are known at compile time; a struct must be of
the same type. A stack (`$`) variable, a borrow, or `val` naming the variable itself is
a compile error.

```palan
[4]int32 a = [1, 2, 3, 4];
[4]int32 c;
a ->> c;                 // c's original array is freed; a is set to null
```

The source must own what it gives away: a variable that owns its array or struct, an owned
field or element (`v.pt ->> w.pt`, `pts[1] ->> w.pt`, `m[1] ->> w.arr`), or a value returned by
a function. A field or element source is set to null like a variable. A borrow (`@T`/`@!T`,
`@[n]T`), a stack (`$`) variable, or a `@T` field is a compile error.

`return` on a tracked array variable also transfers ownership: the variable is removed from
free-tracking and the caller receives the pointer.

## Giving Values Away (`>>`) and Taking Them Over (`<<=`)

`v>>` gives what `v` owns away as a call argument, and `v` is set to null as by `->>`. Given to a
parameter that owns its argument (a struct `T`, `[n]T`, `[+]T`), it is passed without a copy:

```palan
func total([+]int32 v) -> int64 t {   // v is freed when total returns
    0 -> t;
    for copy e in v { t + e -> t; }
}

[+]int32 big = [1, 2, 3];
total(big>>);                // no copy; big is now null
big ->> total();             // the same, chained
```

- The source is an owner, as for `->>`: a variable that owns its array or struct, an owned field
  or element, a value a call returns, or a pointer viewed as an owner (`p as T`).
- `v>>` is written only as a call argument to a parameter that owns it, and cannot be cast.
  Given to a `@T`/`@!T` parameter, a C function's pointer parameter, or a variadic argument, it
  is a compile error, since nothing would own it. A whole array is given to a variadic parameter
  as `...a>>` (see [Variadic Arguments](07-functions.md#variadic-arguments)).
- The call's arguments are evaluated left to right, and `v>>` reads `v` where it is written, but
  `v` becomes null only after all of them, just before the call. Another argument can still
  borrow from it, as a C function taking a request and a part of it expects
  (`(uv_write as @func(write_req_t, _, _, _, _))(req>>, client, @req.buf, 1, on_write)`).
- An argument after `v>>` that could change `v` before that is a compile error: giving `v`, a
  part of it or what contains it away again; borrowing with `@!` (or calling a method on) what
  contains `v`, or a variable its index reads (`f(a[i]>>, g(@!i))`); or, when `v` or its index
  is reached from a global, calling any function.

`T b <<= v;` declares `b` taking over what `v` owns, without a copy. `v` is an owner (set to
null) or a call result:

```palan
[4]int32 a = [1, 2, 3, 4];
[4]int32 c <<= a;                     // a is now null
```

- `b` must own its array or struct: not a `$` variable, a borrow or a primitive. `v` must have
  `b`'s type (for an array, the same sizes where both are known at compile time; a size `b`
  leaves to run time is [`v`'s](08-arrays.md#sizes-known-only-at-run-time)).

## Using a Variable After It Is Given Away

A local variable or parameter that has given its whole value away (`->>`, `>>`, `<<=`) holds
null, and using it is a compile error until `->>` fills it again. Any appearance counts as a use
(`len(@a)` too, `@a`, `-> a`, giving it away again, `return a`), except comparing the variable
itself with `null` (`a == null`, `a != null`) and the release at scope exit.

```palan
[3]int32 a;
[3]int32 b;
a ->> b;
len(@a);                     // error: 'a' was given away
[3]int32 t;
t ->> a;                     // a holds t's array
len(@a);                     // 3
```

- A use is judged along each path to it: given on any path that reaches it (one branch of an
  `if`, a `break` reaching past the loop) is an error, and a path ending in `return` reaches
  nothing. In a loop, a use reached from the loop's start before `->>` fills the variable is an
  error if the end of an iteration (or a `continue`) leaves it given.
- A variable becomes given when its statement ends (for `<<=`, when its initializer does): the
  rest of the same statement is not checked, as the arguments after `v>>` may still borrow it.
- A field or element given away is checked the same way, by its path: `s.p` and `a[2]`, and `a[i]`
  while `i` is not written. Giving away or filling `s` does the same to `s.p`; filling `s.p` does
  not fill `s`. An element at another index (`a[j]` after `a[i] ->> v`) is not checked.

  ```palan
  s.p ->> q;
  s.p.x -> n;                  // error: 's.p' was given away
  if s.p != null { s.p.x -> n; }   // inside, s.p is filled
  ```

- A field [starting empty](09-structs.md#field-initializers) (`T f = null`) of a struct just
  declared or written as a literal is checked as one given away: `'t.left' is null here`.

- An element that may be one given away is a warning (`maybe_empty`), and the program still builds:
  `a[j]` after `a[i] ->> v`, or `a[i]` in a `while` that moves `i`. A `for` index names another
  element in each iteration, so a `for` giving each element away is not warned.

  ```palan
  a[i] ->> q;
  a[j].x -> n;                         // warning: may be a[i] [maybe_empty]
  ```

- What is below `v` is taken as filled after `@!v` is given to a call. A borrow pointing into `v`
  reaches the same `s.p` as `v` does: `b.p ->> q` with `@!S b = @!s` gives `s.p` away. Through a
  borrow that may point into one of several (a call's result), what is below each is no longer
  checked.
- A function leaving what is below a borrow parameter given away when it returns is a warning
  (`left_empty`), since its caller takes it as filled; one marked `&` is an error
  ([Guaranteed Values](#guaranteed-values-t)).

  ```palan
  func take(@!S b) { P q; b.p ->> q; }   // warning: 'b.p' was given away ... [left_empty]
  ```

- In a function, a [global variable](12-modules.md#global-variables) is checked as a borrow parameter is, and
  taken as filled where the function starts and after each call. Any call may read it, a C
  function's too, by calling back a function given to it before, so what is below it given away
  at a call is a warning (`left_empty`) as at a return. The top-level statements check the
  module's globals, imported ones too, the same way. Only they can give a global away as a whole,
  which a call does not fill again. Their end counts as a return, as a function run at exit
  (`atexit`) may read a global; `#allow` before the last statement covers it. A signal handler or
  another thread reading it is not checked: changing a global another flow of execution reads is
  a data race, which the program must guard against itself.

## Guaranteed Values (`&T`)

`&` before an owned struct, array (`[n]T`, `[+]T`, `[""]T`) or union type marks a value that is
never null where it can be seen from outside. It can be written wherever such a type is: a field,
an element (`[4]&P`), a variable, a parameter, a return value.

```palan
type Node { &P head; [4]&P slots; [+]P rest; };   // head and every slot hold a value
```

- A `&` value may be given away for a while, but must be filled again before what holds it can be
  seen from outside: given to a call (a borrow of it too), stored, copied or returned, or, for one
  reached through a parameter, when the function returns. A local owner freed at the end of its
  scope may stay empty. While `a[i]` of `&` elements is given away, no element that may be it
  (`a[j]`, `a[0]`) is used.

  ```palan
  type S { &P p; };
  func take(@!S b) { P q; b.p ->> q; }   // error: 'b.p' is marked '&' but was given away
  ```

- A caller assumes a `&` value is filled after a call.
- A value given where `&T` is required (an argument, a returned value, a store) must hold one: one
  given away is an error; one known to be there (just declared, itself `&`, or inside
  `if x != null { }`) is fine; any other (a parameter or return value without `&`, a field or
  element without `&` reached through a borrow or after a call) is a warning, `maybe_empty`. `&T`
  is always given where `T` is.
- A writable borrow without the elements' `&` (`@![4]P` of `[4]&P`) stored may empty them, so they
  are `maybe_empty` after it; one with it (`@![4]&P`) keeps them filled. Given to a call, it leaves
  them filled, as any borrow parameter.
- `&` does not tell overloads apart: `f(P)` and `f(&P)` are one function. A `$T`, a primitive or
  an enum cannot be marked, nor a `[]T` parameter, nor a type through a [type alias](04-variables.md#type-aliases)
  (`&B` with `type B = @P;`, or `@Q` with `type Q = &P;`).

A borrow marked `&` (`@&T`, `@!&T`) is never null. It has nothing to point to until it is given
one, so it is given where it is declared: a variable's initializer, a struct literal's field, an
array literal's element.

```palan
type N { @&P p; int32 v; };
@&P p = @x;
N n = {p: @x, v: 1};
[2]@&P a = [@x, @y];
[+]@&P v;               // starts with no elements
@P q = p;               // '@&P' is given wherever '@P' is
```

- A borrow given where `@&T` is required follows the same rule as an owned value: one known to be
  `null` is an error; `@x`, one marked `@&` and one inside `if q != null { }` are fine; any other
  (a `@T` parameter or field, a `@T` global inside a function or after a call, which may have
  changed it, a C struct's pointer field, a C function's result) is a warning, `maybe_empty`. `q as @&P` states that it holds one, without a
  warning.
- `resize` of an array of `@&T` elements, or of structs holding one, is an error, as the new
  elements would have nothing to point to; `push` adds them instead.

## Ownership Across C Functions

A C function's pointer parameter only borrows, as C's types say nothing about who frees what. A
C function that keeps what it is given, or hands back what the caller is to free, is called
through a [cast](03-types.md#explicit-cast) to a function pointer type owning that parameter or return
value, and `>>` gives the value to it. Nothing frees it in Palan from then on:

```palan
uv_tcp_t client;
...
(uv_close as @func(uv_tcp_t, @func(uv_tcp_t)))(client>>, on_close);

func on_close(uv_tcp_t client) { }    // libuv hands client back; it is freed here
```

Only a C function named in the cast can be read this way. A Palan function frees what its own
parameters own, so casting it, or any function pointer value, to a type that owns or borrows
differently is an error: `on_close as @func(@!uv_handle_t)` would have the caller keep what
`on_close` frees.

A pointer C hands back inside a struct is viewed as its owner with `as` and taken over:

```palan
func on_read(@!uv_stream_t s, int64 nread, @uv_buf_t buf)
{
    [65536]int8 data <<= buf.base as [65536]int8;
}   // data is freed here; buf.base is left as it is
```

A pointer C is to hold is given the same way, by viewing the location it goes to as an owner.
What the location held is not freed, as it is no Palan owner:

```palan
func alloc_buffer(@!uv_handle_t handle, uint64 size, @!uv_buf_t buf)
{
    [size]int8 data;
    data ->> buf.base as [size]int8;     // data is now null; buf.base holds the block
    size -> buf.len;
}
```

- Whether a pointer really points to a `T` that Palan can free is not checked, as in C.
- A handle C keeps a borrow in is followed as a writable borrow given to the call is (see
  [Borrow Lifetimes](#borrow-lifetimes)); a struct whose contents C does not show (`typedef
  struct conn_s conn_t;`) may hold a borrow of anything. A borrow C keeps where no argument shows
  it (in the library's own state) is not followed in any mode, `#strict` included, as a C
  declaration does not say what a function keeps; a use of it after its storage ends is not
  detected. Give such a function what it keeps as above, owned, not a borrow.
- A C function given a writable handle and a borrow in the same call may be taken to keep the
  borrow in the handle even where it does not: glibc's `FILE` holds a `void *`, so reading into
  a local buffer through a `FILE` parameter is `maybe_freed` when the function returns. Where the
  function is known not to keep it, silence the warning with `#allow`:

  ```palan
  #allow(maybe_freed)
  func rd(@!FILE fp) -> int64 {
      [16]uint8 buf;
      return int64(fread(@!buf, 1, 16, fp));   // fread does not keep buf
  }
  ```
- A Palan function owning a parameter frees what it owns inside it; C's `free` does not, so give
  C's `free` only a struct or array that owns nothing further.
- Giving C's `free` or `realloc` storage Palan frees itself is an error: an owner (`free(q)`), or a
  borrow of a local or a temporary (`free(@!q)`), which would be freed again at its end or is on
  the stack. What a C function returned is C's to free.

## Borrow Lifetimes

A borrow, and a struct holding one, is followed to the storage it points into: a variable or a
field or element of one, a parameter, a global, or a temporary. Assigning it, storing it in a
field or element, `as`, an `is` binding and a `for` variable carry this on. Using a borrow after
its storage has ended is a compile error:

```palan
@!int64 p;
{
    Point s;
    @!s.x -> p;
}
int64 n = p[0];       // error: 'p' points into 's', freed at the end of its scope
```

```palan
[+]int64 v = [1, 2, 3];
@!int64 e = @!v[0];
v.push(4);
int64 n = e[0];       // error: 'e' points into 'v', which has changed since
```

- Storage ends at the end of its scope, and what is below a storage ends when that storage
  changes: `push`, `resize`, `pop`, `remove` and `clear`; adding or removing a dictionary's key;
  changing a union's variant; copying into it (`w -> v`) when it can move (a `[+]T`, a `[""]T`, a
  union, or a struct owning one), as a copy may move or free what it held; and `->>` into it. A
  borrow of the storage itself (`@!v`) stays valid.
- A temporary ends with its statement.
- An array or dictionary literal's borrows are followed together: each element may point into
  any of the storages they point into. A struct literal's fields are followed each on its own.
- A copied struct holds the borrows it was copied with, wherever it is copied to; after `q -> e[0]`,
  `p -> e[0].name` replaces only the copy's.
- Giving storage away does not move it: after `v ->> w`, a borrow into `v` points into `w`. After
  `T b <<= p as T`, `p` points into `b`.
- A borrow read or stored through a borrow of what holds it is followed into the holder: after
  `@![2]@P r = @!e;`, `r[0]` points where `e[0]` does, and `@x -> r[0]` makes `e[0]` point into
  `x`. When `r` may point into several storages, what each of them holds only may be there.
- A call lent storage (`f(@h)`, or a borrow of it by name) may read the borrows it holds, so a
  borrow there that has ended is an error, as copying `h` is. Lent writable (`@!h`), the call may
  store another borrow there first, so it is `maybe_freed`.
- `for` reads its range's elements at the start of each iteration, and a `[]T` given an array
  points to them, so changing the array ends them; changing one element does not.
- A path that may or may not end the storage is a warning, `maybe_freed`: it ended on only some
  paths; a call was given `@!v` of storage that can move (the call may change it); `x -> d[k]`
  (the key may be there already); an element read at an index known only at run time (`b[i]`, a
  `for`), which may be any of them; a borrow a call returns (below).
- A borrow, or a struct holding one, that a call returns may point into any argument given as a
  borrow, or where a borrow it holds of the type returned points (`first(@a)` returning `a[0]`),
  so using it after one of those ends is `maybe_freed`. A function that returns a
  parameter itself ([Returning a Parameter](07-functions.md#returning-a-parameter)) gives the result exactly that
  argument's storage, so using it after that ends is an error:

  ```palan
  func first(@!S s) -> s { }
  func pick(@!S a, @!S b) -> @!P { return @!a.p; }
  @!S r;
  @!P q;
  {
      S s;
      S t;
      first(@!s) -> r;
      pick(@!s, @!t) -> q;
  }
  int64 n = r.p.x;    // error: 'r' points into 's'
  q.x -> n;           // warning: 'q' may point into 's' or 't' [maybe_freed]
  ```

- A call given `@!h`, or a writable borrow by name, may store in what it points to a borrow given
  to the same call, and any call may store one in a global. Where a borrow points is not always
  known (one a C function returned); what is stored is then followed below the borrow itself. A
  borrow below `h` or a global, in its fields and elements, that points to a type another
  argument points to, or reaches through what it owns or its borrows, may then point into that
  argument or where its borrows point, so using it after those end is `maybe_freed`. This holds
  for a C function too; C's `void *` can hold a borrow of anything, and so can an
  [opaque type](12-modules.md#opaque-types) whose contents may hold one, and a C struct whose
  contents C does not show. A builtin (`push` and the like) is followed exactly instead: a borrow
  `push` adds is an element at an index known only at run time, so any element may point where
  it does.

  ```palan
  type H { @P p; @Q q; };
  func keep(@!H h, @P p) { p -> h.p; }
  H h;
  { P s; keep(@!h, @s); }
  int64 n = h.p.x;    // warning: 'h.p' may point into 's' [maybe_freed]
  h.q.y -> n;         // fine: a borrow of a P cannot be stored in 'h.q'
  ```

- A call given `@!v` of storage that can move and also a borrow of something inside `v`
  (`grow(@!v, @!v[0])`) is a warning, `aliased_arg`: the call may move what the second points to.
- Returning a borrow of the function's own storage (a local variable or a by-value parameter)
  is an error on every path, and `maybe_freed` on some of them. So is leaving one, when the
  function returns, where the caller finds it: in a global, or below a writable borrow parameter
  (`h.p` for `@!H h`). Rebinding the parameter itself (`@!x -> h`) is not seen by the caller.
  Storage given away to a call (`take(x>>, h)`) may be kept by it, so pointing into it there is
  not reported.

  ```palan
  global @!P gp for f!;
  func f(@!H h) {
      P x;
      @!x -> gp;
      @!x -> h.p;
  }   // error: 'gp' still points into the storage of 'x' when the function returns
  ```

## Warnings and `#allow`

A warning names its kind:

| Kind | Given when |
|------|------------|
| `maybe_empty` | a field or element that may have been given away is used, or a value that may be null is given where `&` requires one (see [Using a Variable After It Is Given Away](#using-a-variable-after-it-is-given-away), [Guaranteed Values](#guaranteed-values-t)) |
| `maybe_freed` | a borrow is used whose storage may have been freed or moved (see [Borrow Lifetimes](#borrow-lifetimes)) |
| `aliased_arg` | a call is given `@!v` and also a borrow of something inside `v` (see [Borrow Lifetimes](#borrow-lifetimes)) |
| `maybe_not_c` | in a `#strict` module, C's `free` or `realloc` is given a pointer that may not be one C allocated (see [Ownership Across C Functions](#ownership-across-c-functions)) |
| `left_empty` | a function returns with what is below a borrow parameter or a global given away, or calls with a global or what is below it given away, or the top-level statements end so (see [Using a Variable After It Is Given Away](#using-a-variable-after-it-is-given-away)) |

No warning is given where the code shows the value is there: inside `if x != null { }`, in the
`else` of `if x == null { }`, and after an `if x == null { }` that returns. Elsewhere,
`#allow(<kind>, ...)` before a statement silences those kinds in it and in the statements inside
it; before a function, in the whole function. An unknown kind is a compile error.

```palan
#allow(maybe_empty) a[j].x -> n;

#allow(maybe_freed, aliased_arg)
func fill(@![+]P v) { ... }
```

## `#unsafe` and `#strict`

`#unsafe` before a statement, a block or a function, where `#allow` may be written, leaves the
memory safety checks out inside it: no error and no warning of [Using a Variable After It Is
Given Away](#using-a-variable-after-it-is-given-away), [Guaranteed Values](#guaranteed-values-t)
or [Borrow Lifetimes](#borrow-lifetimes) is given there. The rules of types stay: what `&` may
mark, `null` given to `@&T`, read-only pointers.

What the code inside gives away, fills and stores is still followed, so a use outside it is
checked as before:

```palan
#unsafe a ->> b;
int64 n = a.x;        // error: 'a' was given away
```

`#strict` as the first thing in a file (before `library`) makes the module strict, a promise by
its writer that it passes stricter checks, of C as it is ordinarily used: a C global's pointer
given to `@&T` is `maybe_empty`, as C may change it at any call; compare it with `null` first, after
the last call. A
pointer given to C's `free` or `realloc` that may not be one C allocated (a parameter, a global, or
a Palan function's result) is `maybe_not_c`.
Written elsewhere or twice, it is a compile error.

---

[← Address-Of Operator](10-address-of.md) · [Contents](README.md) · [Modules and Program Structure →](12-modules.md)
