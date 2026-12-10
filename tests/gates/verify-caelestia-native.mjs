import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const qmlHost = path.join(root, "bin", "QmlHost.exe");
const fonts = path.join(root, "bin", "fonts");
const fixture = path.join(root, "qmlhost", ".fixtures", "caelestia");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

assert(fs.existsSync(qmlHost), `Missing ${qmlHost}`);
assert(fs.existsSync(path.join(fixture, "shell.qml")), `Missing caelestia fixture at ${fixture}`);
for (const [file, min] of [
  ["MaterialSymbolsRounded.ttf", 10 * 1024 * 1024],
  ["Rubik.ttf", 200 * 1024],
  ["CaskaydiaCoveNerdFont-Regular.ttf", 2 * 1024 * 1024],
  ["MaterialSymbols-LICENSE.txt", 1000],
  ["Rubik-OFL.txt", 1000]
]) {
  const p = path.join(fonts, file);
  assert(fs.existsSync(p), `Missing bundled font/licence ${p}`);
  assert(fs.statSync(p).size >= min, `${p} is only ${fs.statSync(p).size} bytes`);
}

const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "ds-cae-native-"));
try {
  const config = path.join(tmp, "config");
  fs.cpSync(fixture, config, { recursive: true, filter: p => !p.includes(`${path.sep}.git`) });

  const compatJson = path.join(tmp, "compat.json");
  execFileSync(qmlHost, ["--apply-compat", config, "--json", compatJson], {
    encoding: "utf8",
    timeout: 120000,
    stdio: ["ignore", "pipe", "pipe"]
  });
  const compat = JSON.parse(fs.readFileSync(compatJson, "utf8"));
  assert((compat.overlays || []).length >= 1, "caelestia compat overlay did not match");
  for (const ov of compat.overlays) {
    for (const p of ov.patches || []) {
      assert(["applied", "already-applied", "not-needed"].includes(p.status), `overlay ${ov.id}/${p.id}: ${p.status}`);
    }
  }

  // Runtime check for the Hyprland 0.58 workspace address API used by caelestia @872554e.
  const addrDir = path.join(tmp, "address-shell");
  fs.mkdirSync(addrDir, { recursive: true });
  fs.writeFileSync(path.join(addrDir, "shell.qml"), `import QtQuick
import Quickshell
import Quickshell.Hyprland
ShellRoot {
    PanelWindow {
        anchors { top: true; left: true; right: true }
        implicitHeight: 40
        Component.onCompleted: {
            const ok = Hyprland.focusedWorkspace !== null
                && Hyprland.focusedWorkspace.address === "2"
                && Hyprland.focusedWorkspace.lastIpcObject.address === "2"
                && Hyprland.focusedMonitor.activeWorkspace.address === "2"
                && Hyprland.focusedMonitor.lastIpcObject.activeWorkspace.address === "2"
                && Hyprland.workspaces.values[0].address === "1"
                && Hyprland.toplevels.values.length > 0
                && Hyprland.toplevels.values[0].lastIpcObject.workspace.address !== undefined;
            console.log("ADDRESS_API_OK=" + ok);
        }
        color: "transparent"
    }
}
`);
  const addrOut = execFileSync(qmlHost, ["--render", addrDir, path.join(tmp, "addr.png"), "--fake-data", "--size", "800x100"], {
    encoding: "utf8",
    timeout: 120000,
    stdio: ["ignore", "pipe", "pipe"]
  });
  assert(addrOut.includes("ADDRESS_API_OK=true"), `Hyprland workspace address API missing:\n${addrOut}`);

  const png = path.join(tmp, "caelestia.png");
  const out = execFileSync(qmlHost, ["--render", config, png, "--fake-data", "--size", "1920x1080"], {
    encoding: "utf8",
    timeout: 240000,
    stdio: ["ignore", "pipe", "pipe"]
  });
  assert(fs.existsSync(png) && fs.statSync(png).size > 100000, "caelestia render did not produce an image");
  assert(out.includes("Configuration Loaded"), "caelestia did not load");
  assert(out.includes("Material Symbols Rounded") && out.includes("Rubik"),
    `bundled fonts were not loaded for caelestia:\n${out.split(/\r?\n/).filter(l => /font/i.test(l)).join("\n")}`);
  assert(/rendered \d+ window\(s\)/.test(out), `caelestia render failed:\n${out.slice(-2000)}`);

  console.log("GATE_CAELESTIA_NATIVE_ALL_PASSED");
} finally {
  fs.rmSync(tmp, { recursive: true, force: true });
}
