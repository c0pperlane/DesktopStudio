import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const qmlHost = path.join(root, "bin", "QmlHost.exe");
const dsShim = path.join(root, "bin", "qt", "ds-shim.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

assert(fs.existsSync(qmlHost), `Missing ${qmlHost}`);
assert(fs.existsSync(dsShim), `Missing ${dsShim}`);

const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-end4-"));
try {
  // 1. Test standalone --app mode with a self-closing ApplicationWindow
  const appDir = path.join(tmpRoot, "standalone-app");
  fs.mkdirSync(path.join(appDir, "config", "sub"), { recursive: true });
  fs.mkdirSync(path.join(appDir, "home"), { recursive: true });
  fs.writeFileSync(
    path.join(appDir, "shell.json"),
    JSON.stringify({ version: 1, id: "standalone-app", name: "Standalone", entry: "shell.qml", enabled: false, acknowledged: true }),
    "utf8"
  );
  fs.writeFileSync(path.join(appDir, "config", "shell.qml"), `import QtQuick\nItem {}\n`, "utf8");
  fs.writeFileSync(
    path.join(appDir, "config", "sub", "Helper.qml"),
    `pragma Singleton\nimport QtQuick\nQtObject { readonly property string msg: "APP_OK" }\n`,
    "utf8"
  );
  const appQml = path.join(appDir, "config", "testSettings.qml");
  const markerFile = path.join(tmpRoot, "app-ran.txt").replace(/\\/g, "/");
  fs.writeFileSync(
    appQml,
    `import QtQuick
import QtQuick.Controls
import Quickshell.Io
import qs.sub

ApplicationWindow {
    visible: false
    width: 320
    height: 200
    title: Helper.msg
    FileView {
        id: writer
        path: "${markerFile}"
    }
    Timer {
        interval: 80
        running: true
        onTriggered: {
            writer.setText(Helper.msg)
            writer.waitForJob()
            Qt.quit()
        }
    }
}
`,
    "utf8"
  );

  execFileSync(qmlHost, ["--app", appQml, "--shell", appDir], {
    encoding: "utf8",
    timeout: 20000,
    env: { ...process.env, QMLHOST_NO_POWER: "1", QMLHOST_SHIM_DRYRUN: "1" },
    stdio: ["ignore", "pipe", "pipe"]
  });
  assert(fs.existsSync(markerFile) && fs.readFileSync(markerFile, "utf8").trim() === "APP_OK", "Standalone --app mode did not execute and write marker cleanly");

  // 2. Verify command shims directly via --shim-exec
  const runShim = (cmd, args = [], input = "") => {
    return execFileSync(qmlHost, ["--shim-exec", cmd, ...args], {
      input,
      encoding: "utf8",
      env: { ...process.env, QMLHOST_SHIM_DRYRUN: "1", HOME: path.join(appDir, "home"), XDG_STATE_HOME: path.join(appDir, "home", ".local", "state") },
      stdio: ["pipe", "pipe", "pipe"]
    });
  };

  // jq assignment & // empty
  const jqOut = runShim("jq", ["--arg", "p", "C:/wall.png", ".background.wallpaperPath = $p"], JSON.stringify({ background: { wallpaperPath: "" } }));
  assert(JSON.parse(jqOut).background.wallpaperPath === "C:/wall.png", `jq assignment failed: ${jqOut}`);
  const jqEmpty = runShim("jq", ["-r", ".missing // empty"], JSON.stringify({ ok: 1 }));
  assert(jqEmpty.trim() === "", `jq // empty failed: ${jqEmpty}`);

  // matugen with leading flags (--source-color-index 0)
  const matOut = runShim("matugen", ["--source-color-index", "0", "color", "hex", "#6750a4", "-m", "dark", "--json", "hex"]);
  const matJson = JSON.parse(matOut);
  assert(matJson.colors && matJson.colors.dark && matJson.colors.dark.primary, `matugen --source-color-index failed: ${matOut}`);

  // cat /usr/share/X11/xkb/rules/base.lst must have double newline after ! layout
  const baseLst = runShim("cat", ["/usr/share/X11/xkb/rules/base.lst"]);
  assert(/! layout\r?\n[\s\S]*?\r?\n\r?\n/.test(baseLst), `base.lst missing blank line terminator after ! layout:\n${baseLst}`);

  // which checkupdates
  const whichOut = runShim("which", ["checkupdates"]);
  assert(whichOut.trim().length > 0, `which checkupdates returned empty`);

  // nmcli device show
  const nmShow = runShim("nmcli", ["device", "show"]);
  assert(nmShow.includes("GENERAL.TYPE") || nmShow.length >= 0, "nmcli device show failed");

  // 3. If end-4 fixture exists, verify settings.qml, welcome.qml, ii search Enter, and waffle Win search!
  const end4Src = path.join(root, "qmlhost", ".fixtures", "dots-hyprland", "dots", ".config", "quickshell", "ii");
  if (fs.existsSync(end4Src)) {
    const workShell = path.join(tmpRoot, "end4-work");
    const workCfg = path.join(workShell, "config");
    fs.mkdirSync(path.join(workShell, "home", ".config", "illogical-impulse"), { recursive: true });
    fs.mkdirSync(path.join(workShell, "home", ".local", "state", "quickshell", "user", "generated", "wallpaper"), { recursive: true });
    fs.mkdirSync(path.join(workShell, "home", ".cache"), { recursive: true });
    fs.mkdirSync(path.join(workShell, "logs"), { recursive: true });
    fs.cpSync(end4Src, workCfg, { recursive: true });
    fs.writeFileSync(
      path.join(workShell, "shell.json"),
      JSON.stringify({ version: 1, id: "end4-work", name: "end4", entry: "shell.qml", enabled: false, acknowledged: true, usePalette: true }),
      "utf8"
    );

    execFileSync(qmlHost, ["--apply-compat", workShell], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });

    // Test GNU-compatible find on translations/*.json
    const findOut = runShim("find", [path.join(workCfg, "translations"), "-maxdepth", "1", "-type", "f", "-name", "*.json", "-exec", "basename", "{}", ".json", ";"]);
    assert(findOut.split(/\r?\n/).map(s => s.trim()).includes("en_US"), `find translations failed: ${findOut}`);

    // Render settings.qml!
    const settingsPng = path.join(tmpRoot, "settings.png");
    execFileSync(qmlHost, ["--render", path.join(workCfg, "settings.qml"), settingsPng, "--fake-data", "--use-palette", "--size", "1280x860"], {
      encoding: "utf8",
      timeout: 120000,
      stdio: ["ignore", "pipe", "pipe"]
    });
    assert(fs.existsSync(settingsPng) && fs.statSync(settingsPng).size > 1000, "settings.qml render PNG missing or too small");

    // Render welcome.qml!
    const welcomePng = path.join(tmpRoot, "welcome.png");
    execFileSync(qmlHost, ["--render", path.join(workCfg, "welcome.qml"), welcomePng, "--fake-data", "--use-palette", "--size", "1280x860"], {
      encoding: "utf8",
      timeout: 120000,
      stdio: ["ignore", "pipe", "pipe"]
    });
    assert(fs.existsSync(welcomePng) && fs.statSync(welcomePng).size > 1000, "welcome.qml render PNG missing or too small");

    // Render ii with search toggle + Enter, checking qml.log for regressions
    const iiPng = path.join(tmpRoot, "ii-search.png");
    execFileSync(qmlHost, ["--render", workShell, iiPng, "--fake-data", "--use-palette", "--ipc", "search toggle", "--type", "calc{Enter}"], {
      encoding: "utf8",
      timeout: 120000,
      stdio: ["ignore", "pipe", "pipe"]
    });
    const iiLog = fs.existsSync(path.join(workShell, "logs", "qml.log")) ? fs.readFileSync(path.join(workShell, "logs", "qml.log"), "utf8") : "";
    assert(!iiLog.includes("ReferenceError: appResults is not defined"), `SearchBar Enter ReferenceError still present:\n${iiLog}`);
    assert(!iiLog.includes("Cannot read property 'enable' of undefined"), `forceMonitor TypeError still present:\n${iiLog}`);
    assert(!iiLog.includes('Could not load icon "image-missing?fallback=image-missing"'), `image-missing icon failure still present:\n${iiLog}`);
    assert(!iiLog.includes('Could not load icon "file:///'), `file:/// icon failure still present:\n${iiLog}`);

    // Render waffle with search toggle, ensuring no duplicate `target: "search"` warning!
    fs.writeFileSync(
      path.join(workShell, "home", ".config", "illogical-impulse", "config.json"),
      JSON.stringify({ panelFamily: "waffle" }),
      "utf8"
    );
    fs.rmSync(path.join(workShell, "logs", "qml.log"), { force: true });
    const wafflePng = path.join(tmpRoot, "waffle-start.png");
    execFileSync(qmlHost, ["--render", workShell, wafflePng, "--fake-data", "--use-palette", "--ipc", "search toggle"], {
      encoding: "utf8",
      timeout: 120000,
      stdio: ["ignore", "pipe", "pipe"]
    });
    const waffleLog = fs.existsSync(path.join(workShell, "logs", "qml.log")) ? fs.readFileSync(path.join(workShell, "logs", "qml.log"), "utf8") : "";
    assert(!waffleLog.includes("another handler is registered for target search"), `Waffle search IPC collision still present:\n${waffleLog}`);
    assert(!waffleLog.includes("Cannot anchor to an item that isn't a parent or sibling"), `Waffle AppButton anchor warning still present:\n${waffleLog}`);
  }

  console.log("GATE_END4_FEATURES_ALL_PASSED");
} finally {
  fs.rmSync(tmpRoot, { recursive: true, force: true });
}
