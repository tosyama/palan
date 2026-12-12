# Raw Syscalls

A `syscall` declaration binds a Linux x86-64 syscall number to a name, callable afterward like
any other function — bypassing libc entirely:

```palan
syscall sys_write(int32 fd, @void buf, uint64 count) -> int64 = 1;

sys_write(1, "hello, syscall\n", 15u);
```

A cinclude'd macro constant works here too, since it folds to a literal before this point is
checked (see [Macro Constants](13-c-libraries.md#macro-constants)):

```palan
cinclude <sys/syscall.h>;

syscall sys_write(int32 fd, @void buf, uint64 count) -> int64 = SYS_write;
```

- Syntax: `[export] syscall name(parameters) [-> type] = number;`, where `number` must be an
  integer literal (0 to 2^32-1) — a bare literal or a cinclude'd macro constant that folds to
  one; any other expression is not allowed.
- Once declared, the name is called exactly like a normal function, including from other
  functions or across an `import`/`export` boundary (see [Modules and Program Structure](12-modules.md)).
- A block-scoped `syscall` declaration is visible only within that block, same as a nested
  `func`.
- At most 6 parameters. The return, if any, must be a single unnamed type (`-> type`); named or
  multiple return values are not allowed.
- Parameter and return types must be representable as a full 8-byte register: float types and
  the 8-bit/16-bit integer types (including `bool`) are rejected.
- The return value is the kernel's raw result in `rax`: a negative value conventionally means
  `-errno` (e.g. `-9` for `EBADF`), which the caller must interpret itself — libc's `errno`
  variable is never touched.
- `syscall` is a reserved word, so a cinclude'd `<unistd.h>`'s `syscall()` wrapper function
  cannot be called from a file that uses this feature.

---

[← C Library Integration](13-c-libraries.md) · [Contents](README.md) · [Standard Library →](15-standard-library.md)
