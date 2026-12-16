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

## 3. Filling an Array of Structs, or an Existing Array, with One Value

**Summary:** An array declared with one value of its element type starts with every element set to it (v0.3.6; Language Reference, Filling with One Value), for numbers, `bool`s and pointers. Filling an array of structs with one struct value (`[n]$Point a = {x: 0, y: 0};`) is an error in this version, as is filling an existing array (`0 -> a`), which a declaration or a field's initializer does not cover. Both were left for later, not rejected for a reason: the first needs each element copied from the value as a struct element of a literal is, the second the store to accept one value where it now takes an array or an array literal.
