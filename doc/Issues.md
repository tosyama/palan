# Palan Issues

Open issues and topics for future consideration.

---

## 1. Borrows Stored by a Call Are Not Followed

**Summary:** palan-sa follows a borrow to the storage it points into and rejects a use after that storage is freed or moved (v0.3.1; PalanReference.md, Borrow Lifetimes). A caller sees only a function's declaration, though, and a declaration says what a function returns (`-> a`) but not where it stores what it is given. A function keeping a borrow argument in another argument's field or in a global leaves the caller's copy unchecked:

```
type P { int64 x; };
type H { @P p; };
func keep(@!H h, @P p) { p -> h.p; }

H h;
{
    P s;
    keep(@!h, @s);
}
printf("%ld\n", h.p.x);   // s is freed; not detected
```

A C function keeping a pointer it is given (a callback's user data) is the same. A borrow stored as a dictionary's value is not followed either. What the analysis cannot decide stays a warning (`maybe_freed`): a borrow a call returns without `-> a`, a call given `@!v` of storage that can move, and `x -> d[k]`.

---

## 2. No Position-Independent Executables

**Summary:** The build manager links with `ld` directly and palan-codegen supplies `_start` and the glue to libc (see SpecAndDesign.md §3.5), producing an executable at a fixed address. A position-independent executable (PIE), which distributions build by default for address-space layout randomization, would need `ld -pie` and code that reaches libc's functions and globals through the PLT and GOT, which palan-codegen does not emit.

---

## 3. Fields and Elements Not Followed After a Borrow Is Lent or Stored

**Summary:** A field or element given away is followed by its path (v0.3.1), but not below `v` after `@!v` is given to a call, nor below `v` at all once a writable borrow of `v` is stored, since either may fill it, nor below a global. A use there of an empty field or element is not detected:

```
S s;
@!S b = @!s;
s.p ->> q;
s.p.x -> n;     // s.p is NULL; not detected
```

Without `&`, a field or element may also be empty after any call (by design: `&` guarantees it where written). An element that may be one given away (`a[j]` after `a[i] ->> v`) is a warning only, and a use later in the same statement as the give is not checked.

---

## 4. Case Mapping and Normalization

**Summary:** `std/utf8` compares and searches by bytes, so `"é"` as one code point and as `e` with a combining accent differ, and it has no conversion to upper or lower case. Both need Unicode's data (and case mapping, in part, the language of the text), as grapheme clusters (v0.2.7) do; the tables would be generated as theirs are.

---

## 5. A Borrow of a Sized Array as an Element or Pointee

**Summary:** `[2]@[3]int32`, `[+]@[3]int32` and `@@[3]int32` are compile errors, while `@[]T`, `@[+]T` and `@[""]T` can be an element or what a pointer points to. palan-sa types a row of a borrowed array (`@[2][3]T`) and a borrow held as an element (`@[2]@[3]T`) the same way, so it would copy the contents where the element should be bound again, and replace the element's own permission by the outer borrow's. Supporting it needs the two told apart in the type, and every place that takes a level of an array for owned rows to be revisited.

---

## 6. A Loop over a Dictionary's Keys Alone

**Summary:** `for` over a dictionary always takes the value, the key being its second variable, so a loop needing only the keys names a value it does not use (`for @v, k in d`; with `copy` it also copies each value). A form for the keys alone, `for k in keys(@d) { }` (also `for k in d -> keys()`), would be the range of a `for` only and allocate nothing: `k`, without `copy` or `@`, would be what the second variable is now, the dictionary's own copy valid for the iteration, and the body could not add or remove a key of `d`.

---

## 7. `&` on a Borrow

**Summary:** `&` marks an owned value that is never NULL where it can be seen (v0.3.1), but a borrow (`@T`) may always be NULL, and reading through a NULL borrow is not checked. `@&T`, a borrow that is never NULL, would use the same mark: a C function's pointers would stay `@T`, and only giving one where `@&T` is required would need a `NULL` comparison or a cast.

