# Palan Issues

Open issues and topics for future consideration.

---

## 1. A C Function Keeping a Borrow Where No Argument Shows It

**Summary:** palan-sa takes a call given `@!h` to possibly store in `h` a borrow given to the same call, and any call to possibly store one in a global (v0.3.2; Language Reference, Borrow Lifetimes). A C function may also keep a pointer in its own storage, a library's internal state or a handle's user data, which no argument and no global of the program shows, and give it back later, to a callback or from another call. Such a borrow is not followed, so a use of it after what it points into is freed is not detected:

```
cinclude <uv.h>;
{
    Conn c;
    uv_handle_set_data(@!handle, @c);   // the library keeps a pointer to c
}
// a callback reading uv_handle_get_data(handle) reaches freed c; not detected
```

Following it needs a C function's declaration to say what it keeps, which a C header does not. It is not checked in any mode, `#strict` included (v0.3.3); the Language Reference's Ownership Across C Functions states how to give C what it keeps.

---

## 2. A Borrow of a Sized Array as an Element or Pointee

**Summary:** `[2]@[3]int32`, `[+]@[3]int32` and `@@[3]int32` are compile errors, while `@[]T`, `@[+]T` and `@[""]T` can be an element or what a pointer points to. palan-sa types a row of a borrowed array (`@[2][3]T`) and a borrow held as an element (`@[2]@[3]T`) the same way, so it would copy the contents where the element should be bound again, and replace the element's own permission by the outer borrow's. Supporting it needs the two told apart in the type, and every place that takes a level of an array for owned rows to be revisited.

---

## 3. A Value Written in One Iteration Read Again from Memory in the Next

**Summary:** In bench.pa's editdist, `cur[j - 1]`, written in the previous iteration, is loaded again; gcc -O2 keeps it in a register across the iteration. Doing so needs knowing that nothing else writes the element between the store and the load (scalar replacement across iterations), which palan-codegen does not track. Measured against gcc -O2 in v0.3.7, it is one of several differences in editdist's inner loop.

---

## 4. A Jump after an If/Else at the End of a Loop

**Summary:** A loop whose body ends in an if/else takes a jump from one branch to the loop's test (bench.pa's collatz); gcc -O2 copies the test into both branches (tail duplication), so each takes one conditional jump. palan-codegen places blocks in the order the statements are written and copies none.

---

## 5. A Computation Repeated across Basic Blocks

**Summary:** palan-codegen does a computation a basic block repeats with the same operands once, but not one repeated in a later block it always reaches: in bench.pa's lz, `p + len` is computed again after the `&&` that splits the condition into blocks. Removing it needs common subexpressions found over the dominator tree, with the operands' definitions known not to change on the way.
