import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const bin = path.join(root, "bin");
const studioExe = path.join(bin, "Studio.exe");
const runtimeExe = path.join(bin, "Runtime.exe");
const qmlHostExe = path.join(bin, "QmlHost.exe");
const helperExe = path.join(bin, "QmlHostWmHelper.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

for (const exe of [studioExe, runtimeExe, qmlHostExe, helperExe]) {
  assert(fs.existsSync(exe), `Missing built binary: ${exe}`);
}

// 1. Verify QmlHostWmHelper.exe PE OptionalHeader Subsystem == 2 (IMAGE_SUBSYSTEM_WINDOWS_GUI, never console)
{
  const buf = fs.readFileSync(helperExe);
  assert(buf.length > 0x100 && buf.readUInt16LE(0) === 0x5a4d, "Invalid MZ header on QmlHostWmHelper.exe");
  const peOffset = buf.readUInt32LE(0x3c);
  assert(buf.readUInt32LE(peOffset) === 0x00004550, "Invalid PE signature on QmlHostWmHelper.exe");
  const optOffset = peOffset + 24;
  const subsystem = buf.readUInt16LE(optOffset + 68);
  assert(
    subsystem === 2,
    `QmlHostWmHelper.exe PE Subsystem must be 2 (WINDOWS_GUI), got ${subsystem}`
  );
}

// 2. Verify always-on-top Nexus FloatingWindow & Studio + WM helper / Explorer recovery / PanelWindow perf wiring in source
const floatingCpp = fs.readFileSync(
  path.join(root, "qmlhost", "third_party", "quickshell", "src", "window", "floatingwindow.cpp"),
  "utf8"
);
assert(
  floatingCpp.includes("WindowStaysOnTopHint") && floatingCpp.includes("HWND_TOPMOST"),
  "floatingwindow.cpp missing WindowStaysOnTopHint / HWND_TOPMOST for Nexus window"
);

const studioXaml = fs.readFileSync(path.join(root, "studio", "Studio.xaml"), "utf8");
assert(studioXaml.includes('Topmost="True"'), "Studio.xaml missing Topmost=\"True\"");

const workspacesCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "modules", "desktop", "workspaces.cpp"), "utf8");
assert(
  workspacesCpp.includes("SwitchDesktopWithAnimation") && workspacesCpp.includes("reconnect"),
  "workspaces.cpp missing SwitchDesktopWithAnimation or reconnect()"
);

const panelWindowCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "win", "panelwindow.cpp"), "utf8");
assert(
  panelWindowCpp.includes("mAppBarDebounceTimer") && panelWindowCpp.includes("mPinnedHwnd"),
  "panelwindow.cpp missing AppBar debounce / pinWindow cache"
);

// 3. Execute Studio.exe --self-test (Topmost == true, forceIgpu preservation, QML frame rate selector)
execFileSync(studioExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

// 4. Execute QmlHost.exe --self-test and verify new perf / GPU / 60 FPS unit tests
const qmlOut = execFileSync(qmlHostExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});
const requiredQmlPasses = [
  "PASS gpu classify: VRAM fallback immune to identical-LUID poisoning and highIdx bug",
  "PASS frame cap: 60 FPS dGPU default and qmlFpsCap overrides",
  "PASS frame cap: noteUserInput marks interactive input"
];
for (const line of requiredQmlPasses) {
  assert(qmlOut.includes(line), `QmlHost --self-test missing '${line}':\n${qmlOut}`);
}
assert(!qmlOut.includes("\nFAIL "), `QmlHost --self-test reported failures:\n${qmlOut}`);

// 5. Execute Runtime.exe --acceptance and verify gpuModeProfileValidation + desktopSwitchAnimationValidation
const rtTmp = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-perf-rt-"));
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
  assert(parsed.gpuModeProfileValidation === true, `gpuModeProfileValidation failed: ${raw}`);
  assert(parsed.desktopSwitchAnimationValidation === true, `desktopSwitchAnimationValidation failed: ${raw}`);
} finally {
  fs.rmSync(rtTmp, { recursive: true, force: true });
}

console.log("GATE_PERF_DGPU_TOPMOST_HELPER_ALL_PASSED");
