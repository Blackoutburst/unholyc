# UnholyC (UHC)

A custom programming language that transpiles to C++. The transpiler is a single C++ file.

## File Extensions

- `.uhc` — source files. Headers are **optional, per file**: a `.uhc` without a `.uhh` twin gets generated headers (see "Headers")
- `.uhh` — hand-written header. `foo.uhh` beside `foo.uhc` is foo's public header; a `.uhh` with no twin is a facade (e.g. the stdlib's `uhcstd.uhh`). Add one only when a hand-written API is wanted (C++ consumers, library boundary)
- **Never** search for or create `.c`, `.h`, `.cpp`, `.hpp` files for UHC code
- Transpiler outputs `.cc` / `.hh` files (do not edit these)

## Directory Layout

```
transpiler.cpp       Transpiler (~2750 lines, C++17)
lexer.hpp            UnholyC lexer + UHC->C++ type table, shared by transpiler.cpp and lsp.cpp
lsp.cpp              Language server (`unholyc --lsp`), compiled into the same binary
uhcstd/              Standard library: facades uhcstd/uhcio/uhcmath/uhcnet/lambda.uhh,
                     sources in uhc/{std,io,math,net}/*.uhc (headerless), uhc/std/core.uhh
graphics/            Vulkan-based graphics library
examples/            Runnable examples covering language + stdlib features
docgen/              Node.js doc generator for uhclang.org: reads the stdlib .uhc/.uhh (classes,
                     namespaces, /// docs); `node docgen/index.js [config] [--out dir] [--nav file]`
editor/              Editor integrations: litexl/ plugins, vscode/ extension, language-server.md
dist/                Build output — do not edit manually
  bin/               Transpiler binary (unholyc.exe / unholyc)
  include/           Compiled headers (.hh)
  lib/               Compiled libs (libuhc.a, libuhcgraphics.a)
  share/unholyc/src/ stdlib .uhh/.uhc sources (tree kept), read by the language server
state-machine/       Ignore (experimental, not in active use)
```

## Language Features

### Type System (HolyC-style)

| UHC    | C++ equivalent   |
|--------|------------------|
| `U0`   | `void`           |
| `U8`   | `unsigned char`  |
| `U16`  | `unsigned short` |
| `U32`  | `unsigned int`   |
| `U64`  | `unsigned long long` |
| `I8`   | `char`           |
| `I16`  | `short`          |
| `I32`  | `int`            |
| `I64`  | `long long`      |
| `F32`  | `float`          |
| `F64`  | `double`         |

### Namespaces

Namespaces are the primary organization unit. Dot notation is used for everything:

```
namespace Counter {
    self {
        I32 value = 0
    }
    Counter create()
    U0 increment(Counter c)
}
```

### `self` Keyword

`self` replaces `struct It` — it declares the struct type for the namespace and makes the namespace name serve as both namespace and type:

```
namespace Mutex {
    self {
        pthread_mutex_t handle
    }
    Mutex create()       // returns Mutex, not Mutex.It
    U0 lock(Mutex m)     // m is passed by reference automatically
}
```

- `Mutex` is both the namespace and the struct type
- Namespace-self-structs are **references by default** when passed as function parameters — no need to write `&`

### `class` Keyword

Kotlin-flavored classes for types that own resources. Lowered at token level (`cls::` in `transpiler.cpp`, after semicolon injection, before the emitter) into a plain C++ class. Covered by `test/transpiler/classes`.

```
class List<T> {                       // template<typename T> class List
    private T* data = nullptr          // public by default, `private` per member
    U64 len = 0
    init { List.created++ }            // runs first in every constructor
    constructor() { grow(4) }
    constructor(this.len)              // Dart-style: takes the field's type, assigns it
    destructor() { free(data) }        // ~List(); must accept an all-zero object
    U0 add(T v) { this.data[len++] = v }   // `this.x` -> this->x (no `self` in classes)
    T& operator[](U64 i) { return data[i] }  // single-parameter operators
    tostring "List(%llu)", len         // %T hook = const I8* toString() { return "List(%llu)", len }
    object { I32 created = 0 }         // static members: List.created / List<I32>.created
}
```

- `Name.member` / `Name<T>.member` → `Name::member`. A class name shadows a same-named namespace (e.g. the stdlib's `List`).
- Class-typed parameters anywhere (`U0 f(List<I32> l)`) become `const List<I32>& __uhc_p_l` plus `List<I32>& l = const_cast<...>(__uhc_p_l)` at the top of the body: passed by reference, mutable, and temporaries/literals still bind.
- Copy/move: no destructor → C++ defaults. With a destructor: copying is deleted unless there is a copy constructor `constructor(Name other)` (then copy assignment is generated); a move constructor/assignment is always generated (moves each field and zeroes the source).
- Default constructor: a class with no `constructor` gets one when it has an `init` or a `destructor`; a plain-data class stays an aggregate (`Rgb c = {1, 2, 3}`). A class whose constructors all take arguments gets `Name() = default` (or one calling `init`), so `Name x` works without writing `constructor()`; opt out with `constructor() = delete`.
- Out-of-line (non-template classes): declare in `.uhh`, define in `.uhc` as `Name.constructor(...) { }`, `Name.destructor() { }`, `U0 Name.method(...) { }`. `this.x` shorthand only works on in-class constructors. Template classes keep every body in the `.uhh`.
- Trailing lambdas work on methods: `l.each() { (v) -> ... }`.
- `#if` / `#ifdef` between members works (platform handles, e.g. `uhc/std/mutex.uhc`): the generated move constructor / assignment wrap those fields in the same conditions. Covered by `test/transpiler/class_ifdef`.
- Inheritance, including from C++ classes (covered by `test/transpiler/inherit`):

```
class Menu : eng.Scene {                       // → class Menu : public eng::Scene; several: `: A, B<T>`
    constructor() : super("menu")              // initializer list; `super` = first base, `: A(x), B()` for others
    override U0 update(F32 dt) { super.update(dt) }   // → ... override; super.f → eng::Scene::f
    open I32 score() { return 0 }              // → virtual
    abstract U0 tick()                         // → virtual void tick() = 0
    open destructor() { }                      // → virtual ~Menu()
}
```

  - `override` / `open` / `abstract` are contextual (a member can still be named `open`). A class with `open`/`abstract` members gets a virtual destructor (`= default` when none is written).
  - `super` also works in out-of-line definitions (`U0 Menu.update(F32 dt) { super.update(dt) }`); bases are recorded across files (`g_classBases`).
  - A derived class gets no generated default constructor and no generated move members (with a destructor, copying is deleted unless there is a copy constructor).
  - Headerless: bases are hard dependencies in `types.hh`. Paired: the source must `#include` its `.uhh` (as in C++); the generated `.hh` starts with `#pragma once`, since `fwd.hh` includes it back.
  - Static members of a C++ class are not known to UHC: write `eng.Scene::count`, not `eng.Scene.count`.
- Not supported: nested classes, constructor delegation.

### `lambda` Keyword

Kotlin-style trailing lambdas. Two supported forms:

**Lambda parameter in function signature:**
```
U0 forEach(I32* arr, I32 len, lambda block(I32) -> U0) {
    for (I32 i = 0; i < len; i++) { block(arr[i]) }
}
```

The lambda parameter is emitted as a deduced template type `__Block_<name>`. A function that already has a `template<>` gets the extra `typename` injected into it; a plain function gets a `template<typename __Block_<name>>` header of its own, so a lambda-accepting function is always a template (define it in a `.uhh`). Template types in lambda params are fully supported:
```
template<typename T>
U0 forEach(List<T> list, lambda block(T) -> U0) { ... }
```

**Trailing lambda call syntax:**
```
forEach(nums, 5) { (n) ->
    Log.info("%d", n)
}
```

Works anywhere inside a function body — for top-level functions, methods (`list.forEach() { (v) -> ... }`), namespace-scoped functions, cross-file, inside another call's arguments (`f(x, l.any() { (v) -> return v > 1 })`, covered by `test/transpiler/lambda_nested`) and inside another trailing lambda's body. The transpiler pre-scans `.uhh` source headers and compiled `.hh` headers to register lambda-accepting functions before transpiling call sites.

Every trailing lambda is emitted in place as an inline C++ lambda capturing by reference (`[&](auto&& __uhc_l_n) { decltype(auto) n = uhc_loop_arg(__uhc_l_n); ... }`). Arguments of class / struct type are references to what the callee passed (so `list.forEach() { (b) -> b.update() }` updates the elements); primitives, enums and pointers are copies. `HashMap.forEach` passes a copy of the key. The body can therefore read and modify any local or parameter of the enclosing function, whatever its type, and call anything visible at the call site. This is safe because the callee only invokes the block synchronously.

Likewise `for (Name n : range)` with a class or self struct type makes `n` a reference to the element (`cls::lowerRangeFor`; `const Name n` is a read-only reference). Do not grow a list while looping over it: the reference would dangle. Locals, fields and list elements are still stored by value (`B c = list[0]` copies). Covered by `test/transpiler/loop_refs`.

Stored lambdas (`lambda x = ...`) and lambdas with non-void return types are not supported.

### `%T` Format Specifier

`%T` in any format string (Log calls, etc.) is rewritten to `%s` and the corresponding argument is wrapped in `uhc_tostring(...)`. Works both in regular code and inside lambda bodies.

The transpiler auto-generates a `uhc_tostring` specialization for every namespace that defines a `toString` method. Namespaces without `toString` fall back to `"[object]"`.

Shorthand: `tostring "fmt", args` as a member of a class or a `self` block is lowered (`cls::lowerToStringKw`) to `const I8* toString() { return "fmt", args }` (for `self`, a member of `It`; `uhc_tostring` then calls `v.toString()`). Contextual: only at the start of a member and followed by a string literal, so `tostring` stays a usable name. Works for template classes in both header forms (`class Name<T>` and `template<typename T> class Name`). Freestanding builds need the program to provide `snprintf`.

```
namespace Color {
    self {
        U8 r; U8 g; U8 b
        tostring "rgb(%d, %d, %d)", r, g, b
    }
}
```

```
namespace Color {
    self { U8 r; U8 g; U8 b }
    const I8* toString(Color c) {
        return "rgb(%d, %d, %d)", c.r, c.g, c.b
    }
}

Color c = {255, 128, 0}
Log.info("%T", c)  // → [INFO] rgb(255, 128, 0)
```

### `unused` Keyword

Silences compiler warnings for unused variables (emitted as `[[maybe_unused]]`, so it works with any type). Can appear in a function header or body:

```
U0 foo(unused I32 x) { ... }
// or
unused I32 y = someValue
```

### Other Syntax Notes

- Semicolons are **optional** — the transpiler inserts them automatically
- A statement continues onto the next line when that line starts with a binary operator (`+ - / % & | ^ < > = , ? :`, `!=`) or `.`; a line starting with `*` or `(` begins a new statement
- Brace placement is free: K&R, Allman (`{` on its own line) and GNU-indented braces all work, for headers, control flow, initializers (`Foo f =` ⏎ `{ .a = 1 }`) and trailing lambdas. A `{` opening a line attaches to the previous line when that line ends with an identifier or `)`; after a literal, `]`, `++` or `}` it opens a plain scope block, as does a `{` right after a function body's `{`. Inside a function body, a `{` line after `f(...)` is a trailing lambda only when `f` takes a `lambda` parameter (names from every scanned file, `g_lambdaCallees`, plus the current file); after any other call it opens a plain scope block, no `;` needed. Covered by `test/transpiler/brace_styles`
- `Ns.name` becomes `Ns::name`; a further `.` stays a member access (`Config.current.width`) unless `name` is itself a namespace
- `++` / `--` (post-increment/decrement) work as statements
- Full C/C++ interop — `#include` of C headers is allowed
- Cross-platform conditionals: `#if defined(_WIN32)` / `#if defined(__linux__)`
- Templates supported: `template<typename T>` (template-within-template method calls not supported)

## Headers

Headers are optional, per file (`main()` in `transpiler.cpp` sorts the files):

- `foo.uhc` + `foo.uhh` → **paired**: both transpiled as written (`foo.cc`, `foo.hh`). `foo.hh` gets `#include "__uhc/fwd.hh"` first (generated types are visible as forward declarations); `foo.cc` gets the generated `X.hh` of every headerless file whose names it uses.
- `.uhh` without a twin → **facade**. `#include "x.uhc"` in any `.uhh`/legacy `.uhc` is rewritten to x's generated `x.hh`, so a facade re-exports generated headers to C++ / other projects.
- Every hand-written `.uhh` that includes no `.uhc` is included by `__uhc/fwd.hh` after the forward declarations, so headerless files use it without `#include` (explicit `#include` of any project `.uhc`/`.uhh` from a headerless file is dropped). A hand-written header must not hold a generated type by value.
- Every other `.uhc` is **headerless**: `runHeaderless()` (namespace `hl`) splits it (after semicolon injection + class lowering) into layers whose include graph has no cycles:

```
__uhc/fwd.hh      top-of-file #include/#define/#if of every file, forward decls of all types, enums, typedefs/usings
__uhc/X.decl.hh   X's prototypes, extern globals, mid-file directives        (includes fwd only)
__uhc/types.hh    fwd + every decl header + all types (self structs, classes, structs),
                  sorted by by-value fields (hard deps) then other references (soft deps)
X.hh              types + X's template / inline / lambda-taking bodies, const globals, then the .hh of files X uses
X.cc              X.hh + X's ordinary definitions
```

- Every top-level declaration is exported; `static` ones and anonymous `namespace { }` blocks stay in the `.cc`.
- Directives before a file's first declaration are shared (fwd.hh); later ones go in the file's decl header. `#include` of another project file is dropped.
- A user prototype plus its definition in the same file: the prototype (with default args) is the declaration, defaults are stripped from the definition.
- `U0 Ns.f() { }` outside its namespace gets a prototype inside `namespace Ns`.
- Two types holding each other by value is an error (infinite size); pointer cycles are fine (forward decls).
- Generated files are only rewritten when their content changes, so make/-MD skip unchanged code.
- `UHC_STABLE_HEADERS=1` (environment, for incremental builds): a generated header is also kept when only its `#line` numbers moved, so adding a line to a function body rebuilds one file. Errors / debug info pointing into such a header can be a few lines off until it changes for real; `.cc` files are always exact. Covered by `stable_headers` in `test/transpiler/run.sh`.
- C++ code includes `X.hh` to use anything from `X.uhc`.
- `--overlay <file> <buffer>` reads `<buffer>` in place of `<file>` (the language server checks unsaved edits with a whole-project transpile).
- A top-of-file `#if` block that contains declarations keeps its condition (it is not shared).
- Template default arguments stay on the forward declaration and are stripped from the definition.
- Covered by `test/transpiler/headerless`, `test/transpiler/mixed` (paired + facade + C++ interop), and every single-file test.

## Build System

After any edit to `transpiler.cpp`, `uhcstd/`, or `graphics/`:

**Windows:**
```
build-all.bat
install.bat
```

**Linux / macOS:**
```
bash build-all.sh
bash install.sh
```

The script: compiles the transpiler → uses the fresh binary to transpile uhcstd + graphics → compiles everything to `.a` libs. With 4k+ lines of UHC going through the transpiler, errors surface immediately.

`install.sh` / `install.bat` copies `dist/` to `$HOME/.local` (or a custom prefix) and adds the binary to PATH.

Use the `/build` slash command to run this from within a Claude Code session.

## Compiler Modes

**Compiler driver** (transpile + compile to binary in one step):
```
unholyc <input_dir> -o <output_binary> [flags...]
```
The stdlib is auto-detected — no `-I` or `-L` flags needed after installing. Passes remaining flags directly to the C++ compiler (`$CXX`, defaults to `c++`). Generated `.cc` files are cleaned up automatically unless `--preserve-source` is passed.

**Transpile only** (output `.cc` files for manual compilation):
```
unholyc <input_dir> <output_dir> [-I<include_dir> ...]
```

Both `-Ipath` and `-I path` (space) forms are accepted for `-I` and `-L`.

Generated `.cc` / `.hh` files carry `#line` directives, so C++ compiler errors point at the original `.uhc` / `.uhh` line (path relative to the working directory, absolute if outside it). While emitting, each source line break leaves a `\x01<line>\x02` marker; `resolveLineMarkers()` turns a marker into `#line` only where injected code has shifted output lines, and drops it otherwise.

**Freestanding** (`-ffreestanding`, still passed on to the C++ compiler): generated code needs no libc or C++ standard library. No `#include <stdio.h>`, no auto-generated `toString` (`%T` on such a type prints `[object]`), and swizzle uses its own `__uhc_noref` in place of `<type_traits>`. A user `toString` that returns a format string gets an `extern "C" snprintf` declaration, and the program has to provide `snprintf`. The driver skips the stdlib prefix (no `-I`/`-L`/`-luhc`). Covered by `test/transpiler/freestanding`.

```
unholyc --version
```

**Language server** (LSP over stdio, used by the Lite XL and VS Code integrations in `editor/`):
```
unholyc --lsp
```
Completion (`Log.` → namespace members, `c.` → fields of `c`'s type), hover, go to definition, and diagnostics. Diagnostics (on open, on save, and 600 ms after the last edit) transpile the workspace with this binary, overlay the unsaved buffer (written to a temp file, transpiled single-file over the generated tree), and run `c++ -fsyntax-only` on the generated file; `#line` maps errors back to `.uhc` lines. Check flags come from the `compilerArgs` init option plus `<workspace>/compile_flags.txt` (one per line, re-read each check), so a cross target (`--target=x86_64-elf`) or `-ffreestanding` matches the real build. The symbol index is token-based (`Indexer` in `lsp.cpp`): workspace `.uhc`/`.uhh` plus the stdlib sources in `<prefix>/share/unholyc/src` (falls back to `<prefix>/include/*.hh`). Tested by `python3 test/lsp/run.py [unholyc]`. Design notes and next steps: `editor/language-server.md`.

## Stdlib Auto-Detection

The transpiler probes these locations in order and uses the first that contains `lib/libuhc.a`:

1. `$UHC_HOME` env var
2. Sibling of the binary (`<binary>/../`)
3. `$HOME/.local` (Linux/macOS) / `%USERPROFILE%\.local` (Windows)
4. `/usr/local`

Explicit `-I` / `-L` / `-luhc` flags still work and take precedence.

## Coding Patterns

- Types that own state are `class`es with methods (`s.trim()`, `list.push(x)`, `mutex.lock()`); stateless helpers live in namespaces (`Math`, `Time`, `Log`)
- Stdlib style (follow it in new code): non-template classes declare members in the class and define them out of line (`U0 String.concat(...) { }`) so they compile into `libuhc.a`; templates keep bodies in the class. No C++ standard library (no `std::`, no `<new>`): C headers only, placement new via `new (p, UhcPlace{}) T(...)`, errors via `uhcPanic()`, hashing via `uhcHash()` (all in `uhc/std/core.uhh`). Destructors must accept an all-zero object (moved-from), e.g. guard OS handles with an `open`/`ready` flag
- Avoid creating new files unless necessary; prefer extending existing `.uhc` files
- `.uhh` only where a hand-written API is wanted; otherwise headerless
- Use `String` for text data (file paths, names, IPs, identifiers); use `I8*`/`U8*` only for binary buffers or variadic format strings (`const I8* fmt, ...` required by `va_list`)
