# Palan Issues

Open issues and topics for future consideration.

---

## 1. A C Function Keeping a Borrow Where No Argument Shows It

**Summary:** palan-sa takes a call given `@!h` to possibly store in `h` a borrow given to the same call, and any call to possibly store one in a global (v0.3.2; PalanReference.md, Borrow Lifetimes). A C function may also keep a pointer in its own storage, a library's internal state or a handle's user data, which no argument and no global of the program shows, and give it back later, to a callback or from another call. Such a borrow is not followed, so a use of it after what it points into is freed is not detected:

```
cinclude <uv.h>;
{
    Conn c;
    uv_handle_set_data(@!handle, @c);   // the library keeps a pointer to c
}
// a callback reading uv_handle_get_data(handle) reaches freed c; not detected
```

Following it needs a C function's declaration to say what it keeps, which a C header does not.

---

## 2. Case Mapping and Normalization

**Summary:** `std/utf8` compares and searches by bytes, so `"é"` as one code point and as `e` with a combining accent differ, and it has no conversion to upper or lower case. Both need Unicode's data (and case mapping, in part, the language of the text), as grapheme clusters (v0.2.7) do; the tables would be generated as theirs are.

---

## 3. A Borrow of a Sized Array as an Element or Pointee

**Summary:** `[2]@[3]int32`, `[+]@[3]int32` and `@@[3]int32` are compile errors, while `@[]T`, `@[+]T` and `@[""]T` can be an element or what a pointer points to. palan-sa types a row of a borrowed array (`@[2][3]T`) and a borrow held as an element (`@[2]@[3]T`) the same way, so it would copy the contents where the element should be bound again, and replace the element's own permission by the outer borrow's. Supporting it needs the two told apart in the type, and every place that takes a level of an array for owned rows to be revisited.

---

## 4. What Is Given Where `@&T` Is Required Is Not Always Checked

**Summary:** A borrow given where `@&T` (a borrow that is never NULL, v0.3.2) is required must be known to hold a value, or it is a warning (`maybe_empty`). palan-sa knows this from the borrow's written type and from what the code shows, but two kinds of borrow carry neither, so one that may be NULL is given without a warning: a global's borrow used inside a function, whose written type the function does not see, and a C struct's pointer field.

```
type G { @P p; };
global G g for use;
func need(@&P p) { }
func use() { need(g.p); }   // g.p may be NULL; no warning
```

Checking them needs a global's written type carried into the functions that see it, and a C struct's pointer fields taken as `@T`.

---

## 5. A Read at an Index Known Only at Run Time Does Not See the Elements' Borrows

**Summary:** palan-sa follows a borrow stored at a constant index (`@x -> b[0]`) by that element's path. A read at an index known only at run time (`b[i]`), or a `for` over the array, reads any element, but sees only what holds for the array as a whole, so reading a borrow whose storage was freed is not detected:

```
[2]@P b; int64 i = 0;
{ P x; @x -> b[0]; }
@P q = b[i];                         // may be b[0], pointing into freed x; not detected
for copy r in @b { int64 n = r.x; }  // not detected either
```

Detecting it needs such a read to take the records of the elements below as candidates, as a store at such an index adds to them.
