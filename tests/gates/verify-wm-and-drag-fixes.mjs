import { execFileSync } from "node:child_process";
import fs from "node:fs";
import path from "node:path";

const root = process.cwd();
const bin = path.join(root, "bin");
const studioExe = path.join(bin, "Studio.exe");
const qmlHostExe = path.join(bin, "QmlHost.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

for (const exe of [studioExe, qmlHostExe]) {
  assert(fs.existsSync(exe), `Missing built binary: ${exe}`);
}

// 1. Verify Studio precision drag rail/axis preservation & test coverage
const precisionCs = fs.readFileSync(path.join(root, "studio", "PrecisionDrag.cs"), "utf8");
const previewDragCs = fs.readFileSync(path.join(root, "studio", "PreviewDrag.cs"), "utf8");
const precisionTestsCs = fs.readFileSync(path.join(root, "studio", "PrecisionDragTests.cs"), "utf8");
assert(
  precisionCs.includes("PreciseAxis") || precisionCs.includes("RailLocked") || previewDragCs.includes("railLock"),
  "Precision drag missing axis/rail lock protection against false slow-drag unaligning"
);
assert(
  precisionTestsCs.includes("TestLiveRailCornerSnap"),
  "PrecisionDragTests.cs missing TestLiveRailCornerSnap regression test"
);

// 2. Verify QmlHost WM fixes in source (resizeWithMouse, untiled z-order, border refocus settle, follow_mouse)
const layoutHpp = fs.readFileSync(path.join(root, "qmlhost", "src", "wm", "layout.hpp"), "utf8");
const managerCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "wm", "manager.cpp"), "utf8");
const configCpp = fs.readFileSync(path.join(root, "qmlhost", "src", "wm", "config.cpp"), "utf8");
assert(layoutHpp.includes("resizeWithMouse"), "layout.hpp missing resizeWithMouse");
assert(managerCpp.includes("resizeWithMouse"), "manager.cpp dragMove not calling resizeWithMouse");
assert(managerCpp.includes("keepUntiledAboveTiles"), "manager.cpp missing keepUntiledAboveTiles Z-order enforcement");
assert(managerCpp.includes("refreshBordersForFocus"), "manager.cpp missing refreshBordersForFocus border re-assertion");
assert(configCpp.includes("input.follow_mouse"), "config.cpp missing input.follow_mouse parsing");

// 3. Execute Studio.exe --self-test (executes TestLivePrecision, TestLiveRailCornerSnap, TestPreviewPrecisionAt175)
execFileSync(studioExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

// 4. Execute QmlHost.exe --self-test and verify all new WM regression checks pass
const qmlOut = execFileSync(qmlHostExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

const expectedChecks = [
  "PASS tiling: Win+right-drag resizeWithMouse moves divider in mouse direction from any tile quadrant",
  "PASS tiling: untiled and floating windows stay above tiled windows on focus",
  "PASS tiling: DWM border stroke survives app WM_ACTIVATE reset on A -> B -> A refocus",
  "PASS focus follows mouse: dotfiles follow_mouse bool/numeric parsing and hover from unmanaged windows"
];
for (const line of expectedChecks) {
  assert(qmlOut.includes(line), `QmlHost --self-test missing '${line}':\n${qmlOut}`);
}
assert(!qmlOut.includes("\nFAIL "), `QmlHost --self-test reported failures:\n${qmlOut}`);

console.log("GATE_WM_AND_DRAG_FIXES_ALL_PASSED");
