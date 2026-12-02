-- mod-version:3
--
-- Registers the UnholyC language server (`unholyc --lsp`) with the Lite XL
-- `lsp` plugin: completion (`Log.` -> members), hover docs, go to definition,
-- and compiler errors on the right .uhc / .uhh line.
--
-- Requires the community plugins `lsp` and `widget` (see README.md).
--
-- Config (in your init.lua):
--   config.plugins.lsp_unholyc.command       = "/path/to/unholyc"
--   config.plugins.lsp_unholyc.compiler_args = { "-I/opt/include", "-DDEBUG" }
--   config.plugins.lsp_unholyc.cxx           = "clang++"

local core   = require "core"
local common = require "core.common"
local config = require "core.config"

local ok, lsp = pcall(require, "plugins.lsp")
if not ok then
  core.warn("lsp_unholyc: the 'lsp' plugin is not installed; UnholyC language server disabled")
  return
end

config.plugins.lsp_unholyc = common.merge({
  -- unholyc binary; nil = auto-detect
  command = nil,
  -- extra flags for the `c++ -fsyntax-only` check behind diagnostics
  compiler_args = {},
  -- C++ compiler for diagnostics; nil = $CXX or c++
  cxx = nil,
}, config.plugins.lsp_unholyc)

local function find_unholyc()
  local c = config.plugins.lsp_unholyc.command
  if c and c ~= "" then return c end
  -- GUI apps often do not inherit the shell PATH (macOS in particular), so the
  -- usual install locations are probed before falling back to plain "unholyc".
  local exe  = PLATFORM == "Windows" and "unholyc.exe" or "unholyc"
  local home = os.getenv("HOME") or os.getenv("USERPROFILE")
  local candidates = {}
  if os.getenv("UHC_HOME") then
    table.insert(candidates, os.getenv("UHC_HOME") .. PATHSEP .. "bin" .. PATHSEP .. exe)
  end
  if home then
    table.insert(candidates, home .. PATHSEP .. ".local" .. PATHSEP .. "bin" .. PATHSEP .. exe)
  end
  table.insert(candidates, "/usr/local/bin/" .. exe)
  for _, path in ipairs(candidates) do
    if system.get_file_info(path) then return path end
  end
  return exe
end

local init_options = { compilerArgs = config.plugins.lsp_unholyc.compiler_args }
if config.plugins.lsp_unholyc.cxx then
  init_options.cxx = config.plugins.lsp_unholyc.cxx
end

lsp.add_server {
  name          = "unholyc",
  language      = "unholyc",
  file_patterns = { "%.uhc$", "%.uhh$" },
  command       = { find_unholyc(), "--lsp" },
  init_options  = init_options,
  verbose       = false,
}

-- The lsp plugin only draws diagnostics through lintplus.
if config.plugins.lintplus ~= false then
  local has_lintplus = pcall(require, "plugins.lintplus")
  if not has_lintplus then
    core.warn("lsp_unholyc: install the 'lintplus' plugin to see UnholyC errors in the editor "
      .. "(git clone https://github.com/liquidev/lintplus ~/.config/lite-xl/plugins/lintplus)")
  end
end

-- Go to definition: Cmd+click (macOS) / Ctrl+click elsewhere, and F12, in UnholyC
-- files. The lsp plugin's own `alt+d` never fires on macOS, where Lite XL names
-- that key "option". In other files the click falls through to the default
-- binding (Ctrl+click = add a cursor).
local command = require "core.command"
local keymap  = require "core.keymap"
local DocView = require "core.docview"

local function is_uhc(view)
  return view and view:extends(DocView) and view.doc and view.doc.abs_filename
     and (view.doc.abs_filename:match("%.uhc$") or view.doc.abs_filename:match("%.uhh$"))
end

command.add(function(x, y)
  local view = core.active_view
  if not is_uhc(view) or not x then return false end
  return true, view, x, y
end, {
  ["unholyc:goto-definition-at-click"] = function(view, x, y)
    local line, col = view:resolve_screen_position(x, y)
    view.doc:set_selection(line, col)
    command.perform("lsp:goto-definition")
  end,
})

command.add(function()
  return is_uhc(core.active_view)
end, {
  ["unholyc:goto-definition"] = function()
    command.perform("lsp:goto-definition")
  end,
})

keymap.add {
  [PLATFORM == "Mac OS X" and "cmd+1lclick" or "ctrl+1lclick"] = "unholyc:goto-definition-at-click",
  ["f12"] = "unholyc:goto-definition",
}
