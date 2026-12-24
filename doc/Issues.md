# Palan Issues

Open issues and topics for future consideration.

---

## 6. A C Function Taken to Keep a Borrow It Does Not Keep

**Summary:** A call given a writable handle and a borrow may store the borrow in the handle (Language Reference, Borrow Lifetimes). A C declaration does not say which functions keep what they are given, so one that does not is taken to as well: glibc's `FILE` holds a `void *`, and `fread(@!buf, 1, n, fp)` into a local `buf` through a `FILE` parameter is `maybe_freed` when the function returns. It is silenced with `#allow(maybe_freed)` (Language Reference, Ownership Across C Functions).

A proposal considered in v0.3.8, not decided: a file I/O module in std through which a program does not call `fread` itself. Whole-file `readFile(path) -> [+]uint8`, `readText(path) -> utf8` and `writeFile(path, @[]uint8)`, and a `File` opaque type closed when released, with `read(@!File f, n)` returning an owned `[+]uint8`, an iterator over lines as `utf8iter` is, and `write(@!File f, @[]uint8 data)`; failures returned in a union as `parseJson` returns them. It is warning-free when no caller's buffer is given with the handle (data is returned owned) and `File` holds no borrow: built on file descriptors (`read`/`write`) and a buffer of its own, not on `FILE`. A library's `.pai` already marks an opaque type whose contents may hold a borrow (`opaque @`), so `File` would be taken to hold none across modules.
