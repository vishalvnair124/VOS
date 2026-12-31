# VOS Language (`.vosl`) — Official Syntax Specification (v0.1)

> **Purpose:** Official reference grammar for the VOS compiler (`vosc_boot` in C, self-hosted `vosc` in `.vosl`).
>
> **Core Design:** Clean, Java/Dart-inspired syntax with `var` declarations, explicit function return types, mandatory semicolons (`;`), zero legacy noise, and hardware-exact bare-metal capabilities for **VishalOS**.

## 1. Current Implementation Status (`vosc_boot`)

* **Implemented:** variables and functions; `.vosl` function modules and import aliases; integer-valued enums; `int`, `double`, `bool`, strings, and unsigned integer types; arithmetic, bitwise, comparison, and logical operators; input/output; conditionals, switches, loops; classes, constructors, methods, single class inheritance, and abstract interfaces; dynamic collection handles; typed matrices and schema-backed tables; and Linux x86_64 ELF64 output.

* **Planned, not implemented by `vosc_boot`:** freestanding output; raw pointers and hardware memory regions; generic syntax for other dynamic collections; packed structs; foreign-language interop; and exception handling.

## 2. Lexical Rules

* **File extension:** `.vosl`

* **Comments:**

  * Single-line: `// comment`

  * Multi-line (planned): `/* comment */`

* **Statement terminator:** Semicolon (`;`) is **mandatory** at the end of every statement (declarations, assignments, `return`, `print`, `input`, `break`, `continue`, `throw`, `import`, function calls, standalone expressions).

* **Identifiers:** `[a-zA-Z_][a-zA-Z0-9_]*`

* **Literals:**

  * Integers: `42`, `0x400000` (hex planned), `0b1010` (binary planned)

  * Floats/Doubles (planned): `32.0`, `3.14`

  * Strings: `"Hello World\n"` (escapes: `\n`, `\t`, `\\`, `\"`)

  * Booleans (planned): `true`, `false`

  * Null pointer (planned): `null`

## 3. Variables & Types

### 3.1 Variable Declarations

`var` is used for every variable declaration. The type is **optional** (inferred from initializer) or **explicit** (enforced by compiler).

```vos
// Type inferred
var a = 10;
var b = 32.0;
var name = "VishalOS";
var active = true;

// Explicit high-level types
var int count = 10;
var double price = 32.0;
var string title = "VishalOS";
var bool ready = true;

// Hardware-exact bare-metal types (for VishalOS kernel)
var u8 byte_val = 255;
var u16 port = 0x3F8;
var u32 flags = 0;
var u64 addr = 0x400000;
var usize size = 1024;
```

Initializers, assignments, function arguments and defaults, table values, and return values are checked against their declared types. Integer literals may initialize integer types when the value fits; converting between integer variables or between unrelated types requires an explicit cast. Class instances may be used where a base class or implemented interface is expected, and `null` is allowed for strings and class references. Dynamic collections are intentionally untyped. Object arrays cannot be copied or reassigned, and instance field initializers are not supported; initialize instance fields in a constructor.

### 3.2 Constants (planned)

```vos
const int MAX_THREADS = 64;
```

## 4. Functions

Every function **must** specify an explicit return type and parameter list.
Default parameter values are placed at the end of the parameter list.

```vos
// Entry point
int main() {
    var int a = 10;
    var b = 32;
    print("Hello World from VOS Language!\n");
    return a + b;
}

// Functions with parameters and defaults
int add(var int a, var int b = 0) {
    return a + b;
}

void init_uart(var u64 base_addr) {
    // No return value required
}
```

### 4.1 `.vosl` Modules

Imports load `.vosl` files relative to the importing file. Dotted module paths map to directories, and the `.vosl` extension is optional:

```vos
import math as m;
from math import add as sum;

int main() {
    return sum(m.multiply(6, 7), 0);
}
```

`import math;` binds the module under its final path component (`math` here), and `import math as m;` chooses a module alias. Module functions are called through that alias. `from math import add;` makes only the named top-level function available unqualified; `as` renames the imported function. Multiple names may be selected with commas.

An import may also use a quoted file path, such as `import "lib/math.vosl" as m;`. Paths are resolved relative to the importing source file. Modules are loaded once, including when reached through multiple imports. In this bootstrap implementation, imports expose top-level functions; class/type imports and foreign-language interop are not supported yet.

## 5. Operators & Precedence (Highest to Lowest)

 1. Grouping, absolute value, indexing, member & postfix: `( )`, `|x|` (absolute value), `[ ]`, `.`, `++`, `--`

 2. Exponentiation (right-associative): `^` (power, e.g., `2 ^ 3 == 8`)

 3. Unary: `-`, `!`, `~` (bitwise NOT), `&` (address-of), `*` (dereference)

 4. Multiplicative: `*`, `/`, `%`

 5. Additive: `+`, `-`

 6. Bitwise Shift: `<<` (left shift), `>>` (right shift)

 7. Comparison: `<`, `<=`, `>`, `>=`

 8. Equality: `==`, `!=`

 9. Bitwise AND: `&`

10. Bitwise XOR: `xor` (distinct from `^`, which is power)

11. Bitwise OR: `|` (infix binary operator)

12. Logical AND: `&&`

13. Logical OR: `||`

14. Assignment & compound assignment: `=`, `+=`, `-=`, `*=`, `/=`, `%=`, `&=`, `|=`, `<<=`, `>>=`

Division or modulo by zero reports `Runtime error: division or modulo by zero` to standard error and exits with status 1. This applies to `/`, `%`, `/=`, and `%=`.

> **Lexer/Parser Notes:**
> - `|x|` (surrounding single vertical bars) denotes absolute value.
> - `a | b` (infix single vertical bar) denotes bitwise OR.
> - `||` (double vertical bar) denotes logical OR.
> - `^` is reserved for exponentiation (power), so bitwise XOR uses `xor`.

### 5.1 Examples (Power, Absolute Value, Bitwise & Compound Assignment)

```vos
var int x = -15;
var int pos = |x|;         // 15 (absolute value)
var int sq = 2 ^ 8;        // 256 (power)

// Bitwise operations (essential for VishalOS hardware registers)
var u8 flags = 0b00001010;
var u8 masked = flags & 0b00001111;
var u8 combined = flags | 0b00000001;
var u8 toggled = flags xor 0b00000011;
var u8 inverted = ~flags;
var u32 shifted = 1 << 5;  // 32
var u32 back = shifted >> 2; // 8

// Compound assignments
var int count = 10;
count += 5;                // 15
count -= 3;                // 12
count *= 2;                // 24
count /= 4;                // 6
flags |= 0x80;
flags &= 0x0F;
shifted <<= 1;
shifted >>= 2;
```

## 6. Control Flow (Parentheses Required)

### 6.1 If / Else

```vos
if (a > b) {
    return a;
} else if (a == b) {
    return 0;
} else {
    return b;
}
```

### 6.2 Switch / Case (Java Style)

Supports classic `case` / `break` / `default` fallthrough syntax, matching Java.

```vos
var int day = 3;
switch (day) {
    case 1:
        print("Monday\n");
        break;
    case 2:
        print("Tuesday\n");
        break;
    case 3:
        print("Wednesday\n");
        break;
    default:
        print("Other day\n");
        break;
}
```

### 6.3 While & Do-While Loops

```vos
// Standard while loop
var int i = 0;
while (i < 10) {
    i += 1;
}

// Do-while loop (runs at least once, semicolon mandatory)
var int j = 0;
do {
    j += 1;
} while (j < 5);
```

### 6.4 For Loops (Both Styles Supported)

```vos
// Style 1: C / Java classic loop
var int sum = 0;
for (int i = 0; i < 10; i++) {
    sum += i;
}

// Style 2: Range loop
var int count = 0;
for (i in 0..10) {
    count += i;
}
```

### 6.5 Break & Continue

```vos
for (int i = 0; i < 10; i++) {
    if (i == 3) {
        continue; // Skip rest of current iteration
    }
    if (i == 7) {
        break;    // Exit the loop or switch immediately
    }
}
```

## 7. Collections, Data Structures & Pointers

The Stage 1 bootstrap supports fixed/native arrays and built-in collection handles. Collection
handles use a compact 32-byte header plus a fixed mmap-backed storage block. This keeps indexing
and queue/list operations allocation-free after construction.

```vos
var list nums = new list();
nums.append(10);
nums.append(20);
nums.set(1, 12);
var int value = nums[1];

var tuple pair = new tuple(7, 11);
pair.set(1, 13);

var stack work = new stack();
work.push(9);
var int top = work.pop();

var queue tasks = new queue();
tasks.enqueue(21);
var int next = tasks.dequeue();

var map scores = new map();
scores.put(1, 40);
var int score = scores.get(1);

var set ids = new set();
ids.add(3);

var circular_queue cq = new circular_queue(64);
var vring ring = new vring(64);
var linked_list links = new linked_list();
var circular_linked_list circle = new circular_linked_list();
```

### 7.2 Matrices and Tables

Matrices are two-dimensional typed values. A literal must be rectangular, and indexing can read
or assign an element. `get` and `set` are also available; `rows`, `cols`, and `size` report
dimensions. `transpose` returns a transposed matrix. `+` and `-` require equal dimensions, while
`*` performs matrix multiplication; these algebra operators support numeric element types.
Dimension and index accesses are checked at runtime.

```vos
var matrix<int> left = [[1, 2], [3, 4]];
var matrix<int> right = new matrix<int>(2, 2);
right.set(0, 0, 5);
left[1][0] = 9;

var matrix<int> sum = left + right;
var matrix<int> product = left * right;
var matrix<int> transposed = left.transpose();
var int cell = sum.get(0, 0);
```

Tables are declared as named schemas whose fields become typed columns. Construct a schema
value, append rows with `add` in column order, then access rows and columns by index and name.
`size` returns the number of rows.

```vos
table User {
    name: string,
    age: int
}

int main() {
    var User users = new User();
    users.add("Ana", 20);
    var string name = users[0].name;
    return users[0].age;
}
```

### 7.3 Enums

Enums are named sets of integer constants. Values auto-increment from zero; explicit integer
values reset the next value. Reference members as `EnumName.MemberName`.

```vos
enum Direction {
    North,
    East = 4,
    South,
    West = -1
}

int main() {
    var Direction facing = Direction.South;
    return facing;
}
```

### 7.1 Arrays, Lists, Tuples, Maps & Sets

```vos
// Arrays / Dynamic lists
var nums = [1, 2, 3, 4];
var int scores[] = [10, 20, 30];

// Tuple
var tuple pair = (10, "ok");

// Map / unstructured object
var map user = { name: "Vishal", id: 1 };

// Set (unique elements)
var set<int> ids = { 1, 2, 3 };
ids.add(4);
```

### 7.2 Stack, Queue, Ring Buffer (`vring`) & Linked List

```vos
// Stack (LIFO)
var stack<int> st = [];
st.push(10);
var top = st.pop();

// Queue (FIFO)
var queue<string> q = [];
q.enqueue("task1");
var next = q.dequeue();

// Lock-free zero-copy ring buffer (VishalOS IPC)
var vring<u64> ring = vring(1024);
ring.push(42);

// Built-in Linked List
var linked_list<int> ll = [];
ll.append(10);
ll.prepend(5);
```

### 7.3 Pointers & Manual Linked List Node

```vos
// Raw pointers: address-of (&), dereference (*), null
var int x = 42;
var *int ptr = &x;
*ptr = 100;

// Hardware memory region pointers
var *@mmio u32 reg = 0xFEE00000;
var *@dma u8 buffer = null;

// Pointer-based Linked List Node
struct Node {
    var int value;
    var *Node next;
}
```

## 8. Structs & Classes

### 8.1 Java-Style Classes (OOP)

```vos
class Sensor {
    private var int id;
    public var string name;

    public Sensor(var int id, var string name) {
        this.id = id;
        this.name = name;
    }

    public int getId() {
        return this.id;
    }
}
```

### Static Class Members

`static` declares class-owned fields and methods. Static fields are shared by every
instance and static methods have no `this` receiver. Access static members through
the class name; object access is rejected.

```vos
class Counter {
    public static int count = 0;

    public static int bump(var int amount = 1) {
        count += amount;
        return count;
    }
}

int main() {
    print(Counter.bump());
    return Counter.count;
}
```

### 8.2 Hardware Structs & MMIO Pointers (VishalOS Kernel)

```vos
@packed
struct UartControl {
    var u8 enable;
    var u8 status;
    var u16 baud_div;
}

void write_reg(var u64 base_addr) {
    var *mmio UartControl ctrl = base_addr;
    ctrl.enable = 1;
    ctrl.baud_div = 115200;
}
```

### 8.3 Bootstrap OOP Support (Additive Update)

The bootstrap compiler supports single class inheritance, constructors, methods, destructors, member access control, method overriding, function and method overloading, abstract interfaces, and nested structs used as inline value fields. This section supplements the earlier roadmap and grammar; it does not remove those entries.

Hierarchical and multilevel class inheritance are supported: sibling classes may extend the same class, and a class may extend a derived class. Hybrid inheritance is supported by extending one class and implementing multiple interfaces. Interfaces may extend multiple interfaces; classes must provide public instance implementations for every inherited interface method. Interface-typed calls dispatch to the implementing class at runtime. Interface default methods and extending multiple classes are not supported.

```vos
interface Named {
    string name();
}

interface Printable extends Named {
    void show();
}

interface Identified {
    int id();
}

class Record implements Printable, Identified {
    public string name() {
        return "record";
    }

    public void show() {
        print("${this.name()}\\n");
    }

    public int id() {
        return 1;
    }
}
```

Class members are `private` by default. `public` permits access from any code, while `protected` permits access in the declaring class and its subclasses. `private` permits access only in the declaring class. Access is checked at compile time for fields, methods, and constructors.

Public and protected methods dispatch dynamically by the object's runtime class; private methods are bound to their declaring class. Mark an override with `override`; it must match an inherited method's name, parameter types, and return type, and it cannot reduce the inherited method's visibility. Use `super.method(...)` to call the parent implementation directly.

```vos
class Base {
    private var int value;
    protected var int inheritedValue;

    public Base(var int initial = 1) {
        this.value = initial;
        this.inheritedValue = initial;
    }

    public int getValue() {
        return this.value;
    }

    public int describe() {
        return 1;
    }
}

class Child extends Base {
    public struct Point {
        public var int x;
        public var int y;
    }

    public var Point position;

    public Child(var int initial = 2) {
        super(initial);
        this.position.x = initial;
        this.position.y = 3;
    }

    public override int describe() {
        return super.describe() + this.inheritedValue;
    }
}
```

Constructors may be overloaded. A subclass constructor may begin with `super(arguments);` to choose a parent constructor. If omitted, the compiler calls an accessible parent constructor using its trailing defaults; compilation fails if no zero-argument/defaulted parent constructor is available. Parent destructors are called automatically after the most-derived destructor.

Functions and methods may be overloaded by parameter types. Trailing default parameter values may be omitted at a call site. The compiler selects the best type match, prefers fewer defaulted arguments when otherwise equivalent, and reports ambiguous calls. `void` functions, other functions, constructors, and methods can all use trailing defaults.

```vos
int choose(var int value) {
    return 1;
}

int choose(var double value) {
    return 2;
}

int add(var int left, var int right = 0) {
    return left + right;
}

int main() {
    var Child item = new Child(8);
    var Base polymorphic = new Child(9);
    return choose(3) + choose(2.5) + add(4) +
           item.position.x + polymorphic.describe();
}
```

`struct` declarations may appear inside a class, and struct-typed fields are stored inline (by value). Nested struct fields use the same access modifiers and default-private rule. Struct methods and inheritance between structs are not supported.

An owned object is destroyed when its declaring function returns or falls through; the runtime calls its destructor chain and releases the mmap allocation. Object arrays construct elements when created or grown, call destructors for removed elements, and destroy remaining elements before releasing their allocation at function exit. A destructor body is for cleanup; it is not a request to overwrite fields. The runtime releases the object's storage after its destructor returns. Struct-typed fields are inline values; class-typed fields are references and do not automatically transfer or release ownership. There is no explicit `delete` statement.

The bootstrap subset supports one base class plus multiple interfaces and up to six native function parameters (five explicit method parameters because the receiver occupies the first System V AMD64 argument register). Multiple class inheritance, interface default methods, nested classes, struct methods, and user-managed lifetime operations are not supported by this compiler version.

## 9. Built-in I/O (Hosted Mode & Freestanding)

* `print("literal string\n");` — Outputs bytes via raw `sys_write` (Linux x86_64) in hosted mode.

* `input()` / `input("prompt")` — Optionally writes the prompt, then reads up to 64 bytes from standard input using raw `sys_read` (Linux x86_64). It returns an inferred dynamic value: a complete signed decimal line (optional leading `+` or `-`) is treated as an integer; other input is treated as a string. Trailing line-ending bytes are removed from string input.

* `input();` is also valid as an expression statement; it reads and discards the returned value.

* `print("value: ${age}\n");` interpolates a VOS value expression, including grouped arithmetic such as `${(a + b) * c}`. Expressions use the normal VOS operator precedence and parentheses. Assignment expressions are not allowed inside interpolation. Integer, boolean, string, and inferred input values are formatted directly. `print(value);` accepts the same types. `string(value)` can be used as a print-only formatting conversion; converting a number to a stored string is not supported.

* Primitive conversions use type-call syntax: `int(value)`, `double(value)`, `bool(value)`, `u8(value)`, `u16(value)`, `u32(value)`, `u64(value)`, and `usize(value)`. Integer casts between integer types are supported; `u8`, `u16`, and `u32` keep the low bits. `int(double_value)` truncates toward zero, and `double(integer_or_bool)` converts to a double. `bool(number)` is false for zero and true otherwise. `int("42")` parses a decimal string, including an optional leading sign; no digits yields `0`. `int(dynamic_input)` returns a numeric input or parses a decimal string. Arithmetic and numeric operators also accept inferred input values directly: numeric input is unboxed, while text input uses the same integer parsing behavior as `int(value)`. Explicit casts are still recommended when the conversion should be visible in the source. String-to-double parsing and double arithmetic/printing are not supported yet.

```vos
// Output
print("Hello World from VOS Language!\n");

// Read and display either a number or text
var age = input("Enter your age: ");
print("You entered: ${age}\n");

// Convert a decimal string to an integer
var int answer = int("42");
```

> **Freestanding / Kernel Note:** In `--freestanding` mode (VishalOS kernel), `print()` and `input()` are disabled by default or routed to the serial UART / `VRing` console driver.

## 10. Imports & Foreign Language Package Interop (planned)

VOS supports native `.vosl` module imports as well as **cross-language package imports** using a language prefix (`c:`, `cpp:`, `py:`, `rs:`, `js:`, `wasm:`) or an explicit `@ffi` binding.

### 10.1 Native `.vosl` Module Imports

```vos
// Import an entire module
import math;
import kernel.uart;

// Import with an alias
import kernel.memory as mem;

// Import specific symbols
from std.io import print, readLine;
from ./utils.vosl import add, sub;
```

### 10.2 Importing Foreign Language Packages

```vos
// C / C++ header & shared library interop (zero-overhead ABI call)
import c "stdio.h" as stdio;
import c "libz.so" as zlib;
import cpp "opencv2/core.hpp" as cv;

// Python package interop (hosted mode only)
import py "numpy" as np;
from py "math" import sqrt;

// Rust crate / cdylib interop
import rs "serde_json" as json;

// JavaScript / WebAssembly package interop
import js "react" as React;
import wasm "./crypto.wasm" as crypto;
```

### 10.3 Explicit Foreign Function Binding (`@ffi`)

```vos
// Bind a single C symbol directly without importing a full header
@ffi("c")
int puts(var *u8 s);
```

> **Note:** In `--freestanding` mode (VishalOS kernel), only native `.vosl` modules and static C/Rust object files with zero OS/runtime dependencies are allowed.

## 11. Exceptions & Try-Catch (Java Style, planned)

VOS uses **Java-style structured exception handling** with `try`, `catch`, `finally`, `throw`, and `throws`.

### 11.1 `try` / `catch` / `finally`

```vos
try {
    var int result = divide(10, 0);
    print("Result computed\n");
} catch (ArithmeticException e) {
    print(e.getMessage());
} catch (Exception e) {
    print("Unexpected error\n");
} finally {
    print("Cleanup always runs\n");
}
```

### 11.2 Throwing & Declaring Exceptions (`throw`, `throws`)

```vos
int divide(var int a, var int b) throws ArithmeticException {
    if (b == 0) {
        throw new ArithmeticException("Division by zero");
    }
    return a / b;
}
```

### 11.3 Custom Exceptions (Java-Style Inheritance)

```vos
class KernelPanicException extends Exception {
    public KernelPanicException(var string msg) {
        super(msg);
    }
}
```

> **Freestanding / Kernel Note:** In `--freestanding` mode (VishalOS kernel), heavy stack unwinding is disabled by default; exceptions lower to lightweight return-code propagation or trigger a kernel panic handler.

## 12. Formal Grammar Summary (EBNF)

```ebnf
program        ::= import_stmt* (function_decl | class_decl | interface_decl | struct_decl | enum_decl | ffi_decl)* EOF ;
enum_decl      ::= "enum" IDENT "{" enum_member ("," enum_member)* ","? "}" ;
enum_member    ::= IDENT ("=" "-"? INT_LIT)? ;

import_stmt    ::= "import" IDENT? (STRING_LIT | module_path) ("as" IDENT)? ";"
                 | "from" IDENT? (STRING_LIT | module_path) "import" IDENT ("," IDENT)* ";" ;
module_path    ::= IDENT ("." IDENT)* ;
ffi_decl       ::= "@ffi" "(" STRING_LIT ")" type IDENT "(" param_list? ")" ";" ;

function_decl  ::= type IDENT "(" param_list? ")" ("throws" IDENT ("," IDENT)*)? block ;
param_list     ::= param ("," param)* ;
param          ::= "var" type? IDENT ("=" expr)? ;

block          ::= "{" stmt* "}" ;
stmt           ::= var_stmt
                 | assign_stmt
                 | return_stmt
                 | print_stmt
                 | if_stmt
                 | switch_stmt
                 | while_stmt
                 | do_while_stmt
                 | for_c_stmt
                 | for_range_stmt
                 | break_stmt
                 | continue_stmt
                 | try_stmt
                 | throw_stmt
                 | expr ";" ;

var_stmt       ::= "var" type? IDENT ("=" expr)? ";" ;
assign_stmt    ::= lvalue assign_op expr ";" ;
assign_op      ::= "=" | "+=" | "-=" | "*=" | "/=" | "%=" | "&=" | "|=" | "<<=" | ">>=" ;
lvalue         ::= "*"? IDENT ("." IDENT | "[" expr "]")* ;
return_stmt    ::= "return" expr? ";" ;
print_stmt     ::= "print" "(" expr ")" ";" ;
input_expr     ::= "input" "(" STRING_LIT? ")" ;
cast_expr      ::= conversion_type "(" expr ")" ;
conversion_type ::= "int" | "double" | "bool" | "u8" | "u16"
                  | "u32" | "u64" | "usize" | "string" ;
interpolation  ::= "${" expr "}" ;
break_stmt     ::= "break" ";" ;
continue_stmt  ::= "continue" ";" ;

try_stmt       ::= "try" block catch_clause* ("finally" block)? ;
catch_clause   ::= "catch" "(" IDENT IDENT ")" block ;
throw_stmt     ::= "throw" expr ";" ;

if_stmt        ::= "if" "(" expr ")" block ("else" (if_stmt | block))? ;
switch_stmt    ::= "switch" "(" expr ")" "{" switch_case* ("default" ":" stmt*)? "}" ;
switch_case    ::= "case" expr ":" stmt* ;
while_stmt     ::= "while" "(" expr ")" block ;
do_while_stmt  ::= "do" block "while" "(" expr ")" ";" ;
for_c_stmt     ::= "for" "(" var_stmt expr ";" expr ")" block ;
for_range_stmt ::= "for" "(" IDENT "in" expr ".." expr ")" block ;

primary        ::= INT_LIT | FLOAT_LIT | STRING_LIT | BOOL_LIT | "null"
                 | input_expr | cast_expr | IDENT | "(" expr ")" | "|" expr "|" ;

type           ::= ("*" ("@mmio" | "@dma")?)* base_type ("<" type ("," type)* ">")? ;
base_type      ::= "void" | "int" | "double" | "string" | "bool"
                 | "u8" | "u16" | "u32" | "u64" | "usize"
                 | "tuple" | "map" | "set" | "stack" | "queue"
                 | "vring" | "linked_list" | IDENT ;
```

### 12.1 Additive OOP Grammar Rules

The following productions extend the grammar above for the bootstrap OOP subset:

```ebnf
class_decl       ::= "class" IDENT ("extends" IDENT)? ("implements" IDENT ("," IDENT)*)? "{" class_member* "}" ;
interface_decl   ::= "interface" IDENT ("extends" IDENT ("," IDENT)*)? "{" interface_method* "}" ;
class_member     ::= access_modifier? class_field
                   | access_modifier? nested_struct
                   | access_modifier? "override"? method_decl
                   | access_modifier? constructor_decl
                   | access_modifier? destructor_decl ;
interface_method ::= "public"? type IDENT "(" param_list? ")" ";" ;
access_modifier  ::= "public" | "private" | "protected" ;
class_field      ::= "var" type IDENT ";" ;
nested_struct    ::= "struct" IDENT "{" struct_field* "}" ;
struct_field     ::= access_modifier? "var" type IDENT ";" ;
method_decl      ::= type IDENT "(" param_list? ")" block ;
constructor_decl ::= IDENT "(" param_list? ")" block ;
destructor_decl  ::= "~" IDENT "(" ")" block ;
super_ctor_call  ::= "super" "(" argument_list? ")" ";" ;
super_method     ::= "super" "." IDENT "(" argument_list? ")" ;
argument_list    ::= expr ("," expr)* ;
oop_stmt         ::= super_ctor_call | expr ";" ;
```

Class-member access defaults to `private`; an `override` modifier is valid only on a method matching an inherited class or interface signature. Interface methods are public abstract declarations and must be implemented by a public instance method on every concrete implementing class. Explicit constructor declarations may be overloaded. Default values are allowed only on trailing parameters.

## 13. Compiler Architecture, Execution Model & How to Run

### 13.1 Compiled vs. Interpreted

**VOS is a pure Ahead-of-Time (AOT) compiled language — NOT an interpreted language.**

* **No VM / No Interpreter / No Garbage Collector:** Unlike Python or JavaScript, `.vosl` source code is never read line-by-line at runtime.

* **Direct Raw Machine Code:** `vosc_boot` translates `.vosl` source directly into native CPU opcode bytes (`x86_64` now; `ARM64` and `RISC-V` planned) without heavy external backends like LLVM or GCC at runtime.

* **Zero External Dependencies:** Emitted executables contain zero `libc` calls, making them tiny (a few hundred bytes) and suitable for both standalone OS apps and bare-metal **VishalOS** kernel code.

### 13.2 How It Works (5-Stage Pipeline)

```text
[ hello.vosl ] --> [ 1. Lexer ] --> [ 2. Parser ] --> [ 3. Emitter ] --> [ 4. ELF64 Writer ] --> [ hello_vosl ]
                   (Tokens)         (AST Tree)       (x86_64 bytes)      (120-byte header)      (Native CPU)
```

1. **Arena Memory (`Arena`):** Reserves one contiguous memory block via `mmap` for zero-overhead compiler allocations (no scattered `malloc`/`free` calls).

2. **Lexer:** Scans raw `.vosl` text into tokens (`TOK_VAR`, `TOK_INT_LIT`, `TOK_STR_LIT`, `TOK_SEMI`, etc.) while skipping whitespace and `//` comments.

3. **Parser:** Builds an Abstract Syntax Tree (AST), enforcing operator precedence and mandatory semicolons (`;`).

4. **Raw x86_64 Emitter (`CodeBuf`):** Walks the AST and appends exact machine-code bytes (`mov`, `add`, `sub`, `imul`, `syscall`) directly into memory, patching RIP-relative offsets for string literals.

5. **Output Writer (Target Separation):**

   * **Default (Hosted Linux ELF64):** Wraps machine code with a minimal 120-byte ELF64 header and a `_start` stub that calls `main()` and invokes `sys_exit`.

   * **Planned (`--freestanding`):** Strips Linux syscalls and emits raw OS-independent machine code for **VishalKernel** / QEMU.

### 13.3 How to Build & Run (Step-by-Step)

Run these commands inside your WSL2 Ubuntu workspace (`~/vishalos/vos/`):

```bash
# 1. Compile the Stage 1 bootstrap compiler (boot/main.c -> boot/vosc_boot)
make boot

# 2. Compile a .vosl file into a native x86_64 executable
./boot/vosc_boot tests/hello.vosl -o hello_vosl

# 3. Run the compiled binary and print its exit code
./hello_vosl; echo "Exit code: $?"

# (Shortcut) Do steps 1–3 automatically in one command
make test
```

### 13.4 How to Inspect the Generated Machine Code

```bash
# Inspect the 120-byte ELF64 header and load segment
readelf -h -l hello_vosl

# Disassemble the raw x86_64 CPU instructions starting at offset 0x78 (byte 120)
objdump -D -b binary -m i386:x86-64 --start-address=0x78 hello_vosl
```

### 13.5 Development Constraints

* Keep `boot/` in **pure C11**, zero external libraries (no LLVM, no C++).

* Run `make test` after every compiler change and verify both stdout output (`Hello World from VOS Language!`) and the expected exit code (`42`).

## 14. Stage 1 Implementation Addendum (2026-12-31)

This addendum records the syntax accepted by the current `vosc_boot` implementation. It clarifies
earlier roadmap examples without deleting or rewriting them. When an earlier section labels a
feature planned, this section identifies whether that feature has since become available.

### 14.1 Reserved Words and Their Current Status

The lexer reserves the following words; they cannot be used as ordinary identifiers:

| Status | Reserved words |
|---|---|
| Implemented declarations and types | `var`, `void`, `int`, `double`, `string`, `bool`, `u8`, `u16`, `u32`, `u64`, `usize` |
| Implemented statements and control flow | `return`, `print`, `input`, `if`, `else`, `switch`, `case`, `default`, `while`, `do`, `for`, `in`, `break`, `continue` |
| Implemented classes and data declarations | `class`, `interface`, `implements`, `struct`, `table`, `enum`, `public`, `private`, `protected`, `override`, `static`, `this`, `extends`, `super`, `new` |
| Implemented values and operators | `true`, `false`, `null`, `xor` |
| Implemented native module imports | `import`, `from`, `as` |
| Recognized but incomplete | `const`, `try`, `catch`, `finally`, `throw`, `throws` |

`const` is accepted as a variable-declaration introducer, but currently has the same mutable
assignment behavior as `var`; it does not make a value immutable. `static` applies to class
fields and methods. Native `import` and `from` statements load `.vosl` modules and functions;
they do not load Java, Python, C, or other foreign-language packages.

The exception words are reserved, but Stage 1 has no exception runtime: `try` is treated as an
unsupported construct, `catch` and `finally` do not form working clauses, `throw` has no
implemented exception behavior, and a `throws` annotation is ignored by the parser. Do not use
these words to implement error handling. The `@` character is punctuation, not a keyword;
decorators such as `@packed` and `@ffi` are not implemented.

Names such as `matrix`, `list`, `tuple`, `map`, `set`, `stack`, `queue`, `circular_queue`,
`cqueue`, `vring`, `ring`, `linked_list`, and `circular_linked_list` are contextual type or
constructor names, not reserved words.

### 14.2 Lexical Forms Available Now

Both `//` line comments and non-nested `/* ... */` block comments are accepted. String escapes
include `\n`, `\t`, `\\`, and `\"`; other escaped characters are retained without the backslash.
Integer literals may be decimal, hexadecimal (`0x`), or binary (`0b`). A decimal point followed
by decimal digits forms a `double` literal; exponent notation is not implemented. `true`,
`false`, and `null` are implemented literals.

### 14.3 Supported Declaration and Expression Shapes

```vos
var inferred = 12;
var int count = 12;
const string label = "mutable despite const";

int add(var int left, var int right = 0) {
    return left + right;
}

enum Direction { North, East = 4, South }

table User {
    name: string,
    age: int
}

import math as m;
from "lib/helpers.vosl" import add as sum;

var matrix<int> cells = [[1, 2], [3, 4]];
var matrix<int> empty = new matrix<int>(2, 2);

class Item {}
var Item items = new Item[4]();

var list values = new list();
values.append(12);
```

Functions have an explicit return type. Parameters may use `var` and may omit a type; defaults
must be trailing. `void` is valid as a function return type, not as a variable or field type.
The supported `.vosl` imports are declared at module scope, use dotted module names or quoted
paths, and may select top-level functions with `from`. Imports are resolved relative to the
importing file and loaded once. They do not import classes or foreign runtimes.

The `matrix<T>` element type is supported for matrix declarations, literals, and constructors.
It is the only implemented generic form. The built-in dynamic collection handles are created
with `new list(...)`, `new tuple(...)`, `new map(...)`, `new set(...)`, `new stack(...)`,
`new queue(...)`, `new circular_queue(...)` (also `new cqueue(...)`), `new vring(...)`,
`new ring(...)`, `new linked_list(...)`, or `new circular_linked_list(...)`. These collection
handles are untyped; forms such as `list<int>` are not implemented.

Object arrays use a class element type and the initializer `new ClassName[length]()`. They can
be indexed and resized, but cannot be copied, reassigned, or passed as function arguments.
Array values are not a general expression type. In particular, one-dimensional literals such
as `[1, 2, 3]`, tuple literals such as `(1, "text")`, and map/set literals such as
`{ name: "text" }` are not supported by the current parser. Square-bracket matrix literals
must be rectangular and appear in a typed `matrix<T>` declaration.

Class syntax supports one base class, multiple implemented interfaces, and `super` calls.
Interfaces may extend multiple interfaces. Class members default to `private`; supported
modifiers include `public`, `protected`, `private`, `static`, and method `override`. A
constructor may call `super(arguments);` as its first statement. Class instance fields cannot
have initializers; assign them in a constructor. Top-level and nested structs are supported
for inline fields, but structs do not have methods or inheritance.

### 14.4 Implemented Type Checks and Limits

The compiler checks declared types at initializers, assignments, function arguments and
defaults, return values, static fields, table columns, conditions, and supported operators.
Incompatible values and unknown or invalid declared types are compile-time errors. Integer
variables of different integer types require explicit casts; integer literals may be used
where their value fits the destination type. Class-to-base/interface assignment and `null` for
class references or strings are supported. Enums are compatible with their own declared type.
Collections intentionally remain dynamically typed.

Conditions accept `bool` or integer values; strings, classes, and doubles are not truthy
conditions. Scalar `double` literals and conversions are supported, but scalar double
arithmetic, comparisons, and printing are not implemented. Typed `matrix<double>` operations
are supported separately. `string(value)` is a print-only formatting conversion; it does not
create a storable string from another type. Explicit integer casts keep the low bits for `u8`,
`u16`, and `u32`.

Division or modulo by zero in `/`, `%`, `/=`, or `%=` prints
`Runtime error: division or modulo by zero` to standard error and exits with status 1.

### 14.5 Syntax Still Planned or Unsupported in Stage 1

The current compiler does not implement foreign-language imports or same-process Java/Python
interop; `@ffi`; pointer declarations, address-of/dereference behavior, or hardware memory
regions; packed structs; generic dynamic collections; exception handling; one-dimensional
array, tuple, map, or set literals; instance field initializers; stored string conversions;
scalar double arithmetic/comparisons/printing; or freestanding/kernel output. Examples for
these features in earlier roadmap sections are design sketches, not accepted Stage 1 programs.