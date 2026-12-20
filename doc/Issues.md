# Palan Issues

Open issues and topics for future consideration.

---

## 3. A Value Written in One Iteration Read Again from Memory in the Next

**Summary:** In bench.pa's editdist, `cur[j - 1]`, written in the previous iteration, is loaded again; gcc -O2 keeps it in a register across the iteration. Doing so needs knowing that nothing else writes the element between the store and the load (scalar replacement across iterations), which palan-codegen does not track. Measured against gcc -O2 in v0.3.7, it is one of several differences in editdist's inner loop.

---

## 4. A Jump after an If/Else at the End of a Loop

**Summary:** A loop whose body ends in an if/else takes a jump from one branch to the loop's test (bench.pa's collatz); gcc -O2 copies the test into both branches (tail duplication), so each takes one conditional jump. palan-codegen places blocks in the order the statements are written and copies none.

---

## 5. A Computation Repeated across Basic Blocks

**Summary:** palan-codegen does a computation a basic block repeats with the same operands once, but not one repeated in a later block it always reaches: in bench.pa's lz, `p + len` is computed again after the `&&` that splits the condition into blocks. Removing it needs common subexpressions found over the dominator tree, with the operands' definitions known not to change on the way.

---

## 6. A C Function Taken to Keep a Borrow It Does Not Keep

**Summary:** A call given a writable handle and a borrow may store the borrow in the handle (Language Reference, Borrow Lifetimes). A C declaration does not say which functions keep what they are given, so one that does not is taken to as well: glibc's `FILE` holds a `void *`, and `fread(@!buf, 1, n, fp)` into a local `buf` through a `FILE` parameter is `maybe_freed` when the function returns. It is silenced with `#allow(maybe_freed)` (Language Reference, Ownership Across C Functions).

A proposal considered in v0.3.8, not decided: a file I/O module in std through which a program does not call `fread` itself. Whole-file `readFile(path) -> [+]uint8`, `readText(path) -> utf8` and `writeFile(path, @[]uint8)`, and a `File` opaque type closed when released, with `read(@!File f, n)` returning an owned `[+]uint8`, an iterator over lines as `utf8iter` is, and `write(@!File f, @[]uint8 data)`; failures returned in a union as `parseJson` returns them. It is warning-free when no caller's buffer is given with the handle (data is returned owned) and `File` holds no borrow: built on file descriptors (`read`/`write`) and a buffer of its own, not on `FILE`. Across modules this needs a `.pai` to say whether an opaque type's contents may hold a borrow.
