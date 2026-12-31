# SIMD

A processor's SIMD instructions work on several elements of an array at once. `pack for` is a loop
whose body does so: the program says what to do with a *pack* of elements next to each other, and
does not say how many there are in one, nor which instructions to use.

A loop finds the first element that fits a condition, adds up the elements, or computes an array
from others.

## From One Element to a Pack

This function looks at one byte at a time:

```palan
func findByte(@[:]uint8 b, uint8 c) -> int64 {
    for copy x, i in b {
        if x == c { return i; }
    }
    return len(b);
}
```

This one does the same, 16 bytes at a time:

```palan
cinclude <stdio.h>;

// The index of the first c in b, or len(b).
func findByte(@[:]uint8 b, uint8 c) -> int64 {
    pack for copy s, i in b {
        int64 n = firstPos(s == c);
        if n < len(s) { return i + n; }
    }
    return len(b);
}
[+]uint8 text = "a pack for goes over several elements at a time";
printf("%ld\n", findByte(@text, 'v'));      // 17
printf("%ld\n", findByte(@text[:5], 'v'));  // 5
```

| `for` | `pack for` |
|---|---|
| `x` is an element | `s` is a pack of elements |
| `i` is its index | `i` is the index of the pack's first element |
| one iteration for each element | one for each pack, of `len(s)` elements |
| `x == c` is a `bool` | `s == c` is a *mask*, a yes or no for each element |
| `if x == c` | `firstPos(s == c) < len(s)`: is any of them a yes? |
| found at `i` | found at `i + n`, `n` being the position in the pack |

The compiler does not turn a `for` into a `pack for`: where SIMD is used is what the program says.

## Pack Loops

`pack for copy s, i in arr { body }` runs `body` for each pack of `arr`'s elements in order. `i` may
be left out.

- The elements are `uint8`, `int32`, `uint32`, `int64`, `uint64`, `flo32` or `flo64`. A pack's type is
  `simd_` and theirs, as `simd_int32`.
- `len(s)` is the number of elements in the pack. It depends on the processor and the element (16
  bytes' in this version: 16 `uint8` or 4 `int32`), and is less for the last pack when the length does not divide evenly, so write `len(s)` rather
  than a number. No element past the end of the array is read, and an empty array runs no iteration.
- `copy s` is a copy of the elements, and `@!d` the elements themselves, which an assignment writes
  (see [Writing and Several Arrays](#writing-and-several-arrays)).
- The array is what `for` goes over (see [For Loops](06-statements.md#for-loops)), with the same
  rules on changing it in the body and on writing a type before `i`. A
  [part](08-arrays.md#parts-of-arrays) of an array starts anywhere: `@b[pos:]`.
- `break`, `continue` and `return` work as in any loop.
- `pack` is an ordinary name everywhere but before `for`.

## Comparisons and Masks

A comparison of a pack gives a mask, where comparing one element gives a `bool`.

- `==`, `!=`, `<`, `<=`, `>` and `>=` take a pack and a number, a constant or not, in either order.
  The number is converted to the elements' type as an initializer is.
- They also take two packs of one type, as `s > t`, at least one of them `s` or computed from it.
- A mask's type is `simd_mask8`, `simd_mask32` or `simd_mask64`, by the width in bits of the elements
  compared, not their number: a comparison of `int32` and one of `flo32` both give a `simd_mask32`.
- `&&`, `||` and `!` combine masks element by element, with the precedence they have on `bool`. Both
  sides are always computed. A mask is combined with one of its own type, not with a `bool`.
- A variable holds a mask, as `simd_mask8 end = ...` or `end = ...`, and can be assigned another. It
  is declared in the body of a `pack for`, with its first value.
- A mask is not a condition: `if s == ' '` is a compile error, as it could mean any element or all.

| Asked of the pack | Written |
|---|---|
| Is any element a space? | `firstPos(s == ' ') < len(s)` |
| Is none? | `firstPos(s == ' ') == len(s)` |
| Are all? | `firstPos(s != ' ') == len(s)` |

## Arithmetic and Sums

`+`, `-`, `*` and `/` on packs work element by element. A sum keeps one partial sum for each element of a pack,
in a variable declared before the loop, and adds those up at the end:

```palan
cinclude <stdio.h>;

func total(@[:]int32 a) -> int64 {
    simd_int32 t = 0;
    pack for copy s in a { t + s -> t; }
    return sum(t);
}
[+]int32 a = [3, 1, 4, 1, 5, 9, 2, 6, 5, 3];
printf("%ld\n", total(@a));       // 39
printf("%ld\n", total(@a[:3]));   // 8
```

- `+` and `-` take packs of any type, `*` of `int32`, `uint32`, `flo32` and `flo64`, and `/` of
  `flo32` and `flo64`. Both sides have the same type: nothing is converted. Integers wrap, as with
  the operators on two numbers.
- A number beside a pack is every element's: `s - 1`. So is one given to a variable: `simd_int32 t = 0`.
- A pack variable is declared where any local variable is, with its first value. A variable declared
  from a pack may leave the type out: `d = s - 1`.
- `t` above has all the elements a pack can have, and `len(t)` is their number. `s`, and what is
  computed from it, `t + s` too, has `len(s)`.
- **The last pack.** Assigned to a variable like `t`, a pack replaces the elements it has, and the
  others keep their values. So `t + s - 1 -> t` subtracts nothing for elements the array does not have.
- `sum(t)` of integers is of 64 bits, an `int64` for `int32` and `int64`, and a `uint64` for
  `uint8`, `uint32` and `uint64`. `int32(sum(t))` is one of 32 bits, and is made as one. A sum of
  `flo32` or `flo64` is of that type.
- A sum of `flo32` or `flo64` made this way adds in another order than a `for` does, so its last
  digits may differ, as they may on a processor with longer packs.

**Sums that do not fit the elements' type.** The elements of `t` above are `int32`, and wrap where
the partial sums are too large. Adding up `sum(s)` in each iteration does not, and is the way to add
`uint8`, whose partial sums wrap after a few packs. It also counts, with a 1 for each yes of a mask:

```palan
cinclude <stdio.h>;

[+]uint8 a = [200, 32, 250, 32, 32, 255];
uint64 total = 0, spaces = 0;
simd_uint8 one = 1;
pack for copy s in a {
    total + sum(s) -> total;
    spaces + sum(select(s == ' ', one, 0)) -> spaces;
}
printf("%lu %lu\n", total, spaces);   // 801 3
```

## Writing and Several Arrays

`pack for @!d in a` writes to `a`: what is assigned to `d` replaces the array's elements.

```palan
cinclude <stdio.h>;

[+]int32 a = [1, 2, 3, 4, 5, 6];
pack for @!d in a { d * d -> d; }
printf("%d %d\n", a[1], a[5]);   // 4 36
pack for @!d in @!a[1:3] { 0 -> d; }
printf("%d %d %d %d\n", a[0], a[1], a[2], a[3]);   // 1 0 0 16
```

More arrays follow with commas, and the loop goes over all of them together:

```palan
cinclude <stdio.h>;

func blend(@![:]flo32 out, @[:]flo32 a, @[:]flo32 b, flo32 k) {
    pack for @!d in out, copy s in a, copy t in b { s + (t - s) * k -> d; }
}
[+]flo32 a = [0, 10, 20, 30, 40];
[+]flo32 b = [10, 10, 10, 10, 10];
[5]flo32 c;
blend(@!c, @a, @b, 0.5);
printf("%.0f %.0f %.0f\n", c[0], c[2], c[4]);   // 5 15 25
```

- Only the array's elements are written: the last pack writes `len(d)` of them. A number is written
  to each.
- The elements are read once, at the start of the iteration: a change made in it to the same
  elements under another name, as `a[i]`, is not seen in `d`.
- The arrays have one length. A debug build stops where they do not
  (`runtime error: arrays of different lengths in a pack for`); a release build goes by the first
  one's, and reads and writes outside a shorter one.
- Their elements have one width: `int32` goes with `flo32`, and not with `int64`. The index is written
  after the first variable only, `@!d, i in out, copy s in a`, and `len` is the same for all.
- An element beside another is that of a part: `copy s in @b[1:]`, whose elements are one further on
  than `b`'s.
- **Do not read what an earlier iteration writes.** Where a loop writes to `@!a[1:]` and reads
  `@a[:n - 1]`, how many elements are read before they are written depends on the size of a pack, and
  so does the result. The compiler does not find this. Reading and writing the same elements, with
  one `@!d`, is fine, and so are parts that have none in common.

### Choosing by a mask

`select(m, x, y)` is `x`'s element where the mask `m` has a yes, and `y`'s elsewhere, as an `if` with an
`else` does for one element:

```palan
cinclude <stdio.h>;

// The ASCII letters of a text in upper case.
func upper(@![:]uint8 a) {
    pack for @!d in a { select(d >= 'a' && d <= 'z', d - 32, d) -> d; }
}
[+]uint8 text = "A pack at a time";
upper(@!text);
printf("%s\n", @text);   // A PACK AT A TIME
```

`x` and `y` are packs of one type, whose elements are as wide as those compared, or one of them a
number. Both are always computed, so `select(s != 0, k / s, 0)` does divide by 0, which in `flo32`
and `flo64` gives an infinity that is then left out.

## Built-in Functions

| Function | Result |
|---|---|
| `len(s)` | the number of elements in the pack (`int64`, as the next two) |
| `firstPos(m)` | the position in the pack of the first yes in the mask `m`, or `len(s)` when there is none |
| `firstPosInRanges(s, ranges)` | the position in the pack of the first element in one of `ranges`, or `len(s)` when there is none |
| `sum(t)` | the sum of the pack's elements: `int64` or `uint64` for integers, else their type |
| `select(m, x, y)` | `x`'s elements where the mask `m` has a yes, `y`'s elsewhere |

- A position (`Pos`) counts from the pack's first element, 0 to `len(s) - 1`. The index in the array
  is `i + n`.
- `for n in allPos(m)` goes over all the yeses: see [All the Positions](#all-the-positions).
- `ranges` is a constant string of 1 to 8 pairs, each the lowest and the highest byte of a range:
  `"09af"` is `0` to `9` and `a` to `f`, and `"::"` is `:` alone.
- Each can be written as a method too: `m -> firstPos()`, `s -> firstPosInRanges(ranges)`.
- They are chosen by their first argument, so a function of your own named `firstPosInRanges`,
  `firstPos`, `sum` or `select` is still called with any other argument.

**Which to use.** A search for up to 3 bytes or ranges is faster as comparisons and `firstPos`, and
one for more ranges as `firstPosInRanges`: with SSE4.2 it is one instruction, `pcmpestri`, which takes
the same time for 1 range as for 8.

## All the Positions

`for n in allPos(m) { body }` runs `body` for each yes in the mask `m`, in order, with `n` its position
in the pack:

```palan
cinclude <stdio.h>;

func printFields(@[:]uint8 line) {
    int64 start = 0;
    pack for copy s, i in line {
        for n in allPos(s == ',') {
            printf("[%.*s]", int32(i + n - start), @line[start:i + n]);
            i + n + 1 -> start;
        }
    }
    printf("[%.*s]\n", int32(len(line) - start), @line[start:]);
}
[+]uint8 csv = "id,name,,a longer field than one pack holds,end";
printFields(@csv[:len(@csv) - 1]);   // without the NUL at the end
// [id][name][][a longer field than one pack holds][end]
```

- `n` is an `int64` from 0 to `len(s) - 1`, as what `firstPos` gives: the index in the array is
  `i + n`. It cannot be assigned to.
- Where the mask has no yes, `body` does not run.
- The mask is computed once: assigning to a variable that holds it does not change where the loop goes.
- `break` and `continue` are this loop's, not the `pack for`'s around it.
- `n` is written without `copy` or `@`, as the `k` of `for k in keys(@d)`. `allPos` is not a function:
  it names the loop's range only. It can be written `m -> allPos()` too.

## Examples

### Where a run ends

The condition says which element does *not* belong:

```palan
cinclude <stdio.h>;

// The index of the first byte that is not a digit, or len(b).
func digitsEnd(@[:]uint8 b) -> int64 {
    pack for copy s, i in b {
        int64 n = firstPos(s < '0' || s > '9');
        if n < len(s) { return i + n; }
    }
    return len(b);
}
[+]uint8 text = "31415926535897932384626 is pi";
printf("%ld\n", digitsEnd(@text));   // 23
```

### Whether all elements fit a condition

```palan
cinclude <stdio.h>;

func isAscii(@[:]uint8 b) -> bool {
    pack for copy s in b {
        if firstPos(s >= 128) < len(s) { return false; }
    }
    return true;
}
[+]uint8 a = "plain text";
[+]uint8 b = "caf\u{E9}";
printf("%d %d\n", isAscii(@a), isAscii(@b));   // 1 0
```

### Searching on from a place

`allPos` suits a loop that treats all it finds alike. Where what to look for next depends on what was
found, a search takes where to start, and goes over the part from there. What it returns is an index
in the whole array, so `pos` is added too:

```palan
cinclude <stdio.h>;

// The index of the first c from pos on, or len(b).
func findFrom(@[:]uint8 b, int64 pos, uint8 c) -> int64 {
    pack for copy s, i in @b[pos:] {
        int64 n = firstPos(s == c);
        if n < len(s) { return pos + i + n; }
    }
    return len(b);
}

func printFields(@[:]uint8 line) {
    int64 pos = 0;
    while pos <= len(line) {
        int64 end = findFrom(line, pos, ',');
        printf("[%.*s]", int32(end - pos), @line[pos:end]);
        end + 1 -> pos;
    }
    printf("\n");
}
[+]uint8 csv = "id,name,,a longer field than one pack holds,end";
printFields(@csv[:len(@csv) - 1]);   // without the NUL at the end
// [id][name][][a longer field than one pack holds][end]
```

### Many kinds of characters

A name is made of letters, digits and `_`. What ends one is five ranges, so this is a search for
`firstPosInRanges`; joining the pairs with `+` shows them one by one:

```palan
cinclude <stdio.h>;

const NotName = "\x00/" + ":@" + "[^" + "``" + "{\xff";

// The index of the first byte from pos on that is not of a name, or len(b).
func nameEnd(@[:]uint8 b, int64 pos) -> int64 {
    pack for copy s, i in @b[pos:] {
        int64 n = firstPosInRanges(s, NotName);
        if n < len(s) { return pos + i + n; }
    }
    return len(b);
}
[+]uint8 src = "total_2 = a_rather_long_variable_name + 1";
printf("%ld %ld\n", nameEnd(@src, 0), nameEnd(@src, 10));   // 7 37
```

### Two conditions on one pack

A mask kept in a variable is computed once:

```palan
cinclude <stdio.h>;

// The index of the end of the line or of the comment before it, or len(b).
func codeEnd(@[:]uint8 b) -> int64 {
    pack for copy s, i in b {
        simd_mask8 lineEnd = s == '\r' || s == '\n';
        int64 n = firstPos(lineEnd || s == '#');
        if n == len(s) { continue; }
        if firstPos(lineEnd) == n { printf("line end at "); } else { printf("comment at "); }
        return i + n;
    }
    return len(b);
}
[+]uint8 a = "x = 1  # the first\n";
[+]uint8 b = "a_longer_name = 2\n";
printf("%ld\n", codeEnd(@a));   // comment at 7
printf("%ld\n", codeEnd(@b));   // line end at 17
```

### A sum of squares

```palan
cinclude <stdio.h>;

func squares(@[:]flo32 a) -> flo32 {
    simd_flo32 t = 0;
    pack for copy s in a { t + s * s -> t; }
    return sum(t);
}
[+]flo32 a = [1, 2, 3, 4, 5, 6];
printf("%.0f\n", squares(@a));   // 91
```

### The cells around each one

A generation of Conway's Game of Life for a row: how many of the 8 cells around each are alive. The
rows are read shifted by one to each side, as parts of one length:

```palan
cinclude <stdio.h>;

// next's cells from those of row and the rows above and below it, but for the first and the last.
func life(@[:]uint8 up, @[:]uint8 row, @[:]uint8 down, @![:]uint8 next) {
    int64 e = len(row);
    simd_uint8 one = 1;
    pack for @!d in @!next[1:e - 1], copy me in @row[1:e - 1],
             copy a in @up[:e - 2],   copy b in @up[1:e - 1],   copy c in @up[2:],
             copy f in @row[:e - 2],                            copy g in @row[2:],
             copy x in @down[:e - 2], copy y in @down[1:e - 1], copy z in @down[2:] {
        n = a + b + c + f + g + x + y + z;
        select(n == 3 || (me != 0 && n == 2), one, 0) -> d;
    }
}
[3][8]uint8 g = [[0, 0, 0, 1, 0, 0, 0, 0],
                 [0, 0, 0, 1, 0, 1, 1, 0],
                 [0, 0, 0, 1, 0, 1, 1, 0]];
[8]uint8 next = 0;
life(@g[0], @g[1], @g[2], @!next);
for copy c in next { printf("%d", c); }
printf("\n");   // 00110110
```

Both `1` and `0` in the `select` would be numbers, which do not say the type of the elements, so
one of them is a pack.

### The first element out of a range

```palan
cinclude <stdio.h>;

// The index of the first element below lo or above hi, or len(a).
func firstOutside(@[:]flo64 a, flo64 lo, flo64 hi) -> int64 {
    pack for copy s, i in a {
        int64 n = firstPos(s < lo || s > hi);
        if n < len(s) { return i + n; }
    }
    return len(a);
}
[+]flo64 t = [18.5, 20.0, 21.5, 30.5, 19.0];
printf("%ld\n", firstOutside(@t, 15, 25));   // 3
```

A larger program is `samples/http-parser` in Palan's source, parsers of HTTP requests and responses
whose scans are such loops. `std/utf8` and `std/json` use them too.

## When It Is Faster

What counts is how many elements a search passes before it stops. The two `findByte` above, in a
release build on one machine (ns for a call):

| Found at | `for` | `pack for` |
|---|---|---|
| 2 | 2.8 | 2.8 |
| 16 | 18 | 3.3 |
| 256 | 242 | 15 |
| 4096 | 3709 | 229 |

Sums of a whole array, by its length:

| Elements | `int32`: `for` | `pack for` | `flo32`: `for` | `pack for` | `flo64`: `for` | `pack for` |
|---|---|---|---|---|---|---|
| 2 | 1.8 | 6.8 | 4.0 | 7.3 | 4.1 | 4.3 |
| 63 | 48 | 14 | 57 | 16 | 56 | 28 |
| 4095 | 2398 | 537 | 5666 | 1328 | 5636 | 2776 |

Those of `uint8`, with `total + sum(s) -> total`, and how many are spaces, one in six:

| Elements | Sum: `for` | `pack for` | Count: `for` | `pack for` |
|---|---|---|---|---|
| 2 | 2.1 | 6.7 | 2.5 | 8.3 |
| 63 | 48 | 9.4 | 58 | 12 |
| 4095 | 2528 | 296 | 3795 | 476 |

Every comma of 4096 bytes, by how far apart they are on average:

| One in | `for` | `allPos` |
|---|---|---|
| 3 | 10647 | 2983 |
| 8 | 9209 | 1238 |
| 32 | 5934 | 522 |
| 200 | 4077 | 557 |

Loops that write an array of 4096 elements, with `--cpu=x86-64-v2`:

| Loop | `for` | `pack for` |
|---|---|---|
| filled with a number, `int32` | 1895 | 483 |
| `s * 1.5 + 0.5`, `flo32` | 3926 | 770 |
| `s + 3 * t`, `uint32` | 3576 | 1333 |
| `upper` above | 3803 | 544 |

- Elements of 4 bytes gain about 4 times on a long array, and those of 8 about twice. Two operations
  gain less without SSE4.2 (see below): `*` of 32-bit integers about 1.4 times, and an order of
  64-bit ones nothing.
- A sum gains by the number of elements in a pack, and loses on arrays of only a few elements.
- So does a loop that writes: `upper` takes 11 ns for 1 element where the `for` takes 3.7, as long
  as it for 7 (13 ns), and 14 ns for 40 where the `for` takes 58.
- `total + sum(s) -> total` costs more in each iteration than `t + s -> t`. For `uint8` it still takes a
  ninth of the time of the `for`, but for `int32` four fifths: there it is for sums that would wrap.
- It gains most where little is found in much: the end of a long text, a character to be escaped, a
  byte that is not ASCII.
- A search that mostly stops within a few elements gains little or nothing, as the end of a run of
  equal bytes when runs are short.
- Where each element's result needs the one before it, as in a hash, a pack does not fit. Nor does it
  where the elements change places, as in a transposition, or are shifted: packs have no operation for
  either.
- A loop that does little with much memory, as `s + 3 * t` over arrays too large for the
  processor's cache, waits for the memory and may gain nothing.
- To fill several arrays of more than a few thousand elements, write a loop for each: writing to them
  in turn in one loop is slower. A `uint8` and a `flo64` array of 80000 elements took 2.2 ns an
  element filled in one `for`, 1.1 in two, and 0.6 in two `pack for`.

## Processors

[`--cpu`](01-command-line.md) chooses the instructions, and the program stays the same. `x86-64` gives
SSE2, and `x86-64-v2` SSE4.2, where `firstPosInRanges`, `*` of 32-bit integers and comparisons of 64-bit
ones are one instruction each. By default they are those of the
machine compiling, so give `--cpu=x86-64` for a program others will run.

## Not in This Version

- `*` of 64-bit integers, `/` of integers, and other operators, as `%` and `&`.
- Storing a pack or a mask in a field, passing or returning a pack, and indexing one. A pack is
  written to an array through `@!d` alone.
- Passing or returning a mask, storing one in a field, and declaring one outside a `pack for`.
- `pack for @s`: a loop that only reads the elements writes `copy s`.
- A `pack for` inside another.

---

[← Raw Syscalls](14-syscalls.md) · [Contents](README.md) · [Standard Library →](16-standard-library.md)
