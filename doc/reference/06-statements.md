# Statements

```palan
int64 x = 10;              // variable declaration
x + 1 -> x;               // assignment statement
x++;                       // the same: add 1 (x-- subtracts 1)
printf("%ld\n", x);        // expression statement: only a call can be one
return;                    // return from function (no value)
return expr;               // return with single value
(int64 a, b) = foo();      // tapple declaration (receive multiple return values)
foo() -> (a, b);           // assign multiple return values to existing variables
import "lib.pa";           // import Palan source file (see Modules)
if expr { ... }            // conditional
if expr { ... } else { ... }  // conditional with else
while expr { ... }         // loop
for copy a, i in arr { ... }  // loop over an array's elements, or a struct's
pack for copy s, i in arr { ... }  // over a uint8 array, several elements at a time
```

## Increment and Decrement

`x++;` adds 1 to `x` and `x--;` subtracts 1, as `x + 1 -> x` and `x - 1 -> x` do:

```palan
pos++;
r.count--;
a[i]++;
words["the"]++;            // the key must be there, as for a read
```

- What is stepped is anywhere `->` can store: a variable, a field, an element, or a chain of them.
  It must be an integer or a floating-point number.
- A call in it runs once: `a[next()]++` calls `next` once.
- They are statements, not expressions, and are written after their target: `a[i++]`, `f(x++)` and
  `++x` are compile errors.
- `--` is always this operator, so subtracting a negated value needs a space: `5 - -a`.

## If / If-Else Statements

An `if` statement conditionally executes a block. The condition expression must be an integer type; zero is false, non-zero is true.

```palan
if x < 0 {
    printf("negative\n");
}
```

An optional `else` branch executes when the condition is false:

```palan
if x < 0 {
    printf("negative\n");
} else {
    printf("non-negative\n");
}
```

`else if` chains are supported:

```palan
if x < 0 {
    printf("negative\n");
} else if x == 0 {
    printf("zero\n");
} else {
    printf("positive\n");
}
```

- The condition can be any expression that produces an integer value (comparison, variable, call, etc.).
- The `then` and `else` bodies are block statements and create their own scope.

## While Loops

`while cond { body }` repeats `body` as long as `cond` is non-zero.

```palan
cinclude <stdio.h>;

int64 i = 1;
while i <= 5 {
    printf("%ld\n", i);
    i + 1 -> i;
}
```

The condition is evaluated before each iteration. The loop exits when the condition is zero (false).

```palan
cinclude <stdio.h>;

func fizzbuzz(int64 n) {
    int64 i = 1;
    while i <= n {
        if i % 15 == 0 { printf("FizzBuzz\n"); }
        else if i % 3 == 0 { printf("Fizz\n"); }
        else if i % 5 == 0 { printf("Buzz\n"); }
        else { printf("%ld\n", i); }
        i + 1 -> i;
    }
}

fizzbuzz(20);
```

## For Loops

`for copy a in arr { body }` runs `body` once for each element of `arr`, in order, with `a` a
copy of the element. `for copy a, i in arr` also gives the element's index as `i`, an `int64`.

```palan
cinclude <stdio.h>;

[+]int64 v = [10, 20, 30];
int64 s = 0;
for copy a in v { s + a -> s; }
printf("%ld\n", s);                    // 60

for @!a in v { a * 2 -> a; }           // write the element itself
for copy a, i in v { printf("%ld:%ld ", i, a); }
printf("\n");                          // 0:20 1:40 2:60
```

- `arr` can be any array `len` gives the length of (see [Variable-Length
  Arrays](08-arrays.md#variable-length-arrays-t)): a fixed-size or variable-length array, a borrowed one, a
  struct's array field or a row. It is evaluated once, before the first iteration; an array
  returned by a function call is freed after the loop, as are the structs and literals given to
  that call as arguments.
- The loop variable has no type written, but one of `copy`, `@` or `@!` is required (except over a
  dictionary's keys alone; see [Dictionaries](08-arrays.md#dictionaries-t)). `copy a` is
  a copy of the element (an owned struct or array is copied deeply and freed at the end of each
  iteration). `@a` and `@!a` are the element itself, read-only and writable: `a` stands for
  `arr[i]` wherever it is written (`0 -> a`, `a.x`, `a[j]`, `a.push(1)`), so it is given to a
  function as an element is (`f(@!a)`, `len(@a)`). `copy` is not a reserved word; it can still
  name a variable or field. `in` is a reserved word, but it can still name a field.
- `i` cannot be assigned to.
- A type can be written before `i`: `for @c, int32 x in row` gives `x` as an `int32`, so it is
  passed to an `int32` parameter without a cast. It must be an integer type, and for an array of
  constant size every index must fit in it. For an array whose length is known only at run time
  it is not checked: an index too large for the type wraps as `int32(i)` would, while `a` is
  still each element in order.
- The body cannot change `arr`'s length or replace it, directly or through what contains it:
  `push`, `pop`, `resize`, `->>` into or out of it, `->` into a variable-length one, and passing
  `@!arr` are compile errors. Writing elements, changing an inner array (`m[0].push(1)` in
  `for copy r in m`) and `@arr` are fine. So is changing an element at another constant index
  (`vv[1].push(1)` in `for copy a in vv[0]`); one at a variable index may be the same element and
  is rejected. A change made through another borrow of `arr` is not detected.

A struct can be iterated over when its type defines two functions, `iter` and `next`:

```palan
cinclude <stdio.h>;

type bag { [+]int32 v; };
type bagit { @bag b; int64 pos; };     // the iterator: where the loop is
func iter(@bag b) -> bagit { bagit r; b -> r.b; return r; }
func next(@!bagit it) -> bool ok, int32 c
{
    false -> ok;
    if it.pos >= len(@it.b.v) { return; }
    it.b.v[it.pos] -> c;
    true -> ok;
    it.pos + 1 -> it.pos;
}

bag g;
g.v.push(10); g.v.push(20);
for copy c, i in g { printf("%ld:%d ", i, c); }    // 0:10 1:20
```

- `for copy c in s` calls `iter(@s)` once to get an iterator, then calls `next` with it before
  each iteration, running the body while `ok` is true. When `ok` is false the element is not used.
- `iter` is `func iter(@T s) -> I` or `func iter(@!T s) -> I`, one of the two, where `I` is a
  struct type returned by value; with `@!T`, `s` must be writable. `next` is
  `func next(@!I it) -> bool ok, E`. Another shape, or a type without them, is a compile error
  naming the shapes expected. They are found also in a module imported under an alias, since
  `for` never writes their names.
- What `next` returns decides the loop variable: an element `E` by value allows `copy` only (a
  struct is received as returned, without a copy, and freed at the end of each iteration); `@E`
  allows `copy` and `@`; `@!E` allows all three. With `@c` and `@!c`, `c` stands for the element
  itself, as for an array.
- `i` counts the iterations from 0. A type may be written for it, which is not checked to fit,
  as for an array whose length is known only at run time.
- `s` is evaluated once; a struct returned by a call is freed after the loop, as are the structs
  and literals given to that call as arguments, which what it returned may borrow. The body cannot
  change `s` itself: `->` or `->>` into or out of it, and passing `@!s` (also `s.f()` and
  `s << x`), are compile errors. Reading `s` and writing its fields are fine.

## Counting Loops

`for i < n { body }` runs `body` with `i` counting from 0 up to `n - 1`. A start can be written
after `=`, and the comparison sets the direction: `<` and `<=` count up by 1, `>` and `>=` count
down by 1, while the comparison holds.

```palan
cinclude <stdio.h>;

for i < 3 { printf("%ld ", i); }               // 0 1 2
for i = 1 <= 3 { printf("%ld ", i); }          // 1 2 3
for i = 3 > 0 { printf("%ld ", i); }           // 3 2 1
int64 n = 3;
for i = n - 1 >= 0 { printf("%ld ", i); }      // 2 1 0
for uint8 u = 254 <= 255 { printf("%u ", u); } // 254 255
printf("\n");
```

- `i` is a new variable of the loop; a name already declared outside is a compile error. It
  cannot be assigned to.
- A type can be written before `i`: `for int32 i < n`. The start and the bound are then converted
  to it as an initialization would be, so a bound of a wider type needs a cast. Without a type,
  `i` takes the type the comparison of the start and the bound computes in (see [Usual Arithmetic
  Conversions](03-types.md#usual-arithmetic-conversions-binary-operators-and-comparisons)); an integer literal takes the other side's type, so with a `uint32 n`,
  `for i < n` counts in `uint32`, and `for i = 1 <= 10` in `int64`. It must be an integer type.
- The start is evaluated first, then the bound, once each, before the first iteration; changing
  what the bound was computed from does not change the count.
- Counting down needs its start: `for i > 0` is a compile error, as starting from 0 would not run.
- `i` never steps past its last value, so a loop ends as written at its type's ends:
  `for uint32 u = n - 1 >= 0` reaches 0 and stops, and `<= 255` with a `uint8` stops at 255.
  When the comparison does not hold for the start, the body does not run.
- `continue` goes on to the next value of `i`; `break` leaves the loop.

## Pack Loops

`pack for copy s, i in arr { body }` goes over a `uint8` array several elements at a time: `s` is a
*pack* of elements next to each other, which built-in functions take as a whole with the
processor's SIMD instructions. `i` is the index in `arr` of the pack's first element.

```palan
cinclude <stdio.h>;

// The index of the first space or control character, or len(line).
func findBreak(@[:]uint8 line) -> int64 {
    pack for copy s, i in line {
        int64 n = findInRanges(s, "\x00 \x7f\x7f");
        if n < len(s) { return i + n; }
    }
    return len(line);
}
[+]uint8 text = "GET-the-first-word-of-this and the rest";
printf("%ld\n", findBreak(@text));   // 26
```

- `len(s)` is the number of elements in the pack. It depends on the processor (16 in this version),
  and is less for the last pack when the length does not divide evenly, so write `len(s)` rather
  than a number. No element past the end of the array is read, and an empty array runs no iteration.
- `findInRanges(s, ranges)` is the index in `s` of the first element in one of `ranges`, or `len(s)`
  when none is; both are `int64`. `ranges` is a constant string of 1 to 8 pairs, each the lowest and
  the highest byte of a range: `"09af"` is `0` to `9` and `a` to `f`, and `"::"` is `:` alone.
  `s -> findInRanges(ranges)` is the same call.
- `s == '\r'` compares every element with a value and gives a *mask*, described below.
- A pack is only compared and given to these built-in functions in this version: assigning, passing,
  returning or indexing `s` is a compile error. A function of your own named `findInRanges` or
  `findFirst` is still called with any other argument.
- The array is what `for` goes over (see [For Loops](#for-loops)), with the same rules on changing
  it in the body and on writing a type before `i`. Its elements must be `uint8`, and the variable
  `copy`. A `pack for` inside another is not supported in this version.
- `pack` is an ordinary name everywhere but before `for`.

A comparison of a pack gives a mask, of type `simd_mask8`: a yes or no for each element, where
comparing one element gives a `bool`.

```palan
cinclude <stdio.h>;

// The index of the end of the line, or len(text).
func findLineEnd(@[:]uint8 text) -> int64 {
    pack for copy s, i in text {
        simd_mask8 end = s == '\r' || s == '\n';
        int64 n = findFirst(end);
        if n < len(s) { return i + n; }
    }
    return len(text);
}
[+]uint8 reply = "HTTP/1.1 200 OK\r\nServer: palan\r\n";
printf("%ld\n", findLineEnd(@reply));   // 15
```

- `==`, `!=`, `<`, `<=`, `>` and `>=` take a pack and a `uint8` value, a constant or not, in either
  order.
- `&&`, `||` and `!` combine masks element by element, with the precedence they have on `bool`. Both
  sides are always computed. A mask and a `bool` cannot be combined.
- `findFirst(m)` is the index of the first element that is a yes, or `len(s)` when none is.
  `m -> findFirst()` is the same call.
- A variable holds a mask, as `simd_mask8 end = ...` or `end = ...`, and can be assigned another. It
  is declared in the body of a `pack for`, with its first value. In this version a mask is not
  passed, returned or stored elsewhere, and is not a condition: `if s == ' '` is a compile error, as
  it could mean any element or all; write `if findFirst(s == ' ') < len(s)`.
- The 8 in `simd_mask8` is the width in bits of the elements compared, not their number.
- For processors with SSE4.2 ([`--cpu`](01-command-line.md)) `findInRanges` is one instruction,
  `pcmpestri`, which takes the same time for 1 range as for 8. A search for up to 3 bytes or ranges
  is faster as comparisons, and one for more ranges as `findInRanges`.

## break / continue

`break` exits the innermost `while` or `for` loop immediately. `continue` skips the rest of the loop body and goes on to the next iteration. Both are only valid inside a loop; using them outside a loop is a compile error.

```palan
cinclude <stdio.h>;

func print_primes(int64 limit) {
    int64 n = 2;
    while n <= limit {
        int64 i = 2;
        int64 is_prime = 1;
        while i * i <= n {
            if n % i == 0 {
                0 -> is_prime;
                break
            }
            i + 1 -> i;
        }
        if is_prime == 1 { printf("%ld\n", n); }
        n + 1 -> n;
    }
}

func print_nonmult3(int64 limit) {
    int64 i = 0;
    while i < limit {
        i + 1 -> i;
        if i % 3 == 0 { continue }
        printf("%ld\n", i);
    }
}

print_primes(20);
printf("---\n");
print_nonmult3(10);
```

## Block Statements

A block `{ ... }` creates a new scope. Variables and functions declared inside are not visible after the closing brace.

```palan
int64 x = 10;
{
    int64 y = 20;      // y visible only inside this block
    printf("%ld\n", y);
}
// y is no longer visible here
printf("%ld\n", x);   // x is still visible
```

Shadowing — declaring a variable with the same name as one in an outer scope, or a Palan function with the same name and parameter types as one in an outer scope — is a compile error (functions of one name with different parameter types are [overloads](07-functions.md#overloading)). A variable (including a parameter) and a const cannot share a name either way.

Palan function definitions inside a block are block-scoped and support forward references within the same block.

Types and consts declared inside a block follow the same rules (see [Declaration order](09-structs.md#declaration-order)).

`cinclude` inside a block makes the imported C functions available only within that block. A C function brought in again is the same function.

Blocks and the statements holding them (`if`, `while`, `for`) nest up to about 3000 levels; a
deeper source fails to parse with "memory exhausted".

## Optional Semicolons

The semicolon at the end of the last statement in a block (or at top level) may be omitted. Statements ending with `}` (`if`, `while`, standalone block) never require a trailing semicolon. Other statements require a semicolon when followed by another statement.

```palan
int64 x = 5;
int64 y = x + 1     // semicolon optional here (last statement)
```

A semicolon left out between two statements on different lines is reported as `missing ';'` at
the end of the first.

```palan
cinclude <stdio.h>;
int64 i = 0;
while i < 3 {
    i + 1 -> i;
    printf("%ld\n", i)   // semicolon optional at end of block body
}
```

---

[← Expressions](05-expressions.md) · [Contents](README.md) · [Function Definitions →](07-functions.md)
