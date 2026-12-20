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
