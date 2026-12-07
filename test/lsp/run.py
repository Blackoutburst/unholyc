#!/usr/bin/env python3
"""End-to-end test of `unholyc --lsp`: a scripted LSP client (stdlib only).

Usage: python3 test/lsp/run.py [path/to/unholyc]   (default: unholyc on PATH)

Creates a throwaway project, starts the server, and checks completion, hover,
definition and diagnostics against it. Exits non-zero on the first failure.
"""

import json
import os
import platform
import shutil
import subprocess
import sys
import tempfile
import threading
import queue
import time

UHC = sys.argv[1] if len(sys.argv) > 1 else (shutil.which("unholyc") or
                                               os.path.expanduser("~/.local/bin/unholyc"))

UTIL_UHH = """\
#include <uhcio.uhh>

namespace Counter {
    self {
        I32 value
        I32 step
    }
    /// Create a counter starting at zero
    /// @returns A new counter
    Counter create()
    /// Add `step` to the counter
    /// @param c Counter to bump
    U0 increment(Counter c)
}

namespace Config
{
    self
    {
        I32 width
        I32 height
    }
    Config current
}

struct Point { I32 x; I32 y }

enum Shape { CIRCLE, SQUARE }
"""

ASM_UHC = """\
U0 outb(U16 port, U8 val) {
    asm volatile ("outb %0, %1" : : "a"(val), "Nd"(port))
}
"""

UTIL_UHC = """\
#include "util.uhh"

namespace Counter {
    Counter create() {
        return { 0, 1 }
    }
    U0 increment(Counter c) {
        c.value += c.step
    }
}

Config Config.current = { 640, 480 }
"""

MAIN_OK = """\
#include <uhcio.uhh>
#include "util.uhh"

I32 main() {
    Counter c = Counter.create()
    Counter.increment(c)
    Point p = { 1, 2 }
    Log.info("%d %d %d", c.value, p.x, Config.current.width)
    return 0
}
"""

SHAPES_UHC = """\
class Vec2 {
    F32 x
    private F32 secret
    constructor(this.x, this.secret)
    /// Length squared
    F32 len2() { return this.x * this.x }
    init { F32 local = 0 }
    object {
        I32 made = 0
        Vec2 zero() { return Vec2(0, 0) }
    }
}

U0 use() {
    Vec2 v = Vec2.zero()
    F32 a = v.len2()
}
"""

# Line 5 (0-based 4) uses an undeclared identifier.
MAIN_BAD = MAIN_OK.replace("Counter.increment(c)", "Counter.increment(missingVar)")


class Client:
    def __init__(self, cmd, cwd):
        self.p = subprocess.Popen(cmd, cwd=cwd, stdin=subprocess.PIPE,
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE)
        self.next_id = 1
        self.responses = {}
        self.notifications = queue.Queue()
        self.cv = threading.Condition()
        self.stderr = []
        threading.Thread(target=self._read, daemon=True).start()
        threading.Thread(target=self._read_err, daemon=True).start()

    def _read_err(self):
        for line in self.p.stderr:
            self.stderr.append(line.decode(errors="replace").rstrip())

    def _read(self):
        f = self.p.stdout
        while True:
            length = None
            while True:
                line = f.readline()
                if not line:
                    return
                line = line.decode().strip()
                if not line:
                    break
                if line.lower().startswith("content-length:"):
                    length = int(line.split(":", 1)[1])
            msg = json.loads(f.read(length))
            if "id" in msg and "method" not in msg:
                with self.cv:
                    self.responses[msg["id"]] = msg
                    self.cv.notify_all()
            else:
                self.notifications.put(msg)

    def _send(self, msg):
        body = json.dumps(msg).encode()
        self.p.stdin.write(b"Content-Length: %d\r\n\r\n" % len(body) + body)
        self.p.stdin.flush()

    def request(self, method, params, timeout=15):
        rid = self.next_id
        self.next_id += 1
        self._send({"jsonrpc": "2.0", "id": rid, "method": method, "params": params})
        deadline = time.time() + timeout
        with self.cv:
            while rid not in self.responses:
                left = deadline - time.time()
                if left <= 0:
                    raise TimeoutError(method)
                self.cv.wait(left)
            return self.responses.pop(rid)

    def notify(self, method, params):
        self._send({"jsonrpc": "2.0", "method": method, "params": params})

    def wait_diagnostics(self, uri, timeout=60):
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                msg = self.notifications.get(timeout=max(0.1, deadline - time.time()))
            except queue.Empty:
                break
            if msg.get("method") == "textDocument/publishDiagnostics" and \
               msg["params"]["uri"] == uri:
                return msg["params"]["diagnostics"]
        raise TimeoutError("diagnostics for " + uri)


FAILS = []


def check(cond, what, detail=""):
    print(("PASS  " if cond else "FAIL  ") + what)
    if not cond:
        FAILS.append(what)
        if detail:
            print("      " + str(detail)[:600])


def uri(path):
    from urllib.parse import quote
    return "file://" + quote(os.path.realpath(path))


def pos(text, line, needle, after=True):
    """Position just after `needle` on `line` (0-based)."""
    col = text.splitlines()[line].index(needle) + (len(needle) if after else 0)
    return {"line": line, "character": col}


def main():
    tmp = tempfile.mkdtemp(prefix="uhc-lsp-test-")
    try:
        paths = {}
        for name, text in (("util.uhh", UTIL_UHH), ("util.uhc", UTIL_UHC), ("main.uhc", MAIN_BAD),
                           ("shapes.uhc", SHAPES_UHC)):
            paths[name] = os.path.join(tmp, name)
            with open(paths[name], "w") as f:
                f.write(text)

        c = Client([UHC, "--lsp"], tmp)
        r = c.request("initialize", {"processId": os.getpid(), "rootUri": uri(tmp),
                                     "capabilities": {}})
        caps = r.get("result", {}).get("capabilities", {})
        check("." in caps.get("completionProvider", {}).get("triggerCharacters", []),
              "initialize advertises completion on '.'", r)
        check(caps.get("hoverProvider") and caps.get("definitionProvider"),
              "initialize advertises hover + definition", caps)
        c.notify("initialized", {})

        main_uri = uri(paths["main.uhc"])
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": main_uri, "languageId": "unholyc", "version": 1, "text": MAIN_BAD}})

        # ---- diagnostics: error on the right .uhc line ----------------------
        diags = c.wait_diagnostics(main_uri)
        errs = [d for d in diags if d["severity"] == 1]
        check(any(d["range"]["start"]["line"] == 5 and "missingVar" in d["message"] for d in errs),
              "diagnostic: undeclared identifier reported on main.uhc line 6", diags)

        def complete(text, line, needle, doc_uri=None):
            res = c.request("textDocument/completion", {
                "textDocument": {"uri": doc_uri or main_uri}, "position": pos(text, line, needle)})
            items = res.get("result") or []
            if isinstance(items, dict):
                items = items.get("items", [])
            return {i["label"]: i for i in items}

        # ---- completion ------------------------------------------------------
        items = complete(MAIN_BAD, 7, "Log.")
        check("info" in items and "warn" in items, "completion: Log. -> stdlib members", list(items)[:20])
        if "info" in items:
            check("info(" in items["info"].get("detail", "") and "I8" in items["info"]["detail"],
                  "completion: Log.info detail is a UHC signature", items["info"])

        items = complete(MAIN_BAD, 4, "Counter.")
        check({"create", "increment"} <= set(items), "completion: Counter. -> project namespace", list(items))
        check("value" not in items, "completion: namespace does not offer instance fields", list(items))
        if "create" in items:
            doc = items["create"].get("documentation", {}).get("value", "")
            check("Create a counter" in doc, "completion: /// doc attached", items["create"])

        items = complete(MAIN_BAD, 7, "c.")
        check({"value", "step"} <= set(items), "completion: c. -> self fields of Counter", list(items))

        items = complete(MAIN_BAD, 7, "p.")
        check({"x", "y"} <= set(items), "completion: p. -> struct fields", list(items))

        items = complete(MAIN_BAD, 7, "Config.current.")
        check({"width", "height"} <= set(items), "completion: Config.current. -> namespace variable fields",
              list(items))

        items = complete(MAIN_BAD, 4, "Coun")
        check({"Counter", "Config", "Log", "I32", "Point", "CIRCLE"} <= set(items),
              "completion: bare word -> namespaces, types, structs, enumerators", sorted(items)[:30])

        # ---- classes ---------------------------------------------------------
        shapes_uri = uri(paths["shapes.uhc"])
        c.notify("textDocument/didOpen", {"textDocument": {
            "uri": shapes_uri, "languageId": "unholyc", "version": 1, "text": SHAPES_UHC}})
        items = complete(SHAPES_UHC, 15, "v.", shapes_uri)
        check({"x", "secret", "len2"} <= set(items), "completion: v. -> class fields + methods", list(items))
        check(not {"zero", "made", "local", "constructor"} & set(items),
              "completion: v. -> no statics / init locals / keywords", list(items))
        items = complete(SHAPES_UHC, 14, "Vec2.", shapes_uri)
        check({"zero", "made"} <= set(items) and "len2" not in items and "x" not in items,
              "completion: Vec2. -> object (static) members only", list(items))
        items = complete(SHAPES_UHC, 5, "this.", shapes_uri)
        check({"x", "len2"} <= set(items), "completion: this. -> enclosing class members", list(items))
        if "len2" in items:
            check("Length squared" in items["len2"].get("documentation", {}).get("value", ""),
                  "completion: /// doc on class method", items["len2"])

        # ---- hover -----------------------------------------------------------
        h = c.request("textDocument/hover", {"textDocument": {"uri": main_uri},
                                             "position": pos(MAIN_BAD, 5, "Counter.incr")})
        val = ((h.get("result") or {}).get("contents") or {}).get("value", "")
        check("U0 increment(Counter c)" in val and "Add `step`" in val,
              "hover: signature + doc of Counter.increment", val)

        h = c.request("textDocument/hover", {"textDocument": {"uri": main_uri},
                                             "position": pos(MAIN_BAD, 3, "I3")})
        val = ((h.get("result") or {}).get("contents") or {}).get("value", "")
        check("int" in val, "hover: UHC primitive type shows C++ type", val)

        # ---- definition ------------------------------------------------------
        d = c.request("textDocument/definition", {"textDocument": {"uri": main_uri},
                                                  "position": pos(MAIN_BAD, 4, "Counter.cr")})
        locs = d.get("result") or []
        files = {(os.path.basename(l["uri"]), l["range"]["start"]["line"]) for l in locs}
        check(("util.uhh", 9) in files, "definition: Counter.create -> util.uhh:10", files)
        check(("util.uhc", 3) in files, "definition: Counter.create -> util.uhc:4 (implementation)", files)

        # ---- diagnostics clear after a fix + save ----------------------------
        with open(paths["main.uhc"], "w") as f:
            f.write(MAIN_OK)
        c.notify("textDocument/didChange", {"textDocument": {"uri": main_uri, "version": 2},
                                            "contentChanges": [{"text": MAIN_OK}]})
        c.notify("textDocument/didSave", {"textDocument": {"uri": main_uri}})
        diags = c.wait_diagnostics(main_uri)
        check(not [d for d in diags if d["severity"] == 1], "diagnostic: cleared after fix + save", diags)

        # ---- live diagnostics: unsaved edits (full text, then incremental) ---
        live_bad = MAIN_OK.replace("    return 0\n", "    random stuff here\n    return 0\n")
        c.notify("textDocument/didChange", {"textDocument": {"uri": main_uri, "version": 3},
                                            "contentChanges": [{"text": live_bad}]})
        diags = c.wait_diagnostics(main_uri)
        check(any(d["severity"] == 1 and d["range"]["start"]["line"] == 8 for d in diags),
              "live diagnostic: unsaved typing reported on line 9 (no save)", diags)

        # incremental edit: delete the bad line again
        c.notify("textDocument/didChange", {"textDocument": {"uri": main_uri, "version": 4},
                                            "contentChanges": [{"range": {
                                                "start": {"line": 8, "character": 0},
                                                "end": {"line": 9, "character": 0}}, "text": ""}]})
        diags = c.wait_diagnostics(main_uri)
        check(not [d for d in diags if d["severity"] == 1],
              "live diagnostic: cleared after incremental edit", diags)

        # ---- compile_flags.txt: project flags reach the check ---------------
        # x86-only asm constraints: rejected by an arm64 host compiler, accepted once
        # compile_flags.txt names an x86 target. Needs a clang-style --target.
        probe = subprocess.run(["c++", "--target=x86_64-elf", "-ffreestanding", "-fsyntax-only",
                                "-x", "c++", "-"], input="", capture_output=True, text=True)
        if probe.returncode == 0:
            asm_path = os.path.join(tmp, "asm.uhc")
            with open(asm_path, "w") as f:
                f.write(ASM_UHC)
            asm_uri = uri(asm_path)
            c.notify("textDocument/didOpen", {"textDocument": {
                "uri": asm_uri, "languageId": "unholyc", "version": 1, "text": ASM_UHC}})
            diags = c.wait_diagnostics(asm_uri)
            if platform.machine().lower() not in ("x86_64", "amd64", "i386", "i686"):
                check(any("constraint" in d["message"] for d in diags),
                      "compile_flags.txt: x86 asm rejected on non-x86 host without it", diags)
            with open(os.path.join(tmp, "compile_flags.txt"), "w") as f:
                f.write("# target of the real build\n--target=x86_64-elf\n-ffreestanding\n")
            c.notify("textDocument/didSave", {"textDocument": {"uri": asm_uri}})
            diags = c.wait_diagnostics(asm_uri)
            check(not [d for d in diags if d["severity"] == 1],
                  "compile_flags.txt: --target / -ffreestanding used by the check", diags)
            os.remove(os.path.join(tmp, "compile_flags.txt"))
        else:
            print("SKIP  compile_flags.txt (c++ has no --target=x86_64-elf)")

        # ---- headerless project (no .uhh): whole-project transpile + overlay ----
        hl = tempfile.mkdtemp(prefix="uhc-lsp-hl-")
        try:
            lib_src = "namespace Lib {\n    I32 answer() { return 42 }\n}\n"
            app_src = "I32 main() {\n    return Lib.answer()\n}\n"
            for name, text in (("lib.uhc", lib_src), ("app.uhc", app_src)):
                with open(os.path.join(hl, name), "w") as f:
                    f.write(text)
            h = Client([UHC, "--lsp"], hl)
            h.request("initialize", {"processId": os.getpid(), "rootUri": uri(hl), "capabilities": {}})
            h.notify("initialized", {})
            app_uri = uri(os.path.join(hl, "app.uhc"))
            h.notify("textDocument/didOpen", {"textDocument": {
                "uri": app_uri, "languageId": "unholyc", "version": 1, "text": app_src}})
            diags = h.wait_diagnostics(app_uri)
            check(not [d for d in diags if d["severity"] == 1],
                  "headerless: call into another file has no header and no error", diags)
            bad = app_src.replace("Lib.answer()", "Lib.nope()")
            h.notify("textDocument/didChange", {"textDocument": {"uri": app_uri, "version": 2},
                                                "contentChanges": [{"text": bad}]})
            diags = h.wait_diagnostics(app_uri)
            check(any(d["severity"] == 1 and d["range"]["start"]["line"] == 1 for d in diags),
                  "headerless: unsaved edit checked through --overlay (line 2)", diags)
            # compile_flags.txt: relative include dirs resolve against its own directory
            os.makedirs(os.path.join(hl, "third", "inc"))
            with open(os.path.join(hl, "third", "inc", "extra.h"), "w") as f:
                f.write("#define EXTRA_ANSWER 42\n")
            with open(os.path.join(hl, "compile_flags.txt"), "w") as f:
                f.write("-isystem\nthird/inc\n")
            inc_src = "#include <extra.h>\n\nI32 main() {\n    return EXTRA_ANSWER\n}\n"
            h.notify("textDocument/didChange", {"textDocument": {"uri": app_uri, "version": 3},
                                                "contentChanges": [{"text": inc_src}]})
            diags = h.wait_diagnostics(app_uri)
            check(not [d for d in diags if d["severity"] == 1],
                  "compile_flags.txt: relative -isystem resolved against its directory", diags)
            h.request("shutdown", None)
            h.notify("exit", None)
        finally:
            shutil.rmtree(hl, ignore_errors=True)

        # ---- protocol --------------------------------------------------------
        r = c.request("workspace/unknownThing", {})
        check(r.get("error", {}).get("code") == -32601, "unknown request -> MethodNotFound", r)

        r = c.request("shutdown", None)
        check("error" not in r, "shutdown", r)
        c.notify("exit", None)
        try:
            rc = c.p.wait(timeout=10)
        except subprocess.TimeoutExpired:
            rc = None
            c.p.kill()
        check(rc == 0, "exit after shutdown -> code 0", rc)
        if FAILS:
            print("\nserver stderr:\n  " + "\n  ".join(c.stderr[-20:]))
    finally:
        shutil.rmtree(tmp, ignore_errors=True)

    print("\n%d failed" % len(FAILS) if FAILS else "\nAll LSP checks passed.")
    sys.exit(1 if FAILS else 0)


if __name__ == "__main__":
    main()
