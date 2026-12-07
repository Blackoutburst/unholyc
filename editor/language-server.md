# UnholyC language server — design notes

Status: **first milestone done** (`unholyc --lsp`, implemented in `lsp.cpp`):
completion for namespace members, variable fields (heuristic type lookup) and bare
words; hover; go to definition; diagnostics on open, save and while typing (debounced, unsaved buffer). Stdlib `.uhh` sources are
installed to `<prefix>/share/unholyc/src`. Wired into Lite XL (`editor/litexl/lsp_unholyc.lua`)
and VS Code (`editor/vscode`). Tests: `test/lsp/run.py`.

**Not done yet:** C/C++ header symbols (ctags), signature help, completion of members of
the enclosing namespace without a qualifier, locals and
parameters in completion. The sections below are the original design notes.

## Goal

Typing `Log.` in a `.uhc` file shows every function in namespace `Log`, whether it
comes from:

1. **project sources**: `.uhc` / `.uhh` files in the project,
2. **the installed stdlib**: precompiled, so only C++ `.hh` headers are available,
3. **C / C++ headers** pulled in with `#include <...>`.

Results must be shown in UnholyC form (`Log.info`, `I32`), not C++ (`Log::info`, `int`).

## Architecture

Put the logic in the transpiler binary, not in editor plugins:

```
editor plugin (Lua, VS Code, Neovim…)  ──JSON──▶  unholyc --symbols / --lsp
```

The transpiler already has the lexer and the scanners needed (`collectNSInfo`,
`collectLambdaDecls`, `collectLambdaDeclsFromHH`, stdlib auto-detection). Writing a
second parser in Lua would duplicate all of it and drift.

Two stages, each useful on its own:

### Stage 1 — `unholyc --symbols <project_dir> [file]`

One-shot command that prints a JSON symbol index and exits. Simple to build, simple
to debug from a terminal.

```json
{
  "namespaces": {
    "Log": {
      "origin": "stdlib",
      "file": "/home/u/.local/include/uhcio.hh",
      "functions": [
        { "name": "info", "signature": "U0 info(const I8* fmt, ...)",
          "doc": "Log an info message", "line": 42 }
      ],
      "fields": []
    },
    "Color": {
      "origin": "project",
      "file": "src/color.uhh",
      "functions": [ { "name": "toString", "signature": "const I8* toString(Color c)", "line": 3 } ],
      "fields": [ { "name": "r", "type": "U8" } ]
    }
  },
  "globals": [ { "name": "forEach", "signature": "U0 forEach(I32* arr, I32 len, lambda block(I32) -> U0)" } ]
}
```

A Lite XL plugin calls it on project open and on save (async via `process.start`),
caches the result, and feeds Lite XL's built-in `autocomplete` popup:
on `.` after an identifier that is a known namespace, show that namespace's members.

### Stage 2 — `unholyc --lsp`

Same index, served over the Language Server Protocol (JSON-RPC on stdio). Works in
Lite XL through the community `lsp` plugin, and unchanged in VS Code, Neovim, Zed,
Helix…

Capabilities, in priority order:

| Capability | How |
|---|---|
| `textDocument/completion` | Stage 1 index, kept in memory and updated incrementally |
| `textDocument/publishDiagnostics` | Transpile the buffer, run `c++ -fsyntax-only` on the output; the `#line` directives already map errors back to `.uhc` lines. Extra flags: `compilerArgs` init option, then `<workspace>/compile_flags.txt` (one per line, `#` comments); `-ffreestanding` there is also passed to the transpile runs |
| `textDocument/hover` | Signature + `///` doc comment from the index |
| `textDocument/definition` | File + line stored in the index |
| `textDocument/signatureHelp` | Signature from the index while typing arguments |

## What is "in the project" vs "from the environment"

| Source | Discovery |
|---|---|
| Project | Every `.uhc` / `.uhh` under the project root (the directory the editor opened). Respect `.gitignore`; skip `dist/` and generated `.cc` / `.hh`. |
| Stdlib | Same probe order as the compiler driver: `$UHC_HOME` → sibling of the binary → `~/.local` → `/usr/local`. Index `include/*.hh`. |
| User `-I` dirs | Read from a project config file (e.g. `.unholyc.json` with `includeDirs`), the same paths passed to `unholyc -I`. |
| C / C++ headers | Only headers reachable from `#include` lines in the project, transitively. See below. |

### Indexing the precompiled stdlib (`.hh` → UnholyC view)

The installed headers are C++, so the indexer has to reverse the transpiler's rewrites:

- `Ns::fn` → `Ns.fn`, `Ns::It` → `Ns`
- C++ types → UHC types: reverse of `TYPE_MAP` (`int` → `I32`, `unsigned char` → `U8`…)
- `template<typename __Block_x> … __Block_x x` → `lambda x(...)`. The lambda signature
  itself is lost in C++; keep it by emitting it as a comment in the `.hh`
  (e.g. `// uhc-lambda: block(I32) -> U0`), or index the `.uhh` sources shipped
  alongside the headers.
- The `///` doc comments survive transpilation, so they can be read straight from the `.hh`.

The simplest robust option is to **install the stdlib `.uhh` sources next to the
`.hh` headers** (e.g. `include/uhc-src/`) and index those with the normal UHC scanner.
The `.hh` reverse mapping then only matters for third-party precompiled libraries.

### C / C++ headers

Full C++ header indexing is the expensive part (system headers are huge, macros,
templates). Options, cheapest first:

1. **ctags**: `ctags --c-kinds=+p -f - <header>` on each included header. Fast and
   good enough for C APIs (`printf`, `pthread_*`, Vulkan).
2. **`clang -Xclang -ast-dump=json -fsyntax-only`** on a stub that includes the
   headers. Exact, but slow; cache per header path + mtime.
3. **Delegate to clangd** for C/C++ symbols: transpile, run clangd on the `.cc`, and
   forward completion requests at the mapped position. Most precise, most complex
   (position mapping both ways).

Recommendation: ctags first, cached on disk per header (`~/.cache/unholyc/`). Only
global functions/types/macros from C headers; namespaces from C++ headers are low
priority.

## Completion on variables (`c.` where `Color c`)

Namespace completion (`Log.`) only needs the identifier before the dot. Member
completion on a variable needs its type:

1. **Heuristic (cheap, ~80%)**: scan backwards in the current function for a
   declaration `<Type> c` / `<Type>* c` or a parameter `<Type> c`. If `Type` is a
   namespace with `self`, offer its `self` fields plus the namespace functions whose
   first parameter is `Type` (UFCS-style hint).
2. **Exact**: needs a real parser with scopes. Out of scope while the transpiler is
   token-based.

UHC `class` bodies are indexed in their own frame (`Frame::Class`): fields and
methods are owned by the class, `private` is skipped, `init { }` is a body, and
`object { }` members are tagged `isStatic`. So `v.` (a class value) offers fields +
methods, `Name.` / `Name<T>.` offers only the `object` members, and `this.` resolves
to the class whose body (or out-of-line `Name.method(...) {` body) encloses the
cursor (`enclosingClass`, brace counting over the text before the cursor).

## Suggested milestones

1. `--symbols` for project + stdlib `.uhh` sources; Lite XL plugin wired to `autocomplete`.
2. Install stdlib `.uhh` sources alongside headers (build/install script change).
3. Variable-type heuristic for member completion.
4. ctags-based C header symbols, cached.
5. `--lsp` with completion + diagnostics (`c++ -fsyntax-only` + `#line`).
6. Hover, definition, signature help.

## Prior art in this repo

- `editor/litexl/unholyc_cppview.lua`: shows how to run `unholyc` asynchronously from
  Lite XL and consume `#line` directives.
- `transpiler.cpp`: `collectNSInfo`, `collectLambdaDecls`, `collectLambdaDeclsFromHH`,
  `lineDirectiveName`, stdlib auto-detection in `main`.
