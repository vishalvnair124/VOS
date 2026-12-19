# VOS Language (`.vos`)

> **A full-spectrum programming language for VishalOS — spanning raw bare-metal assembly control up to declarative UI & web frameworks (like React, Flutter/Dart, and Next.js), with zero-copy interoperability across every major language.**

VOS Language is designed so you only need **one language** for the entire computing stack: write a 120-byte bootloader or GPU kernel with explicit CPU cache control, build reactive mobile/desktop/web UI frameworks with hot reload, and seamlessly call existing **C, C++, Rust, Python, Java, C#, Go, JavaScript, PHP, and Dart** libraries with zero memory copies.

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

## Language Features

### 1. Complete Type System & Data Structures
- **Primitives & Hardware Types:** `u1`–`u64`, `i8`–`i64`, `f16`/`f32`/`f64`, `bool`, `char`, `str`, `usize`, `be16`/`be32`/`be64`, `any` (unstructured).
- **Low-Level Memory & SIMD:** Raw pointers (`*T`, `*mmio T`, `*@dma T`), non-aliasing pointers by default, `vec4<f32>`/`vec8<f32>`/`vec16<u8>` SIMD vectors, bitfields, `@packed` structs, and `@cache_align(64)`.
- **Built-In Collections:**
  - Fixed & Dynamic **Arrays / Lists** (`Array<T, N>`, `list<T>`)
  - **Tuples** (`(i32, str, f32)`)
  - **Stacks, Queues & Ring Buffers** (`stack<T>`, `queue<T>`, `VRing<T>`)
  - **Hash Maps / Dictionaries & Sets** (`map<K, V>`, `set<T>`)
  - **Structs (`struct`), Struct-of-Arrays (`@soa`), Unions, Enums, and Classes (`class`)**

### 2. One Language: From Bare Metal to Reactive UI Frameworks

```vos
// ── Universal Imports (Zero Rewriting) ─────────────────────────
@c_import("zlib.h", link = "z")
@py_import("torch") as torch
@java_import("com.vishal.Analytics")
@js_import("./ui/formatter.js")
@php_import("./api/legacy_auth.php")

// ── Security & Privacy ─────────────────────────────────────────
@zero_on_drop
struct SecretKey {
    bytes: [32]u8
}

// ── Assembly / Hardware Level (Bare Metal & GPU) ───────────────
@cache_align(64)
fn dispatch_tensor(buf: *@gpu_pinned f32, doorbell: *mmio u64, count: usize) -> void {
    @prefetch(buf, level = .L1, mode = .Read)
    let t = torch.from_dlpack(@to_dlpack(buf, [count]))   // Python (0-copy)
    Analytics.process(jvm.direct_buffer(buf, count * 4))  // Java (0-copy)
    *doorbell = @phys_addr(buf)                           // Direct GPU doorbell
}

// ── OOP Class (Java / C++ / Dart Style) ────────────────────────
class SensorNode {
    private id: u32
    public readings: list<f32> = []
    public meta: (str, bool) = ("active", true)

    fn new(id: u32) {
        this.id = id
    }

    fn scale = (factor: f32) -> list<f32> => {
        return this.readings.map((x) => x * factor)
    }
}

// ── Declarative UI Component (React / Flutter / Dart Style) ────
@component
fn CounterApp() -> Widget {
    let count = @state(0)

    return Column(padding = 16, gap = 12) {
        Text("VishalOS Counter: ${count.value}", size = 24, weight = .Bold)
        Row(gap = 8) {
            Button(label = "+", on_click = () => count.value += 1)
            Button(label = "Reset", on_click = () => count.value = 0)
        }
    }
}
```

### 3. Framework-Building Superpowers
- **Fine-Grained Reactivity (`@state`, `@computed`, `@effect`):** Built-in signal graph updates only the exact UI nodes or data streams that change—no heavy Virtual DOM diffing overhead.
- **Compile-Time Macros & Decorators (`comptime`):** Powers `@component`, `@route("/api/users")`, `@entity`, and ORM/validation frameworks with zero runtime reflection cost.
- **Stackless Async & Concurrency:** Lightweight coroutines over `@arena` memory enable millions of concurrent HTTP/WebSocket connections or smooth 120 FPS UI animations.
- **Multi-Target Rendering:** Compiles the same UI/framework code to native **VishalOS GPU**, **Linux/Windows/macOS**, **Android/iOS**, or **WebAssembly (WASM)**.

---

## Universal Interoperability Matrix

VOS Language acts as the **off-heap memory owner** (`@dma` / `@gpu_pinned`) and exposes zero-copy views or native ABI bridges to each language:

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
2. **Stage 2 — Self-Hosting (`vosc.vos`)**
   - Rewrite the compiler in VOS Language itself using `@soa` AST arrays and 64-byte cache-aligned arenas (`@cache_align(64)`).
   - Compile `vosc.vos` with `vosc_boot` → `vosc_stage1`, then compile `vosc.vos` with `vosc_stage1` → final `vosc`.
3. **Stage 3 — Multi-Arch, Frameworks & Interop Expansion**
   - Add native emitters (`emit_arm64.vos`, `emit_riscv64.vos`, `pe64.vos` for Windows `.exe`, `wasm.vos` for the web).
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
│   ├── arena.c                 # Single mmap bump allocator
│   ├── lexer.c                 # Tokenizer for .vos syntax
│   ├── parser.c                # Recursive descent + Pratt parser
│   ├── sema.c                  # Type checker, struct layout & memory regions
│   ├── emit_x86_64.c           # Raw x86_64 machine-code byte emitter
│   ├── elf64.c                 # Minimal ELF64 executable writer
│   └── main.c                  # CLI entry point (./vosc_boot input.vos -o out)
│
├── compiler/                   # Stage 2: Self-hosted VOS Language compiler (written in .vos)
│   ├── main.vos
│   ├── frontend/
│   │   ├── lexer.vos
│   │   ├── parser.vos
│   │   └── ast.vos             # @soa cache-aligned AST nodes
│   ├── sema/
│   │   ├── types.vos           # Primitives, classes, generics, unstructured 'any'
│   │   ├── regions.vos         # @stack, @dma, @mmio, @gpu_pinned safety
│   │   └── security.vos        # CapID & @zero_on_drop verification
│   ├── backend/
│   │   ├── arch/
│   │   │   ├── x86_64.vos      # AVX/SSE + REX/ModR/M encoder
│   │   │   ├── arm64.vos       # Fixed 32-bit ARM64 encoder
│   │   │   └── riscv64.vos     # Fixed 32-bit RISC-V encoder
│   │   └── format/
│   │       ├── elf64.vos       # Linux & VishalOS binaries
│   │       ├── pe64.vos        # Windows .exe binaries
│   │       └── wasm.vos        # WebAssembly output for web frameworks
│   └── interop/                # Compile-time foreign import codegen
│       ├── c_cpp.vos
│       ├── python.vos
│       ├── java.vos
│       ├── js_ts.vos
│       ├── php.vos
│       ├── csharp.vos
│       ├── go_rust.vos
│       └── dart.vos
│
├── runtime/                    # Lightweight hosted runtime (omitted in --freestanding)
│   ├── mem_dma.vos             # Page-locked @dma / @gpu_pinned allocator
│   ├── vring.vos               # Lock-free shared-memory IPC queues
│   ├── reactive.vos            # Signal graph for @state / @computed / @effect
│   └── bridges/                # Dynamic dlopen/dlsym runtime glue
│       ├── py_dlpack.vos       # CPython + DLPack capsule bridge
│       ├── jvm_jni.vos         # libjvm + DirectByteBuffer bridge
│       ├── js_bridge.vos       # QuickJS/V8 SharedArrayBuffer bridge
│       └── php_bridge.vos      # PHP FFI bridge
│
├── frameworks/                 # First-party frameworks built in pure VOS Language
│   ├── vui/                    # Declarative UI framework (React / Flutter / Dart style)
│   ├── vweb/                   # High-concurrency HTTP / WebSocket / API framework
│   └── vai/                    # GPU-accelerated AI & tensor compute framework
│
├── std/                        # Dual-layer standard library
│   ├── core/                   # Bare-metal safe (no OS required)
│   │   ├── math.vos
│   │   ├── atomic.vos
│   │   ├── collections/        # array, list, tuple, stack, queue, map, set
│   │   └── crypto.vos          # @zero_on_drop security helpers
│   └── os/                     # Hosted OS wrappers (VishalOS, Linux, Windows)
│       ├── fs.vos
│       ├── net.vos
│       └── thread.vos
│
├── tests/                      # Unit & end-to-end tests
│   ├── hello.vos
│   ├── oop_and_structs.vos
│   ├── hardware_cache.vos
│   ├── ui_counter.vos
│   └── interop_bridges.vos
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
./boot/vosc_boot tests/hello.vos -o hello_vos
./hello_vos

# 3. Inspect the emitted raw machine code
objdump -d hello_vos
```

---

## License

TBD (recommended: MIT or Apache 2.0)
