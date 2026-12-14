# Lite XL plugins for UnholyC

## `unholyc_cppview.lua` — live C++ view

Shows the C++ that `unholyc` generates for the current `.uhc` / `.uhh` file in a
read-only split to the right of the editor.

- Refreshes every time the source file is saved.
- Follows whichever UnholyC file has focus.
- Highlights and scrolls to the C++ produced by the source line under the cursor
  (uses the `#line` directives the transpiler emits).
- If `unholyc` fails, its error output is shown in the view instead.

| Command | Default key |
|---|---|
| `UnholyC: Toggle Cpp View` | `ctrl+alt+u` (macOS: `cmd+option+u`) |
| `UnholyC: Refresh Cpp View` | — |

### Install

Copy or symlink the file into your Lite XL user plugins directory:

```sh
# Linux / macOS
ln -s "$PWD/editor/litexl/unholyc_cppview.lua" ~/.config/lite-xl/plugins/
```

```bat
:: Windows
mklink "%USERPROFILE%\.config\lite-xl\plugins\unholyc_cppview.lua" "%CD%\editor\litexl\unholyc_cppview.lua"
```

Restart Lite XL (or run `Core: Restart`).

### Configuration

The transpiler is found automatically: `$UHC_HOME/bin`, `~/.local/bin`, `/usr/local/bin`,
then `PATH`. GUI apps on macOS do not inherit the shell `PATH`, which is why the
install locations are probed first. To override, in your `init.lua`:

```lua
local config = require "core.config"
config.plugins.unholyc_cppview.command     = "/path/to/unholyc"
config.plugins.unholyc_cppview.args        = { "-I", "/path/to/headers" } -- extra unholyc args
config.plugins.unholyc_cppview.sync_cursor = false                       -- disable line sync
```

### How it works

On save, the plugin runs `unholyc <file> <tmpdir>` in the background (transpile-only,
single-file mode) with the source directory as working directory, plus the flags from
the nearest `compile_flags.txt` at or above the source (the file the language server
reads; relative `-I` paths resolve against its directory), then loads the
generated `.cc` / `.hh` into the view. A `.uhc` without a `.uhh` twin is headerless: one
source is spread over several generated files, so the view shows the file's share
of `__uhc/fwd.hh`, `__uhc/X.decl.hh`, `__uhc/types.hh` (its classes and structs),
`X.hh` and `X.cc`, in that order, each under a `// ── <file>` banner. The output goes to
`$TMPDIR/unholyc-cppview/<hash of source path>/`. The `#line` directives in the
output map each C++ line back to its source line, which drives the cursor sync.

Note: the transpiler does not validate UnholyC syntax, so invalid code usually still
produces C++. Errors show up when that C++ is compiled.

## `lsp_unholyc.lua`: language server

Registers `unholyc --lsp` with the community [`lsp`](https://github.com/lite-xl/lite-xl-lsp)
plugin:

- **Completion**: `Log.` lists the members of `Log`, `c.` lists the fields of `c`'s type,
  bare words list namespaces, functions, structs, enumerators, UHC types and keywords.
  Covers the project's `.uhc`/`.uhh` files and the installed stdlib, with `///` docs.
- **Hover**: signature and doc of the symbol under the cursor.
- **Go to definition**: Cmd+click (macOS) / Ctrl+click, or F12. Jumps to the declaration
  and the implementation. (The `lsp` plugin's own `alt+d` does not fire on macOS.)
- **Diagnostics**: while you type (about 0.6 s after you stop) and on save, the project is
  transpiled with your unsaved buffer and the generated C++ is checked with
  `c++ -fsyntax-only`. Errors show on the right `.uhc`/`.uhh` line. Needs `lintplus`.

### Install

1. Install the `lsp` plugin, its `widget` library, and `lintplus` (the `lsp` plugin
   draws errors only through lintplus), either with
   [lpm](https://github.com/lite-xl/lite-xl-plugin-manager) (`lpm install lsp lintplus`) or by hand:

   ```sh
   git clone https://github.com/lite-xl/lite-xl-lsp     ~/.config/lite-xl/plugins/lsp
   git clone https://github.com/lite-xl/lite-xl-widgets ~/.config/lite-xl/libraries/widget
   git clone https://github.com/liquidev/lintplus       ~/.config/lite-xl/plugins/lintplus
   ```

2. Link the server registration (and the syntax plugin, if not done yet):

   ```sh
   ln -s "$PWD/editor/litexl/lsp_unholyc.lua"      ~/.config/lite-xl/plugins/
   ln -s "$PWD/editor/litexl/language_unholyc.lua" ~/.config/lite-xl/plugins/
   ```

3. Make sure `unholyc` is installed (`bash install.sh`): the server ships in the same binary,
   and `install.sh` also installs the stdlib sources it reads.

Restart Lite XL and open a `.uhc` file.

### Configuration

```lua
local config = require "core.config"
config.plugins.lsp_unholyc.command       = "/path/to/unholyc"        -- default: auto-detect
config.plugins.lsp_unholyc.compiler_args = { "-I/opt/include" }      -- extra flags for diagnostics (or one per line in <project>/compile_flags.txt)
config.plugins.lsp_unholyc.cxx           = "clang++"                 -- default: $CXX or c++
```
