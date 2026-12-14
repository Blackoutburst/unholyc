-- mod-version:3
--
-- UnholyC C++ view for Lite XL.
--
-- Shows the C++ that unholyc generates for the current .uhc / .uhh file in a
-- read-only split. The view is refreshed every time the source is saved and
-- follows whichever UnholyC file is focused. The generated code carries #line
-- directives, so the C++ lines produced by the source line under the cursor
-- are highlighted and scrolled into view.
--
-- Command:    UnholyC: Toggle Cpp View   (ctrl+alt+u, cmd+option+u on macOS)
--             UnholyC: Refresh Cpp View
--
-- Flags from the nearest compile_flags.txt (same file the language server and
-- clangd read, one flag per line) are passed to unholyc too, so -ffreestanding
-- and -I paths match the real build.
--
-- Config (in your init.lua):
--   config.plugins.unholyc_cppview.command = "/path/to/unholyc"
--   config.plugins.unholyc_cppview.args    = { "-I", "/some/include" }
--   config.plugins.unholyc_cppview.sync_cursor = false

local core     = require "core"
local common   = require "core.common"
local config   = require "core.config"
local command  = require "core.command"
local keymap   = require "core.keymap"
local Doc      = require "core.doc"
local DocView  = require "core.docview"

-- ---------------------------------------------------------------------------
-- Config
-- ---------------------------------------------------------------------------

local function default_command()
  -- GUI apps often do not inherit the shell PATH (macOS in particular), so the
  -- usual install locations are probed before falling back to plain "unholyc".
  local exe   = PLATFORM == "Windows" and "unholyc.exe" or "unholyc"
  local home  = os.getenv("HOME") or os.getenv("USERPROFILE")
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

config.plugins.unholyc_cppview = common.merge({
  -- unholyc binary; nil = auto-detect
  command = nil,
  -- extra arguments passed after `<file> <outdir>` (e.g. -I paths)
  args = {},
  -- highlight + scroll to the C++ produced by the source line under the cursor
  sync_cursor = true,
  config_spec = {
    name = "UnholyC C++ View",
    {
      label = "Transpiler",
      description = "Path to the unholyc binary. Empty = auto-detect.",
      path = "command",
      type = "string",
      default = "",
    },
    {
      label = "Sync Cursor",
      description = "Highlight the generated C++ for the source line under the cursor.",
      path = "sync_cursor",
      type = "toggle",
      default = true,
    },
  },
}, config.plugins.unholyc_cppview)

local function conf() return config.plugins.unholyc_cppview end

local function transpiler_command()
  local c = conf().command
  if c and c ~= "" then return c end
  return default_command()
end

-- ---------------------------------------------------------------------------
-- Helpers
-- ---------------------------------------------------------------------------

local function is_uhc_doc(doc)
  local f = doc and doc.abs_filename
  return f ~= nil and (f:match("%.uhc$") or f:match("%.uhh$")) ~= nil
end

local function basename(path)
  return path:match("[^/\\]*$")
end

local function dirname(path)
  return path:match("^(.*)[/\\][^/\\]*$") or "."
end

-- Small stable hash so each source file gets its own output directory.
local function hash(s)
  local h = 5381
  for i = 1, #s do h = (h * 33 + s:byte(i)) % 4294967296 end
  return string.format("%08x", h)
end

local function temp_root()
  local tmp = os.getenv("TMPDIR") or os.getenv("TEMP") or os.getenv("TMP")
  if not tmp or tmp == "" then tmp = PLATFORM == "Windows" and USERDIR or "/tmp" end
  return (tmp:gsub("[/\\]$", "")) .. PATHSEP .. "unholyc-cppview"
end

local function output_path(src)
  local dir = temp_root() .. PATHSEP .. hash(src)
  local ext = src:match("%.uhh$") and ".hh" or ".cc"
  return dir, dir .. PATHSEP .. basename(src):gsub("%.uh[ch]$", "") .. ext
end

local function read_file(path)
  local fp = io.open(path, "rb")
  if not fp then return nil end
  local text = fp:read("*a")
  fp:close()
  return text
end

local function is_absolute(path)
  return path:match("^[/\\]") or path:match("^%a:[/\\]")
end

-- Flags from the closest compile_flags.txt at or above the source's directory
-- (clangd's lookup). Read on every run, so edits apply on the next save. A
-- relative -I is resolved against the file's directory: unholyc runs in the
-- source directory, which may be a subdirectory.
local function project_flags(src)
  local dir = dirname(src)
  while true do
    local file = dir .. PATHSEP .. "compile_flags.txt"
    local text = read_file(file)
    if text then
      local flags, pending_i = {}, false
      for line in (text .. "\n"):gmatch("(.-)\r?\n") do
        line = line:match("^%s*(.-)%s*$")
        if line ~= "" and line:sub(1, 1) ~= "#" then
          if pending_i then
            if not is_absolute(line) then line = dir .. PATHSEP .. line end
            pending_i = false
          elseif line == "-I" then
            pending_i = true
          elseif line:sub(1, 2) == "-I" and not is_absolute(line:sub(3)) then
            line = "-I" .. dir .. PATHSEP .. line:sub(3)
          end
          table.insert(flags, line)
        end
      end
      return flags
    end
    local parent = dirname(dir)
    if parent == dir or parent == "." or parent == "" then return {} end
    dir = parent
  end
end

-- ---------------------------------------------------------------------------
-- Headerless projects
-- ---------------------------------------------------------------------------

-- A headerless project spreads one source file over several generated files:
-- shared layers (__uhc/fwd.hh, __uhc/types.hh) holding every file's types,
-- plus X.decl.hh, X.hh and X.cc. The view shows the source's share of each,
-- in include order, under a banner line per file.

local BANNER = "// ── "

-- Lines of a shared layer that belong to `want`: each block there opens with
-- `#line N "file"`. The generated uhc_tostring fallback guard is skipped.
local function shared_part(text, want)
  local out, cur, skip = {}, nil, false
  for line in (text .. "\n"):gmatch("(.-)\r?\n") do
    local f = line:match('^#line%s+%d+%s+"(.-)"')
    if f then cur = basename(f) end
    if line:match("^#ifndef UHC_TOSTRING_DEFINED") then skip = true end
    if not skip and cur == want then table.insert(out, line) end
    if skip and line:match("^#endif") then skip = false end
  end
  -- Drop #line directives left with nothing after them.
  while #out > 0 and (out[#out]:match("^%s*$") or out[#out]:match("^#line")) do
    table.remove(out)
  end
  return out
end

-- Own file of the layer, minus `#pragma once`, leading blank lines and the
-- uhc_tostring fallback guard.
local function own_part(text)
  local out, skip = {}, false
  for line in (text .. "\n"):gmatch("(.-)\r?\n") do
    if line:match("^#ifndef UHC_TOSTRING_DEFINED") then skip = true end
    if not skip and not (#out == 0 and (line:match("^#pragma once") or line:match("^%s*$"))) then
      table.insert(out, line)
    end
    if skip and line:match("^#endif") then skip = false end
  end
  while #out > 0 and out[#out]:match("^%s*$") do table.remove(out) end
  return out
end

-- Combined view for `src`, or nil when the output is not headerless.
local function headerless_view(out_dir, src)
  local gen = out_dir .. PATHSEP .. "__uhc" .. PATHSEP
  if not system.get_file_info(gen .. "types.hh") then return nil end
  -- A hand-written header (mixed project) is transpiled as is: show its .hh alone
  if src:match("%.uhh$") then return nil end
  -- So is a .uhc with a .uhh twin: no generated layers of its own
  if system.get_file_info((src:gsub("%.uhc$", ".uhh"))) then return nil end
  local want = basename(src)
  local stem = want:gsub("%.uh[ch]$", "")
  local parts = {
    { "__uhc/fwd.hh",            gen .. "fwd.hh",   true },
    { "__uhc/" .. stem .. ".decl.hh", gen .. stem .. ".decl.hh", false },
    { "__uhc/types.hh",          gen .. "types.hh", true },
    { stem .. ".hh",             out_dir .. PATHSEP .. stem .. ".hh", false },
    { stem .. ".cc",             out_dir .. PATHSEP .. stem .. ".cc", false },
  }
  local out = {}
  for _, p in ipairs(parts) do
    local text = read_file(p[2])
    local lines = text and (p[3] and shared_part(text, want) or own_part(text)) or {}
    local skip = #lines == 0 or (#lines == 1 and lines[1]:match("^#include"))
    if p[1] == stem .. ".cc" then skip = #lines == 0 end
    if not skip then
      if #out > 0 then table.insert(out, "") end
      table.insert(out, BANNER .. p[1])
      for _, l in ipairs(lines) do table.insert(out, l) end
    end
  end
  return table.concat(out, "\n") .. "\n"
end

-- ---------------------------------------------------------------------------
-- Read-only document holding the generated C++
-- ---------------------------------------------------------------------------

local CppDoc = Doc:extend()

function CppDoc:new(source_name)
  -- new_file = true: nothing is loaded from disk by the base constructor.
  CppDoc.super.new(self, nil, nil, true)
  self.source_name = source_name
  self.src_to_out = {}
end

-- Named after the generated file (window.uhc → window.cc) so icon plugins such
-- as devicons, which key on the extension at the end of the name, show C++.
function CppDoc:get_name()
  local src = self.source_name or "?"
  local ext = src:match("%.uhh$") and ".hh" or ".cc"
  return "preview · " .. src:gsub("%.uh[ch]$", "") .. ext
end

function CppDoc:is_dirty() return false end
function CppDoc:save() end
function CppDoc:insert() end
function CppDoc:remove() end
function CppDoc:text_input() end
function CppDoc:ime_text_editing() end
function CppDoc:raw_insert() end
function CppDoc:raw_remove() end

-- Replace the content. `syntax_path` picks the highlighter (.cc → C++).
function CppDoc:set_content(text, syntax_path, source_file)
  local lines = {}
  for line in (text .. "\n"):gmatch("(.-)\r?\n") do
    table.insert(lines, line .. "\n")
  end
  -- gmatch on "x\n" + "\n" yields a trailing empty line; drop it.
  if #lines > 1 and lines[#lines] == "\n" then table.remove(lines) end
  if #lines == 0 then lines = { "\n" } end

  local sel_line = self:get_selection()
  self:reset()
  self.lines = lines
  for i = 1, #lines do self.highlighter.lines[i] = false end
  self.filename = syntax_path
  self:reset_syntax()
  self:set_selection(math.min(sel_line, #lines), 1)

  self:build_line_map(source_file)
end

-- Map source line → { first, last } output line, from the #line directives.
function CppDoc:build_line_map(source_file)
  self.src_to_out = {}
  if not source_file then return end
  local want = basename(source_file)
  local cur, cur_file
  for i, line in ipairs(self.lines) do
    local n, f = line:match('^#line%s+(%d+)%s+"(.-)"')
    if line:sub(1, #BANNER) == BANNER then
      cur = nil -- a new generated file starts
    elseif n then
      cur, cur_file = tonumber(n), basename(f)
    elseif cur then
      if cur_file == want then
        local r = self.src_to_out[cur]
        if r then r[2] = i else self.src_to_out[cur] = { i, i } end
      end
      cur = cur + 1
    end
  end
end

-- ---------------------------------------------------------------------------
-- State
-- ---------------------------------------------------------------------------

local state = {
  view = nil,        -- DocView showing the CppDoc
  doc = nil,         -- the CppDoc
  source_view = nil, -- DocView of the UnholyC file being mirrored
  generation = 0,    -- bumps on every run; stale results are dropped
  last_line = nil,   -- last synced source line
}

-- DocView that forgets the plugin state when its tab is closed.
local CppView = DocView:extend()

function CppView:try_close(do_close)
  do_close()
  if state.view == self then
    state.view, state.doc, state.source_view = nil, nil, nil
  end
end

-- The view clears state.view itself when its tab closes (CppView:try_close),
-- so no node-tree walk is needed here: the tree is briefly inconsistent while
-- Node:split() runs, and this is called from update/set_active_view hooks.
local function view_is_open()
  return state.view ~= nil
end

local function sync_cursor(force)
  if not conf().sync_cursor or not view_is_open() or not state.source_view then return end
  local line = state.source_view.doc:get_selection()
  if line == state.last_line and not force then return end
  state.last_line = line
  local range = state.doc.src_to_out[line]
  if not range then return end
  local first, last = range[1], range[2]
  state.doc:set_selection(last, #state.doc.lines[last], first, 1)
  state.view:scroll_to_line(first, true)
end

-- ---------------------------------------------------------------------------
-- Transpile
-- ---------------------------------------------------------------------------

local function refresh()
  if not view_is_open() or not state.source_view then return end
  local src = state.source_view.doc.abs_filename
  if not src then return end

  state.generation = state.generation + 1
  local gen = state.generation
  local out_dir, out_file = output_path(src)
  local doc = state.doc
  doc.source_name = basename(src)

  core.add_thread(function()
    common.mkdirp(out_dir)
    os.remove(out_file) -- never show a stale result after a failed run

    local cmd = { transpiler_command(), src, out_dir }
    for _, a in ipairs(project_flags(src)) do table.insert(cmd, a) end
    for _, a in ipairs(conf().args or {}) do table.insert(cmd, a) end

    -- cwd = source dir: #line paths come out as plain file names.
    local ok, proc = pcall(process.start, cmd, {
      cwd = dirname(src),
      stdout = process.REDIRECT_PIPE,
      stderr = process.REDIRECT_STDOUT,
    })
    if not ok or not proc then
      if gen == state.generation then
        doc:set_content("// unholyc C++ view: could not start '" .. cmd[1] .. "'\n// "
          .. tostring(proc) .. "\n//\n// Set config.plugins.unholyc_cppview.command"
          .. " to the unholyc binary.", out_file)
      end
      return
    end

    local chunks = {}
    while proc:running() do
      local s = proc:read_stdout()
      if s and s ~= "" then table.insert(chunks, s) end
      coroutine.yield(0.02)
    end
    repeat
      local s = proc:read_stdout()
      if s and s ~= "" then table.insert(chunks, s) end
    until not s or s == ""

    if gen ~= state.generation or not view_is_open() then return end

    local rc = proc:returncode()
    local text = nil
    if rc == 0 then text = headerless_view(out_dir, src) or read_file(out_file) end
    if text then
      doc:set_content(text, out_file, src)
      state.last_line = nil
      sync_cursor(true)
    else
      local msg = table.concat(chunks)
      local body = {}
      for l in (msg .. "\n"):gmatch("(.-)\r?\n") do table.insert(body, "// " .. l) end
      doc:set_content("// unholyc failed (exit " .. tostring(rc) .. ")\n"
        .. table.concat(body, "\n"), out_file)
    end
    core.redraw = true
  end)
end

-- ---------------------------------------------------------------------------
-- Open / close
-- ---------------------------------------------------------------------------

local function open_for(src_view)
  local node = core.root_view.root_node:get_node_for_view(src_view)
  if not node then return end
  state.doc = CppDoc(basename(src_view.doc.abs_filename))
  state.view = CppView(state.doc)
  state.source_view = src_view
  state.last_line = nil
  node:split("right", state.view)
  core.set_active_view(src_view)
  refresh()
end

local function forget()
  state.view, state.doc, state.source_view = nil, nil, nil
end

local function close_view()
  local view = state.view
  forget()
  local node = view and core.root_view.root_node:get_node_for_view(view)
  if node then node:close_view(core.root_view.root_node, view) end
end

-- ---------------------------------------------------------------------------
-- Hooks
-- ---------------------------------------------------------------------------

local doc_save = Doc.save
function Doc:save(...)
  local res = doc_save(self, ...)
  if view_is_open() and state.source_view and state.source_view.doc == self then
    refresh()
  end
  return res
end

-- Follow the focused UnholyC file.
local set_active_view = core.set_active_view
function core.set_active_view(view)
  set_active_view(view)
  if view_is_open() and view ~= state.view and view:is(DocView)
     and is_uhc_doc(view.doc) and view ~= state.source_view then
    state.source_view = view
    state.last_line = nil
    refresh()
  end
end

local docview_update = DocView.update
function DocView:update(...)
  docview_update(self, ...)
  if self == state.source_view then sync_cursor(false) end
end

-- ---------------------------------------------------------------------------
-- Commands
-- ---------------------------------------------------------------------------

command.add(function()
  local v = core.active_view
  return view_is_open() or (v and v:is(DocView) and is_uhc_doc(v.doc)), v
end, {
  ["unholyc:toggle-cpp-view"] = function(v)
    if view_is_open() then close_view() else open_for(v) end
  end,
})

command.add(function() return view_is_open() end, {
  ["unholyc:refresh-cpp-view"] = function() refresh() end,
})

-- macOS names the Option key "option", not "alt" (see core/modkeys-macos.lua).
if PLATFORM == "Mac OS X" then
  keymap.add { ["cmd+option+u"] = "unholyc:toggle-cpp-view" }
else
  keymap.add { ["ctrl+alt+u"] = "unholyc:toggle-cpp-view" }
end
