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

## 2. Case Mapping and Normalization

**Summary:** `std/utf8` compares and searches by bytes, so `"é"` as one code point and as `e` with a combining accent differ, and it has no conversion to upper or lower case. Both need Unicode's data (and case mapping, in part, the language of the text), as grapheme clusters (v0.2.7) do; the tables would be generated as theirs are.

---

## 3. A Borrow of a Sized Array as an Element or Pointee

**Summary:** `[2]@[3]int32`, `[+]@[3]int32` and `@@[3]int32` are compile errors, while `@[]T`, `@[+]T` and `@[""]T` can be an element or what a pointer points to. palan-sa types a row of a borrowed array (`@[2][3]T`) and a borrow held as an element (`@[2]@[3]T`) the same way, so it would copy the contents where the element should be bound again, and replace the element's own permission by the outer borrow's. Supporting it needs the two told apart in the type, and every place that takes a level of an array for owned rows to be revisited.
