# Function Definitions

Functions are defined with the `func` keyword. Return values are declared after `->`.
The optional `export` keyword makes the function callable from other Palan files that import this file (see [Modules and Program Structure](12-modules.md)).
Parameters and return values may be float types as well as integer types (see [Floating-Point Types](03-types.md#floating-point-types)).

## No Return Value

```palan
cinclude <stdio.h>;

func greet() {
    printf("hello\n");
}
```

## Single Return Value (unnamed)

```palan
cinclude <stdio.h>;

func add(int32 a, int32 b) -> int32 {
    return a + b;
}

printf("%d\n", add(3, 4));
```

Every way through the function must end in a `return`; one that can reach the end is an error:

```palan
func sign(int64 n) -> int64 {    // error: 'sign' can reach its end without returning a value.
    if n < 0 { return -1; }
    if n > 0 { return 1; }
}
```

The end is not reached after an `if` and an `else` that both return, a `while true` without a `break`,
or a call of a C function declared never to return, such as `exit` and `abort`. A Palan function that
always calls `exit` is not known to, so a `return` follows its call.

## Single Named Return Value

Named return variables are pre-declared and can be assigned via `->`. An implicit `return` at the end of the function is valid.

```palan
func passthrough(int32 x) -> int32 y {
    x -> y;
    return;
}
```

## Multiple Named Return Values

```palan
func sumsOf(int64 a, int64 b, int64 c) -> int64 ab, int64 bc {
    a + b -> ab;
    b + c -> bc;
    return;
}
```

A named return starts at `0` unless it has an initializer. Initializers are evaluated in order at function entry and can use the parameters:

```palan
func range(int32 from) -> int32 lo = from, int32 hi = from + 10 { }
```

A struct-type named return is allocated at function entry and can't have an initializer. Declaring it again in the body is an error.

## Returning a Parameter

A function that returns one of its parameters itself writes the parameter's name as its return:

```palan
func first(@!S s) -> s { }
func scaled(P p) -> p { p.x * 2 -> p.x; }
```

The parameter is returned at the end, as a named return is, so the body writes only `return;`; it
cannot give the parameter away or, for a borrow, bind it to another storage. For a borrow, the
caller then knows what the result points into (see [Borrow Lifetimes](11-ownership.md#borrow-lifetimes)). A
variadic parameter cannot be returned this way.

## Default Arguments

A parameter may have a default value, used when a call leaves the argument out. Parameters
with defaults come last:

```palan
cinclude <stdio.h>;

type Align enum { Left, Right };
const WIDTH = 8;

func pad(int32 n, int32 width = WIDTH, Align a = Align.Right, @[]uint8 mark = "|") {
    int32 w = width;
    if a == Align.Left { -width -> w; }
    printf("%s%*d%s\n", mark, w, n, mark);
}

pad(42);                   // pad(42, 8, Align.Right, "|")
pad(42, 4);                // pad(42, 4, Align.Right, "|")
42 -> pad(3, Align.Left);  // chained and method-form calls use defaults too
```

- A default is a constant: a number, `true` or `false`, an enum value, a `const` (or an
  expression of them, such as `WIDTH * 2`), or a string literal for a parameter taking one. A
  variable, a function call, or a value for a struct parameter is a compile error.
- The default is filled in where the function is called. When a module or library changes a
  default, the programs calling the function are compiled again with the new value; the
  function's own code does not change.
- Leaving out an argument that has no default is a compile error.
- An [operator function](#operator-functions) cannot have defaults.
- A function pointer type has no defaults: a call through a pointer gives every argument.
- With [overloading](#overloading), see there for how a call that could use a default is chosen.

## Variadic Arguments

`[...]T` as the last parameter takes any number of arguments of type `T`, none included. In the
function the parameter is an array whose length is the number of arguments:

```palan
cinclude <stdio.h>;

func sum(int32 base, [...]int64 xs) -> int64 t {
    base -> t;
    for copy x in xs { t + x -> t; }
}

func say(@[]uint8 sep, [...]@[]uint8 words) {
    for copy w, i in words {
        if i > 0 { printf("%s", sep); }
        printf("%s", w);
    }
    printf(" (%ld)\n", len(@words));
}

printf("%ld\n", sum(1, 2, 3));   // 6
printf("%ld\n", sum(1));         // 1
say(", ", "a", "b", "c");         // a, b, c (3)
say(", ");                        //  (0)
```

- Each argument is given as it would be to a parameter of type `T`: converted the same way, a
  struct `T` copied (or taken over from a call returning it), a borrow written `@x`. `T` may be a
  primitive, an enum, a struct, a borrow (`@T`, `@!T`, `@[]uint8`), but not an array by value
  (`[n]T`, `[]T`, `[+]T`) or `$T`.
- In the function the parameter works as a local array sized at run time
  (see [Sizes Known Only at Run Time](08-arrays.md#sizes-known-only-at-run-time)): `len(@xs)`, `xs[i]`,
  `for`, and `->` copying it to or from another array. Its elements may be written. The array
  itself belongs to the call, so it cannot be moved out (`->>`, `<<=`) or given away.
- Struct elements are the function's: those still there when it returns are freed, and one can
  be taken out with `xs[i] ->> v`, which leaves null in its place.
- A function cannot have both [default arguments](#default-arguments) and a variadic parameter.
  An operator function and a `syscall` cannot be variadic.
- A function pointer type can end with `[...]T` (`@func(int32, [...]int64) -> int64`) and is
  called the same way. It is a different type from one taking `@[]T`, and a variadic function
  cannot be given to a C function as a callback.
- `...a` passes the array `a` as all of the arguments (see below).

`...a` passes an existing array as all of the arguments, as a `[n]T` parameter takes an array:

```palan
func avg([...]int64 xs) -> int64 { return sum(0, ...xs) / len(@xs); }

[3]int64 a = [1, 2, 3];
printf("%ld\n", sum(1, ...a));     // 7: the callee gets a copy
printf("%ld\n", avg(...a));        // 2
printf("%ld\n", sum(0, ...a>>));   // 6: a itself is passed, and a is now null
```

- It is the last argument and the only one for the variadic parameter: `sum(1, 2, ...a)` is an
  error. It is written only to a Palan variadic parameter, not to C's `...`.
- `...a` passes a copy: what the function writes into its elements does not reach `a`.
  `...a>>` passes `a` itself without a copy, and `a` becomes null (see
  [Giving Values Away](11-ownership.md#giving-values-away--and-taking-them-over-)). A call returning an array is
  passed without a copy too (`...mk()`). Either way the struct elements are the function's.
- `a` is any array with a length: a `[n]T` (also sized at run time), a `[+]T`, a row, a field,
  a borrowed `@[n]T` or `@[+]T`, or the function's own variadic parameter. A `[]T` keeps no
  length and cannot be spread.
- The elements must be exactly `T`, as for [copying](11-ownership.md#copying--); they are not converted:
  `[3]int32` cannot be spread into `[...]int64`, nor `[n]$T` into `[...]T`.

## Method-Form Calls

A function whose first parameter is a writable borrow (`@!T`, `@![n]T`, or a C function's
non-const pointer) can also be called as `x.f(args)`, which is the same as `f(@!x, args)`:

```palan
type Counter { int32 n; };
func add(@!Counter c, int32 d) { c.n + d -> c.n; }

Counter c;
c.add(1);               // add(@!c, 1)

jpeg_compress_struct cinfo;  // cinclude <jpeglib.h>
cinfo.jpeg_set_defaults();  // jpeg_set_defaults(@!cinfo)
```

- `x` must be something `@!` can be applied to: a variable, a struct field, or an array element.
- If `x` is already a borrow (a `@!T` variable, parameter or field), it is passed as it is, so a
  function taking `@!Counter c` can write `c.add(1)`. A read-only `@T` borrow is a compile error.
- A function whose first parameter is not `@!` (a value, `@T`, or no parameters) cannot be called
  this way.
- If `x` is both a variable and a [module alias](12-modules.md#alias-import), the variable is used.
- A method-form call can follow `->`; see [Chained Calls](#chained-calls).

## Chained Calls

`v -> f(args)` calls `f` with `v` in front of the arguments, `f(v, args)`, and can be continued
like an assignment chain:

```palan
x -> add(4) -> y;                              // add(x, 4) -> y
reflect(d, @n) -> normalized() -> dir;         // normalized(@vec3 v)
divmod(17, 5) -> add3(100);                    // add3(q, r, 100)
```

- `v` is any value: a variable, a field, a call, an arithmetic expression. A call returning
  several values gives all of them, in order.
- The arguments are then checked as in a plain call: the count must match, and each value must
  fit its parameter.
- For a read-only borrow parameter (`@T`, `@[n]T`, or a C function's const pointer), `@` may be
  omitted: `v -> len()` is `len(@v)`. `@!` must be written: `@!v -> scale(2)`.
- As a statement, `x -> v -> f()` stores `x` in `v`, then calls `f(v)`. A call is evaluated once.
- A method-form call takes the chained values after `x`: `v -> x.f(args)` is `f(@!x, v, args)`,
  and `divmod(7, 2) -> acc.add3(9)` is `add3(@!acc, q, r, 9)`. `v` is evaluated before `x`, so in
  `next(@!i) -> a[i].f()` `a[i]` uses the `i` `next` changed, and in `n -> a[bump(@!n)].f()` the
  `n` passed is the one before `bump`.
- A call through a function pointer takes chained values as a call by name does: `3 -> tbl[1]()`,
  `3 -> pick(true)()`, `3 -> s.f()` for a function pointer field `f`, `3 -> (e)(4)`. `v` is
  evaluated before the function pointer, so in `next(@!i) -> tbl[i]()` `tbl[i]` uses the `i`
  `next` changed.
- `v ->> f()` gives `v` away to `f`, as `f(v>>)` does (see
  [Giving Values Away](11-ownership.md#giving-values-away--and-taking-them-over-)).
- A chain's return values are received with `(a, b) = ...` or `-> (a, b)` as a call's are:
  `(a, b) = g() -> acc.two();`. A temporary the chain makes is released at the end of the
  statement, so a received borrow may point into it.

## Receiving Multiple Return Values

A **tapple declaration** `(type name, ...) = call(...)` receives multiple return values into newly declared variables in one statement:

```palan
(int64 ab, int64 bc) = sumsOf(1, 2, 3);
printf("%ld %ld\n", ab, bc);
```

**Type inheritance** applies here as well — variables after the first can omit the type:

```palan
(int64 ab, bc) = sumsOf(1, 2, 3);   // bc is also int64
```

Variables before the first typed one take their return value's type
([Type inference](04-variables.md)): `(ab, bc) = sumsOf(1, 2, 3);`.

Each variable is initialized from its return value with the same type rules as a single declaration `int64 ab = ...;` (widening is implicit, narrowing is an error). A returned struct is owned by the variable that receives it; a `$T` variable receives it into the stack frame as `$T p = f();` does (see [Stack Structs](09-structs.md#stack-structs-t)).

To store the values into existing variables, array elements or fields instead, assign the call to a parenthesized target list:

```palan
sumsOf(1, 2, 3) -> (ab, arr[1]);
```

All return values are received first, then assigned to the targets from left to right, with the same type rules as a single `->` (a struct is copied into its target). So in `f() -> (i, arr[i])`, `arr[i]` uses the newly assigned `i`.

## Function Pointers

`@func(T1, T2) -> R` is a pointer to a function taking `T1`, `T2` and returning `R`. Without
`-> R` the function returns nothing. A function's name is a value of its function pointer type,
and a function pointer is called like a function:

```palan
cinclude <stdio.h>;

func twice(int32 x) -> int32 { return x * 2; }
func plus1(int32 x) -> int32 { return x + 1; }
func apply(@func(int32) -> int32 f, int32 x) -> int32 { return f(x); }

@func(int32) -> int32 g = twice;
printf("%d\n", g(5));              // 10
plus1 -> g;
printf("%d\n", g(5));              // 6
printf("%d\n", apply(twice, 21));  // 42

type Ops { @func(int32) -> int32 op; };
Ops o;
twice -> o.op;
printf("%d\n", o.op(4));           // 8
```

- A function pointer can be a variable, a parameter, a return type, a struct field, or an array
  element (`[4]@func(int32) -> int32`). Parameter names are not written.
- It is read-only like `@T`: code is never written through it, so `@!func(...)` is an error.
  The variable itself can be given another function with `->`.
- A parameter or return type is a primitive, a borrowed pointer (`@T`/`@!T`, including another
  function pointer), a borrowed array or dictionary (`@[n]T`, `@[]T`, `@[+]T`, `@[""]T`, or with
  `@!`), or an owned struct, array or dictionary (`T`, `[n]T` with a constant `n`, `[+]T`,
  `[""]T`), which is passed and returned as a function passes it: the called function owns an
  owned argument and frees it, and the caller owns an owned return value. A `$T` or `[]T` is not
  allowed. The last parameter can be [variadic](#variadic-arguments) (`[...]T`).
- A function becomes a function pointer by writing its name where a value is expected. This works
  for a Palan function returning nothing or one value (a single named return counts as one), an
  imported function (`M.f` under an alias), and a C function that is not variadic. A function with several return
  values, a variadic C function, a C function taking or returning a struct by value, and a
  `syscall` cannot be used this way. A variable of the same
  name is used in preference to the function.
- A function fits a function pointer type when the parameter count is the same, each parameter
  and the return type are the same type (no widening: `int32` does not fit `int64`), and pointer
  permissions flow the right way: a function taking `@!T` does not fit a pointer that passes
  `@T`, while a function taking `@T` fits one that passes `@!T`. Ownership must match too: a
  function owning a parameter (`T`) does not fit a pointer that lends it (`@!T`), nor the
  reverse, and so must an array's shape: its size (`[3]T` does not fit `[4]T`) and whether it
  owns its elements (`[+]T` does not fit `[+]@T`). A `@void` parameter or return matches any pointer, as it does elsewhere.
- A function pointer is a pointer otherwise: it can be `null` and compared with `==`/`!=`, a
  `@void` converts to it, and `as` converts it to `@void` or `int64`/`uint64` and back. Calling a
  `null` function pointer is not checked.
- `f(x)` when both a function pointer `f` and a function `f` are visible is an error, and so is
  `s.f(x)` when `s` has a function pointer field `f` and a function `f` could take `s` as a method
  (its first parameter is `@!`).
- An element or a call's result is called through: `tbl[0](3)`, `t[i][j](3)`, `s.fs[0](3)`,
  `pick(true)(3)`. Any other expression is called through in parentheses:
  `(f as @func(@!int8))(p)`.

## Overloading

Functions may share a name when their parameter types differ. A call takes the one its
arguments fit:

```palan
cinclude <stdio.h>;

func show(int32 x) { printf("int %d\n", x); }
func show(flo64 x) { printf("float %.1f\n", x); }

int32 n = 3;
show(n);            // int 3
show(2.5);          // float 2.5
```

- Two functions with the same parameter types are a compile error, even if they return
  different types.
- C functions and imported functions of the name are candidates too: after
  `cinclude <stdlib.h>;`, `func abs(flo64 x) -> flo64` adds a float version of C's `abs(int)`.
- If one function fits the arguments, it is called. If several fit, the one every argument
  matches exactly (same type, and for a pointer the same `@`/`@!`, down to the elements of a
  borrowed array or dictionary) is called. Failing that, the one that differs only by taking a `@!` argument as
  `@`, at its outermost level, is called: given `@!s` of a `[2]@!P s`, `f(@[2]@!P)` is chosen
  over `f(@[2]@P)`. Where several remain that differ only in an array's shape, the one whose shapes
  (lengths, rows and who owns the elements) are also the arguments' is called: given `@a` of a
  `[3]int32 a`, `f(@[3]int32)` is chosen over `f(@[]int32)`. Otherwise the call is ambiguous and a compile error. With `f(int32)` and `f(int64)`, an `int16` argument is
  ambiguous: write `f(int32(x))`.
- A literal matches exactly only its default type: `int64` for an integer, `uint64` with `u`,
  `flo64` for a decimal. With `f(int32)` and `f(int64)`, `f(1)` calls `f(int64)`.
- An arithmetic expression with a literal in it is taken as a literal is, unless an operand is
  known to be a struct, which makes the expression an [operator function](#operator-functions)
  call. Known to be a struct are a variable, a field reached from one, and a call whose functions
  all return one struct type or whose arguments, all of these kinds, choose a function returning
  one. Given `h(int32) -> vec2` and `h(flo64) -> flo64`, `g(h(n) * 2.0)` with an `int32 n` passes
  a `vec2`, while `g(h(2.5) * 2.0)` is taken as a number: a literal argument is typed only once
  `g` is chosen.
- A method-form call `x.f()` considers only the functions whose first parameter is `@!`. In a
  chained call `v -> f()`, `v` fits a `@T` parameter as `@v`.
- A function name used as a value takes the function that [fits](#function-pointers) the pointer
  type it is given to, and of several, the one of exactly that type:
  `@func(int32) -> int32 g = show;` is an error here (no `show` returns `int32`), and one
  written where no function pointer type is expected is a compile error.
- Receiving several return values (`(a, b) = f(x)`) considers only the functions returning that
  many, and of them the arguments choose one as in any call.
- If one of several functions fitting the arguments fits only by using its
  [defaults](#default-arguments) or its [variadic parameter](#variadic-arguments), the call is
  ambiguous: with `f(int32)` and
  `f(int32, int32 = 0)`, `f(1)` is a compile error, and `f(1, 0)` calls the second. A function
  using defaults or a variadic parameter is called when it is the only one that fits.
- A literal [converts](09-structs.md#conversion-from-a-literal) to a struct parameter only when no function
  fits without the conversion, so `f(@[]uint8)` is chosen over `f(@name)` for `f("Ann")`, and
  `f(int64)` over `f(big)` for `f(12)`.
  Among those needing it, the rules above apply, a converted argument counting as exact.
- An array literal fits only a struct, sized array or `[+]T` parameter, and a dictionary literal only
  a struct or `[""]T` one. Its elements are not looked at, so with `f(@[]uint8)` and `f([+]int64)`, `f([1, 2])` calls the second, while with
  `f([+]int64)` and `f([+]uint8)` it is ambiguous.

## Operator Functions

A function named by an operator defines binary `+`, `-`, `*`, `/`, `%` or unary `-` where an
operand is a struct (a struct variable, field, borrow or returned struct):

```palan
cinclude <stdio.h>;

type vec3 { flo32 x; flo32 y; flo32 z; };

func +(@vec3 a, @vec3 b) -> vec3 { return [a.x + b.x, a.y + b.y, a.z + b.z]; }
func *(@vec3 v, flo32 f) -> vec3 { return [v.x * f, v.y * f, v.z * f]; }
func *(flo32 f, @vec3 v) -> vec3 { return [v.x * f, v.y * f, v.z * f]; }
func -(vec3 v) -> vec3 {
    -v.x -> v.x; -v.y -> v.y; -v.z -> v.z;
    return v;
}

vec3 a = [1, 2, 3];
vec3 b = -(a + a * 2.0);           // -3 -6 -9
vec3 c = 2.0 * b;                  // -6 -12 -18
printf("%g %g %g\n", c.x, c.y, c.z);
```

- `a + b` calls the `+` functions as `+(a, b)` would, chosen as an [overloaded](#overloading)
  call among those taking two parameters; `-a` among the `-` functions taking one. With no
  function for the operator and the operands' types, it is a compile error.
- An operand is passed as a value chained into a call (`a -> f()`) is: a `@T` parameter borrows
  it, a `T` parameter receives a copy, and a struct an operator or a call returns is handed over
  without one. When both a `@T` and a `T` function fit, the operator is ambiguous.
- `+`, `*`, `/` and `%` take two parameters, `-` one or two. At least one parameter must be a
  struct (`T` or `@T`), and none can be `@!`.
- An operator over numbers only is the built-in one and cannot be defined.
- A struct an operator returns can be borrowed as a call argument: `f(@(a + b))`.
- `func ->` is not an operator function but part of a type: see
  [A Type's Own Copy](11-ownership.md#a-types-own-copy-func--).

### Comparison Functions

A type defines `==` and `<`; `!=`, `>`, `<=` and `>=` are derived from them and cannot be
defined:

```palan
cinclude <stdio.h>;

type ver { int32 major; int32 minor; };

func ==(@ver a, @ver b) -> bool { return a.major == b.major && a.minor == b.minor; }
func <(@ver a, @ver b) -> bool {
    if (a.major != b.major) { return a.major < b.major; }
    return a.minor < b.minor;
}

ver a = [1, 2];
ver b = [1, 3];
printf("%d %d %d\n", a == b, a != b, a >= b);   // 0 1 0
```

- `a != b` is `!(a == b)`, `a > b` is `b < a`, `a <= b` is `!(b < a)` and `a >= b` is
  `!(a < b)`. `a` is still evaluated before `b`. A type without an order defines only `==`.
- A comparison function takes two parameters, at least one a struct (`T` or `@T`), none `@!`, and
  returns `bool`. The two types may differ: `a == b` looks for `==(A, B)` only, never `==(B, A)`,
  and `5 > s` looks for `<(S, int32)`.
- A comparison with a struct operand — a struct variable, field, borrow or returned struct, of a
  Palan type or a C one — calls these functions; with no function for the operands' types it is
  a compile error. Two structs are never compared by address.
- A comparison with `null` stays a pointer comparison: `p == null` for a borrow `@T p`. Whether
  two borrows point to the same value is written `int64(a) == int64(b)`.

### Append

A type defines `<<` to append to a value of it in place:

```palan
cinclude <stdio.h>;

type tally { int64 sum; int32 count; };

func <<(@!tally t, int64 x) -> t {
    t.sum + x -> t.sum;
    t.count + 1 -> t.count;
}

tally t;
t << 3 << 4 + 5;
printf("%ld %d\n", t.sum, t.count);   // 12 2
```

- The function is `<<(@!T s, X x) -> s`: two parameters, the first a `@!` borrow of a struct, the
  second anything but `@!`, and it returns `s` itself ([Returning a Parameter](#returning-a-parameter)),
  so that `s << a << b` appends both to `s`. It may also return `@!T` of the same `T`; returning
  `s` is then a contract the compiler cannot check.
- The left operand is what a method-form call's receiver may be (`s.f()`, see
  [Method-Form Calls](#method-form-calls)), passed as `@!s` without writing `@!`: a variable, a field or an
  element, or a `@!T` borrow; also a call returning `@!T`, which is how `s << a << b` continues.
  A `@T` borrow is an error, and so is a struct a call or an operator returns: what is appended to
  a temporary would be lost.
- The right operand is passed as an operand of `+` is, and chooses among overloads the same way.
- `<<` binds as the shifts do: `s << a + b` appends `a + b`, and `s << x -> f()` is `f(s << x)`.
- `[+]T` has no `<<`; it uses `push`. For a `[+]uint8`, `v << "abc"` would not say whether it
  adds the bytes or one element.

### Subscript

A type defines `[]` to be indexed, and `->[]` to store with `x -> t[k]`:

```palan
cinclude <stdio.h>;

type vec { [+]flo64 v; };

func [](@vec a, int64 i) -> flo64 { return a.v[i]; }
func [](@!vec a, int64 i) -> @!flo64 { return @!a.v[i]; }

vec a = {v: [1.0, 2.0]};
5.0 -> a[0];                // through [](@!vec, int64)
a[0] + 1.0 -> a[1];
printf("%g %g\n", a[0], a[1]);   // 5 6
```

- `[]` is `func [](@T t, K k) -> @E` (or `E` by value), or `func [](@!T t, K k) -> @!E`, of a
  struct or union `T`; `->[]` is `func ->[](V v, @!T t, K k)`, returning nothing. `k` and `v` cannot
  be `@!`, and nothing has a default. Another shape is a compile error.
- Where the element is written or borrowed `@!` (`x -> t[k]`, `1 -> t[k].f`, `@!t[k]`,
  `t[k].push(x)`), `t[k]` calls a `[]` taking `@!T`; elsewhere one taking `@T`, so a read never needs
  `t` writable. Among those, the key chooses as an [overloaded](#overloading) call's arguments do.
  `k` is passed as an operand of `+` is; an array key is written by name (`t[buf]`).
- `x -> t[k]` and `x ->> t[k]` call `->[](x, @!t, k)` when `T` has any `->[]`, so a type adding keys,
  as a dictionary does, decides how. `x` is evaluated before `k`. Without a `->[]`, `x` is stored
  into the element `[](@!T, K)` returns.
- With a `[]` for `T`, `t[k]` always calls one, also through a borrow `@T p`: `p[i]` is then never
  a [pointer's subscript](10-address-of.md), and a key no `[]` takes is a compile error.
- A borrow returned is the element itself, as an array's is. A struct returned by value is a
  temporary: it can be received or passed, but `t[k].f` and `@t[k]` on it are compile errors, as
  for a call.
- While `t` is a `for` range or a union an `is` binds, `[]` taking `@!T` and `->[]` cannot be
  used on it, as `@!t` cannot.

---

[← Statements](06-statements.md) · [Contents](README.md) · [Arrays →](08-arrays.md)
