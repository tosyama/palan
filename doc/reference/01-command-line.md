# Command-Line Usage

```
palan source.pa                  # compile, link and run
palan source.pa a -b             # run with the arguments "a" and "-b"
palan -o myapp source.pa         # compile & link -> ./myapp
palan --lib -o dir main.pa        # build the library main.pa is the main source of
palan --debug -o myapp source.pa # keep the run-time checks in myapp
palan --cpu=x86-64 -o myapp source.pa # myapp runs on every x86-64 machine
palan --clean                    # clean intermediate files
```

The build manager (`palan`) orchestrates the full pipeline: parse → semantic analysis → code generation → assemble → link.
The executable is position-independent (PIE).
Options go before the source file; everything after it is passed to the program (see
[Program Structure](12-modules.md#program-structure) for `args`). Without `-o`, the executable is built among
the intermediate files under `~/.palan/work/`, not in the current directory.

A build is a debug build when the program is run directly and a release build with `-o` (`--lib`
too). A run-time check that fails prints `runtime error: <what>` and aborts the program. A
release build leaves out the checks of the writer's errors (a negative array size, a part outside
its array, `pop` and `resize` of a variable-length array), so what they would stop is undefined; a failed allocation
(`out of memory`) is checked in either. A release build also expands small functions where they
are called, those of imported files and libraries too, so a debugger follows a debug build.
`--debug` and `--release` choose the mode either way. A library keeps the checks of the mode it was
built in. In either mode, a program holds only the functions and data it reaches.

`--cpu` chooses the processors the program is compiled for, by the instructions they have:

| `--cpu=` | Instructions |
|---|---|
| `native` (the default) | those of the machine compiling: the newer one below that it runs |
| `x86-64` | up to SSE2, which every x86-64 processor has |
| `x86-64-v2` | up to SSE4.2 |

A program for `x86-64-v2` may stop with an illegal instruction on a processor without SSE4.2, so give
`--cpu=x86-64` for an executable or a library that others will run. The standard library is built for
every x86-64. valgrind does not run every instruction of SSE4.2 (`firstPosInRanges` stops it), so give
it a program built with `--cpu=x86-64`.

What the compiler cannot decide about memory safety is a warning,
`<file>:<line>:<col>: warning: <message> [<kind>]`, and the build goes on (see
[Warnings and `#allow`](11-ownership.md#warnings-and-allow)). A module whose earlier result is reused is not
analyzed again, so its warnings are not shown again.

The environment variable `PALAN_WORK` names another directory for the intermediate files, in place
of `~/.palan/work/`. `--clean` removes only what `palan` put there.

---

[Contents](README.md) · [Lexical Rules →](02-lexical-rules.md)
