// UnHolyC VS Code extension: starts the language server (`unholyc --lsp`).
const fs = require("fs");
const os = require("os");
const path = require("path");
const vscode = require("vscode");
const { LanguageClient } = require("vscode-languageclient/node");

let client;

// The configured path, else the usual install locations, else `unholyc` on PATH.
function findServer() {
  const configured = vscode.workspace.getConfiguration("unholyc").get("serverPath");
  if (configured) return configured;
  const exe = process.platform === "win32" ? "unholyc.exe" : "unholyc";
  const candidates = [];
  if (process.env.UHC_HOME) candidates.push(path.join(process.env.UHC_HOME, "bin", exe));
  candidates.push(path.join(os.homedir(), ".local", "bin", exe));
  if (process.platform !== "win32") candidates.push(path.join("/usr/local/bin", exe));
  for (const c of candidates) {
    if (fs.existsSync(c)) return c;
  }
  return exe;
}

function initializationOptions() {
  const cfg = vscode.workspace.getConfiguration("unholyc");
  const opts = { compilerArgs: cfg.get("compilerArgs") || [] };
  const cxx = cfg.get("cxx");
  if (cxx) opts.cxx = cxx;
  return opts;
}

async function startClient(context) {
  const command = findServer();
  client = new LanguageClient(
    "unholyc",
    "UnHolyC Language Server",
    { command, args: ["--lsp"] },
    {
      documentSelector: [{ scheme: "file", language: "unholyc" }],
      initializationOptions: initializationOptions(),
    }
  );
  try {
    await client.start();
  } catch (err) {
    vscode.window.showErrorMessage(
      `UnHolyC: could not start '${command} --lsp' (${err.message || err}). ` +
      "Set 'unholyc.serverPath' to the unholyc binary."
    );
  }
  context.subscriptions.push(client);
}

async function activate(context) {
  await startClient(context);

  context.subscriptions.push(
    vscode.commands.registerCommand("unholyc.restartServer", async () => {
      if (client) await client.stop();
      await startClient(context);
    }),
    vscode.workspace.onDidChangeConfiguration(async (e) => {
      if (e.affectsConfiguration("unholyc")) {
        if (client) await client.stop();
        await startClient(context);
      }
    })
  );
}

async function deactivate() {
  if (client) await client.stop();
}

module.exports = { activate, deactivate };
