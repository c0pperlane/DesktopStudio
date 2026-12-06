import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const bin = path.join(root, "bin");
const studioExe = path.join(bin, "Studio.exe");
const runtimeExe = path.join(bin, "Runtime.exe");
const qmlHostExe = path.join(bin, "QmlHost.exe");
const lidFoldExe = path.join(bin, "LidFold.exe");
const panelsExe = path.join(bin, "Panels.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

for (const exe of [studioExe, runtimeExe, qmlHostExe, lidFoldExe, panelsExe]) {
  assert(fs.existsSync(exe), `Missing built binary: ${exe}`);
}

// 1. Static source / contract invariants across QmlHost & Studio
const popupAnchorCpp = fs.readFileSync(
  path.join(root, "qmlhost", "third_party", "quickshell", "src", "core", "popupanchor.cpp"),
  "utf8"
);
assert(
  popupAnchorCpp.includes("computePopupRepositionGeometry") && !popupAnchorCpp.includes("effectiveY < screenGeometry.left()"),
  "popupanchor.cpp still compares effectiveY against screenGeometry.left()"
);

const appbarCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "win", "appbar.cpp"), "utf8");
const panelWindowCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "win", "panelwindow.cpp"), "utf8");
assert(
  appbarCpp.includes("bool queryPos(") && panelWindowCpp.includes("onAppBarPosChangedDebounced"),
  "AppBar ABN_POSCHANGED read-only queryPos debounce guard missing"
);

const gamemodeHpp = fs.readFileSync(path.join(root, "qmlhost", "src", "host", "gamemode.hpp"), "utf8");
assert(gamemodeHpp.includes("isMonitorFullscreen"), "gamemode.hpp missing isMonitorFullscreen()");

const dispatchCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "hyprland", "dispatch.cpp"), "utf8");
assert(dispatchCpp.includes("focusmonitor"), "dispatch.cpp missing focusmonitor dispatcher");

const gpuSettingsCs = fs.readFileSync(path.join(root, "studio", "GpuSettings.cs"), "utf8");
assert(
  gpuSettingsCs.includes("if (mode == Igpu)"),
  "GpuSettings.cs should only pin Studio.exe to iGPU when mode == Igpu"
);

// 2. Execute Studio.exe --self-test (physical-pixel placement, mixed DPI, negative coords, Island & All displays)
execFileSync(studioExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

// 3. Execute Runtime.exe --self-test & --acceptance (multiMonitorValidation === true)
execFileSync(runtimeExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 120000,
  stdio: ["ignore", "pipe", "pipe"]
});
const rtTmp = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-mm-rt-"));
try {
  execFileSync(runtimeExe, ["--acceptance", rtTmp], {
    encoding: "utf8",
    timeout: 120000,
    stdio: ["ignore", "pipe", "pipe"]
  });
  const rtReport = JSON.parse(fs.readFileSync(path.join(rtTmp, "runtime-acceptance.json"), "utf8"));
  assert(rtReport.multiMonitorValidation === true, `Runtime acceptance multiMonitorValidation failed: ${JSON.stringify(rtReport)}`);
} finally {
  fs.rmSync(rtTmp, { recursive: true, force: true });
}

// 4. Execute LidFold.exe --self-test (internal display only, never folds external monitor) & Panels.exe --self-test
const lidOut = execFileSync(lidFoldExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 60000,
  stdio: ["ignore", "pipe", "pipe"]
});
assert(lidOut.includes("SELF-TEST PASSED"), `LidFold --self-test failed:\n${lidOut}`);

execFileSync(panelsExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 60000,
  stdio: ["ignore", "pipe", "pipe"]
});

// 5. Execute QmlHost.exe --self-test (multi-monitor WM, Discord wide-min split auto-flip, stable aliases, PopupPositioner)
const qmlOut = execFileSync(qmlHostExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});
assert(!qmlOut.includes("\nFAIL "), `QmlHost --self-test reported failures:\n${qmlOut}`);
assert(qmlOut.includes("0 failed"), `QmlHost --self-test did not report 0 failed:\n${qmlOut}`);
const requiredMultiMonitorChecks = [
  "PASS tiling: min size: dwindle auto-flips wide-minimum Electron (Discord) to vertical stack and tall to horizontal",
  "PASS multi-monitor: movewindow l/r moves into populated adjacent monitor without swapping across monitors",
  "PASS multi-monitor: focusmonitor, movewindow mon:, movecurrentworkspacetomonitor and swapactiveworkspaces dispatchers",
  "PASS multi-monitor: stable monitor alias preservation on left-monitor hot-plug",
  "PASS multi-monitor: monitorGone bypasses grace/busy, prunes empty spaces & parked keys, invalidates DPI minSize"
];
for (const line of requiredMultiMonitorChecks) {
  assert(qmlOut.includes(line), `QmlHost --self-test missing '${line}'`);
}

console.log("GATE_MULTIMONITOR_ALL_PASSED");
