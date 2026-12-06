import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const qmlHost = path.join(root, "bin", "QmlHost.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

assert(fs.existsSync(qmlHost), `Missing ${qmlHost}`);

// 1. Verify architectural invariants in source + execute QmlHost self-test covering LaunchFollow & VirtualDesktop cloaking
const panelSrc = fs.readFileSync(path.join(root, "qmlhost", "src", "win", "panelwindow.cpp"), "utf8");
const deskSrc = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "desktop", "desktopmodel.cpp"), "utf8");
const wsSrc = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "desktop", "workspaces.cpp"), "utf8");
const lfSrc = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "desktop", "launchfollow.cpp"), "utf8");
const lflSrc = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "desktop", "launchfollowlogic.hpp"), "utf8");
const dispSrc = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "hyprland", "dispatch.cpp"), "utf8");

// Ensure restoreForeground checks cloaking / workspace before SetForegroundWindow
assert(panelSrc.includes("DWMWA_CLOAKED"), "panelwindow.cpp must check DWMWA_CLOAKED so restoreForeground never activates a cloaked Desktop-1 window");
// Ensure PanelWindow pins or syncs desktop before foregrounding
assert(panelSrc.includes("pinWindow") || panelSrc.includes("moveAnyWindow") || panelSrc.includes("moveWindow"), "panelwindow.cpp must pin/move panel window so taking keyboard focus never yanks Windows back to Desktop 1");
// Ensure VirtualDesktopBackend supports pinning or current-desktop placement
assert(wsSrc.includes("PinView") || wsSrc.includes("MoveWindowToDesktop"), "workspaces.cpp must support pinning or current-desktop placement");
// Ensure LaunchFollow hooks windowAdded and protects against ds-shim overwrite
assert(lfSrc.includes("windowAdded"), "launchfollow.cpp must listen to DesktopModel::windowAdded for foreground-locked launches");
assert(lfSrc.includes("ds-shim"), "launchfollow.cpp must guard against ds-shim overwriting an active launcher intent");
// Ensure dispatch.cpp uses process::prepare + setProcessEnvironment
assert(dispSrc.includes("setProcessEnvironment"), "dispatch.cpp exec must pass prepared environment to QProcess");
// Ensure desktopmodel.cpp does not drop DWM_CLOAKED_SHELL windows on ws == mCurrent transitions
assert(!deskSrc.includes("if (ws <= 0 || ws == this->mCurrent) return false;"), "desktopmodel.cpp still has the buggy ws == this->mCurrent DWM_CLOAKED_SHELL rejection");

const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-ws-"));
try {
  const report = path.join(tmpRoot, "selftest.txt");
  execFileSync(qmlHost, ["--self-test", "--report", report], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });
  const text = fs.readFileSync(report, "utf8");
  assert(/^0 failed/m.test(text), `QmlHost self-test failed:\n${text}`);
  console.log("GATE_WORKSPACE_LAUNCH_ALL_PASSED");
} finally {
  fs.rmSync(tmpRoot, { recursive: true, force: true });
}
