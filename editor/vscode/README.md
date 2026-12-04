# UnHolyC for VS Code

Syntax highlighting plus the UnholyC language server (`unholyc --lsp`):

- **Completion**: `Log.` lists the members of `Log`, `c.` lists the fields of `c`'s type.
  Covers the workspace's `.uhc`/`.uhh` files and the installed stdlib, with `///` docs.
- **Hover**: signature and documentation.
- **Go to definition**: declaration and implementation.
- **Diagnostics**: while you type (about 0.6 s after you stop) and on save, the workspace
  is transpiled with the unsaved buffer and the generated C++ is checked with
  `c++ -fsyntax-only`; errors show on the right `.uhc`/`.uhh` line.

## Install

1. Install `unholyc` (`bash install.sh` / `install.bat` from the repo root).
2. In VS Code: *Extensions* → `…` → *Install from VSIX…* → pick `unholyc-0.2.0.vsix`,
   or run `code --install-extension editor/vscode/unholyc-0.2.0.vsix`.

## Settings

| Setting | Default | |
|---|---|---|
| `unholyc.serverPath` | auto | `unholyc` binary. Auto: `$UHC_HOME/bin`, `~/.local/bin`, `/usr/local/bin`, then `PATH` |
| `unholyc.compilerArgs` | `[]` | Extra flags for the diagnostics check (`-I`, `-D`, …). Per-project flags such as `--target=x86_64-elf` are better in a `compile_flags.txt` at the workspace root, one per line |
| `unholyc.cxx` | `""` | C++ compiler for diagnostics. Empty: `$CXX`, else `c++` |

Command: **UnHolyC: Restart Language Server**.

## Build the .vsix

```sh
cd editor/vscode
npm install
npx @vscode/vsce@3.2.1 package --allow-missing-repository --skip-license
```
