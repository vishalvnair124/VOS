# VOS Developer Guide

This guide explains the compiler that exists today, how to build and inspect it, and how the project is expected to grow. It separates implemented behavior from the longer-term language design.

Last updated: 2026-12-23

## 1. Where the Project Is Now

**You have built the first working compiler for VOS.** It is a C program (`boot/vosc_boot`) that reads `.vosl` source, parses the implemented language subset, emits x86-64 machine code, and writes a Linux executable. The compiler source has now been split into modules, and `make test` passes.

**Your current goal is to finish and stabilize this Stage 1 compiler.** Stage 1 is not the whole VOS vision: it is the small, reliable compiler that proves the core language and provides a foundation for a VOS-written compiler later.

| Status | What it means |
|---|---|
| Done | A C bootstrap compiler, lexer/parser, declaration/layout checks, x86-64 code generation, ELF output, modular source files, and an integration test suite exist. |
| Now | Make the Stage 1 feature list precise, close correctness/documentation gaps, and verify the supported subset consistently. |
| Later | Write a compiler in VOS itself (Stage 2), then expand targets and runtime/framework capabilities. |

The module split is an architecture cleanup, not a new language feature. The compiler currently targets hosted Linux x86-64; it does not yet produce VishalOS kernel images.

## 2. Stage 1: Scope and Completion Checklist

### What Stage 1 supports today

The current implemented subset includes:

- Variables, primitive types, functions, parameters, defaults, and overloads.
- Arithmetic, power, comparisons, boolean and bitwise operators, casts, and string interpolation.
- `print`, `input`, conditionals, switch, loops, `break`, and `continue`.
- Classes, fields, constructors/destructors, methods, single class inheritance (including hierarchical and multilevel chains), hybrid class/interface inheritance, multiple abstract interfaces, access modifiers, and `super`.
- Fixed/native arrays and class-object arrays, including resize and destructor behavior.
- Linux x86-64 machine-code and ELF64 output.

The README has the fuller feature summary. The test suite verifies many supported cases, but passing tests do not by themselves prove every syntax edge case is covered.

#### Stage 1 Keyword Support

The keyword set below is split by actual Stage 1 behavior. A keyword marked **recognized/stub** is
accepted or consumed by the lexer/parser, but its full language behavior is not implemented.

| Status | Keywords |
|---|---|
| Implemented | `var`, `const`, `static`, `void`, `int`, `double`, `string`, `bool`, `u8`, `u16`, `u32`, `u64`, `usize` |
| Implemented | `return`, `print`, `input` |
| Implemented | `if`, `else`, `switch`, `case`, `default`, `while`, `do`, `for`, `in`, `break`, `continue` |
| Implemented | `class`, `interface`, `implements`, `struct`, `enum`, `public`, `private`, `protected`, `override`, `this`, `extends`, `super`, `new` |
| Implemented | `true`, `false`, `null`, `xor` |
| Recognized/stub only | `try`, `catch`, `finally`, `throw`, `throws`, `import`, `from`, `as` |

Identifier names do not need to be declared in the lexer keyword table unless they are reserved
words above. Module import/export, foreign interop, decorators, exception handling, and other
advanced constructs may therefore appear in the lexer or be skipped by parser stubs, but they
must not be considered implemented unless they are documented and tested under `make test`.

#### Stage 1 Operator Support

| Category | Operators | Stage 1 behavior |
|---|---|---|
| Arithmetic | `+`, `-`, `*`, `/`, `%` | Implemented; also usable in expressions and print interpolation |
| Power | `^` | Implemented as right-associative exponentiation |
| Absolute value | `\|x\|` | Implemented with matching `\|` delimiters |
| Unary | `-`, `!`, `~` | Implemented: negative, logical NOT, and bitwise NOT |
| Comparisons | `<`, `<=`, `>`, `>=`, `==`, `!=` | Implemented |
| Bitwise | `&`, `\|`, `xor`, `<<`, `>>`, `~` | Implemented as binary bitwise operations where stated; `&=` and `\|=` are compound assignments |
| Logical | `&&`, `\|\|` | Implemented |
| Assignment | `=`, `+=`, `-=`, `*=`, `/=`, `%=` | Implemented for assignable variables and supported object/array fields |
| Bitwise compound assignment | `&=`, `\|=`, `<<=`, `>>=` | Implemented |
| Postfix | `++`, `--` | Implemented for variables and supported member targets |
| Grouping/member/index | `( )`, `[ ]`, `.`, `..` | Implemented where used by expressions, arrays, member access, and range `for` |
| Input/cast syntax | `input(...)`, `int(...)`, `double(...)`, `string(...)`, `bool(...)`, `u8(...)`, `u16(...)`, `u32(...)`, `u64(...)`, `usize(...)` | Implemented primitive input/cast syntax |

Operator precedence from highest to lowest is: grouping, absolute-value and postfix operations;
power; unary; multiplicative; additive; shifts; comparisons; equality; bitwise AND; bitwise XOR;
bitwise OR; logical AND; logical OR; assignment. Assignment is right-associative. See
`docs/syntax_spec.md` for syntax examples and conversion behavior.

The lexer also recognizes separators and low-level/punctuation tokens such as `;`, `,`, `:`,
`{}`, `@`, and `*`/`&` in declarations or expressions. Raw pointer, address-of/dereference,
`@` decorator, and `..` notation beyond range loops are planned or otherwise not guaranteed by
the Stage 1 feature set.

### What remains before calling Stage 1 complete

These are recommended closure tasks for the Stage 1 scope—not a claim that each is an already-promised language feature:

1. **Freeze the Stage 1 feature list.** Mark every syntax item as supported, unsupported, or planned. Keep `README.md`, `docs/syntax_spec.md`, and tests consistent.
2. **Close behavior gaps in the supported list.** For each advertised feature, add or confirm a positive test and the important invalid-input cases. Fix mismatches between the documented behavior and actual compiler behavior.
3. **Make unsupported syntax explicit.** Features outside Stage 1 should produce a clear diagnostic rather than being silently ignored or appearing to compile successfully.
4. **Verify a clean build and full test run.** From WSL/Linux, run `make clean` followed by `make test`; confirm generated programs run as Linux x86-64 executables.
5. **Record the Stage 1 boundary.** State what the compiler can compile, its Linux x86-64 target, and what is deliberately deferred. Once these criteria pass, call Stage 1 complete and begin the Stage 2 compiler as a separate milestone.

`--freestanding` is listed as a future target in the current project documentation, so it is **not required to finish Stage 1 under the current scope**. If you want freestanding VishalOS output to be part of Stage 1, add it to the Stage 1 checklist explicitly and expand the tests accordingly.

### Stage 1 exit condition

Stage 1 is complete when the supported subset is documented accurately, supported cases and diagnostics are covered by tests, unsupported syntax fails clearly, and a clean `make test` succeeds on the declared Linux x86-64 environment. It does **not** require the compiler to be written in VOS.

## 3. Stage 2 and Later Roadmap

### Stage 2 — planned self-hosted compiler

The goal is to rewrite the compiler in VOS itself. The planned compiler sources are not present yet; there is currently no `compiler/` directory and the C bootstrap does not compile a self-hosted VOS compiler.

The intended bootstrap sequence is:

1. Implement enough VOS syntax and runtime/compiler support to express the compiler.
2. Write the compiler in `.vosl` (planned frontend, semantic analysis, and backend modules).
3. Use `vosc_boot` to compile that source into a first VOS-written compiler, often called `vosc_stage1`.
4. Use `vosc_stage1` to compile the same compiler source again, producing the next self-hosted compiler.
5. Run the same tests with each compiler and compare behavior to ensure the bootstrap has not changed language semantics.

This is a roadmap, not a feature claim. Imports/modules and other features required by the planned compiler are not currently implemented by `vosc_boot`.

### Later targets — planned

After the bootstrap and self-hosting work, the broader plan includes freestanding VishalOS execution, ARM64/RISC-V/WASM or other target backends, foreign-language interop, richer collections, runtime support, and UI/web/AI frameworks. These are design goals, not current compiler capabilities.

## 4. Current Source Layout

| File or directory | Purpose |
|---|---|
| `boot/main.c` | CLI entry point; coordinates compilation and selects the output path. |
| `boot/vosl.h` | Shared tokens, AST/program structures, code buffer, and interfaces used across compiler modules. |
| `boot/arena.c` | `mmap`-backed arena allocation and source-file loading. |
| `boot/lexer.c` | Converts source characters into tokens. |
| `boot/parser.c` | Parses tokens into expressions, statements, functions, classes, and structs. |
| `boot/sema.c` | Resolves declarations/inheritance and calculates class/struct field layouts. |
| `boot/emit_x64.c` | Performs some expression/access/overload checks, emits x86-64 instructions, and writes ELF64 output. |
| `tests/` | Valid programs and programs expected to be rejected by the compiler. |
| `docs/syntax_spec.md` | Syntax reference; keep its implementation status aligned with the compiler. |
| `README.md` | Project overview, feature summary, setup, and long-term vision. |
| `Makefile` | Build, test, and clean targets. |

The `compiler/`, `runtime/`, `frameworks/`, and `std/` folders shown in the README's future architecture are not in the current repository.

## 5. Stage 1 Architecture: What Happens to a Program

```text
source.vosl
    |
    v
main.c -> arena.c -> lexer.c -> parser.c -> sema.c
                                      |
                                      v
                              emit_x64.c -> ELF64 file
```

In more detail:

1. **CLI (`main.c`)** reads the input path and optional `-o` output path. It creates the arena and calls the compiler stages.
2. **Source storage (`arena.c`)** maps a region of memory and reads the whole source into it. Tokens and AST nodes also use this arena, so the compiler can discard them together when the process exits.
3. **Lexing (`lexer.c`)** scans the source and returns tokens such as identifiers, keywords, literals, and operators. Each token retains its source text/line information for parsing and diagnostics.
4. **Parsing (`parser.c`)** consumes tokens and builds the in-memory `Program`: functions, classes, structs, statements, and expressions. Expression parsing uses precedence levels so, for example, multiplication binds more tightly than addition.
5. **Declaration resolution (`sema.c`)** connects class base names, calculates field offsets/sizes, and checks declaration relationships such as invalid inheritance and duplicate signatures.
6. **Code generation (`emit_x64.c`)** walks the program, emits machine-code bytes into `CodeBuf`, and patches jumps and calls once their target locations are known. It also handles the current expression typing, access checks, overload selection, object/array operations, and hosted I/O code.
7. **Executable writing (`emit_x64.c`)** places the machine code after a minimal ELF64 header, writes the output file, and marks it executable. The generated program uses Linux system calls; it is not a VishalOS boot image.
8. **Execution/testing** runs the generated Linux x86-64 program. The Makefile checks expected stdout and exit codes, and verifies that invalid programs fail with expected diagnostics.

### Important separation boundary

The compiler is split by responsibility, but semantic analysis is not fully isolated yet. Declaration layout and inheritance checks are in `sema.c`; expression typing, member-access checks, and overload resolution still live alongside code generation in `emit_x64.c`. Moving those checks into a distinct semantic pass is a possible future refactor.

## 6. Important Functions

- **Memory and input — `arena_init`, `arena_alloc`, `read_file` (`arena.c`)**: initialize the compiler arena, allocate compiler data, and load source text.
- **Lexer — `lex_next`, `tok_eq` (`lexer.c`)**: advance through source tokens and compare token text.
- **Parser — `parse_program` (`parser.c`)**: top-level entry point. Helpers such as `parse_expr`, `parse_stmt`, `parse_class`, and `parse_struct_decl` handle language constructs.
- **Semantic resolution — `resolve_program` (`sema.c`)**: resolve class relationships and run declaration/layout checks. `layout_class` and `layout_struct` calculate field positions and sizes.
- **Emitter — `compile_program` (`emit_x64.c`)**: compile the full program. `emit_expr` and `emit_stmt` generate code for expression and statement nodes; `expr_type` and overload/access helpers support checks during emission.
- **ELF output — `write_elf64` (`emit_x64.c`)**: write the emitted bytes into a Linux x86-64 executable.
- **Orchestration — `main` (`main.c`)**: invoke the stages in order.

## 7. What `make boot` Does

`make boot` is a Makefile target, not a VOS-language command. It asks GCC to compile the six C source files (`main.c`, `arena.c`, `lexer.c`, `parser.c`, `sema.c`, and `emit_x64.c`) using the configured C11, optimization, and warning flags, then links them into one native executable:

```text
boot/vosc_boot
```

The header `boot/vosl.h` is included by those C files; it is not compiled as a separate source file. Run `make boot` after changing compiler C code. The resulting `vosc_boot` is the compiler program; it is not one of the generated `.vosl` programs.

## 8. Build and Run

Use WSL/Linux with GCC and Make:

```sh
# Build the C bootstrap compiler
make boot

# Compile a VOS example into a native Linux executable
./boot/vosc_boot tests/hello.vosl -o hello

# Run the generated executable
./hello

# Build the compiler and run the complete integration suite
make test
```

`make test` first builds `boot/vosc_boot`, then compiles test programs and verifies their output/exit codes. It also checks programs that should be rejected. Use `make clean` to remove the compiler binary and generated test executables; it does not remove source files.

## 9. Useful Commands for Exploring the Project

Run these from the repository root in WSL/Linux:

| Command | What it helps you inspect |
|---|---|
| `pwd` | Confirm the current directory. |
| `find boot tests docs -maxdepth 2 -type f` | List implementation, test, and documentation files. |
| `rg "parse_program" boot` | Find a symbol and its callers/definitions. Replace the search text with a function or feature name. |
| `sed -n '1,180p' boot/vosl.h` | Read a particular line range from a file. |
| `make -n boot` | Show the build command without running it. |
| `make boot` | Build the bootstrap compiler. |
| `make test` | Run the compiler integration tests. |
| `readelf -h hello` | Inspect the generated executable's ELF header. |
| `objdump -d hello` | Disassemble generated machine code. |
| `git status --short` | See modified, added, or untracked project files. |
| `git log --oneline -10` | Review recent committed milestones. |
| `git diff` | Inspect changes not yet committed. |

`readelf` and `objdump` come from the Linux `binutils` package. If a command is unavailable, install the matching WSL/Linux development tools rather than changing the compiler source to work around it.

## 10. Recording the Next Step

Add a milestone to the history below when a meaningful step is complete. Keep it factual, note whether it is committed, and distinguish implemented behavior from planned work.

Suggested entry format:

```text
YYYY-MM-DD — <milestone>
Files: <created/changed files>
Reason: <problem or goal>
Result: <behavior or architecture change>
Validation: <commands/tests run>
```

## 11. Development History

| Date | Milestone | What changed and why |
|---|---|---|
| 2026-12-19 | Stage 1 bootstrap and tests (`fbf0db6`) | Added the first C bootstrap compiler, syntax notes, and runnable/negative `.vos` tests. The compiler initially lived in `boot/main.c`, keeping the first implementation easy to build. |
| 2026-12-20 | Language extension rename (`cedf1db`) | Renamed source examples and related references from `.vos` to `.vosl`, establishing the current source-file extension. |
| 2026-12-20 | Documentation revision (`163cb08`) | Updated the README to explain the language vision and distinguish implemented features from planned targets. |
| 2026-12-20 | Test suite verification (`c83b5a6`) | Verified the existing compiler and language test suite against the current Stage 1 implementation. |
| 2026-12-21 | Bootstrapped x64 compiler (`d736aee`) | Split the bootstrap implementation into `arena.c`, `lexer.c`, `parser.c`, `sema.c`, `emit_x64.c`, and `vosc_boot` CLI code. Added the shared `vosl.h` interface and updated the build and developer documentation. |
| 2026-12-21 | Compiler benchmark follow-up (`b16403f`) | Updated the compiler benchmark fixture and its build integration without changing the language syntax. |
| 2026-12-22 | Static feature support (`d73e0c5`) | Added static fields and static methods, including a negative test that rejects instance access to static fields. |
| 2026-12-23 | Developer documentation update (`1476a61`) | Expanded the developer guide with build, debugging, testing, and milestone-recording guidance. |
| 2026-12-24 | Inheritance and interface expansion (`44c412a`) | Added hierarchical and multilevel inheritance coverage, interface inheritance and implementation checks, and related negative tests. |
| 2026-12-25 | Regression-test expansion (`7af863b`) | Reworked and expanded hierarchical-inheritance and interface tests so they remained readable and covered missing implementations. |
| 2026-12-26 | Dynamic collection support (`90d7bbc`) | Added bootstrap dynamic `list`, `tuple`, `map`, `set`, `stack`, `queue`, `ring`, and linked-list collections, with constructor, index, and method tests. |
| 2026-12-27 | Enum support (`297209f`) | Added integer-valued enum declarations and `Enum.Member` references, plus unknown-member rejection coverage. |
| 2026-12-28 | `.vosl` module imports (`e231922`) | Implemented module-qualified calls and selected top-level function imports with aliases. Added missing-symbol and unimported-symbol rejection tests. |
| 2026-12-29 | Matrices and tables (`748040b`) | Implemented typed two-dimensional matrices and table schemas with rows and named typed columns, plus matrix/table examples and build integration. |
| 2026-12-30 | Project direction update (`f929144`) | Updated the README to clarify the intended full-spectrum language direction and the scope of the Stage 1 bootstrap. |
| 2026-12-31 | Stage 1 type-safety and bug fixes (`61b1693`) | Expanded compile-time type and boundary checks, division-by-zero runtime diagnostics, and negative-regression coverage. Appended the implementation conformance addendum to the syntax and developer documentation. |

For future milestones, use the actual commit date/hash when committed. For work not yet committed, label it as a working change and do not imply it is in repository history.

## 12. Stage 1 Language Conformance Addendum (2026-12-31)

The syntax reference now has an implementation addendum documenting the current Stage 1
language rather than the full long-term design. It is appended intentionally: earlier material
is retained, while the new addendum clarifies examples and status that have changed or were
previously described too broadly.

### Current keyword and syntax clarifications

- `table` is a reserved word and table schemas are implemented. Block comments, hexadecimal
  and binary integer literals, booleans, `null`, enums, matrices, and native `.vosl` function
  imports are also implemented.
- `import`, `from`, and `as` are not stubs for local `.vosl` modules. They support module
  aliases and selected top-level function imports. Foreign package imports (`py`, `java`,
  `c`, and others) and type/class imports are not implemented.
- `const` is lexed and parsed as a variable declaration but does not enforce immutability.
  `try`, `catch`, `finally`, `throw`, and `throws` are reserved words without functional
  exception handling. `@packed` and `@ffi` are not implemented decorators.
- `matrix<T>` is the only supported generic type syntax. Collections such as `list`, `map`,
  `set`, `stack`, and `queue` are dynamic untyped handles; generic collection declarations
  and the one-dimensional, tuple, map, and set literals shown in earlier examples are not
  accepted Stage 1 syntax.
- Object arrays are created with `new ClassName[length]()` and support indexing/resizing.
  They cannot be copied, reassigned, or passed as function arguments. Instance-field
  initializers are rejected and should be replaced with constructor assignments.
- Type mismatches at the principal value boundaries are diagnosed at compile time. Numeric
  integer literals must fit their declared target; integer variables of different types need
  explicit casts. Scalar double arithmetic, comparisons, and printing are unsupported, while
  typed `matrix<double>` operations are supported.
- Division and modulo by zero in `/`, `%`, `/=`, and `%=` report a runtime error to standard
  error and exit with status 1.

The exact reserved-word inventory, declaration examples, and unsupported-feature list are in
the appended Stage 1 implementation addendum of `docs/syntax_spec.md`. Treat that addendum as
the current conformance reference when older design examples conflict with the compiler.

### Type-safety milestone

The Stage 1 compiler now rejects incompatible initializers, assignments, arguments, defaults,
returns, static field initializers, table values, and invalid operator/condition types. It
also rejects unknown or invalid local types, incompatible integer widths/ranges, mismatched
matrix element types, array reassignment, unsupported scalar double arithmetic, and
unsupported instance-field initializers. Matching regression cases are in `tests/`; run
`make test` from the WSL/Linux repository root to validate compiler behavior.

This documentation and type-safety work was committed in `61b1693`; subsequent history entries
should use the actual commit hash and date.
