import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const bin = path.join(root, "bin");
const studioExe = path.join(bin, "Studio.exe");
const runtimeExe = path.join(bin, "Runtime.exe");
const qmlHostExe = path.join(bin, "QmlHost.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

for (const exe of [studioExe, runtimeExe, qmlHostExe]) {
  assert(fs.existsSync(exe), `Missing built binary: ${exe}`);
}

// 1. Verify Studio DesktopSwitchSettings & UI wiring across Windows Widgets and QML Dotfiles
const dsSettingsPath = path.join(root, "studio", "DesktopSwitchSettings.cs");
assert(fs.existsSync(dsSettingsPath), "Missing studio/DesktopSwitchSettings.cs");
const dsSettingsCs = fs.readFileSync(dsSettingsPath, "utf8");
assert(
  dsSettingsCs.includes("Enable Desktop Switch Animation"),
  "DesktopSwitchSettings.cs missing 'Enable Desktop Switch Animation' label"
);
assert(
  dsSettingsCs.includes("desktop-switch-animation.json"),
  "DesktopSwitchSettings.cs missing 'desktop-switch-animation.json' sidecar"
);

const appearanceCs = fs.readFileSync(path.join(root, "studio", "Appearance.cs"), "utf8");
const qmlPageCs = fs.readFileSync(path.join(root, "studio", "QmlShellsPage.cs"), "utf8");
assert(
  appearanceCs.includes("DesktopSwitchAnimationInspector"),
  "Appearance.cs missing DesktopSwitchAnimationInspector in Windows Widgets mode"
);
assert(
  qmlPageCs.includes("DesktopSwitchAnimationInspector"),
  "QmlShellsPage.cs missing DesktopSwitchAnimationInspector in QML Dotfiles mode"
);

// 2. Verify QmlHost DesktopSwitchAnimator, native Windows SwitchDesktopWithAnimation & Hyprland workspaces animation parser
const switchAnimHpp = path.join(root, "qmlhost", "src", "modules", "desktop", "switchanim.hpp");
const switchAnimCpp = path.join(root, "qmlhost", "src", "modules", "desktop", "switchanim.cpp");
const workspacesCpp = path.join(root, "qmlhost", "src", "modules", "desktop", "workspaces.cpp");
assert(fs.existsSync(switchAnimHpp) && fs.existsSync(switchAnimCpp) && fs.existsSync(workspacesCpp), "Missing QmlHost desktop switch sources");
const desktopModelCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "desktop", "desktopmodel.cpp"), "utf8");
const wsCpp = fs.readFileSync(workspacesCpp, "utf8");
assert(desktopModelCpp.includes("DesktopSwitchAnimator"), "desktopmodel.cpp switchWorkspace not wired to DesktopSwitchAnimator");
assert(wsCpp.includes("SwitchDesktopWithAnimation"), "workspaces.cpp missing native Windows SwitchDesktopWithAnimation");

// 3. Execute Studio.exe --self-test (includes TestDesktopSwitchAnimationSettings)
execFileSync(studioExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

// 4. Execute Runtime.exe --acceptance and verify desktopSwitchAnimationValidation
const rtTmp = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-dswitch-rt-"));
try {
  execFileSync(runtimeExe, ["--acceptance", rtTmp], {
    encoding: "utf8",
    timeout: 120000,
    stdio: ["ignore", "pipe", "pipe"]
  });
  const rtReportPath = path.join(rtTmp, "runtime-acceptance.json");
  assert(fs.existsSync(rtReportPath), "Missing runtime-acceptance.json");
  const raw = fs.readFileSync(rtReportPath, "utf8");
  const parsed = JSON.parse(raw);
  assert(
    parsed.desktopSwitchAnimationValidation === true,
    `Runtime acceptance desktopSwitchAnimationValidation failed: ${raw}`
  );
} finally {
  fs.rmSync(rtTmp, { recursive: true, force: true });
}

// 5. Execute QmlHost.exe --self-test and verify desktop switch animation & dotfile workspaces curve checks
const qmlOut = execFileSync(qmlHostExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

const expectedLines = [
  "PASS desktop switch animation: slide, slidevert, slidefade and fade geometry and sidecar toggle",
  "PASS desktop switch animation: Win32 non-activating click-through transition surface renders cleanly",
  "PASS tiling config: Hyprland workspaces animation curve, speed, style and gaps_workspaces parsed"
];
for (const line of expectedLines) {
  assert(qmlOut.includes(line), `QmlHost --self-test missing '${line}':\n${qmlOut}`);
}
assert(!qmlOut.includes("\nFAIL "), `QmlHost --self-test reported failures:\n${qmlOut}`);

console.log("GATE_DESKTOP_SWITCH_ANIMATION_ALL_PASSED");
