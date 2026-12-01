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
single-file mode) with the source directory as working directory, then loads the
generated `.cc` / `.hh` into the view. The output goes to
`$TMPDIR/unholyc-cppview/<hash of source path>/`. The `#line` directives in the
output map each C++ line back to its source line, which drives the cursor sync.

Note: the transpiler does not validate UnholyC syntax, so invalid code usually still
produces C++. Errors show up when that C++ is compiled.
