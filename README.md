# VOS Language (`.vosl`)

> **A full-spectrum programming language for VishalOS — spanning raw bare-metal assembly control up to declarative UI & web frameworks (like React, Flutter/Dart, and Next.js), with zero-copy interoperability across every major language.**

VOS Language is designed so you only need **one language** for the entire computing stack: write a 120-byte bootloader or GPU kernel with explicit CPU cache control, build reactive mobile/desktop/web UI frameworks with hot reload, and seamlessly call existing **C, C++, Rust, Python, Java, C#, Go, JavaScript, PHP, and Dart** libraries with zero memory copies.

The project's next and defining goal is interoperability: letting a single .vosl program call Java and Python libraries directly, in the same process, with no REST API, no subprocess, and no file-based data exchange. The pitch is "one line, same process" — where today's options (GraalVM, Py4J, JPype) require heavy setup or separate runtimes.

---

## Core Vision: From Silicon to Frameworks

- **Assembly-Level Power (Ring 0 / Bare Metal):** Direct raw machine-code emission (`x86_64`, `ARM64`, `RISC-V`, GPU `NVPTX`/`SPIR-V`), inline `asm volatile`, `*mmio` hardware pointers, 64-byte cache-line alignment (`@cache_align(64)`), non-temporal streaming stores (`@stream_store`), and zero-copy DMA (`@dma`, `@gpu_pinned`).
- **Build Any Framework (Ring 3 / Full-Stack):** First-class primitives (reactive state, component trees, async coroutines, compile-time macros, decorators, and GPU-accelerated rendering) to build:
  - **Declarative UI Frameworks** (Flutter / Dart / SwiftUI / React-style component trees)
  - **Web & Backend Frameworks** (Node.js / Spring / FastAPI / Next.js-style high-concurrency servers)
  - **AI / ML & Scientific Engines** (PyTorch / CUDA-style tensor graphs & SIMD compute)
  - **Game Engines & Real-Time Graphics** (Vulkan / DirectX / WebGPU-style zero-overhead pipelines)
- **Universal Multi-Language Hub:** Directly imports and runs **C, C++, Rust, Python, Java, C#, Go, JavaScript/TS, PHP, and Dart** libraries using shared off-heap memory instead of slow JSON/HTTP serialization.
- **Mixed, Expressive Syntax:** Combines the best ergonomics from **C++** (pointers, hardware control, templates), **Java** (clean OOP, interfaces, packages), **Python** (readability, lists/tuples, zero boilerplate), and **JavaScript / Dart** (arrow functions, reactive UI components, async/await).
- **Full Paradigm Freedom:** Mix **non-OOP procedural**, **full OOP** (`class`, inheritance, interfaces, polymorphism), **data-oriented** (`@soa`, SIMD), and **declarative/reactive** styles in the same project.
- **Structured & Unstructured Support:** Strict hardware-exact static types (`@packed struct`, `u1`–`u64`, fixed arrays) alongside flexible dynamic/unstructured data (`any`, JSON-like maps, dynamic lists/tuples).
- **Security & Privacy First:** Capability-based access control (`CapID`), compile-time memory region tracking (`@stack`, `@dma`, `@mmio`, `@enclave`), and `@zero_on_drop` to automatically wipe sensitive data from RAM and CPU caches.

---

## Current Development Status

The project is now in the **stage-1 bootstrap implementation**. The exact aim remains a full-spectrum VOS Language, but the features below describe what is working today rather than future target syntax:

- **Implemented in `vosc_boot`:** variables and explicit/inferred types, integer-valued enums, multi-function programs, `.vosl` function modules (`import`, `from ... import`, aliases, and module-qualified calls), parameters and trailing defaults, overload resolution, integer/double/bool/string types, arithmetic and power, absolute value, bitwise and compound operators, comparisons and logical operators, primitive casts, hosted `print()` and `input()`, string interpolation, `if`/`else`, `switch`, `while`, `do-while`, C-style and range `for`, `break`, `continue`, typed matrices (`matrix<T>`) with literals, indexing, transpose, and algebra, typed table schemas with row access, and raw x86_64 ELF64 output.
- **Implemented OOP subset:** classes, instance/static fields, constructors, destructors, instance/static methods, single class inheritance with hierarchical and multilevel chains, hybrid class/interface inheritance, multiple abstract interfaces through `implements`, interface inheritance, `override`, `super`, public/private/protected access, nested struct fields, ambiguous-overload rejection, object arrays, and array resize/destructor behavior. Multiple class inheritance and interface default methods are not supported.
- **Bootstrap collection subset:** fixed/native arrays and class-object arrays are supported, along with dynamic `list`, `tuple`, `map`, `set`, `stack`, `queue`, `circular_queue`, `vring`/`ring`, `linked_list`, and `circular_linked_list` handles. Matrices and schema-backed tables are also implemented; see the syntax specification for their syntax.
- **Future language targets:** raw pointers and hardware region pointers, `@packed` structs, foreign-language interop, exception handling, freestanding VishalOS execution, ARM64/RISC-V/WASM emitters, reactive UI primitives, and first-party frameworks are planned and not currently implemented by `vosc_boot`.

The specification and examples are therefore divided into two categories: **implemented bootstrap syntax** and **planned language syntax**. Planned syntax must not be assumed to compile until it is marked implemented.

---

## Language Features

### 1. Implemented and Planned Type System
- **Implemented bootstrap types:** `int`, `double`, `bool`, `string`, `void`, `u8`, `u16`, `u32`, `u64`, `usize`; `matrix<T>` supports typed 2D data, and `table` schemas define rows with named typed columns. Enums are integer-valued constants referenced as `Enum.Member`.
- **Implemented collections:** fixed/native arrays and class-object arrays. Object arrays support `new Counter[n]()` and `resize(n)`. Bootstrap dynamic collections also support `list`, `tuple`, `map`, `set`, `stack`, `queue`, `circular_queue`, `vring`/`ring`, `linked_list`, and `circular_linked_list` handles created with `new <collection>(...)`.
- **Planned target types:** `u1`–`u64`, `i8`–`i64`, `f16`/`f32`/`f64`, `char`, `str`, `be16`/`be32`/`be64`, and `any`.
- **Planned low-level features:** raw pointers (`*T`, `*mmio T`, `*@dma T`), `@packed`/`@soa` structs, SIMD vectors, bitfields, cache alignment, DMA/GPU memory regions, and security annotations.

### 2. One Language: From Bare Metal to Reactive UI Frameworks

The following example uses syntax currently accepted by `vosc_boot`:

```vos
class Counter {
    private var int value;

    public Counter(var int start = 0) {
        this.value = start;
    }

    public void add(var int amount = 1) {
        this.value += amount;
    }

    public int get() {
        return this.value;
    }

    ~Counter() {
        print("counter destroyed\n");
    }
}

int main() {
    var Counter counter = new Counter(3);
    counter.add(4);

    var int number = int(input("Enter a number: "));
    print("Counter: ${counter.get()}, entered: ${number}\n");

    if (counter.get() == 7) {
        return 42;
    } else {
        return 1;
    }
}
```

### 3. Framework-Building Superpowers

These features are planned target capabilities for later stages of VOS; they are not implemented by `vosc_boot`.

- **Fine-Grained Reactivity (`@state`, `@computed`, `@effect`):** Built-in signal graph updates only the exact UI nodes or data streams that change—no heavy Virtual DOM diffing overhead.
- **Compile-Time Macros & Decorators (`comptime`):** Powers `@component`, `@route("/api/users")`, `@entity`, and ORM/validation frameworks with zero runtime reflection cost.
- **Stackless Async & Concurrency:** Lightweight coroutines over `@arena` memory enable millions of concurrent HTTP/WebSocket connections or smooth 120 FPS UI animations.
- **Multi-Target Rendering:** Compiles the same UI/framework code to native **VishalOS GPU**, **Linux/Windows/macOS**, **Android/iOS**, or **WebAssembly (WASM)**.

---

## Universal Interoperability Matrix

The interoperability syntax below is a planned stage-3 design. Foreign imports are not implemented by `vosc_boot`. VOS Language will act as the **off-heap memory owner** (`@dma` / `@gpu_pinned`) and expose zero-copy views or native ABI bridges to each language:

| Language | Import Directive | Bridge Mechanism |
| :--- | :--- | :--- |
| **C / C++** | `@c_import` / `@cpp_import` | Direct native C-ABI (`extern "C"`) & header mapping |
| **Rust** | `@rust_import` | Direct `cdylib` / C-ABI zero-overhead calls |
| **Go** | `@go_import` | C-shared library (`-buildmode=c-shared`) + shared `VRing` |
| **Python** | `@py_import` | Embedded `libpython` + `PyMemoryView` / **DLPack** (0-copy tensors) |
| **Java / Kotlin** | `@java_import` | Embedded `libjvm` (JNI) + **`DirectByteBuffer`** (0-copy) |
| **C# / .NET** | `@cs_import` | NativeAOT / P/Invoke + pinned off-heap `Span<T>` |
| **JavaScript / TS** | `@js_import` | Embedded JS runtime (QuickJS/V8) + `SharedArrayBuffer` |
| **PHP** | `@php_import` | Embedded PHP SAPI / FFI extension over shared memory |
| **Dart / Flutter** | `@dart_import` | `dart:ffi` native C-ABI exports (`@export_c`) |

> Any VOS Language function marked `@export_c` compiles into a standard `.so` / `.dll` so any language above can also call VOS Language directly as a native accelerator.

---

## How VOS Language Is Built (3-Stage Bootstrap)

VOS Language avoids C++ bloat and massive LLVM dependencies by following a pure raw machine-code bootstrap:

1. **Stage 1 — `vosc_boot` (Pure C, Zero External Libraries)**
   - A minimal bootstrap compiler (`lexer.c`, `parser.c`, `sema.c`, `emit_x86_64.c`, `elf64.c`) using a single `mmap` memory arena.
   - Emits raw x86_64 opcode bytes directly into a 120-byte ELF64 header—no linker required for standalone binaries.
   - Provides the currently implemented procedural, I/O, control-flow, primitive, collection-array, and OOP subset described above.
2. **Stage 2 — Self-Hosting (`vosc.vosl`)**
   - Rewrite the compiler in VOS Language itself using `@soa` AST arrays and 64-byte cache-aligned arenas (`@cache_align(64)`).
   - Compile `vosc.vosl` with `vosc_boot` → `vosc_stage1`, then compile `vosc.vosl` with `vosc_stage1` → final `vosc`.
3. **Stage 3 — Multi-Arch, Frameworks & Interop Expansion**
   - Add native emitters (`emit_arm64.vosl`, `emit_riscv64.vosl`, `pe64.vosl` for Windows `.exe`, `wasm.vosl` for the web).
   - Add `frameworks/` (`vui` declarative UI engine, `vweb` backend framework, `vai` GPU tensor engine) and dynamic `dlopen`/`dlsym` interop bridges.

---

## Required Tools (WSL2 / Ubuntu Linux)

### Core Build Tools (Required Now)
```bash
sudo apt update && sudo apt install -y \
  build-essential \
  binutils \
  nasm \
  gdb \
  git \
  make
```
- **`build-essential`**: `gcc` and base headers to compile `vosc_boot`.
- **`binutils`**: `objdump`, `readelf`, and `nm` for inspecting raw ELF64 headers and machine-code bytes.
- **`nasm`**: Optional reference assembler for low-level opcode verification.
- **`gdb`**, **`git`**, **`make`**: Debugging, version control, and build automation.

### Optional Tools (Install Later Per Feature)
- **OS / Kernel Testing:** `qemu-system-x86`, `xorriso`
- **Python / Java Bridges:** `python3-dev`, `openjdk-21-jdk`
- **Other Language Runtimes:** `rustc`/`cargo`, `golang`, `dotnet-sdk-8.0`, `php-dev`, `nodejs`, `dart`
- **Editor:** Visual Studio Code (with **WSL**, **C/C++**, and **Hex Editor** extensions)

---

## Repository Folder Structure

```text
vos/
├── README.md
├── Makefile
├── boot/                       # Stage 1: Zero-dependency pure C bootstrap compiler
│   ├── vosl.h                  # Shared compiler types and module interfaces
│   ├── arena.c                 # Single mmap bump allocator and source loading
│   ├── lexer.c                 # Tokenizer for .vosl syntax
│   ├── parser.c                # Recursive descent + Pratt parser
│   ├── sema.c                  # Class/struct layout and declaration validation
│   ├── emit_x64.c              # x86_64 emitter and minimal ELF64 writer
│   └── main.c                  # CLI entry point (./vosc_boot input.vosl -o out)
│
├── compiler/                   # Stage 2: Self-hosted VOS Language compiler (written in .vosl)
│   ├── main.vosl
│   ├── frontend/
│   │   ├── lexer.vosl
│   │   ├── parser.vosl
│   │   └── ast.vosl             # @soa cache-aligned AST nodes
│   ├── sema/
│   │   ├── types.vosl           # Primitives, classes, generics, unstructured 'any'
│   │   ├── regions.vosl         # @stack, @dma, @mmio, @gpu_pinned safety
│   │   └── security.vosl        # CapID & @zero_on_drop verification
│   ├── backend/
│   │   ├── arch/
│   │   │   ├── x86_64.vosl      # AVX/SSE + REX/ModR/M encoder
│   │   │   ├── arm64.vosl       # Fixed 32-bit ARM64 encoder
│   │   │   └── riscv64.vosl     # Fixed 32-bit RISC-V encoder
│   │   └── format/
│   │       ├── elf64.vosl       # Linux & VishalOS binaries
│   │       ├── pe64.vosl        # Windows .exe binaries
│   │       └── wasm.vosl        # WebAssembly output for web frameworks
│   └── interop/                # Compile-time foreign import codegen
│       ├── c_cpp.vosl
│       ├── python.vosl
│       ├── java.vosl
│       ├── js_ts.vosl
│       ├── php.vosl
│       ├── csharp.vosl
│       ├── go_rust.vosl
│       └── dart.vosl
│
├── runtime/                    # Lightweight hosted runtime (omitted in --freestanding)
│   ├── mem_dma.vosl             # Page-locked @dma / @gpu_pinned allocator
│   ├── vring.vosl               # Lock-free shared-memory IPC queues
│   ├── reactive.vosl            # Signal graph for @state / @computed / @effect
│   └── bridges/                # Dynamic dlopen/dlsym runtime glue
│       ├── py_dlpack.vosl       # CPython + DLPack capsule bridge
│       ├── jvm_jni.vosl         # libjvm + DirectByteBuffer bridge
│       ├── js_bridge.vosl       # QuickJS/V8 SharedArrayBuffer bridge
│       └── php_bridge.vosl      # PHP FFI bridge
│
├── frameworks/                 # First-party frameworks built in pure VOS Language
│   ├── vui/                    # Declarative UI framework (React / Flutter / Dart style)
│   ├── vweb/                   # High-concurrency HTTP / WebSocket / API framework
│   └── vai/                    # GPU-accelerated AI & tensor compute framework
│
├── std/                        # Dual-layer standard library
│   ├── core/                   # Bare-metal safe (no OS required)
│   │   ├── math.vosl
│   │   ├── atomic.vosl
│   │   ├── collections/        # array, list, tuple, stack, queue, map, set
│   │   └── crypto.vosl          # @zero_on_drop security helpers
│   └── os/                     # Hosted OS wrappers (VishalOS, Linux, Windows)
│       ├── fs.vosl
│       ├── net.vosl
│       └── thread.vosl
│
├── tests/                      # Unit & end-to-end tests
│   ├── hello.vosl
│   ├── oop_and_structs.vosl
│   ├── hardware_cache.vosl
│   ├── ui_counter.vosl
│   └── interop_bridges.vosl
│
└── docs/
    ├── syntax_spec.md          # Frozen VOS Language grammar specification
    └── abi_and_security.md     # Calling conventions, VRing & CapID design
```

---

## Quick Start (Stage 1)

```bash
# 1. Build the zero-dependency bootstrap compiler
make boot

# 2. Compile and run your first VOS Language program
./boot/vosc_boot tests/hello.vosl -o hello_vosl
./hello_vosl

# 3. Inspect the emitted raw machine code
objdump -d hello_vosl

# 4. Build and run the complete bootstrap test suite
make test
```

---

