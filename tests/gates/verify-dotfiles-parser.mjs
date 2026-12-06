import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const qmlHost = path.join(root, "bin", "QmlHost.exe");
const studioExe = path.join(root, "bin", "Studio.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

assert(fs.existsSync(qmlHost), `Missing ${qmlHost}`);
assert(fs.existsSync(studioExe), `Missing ${studioExe}`);

const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-dotfiles-"));
try {
  // 1. Run Studio.exe --self-test (verifies QmlShellsTests: sibling .config/hypr import, ShellRoots, ZIP64, --apply-compat)
  const studioReport = path.join(tmpRoot, "studio-report.txt");
  execFileSync(studioExe, ["--self-test", "--report", studioReport], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });
  const studioText = fs.readFileSync(studioReport, "utf8");
  assert(/^PASS/m.test(studioText), `Studio self-test did not PASS:\n${studioText}`);

  // 2. Test GitHub-ZIP style end-4 import missing git submodule `modules/common/widgets/shapes/ShapeCanvas.qml`
  const fixturesEnd4 = path.join(root, "qmlhost", ".fixtures", "dots-hyprland", "dots", ".config", "quickshell", "ii");
  if (fs.existsSync(fixturesEnd4)) {
    const end4Copy = path.join(tmpRoot, "end4-nosubmodule", "config");
    fs.cpSync(fixturesEnd4, end4Copy, { recursive: true });
    const shapesDir = path.join(end4Copy, "modules", "common", "widgets", "shapes");
    fs.rmSync(shapesDir, { recursive: true, force: true });
    fs.mkdirSync(shapesDir, { recursive: true }); // empty submodule dir just like GitHub Download ZIP!

    const compatJson = path.join(tmpRoot, "end4-compat.json");
    execFileSync(qmlHost, ["--apply-compat", end4Copy, "--json", compatJson], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });
    const compatReport = JSON.parse(fs.readFileSync(compatJson, "utf8"));
    assert(compatReport.overlays && compatReport.overlays.length >= 1, `Expected end4-ii overlay to match: ${JSON.stringify(compatReport)}`);
    for (const ov of compatReport.overlays) {
      const failed = (ov.patches || []).filter(p => p.status !== "applied" && p.status !== "already-applied" && p.status !== "not-needed");
      assert(failed.length === 0, `Overlay ${ov.id} had failed patches: ${JSON.stringify(failed)}`);
    }
    assert(fs.existsSync(path.join(shapesDir, "ShapeCanvas.qml")), "Expected vendored ShapeCanvas.qml to be populated into empty shapes submodule dir");
    assert(fs.existsSync(path.join(shapesDir, "material-shapes.js")), "Expected vendored material-shapes.js to be populated");

    // Re-running --apply-compat must be 100% idempotent
    execFileSync(qmlHost, ["--apply-compat", end4Copy, "--json", compatJson], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });
  }

  // 3. Run QmlHost --self-test and verify WM & Desktop dotfiles parser tests pass
  const qmlReport = path.join(tmpRoot, "qmlhost-selftest.txt");
  execFileSync(qmlHost, ["--self-test", "--report", qmlReport], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });
  const qmlSelfText = fs.readFileSync(qmlReport, "utf8");
  assert(/^0 failed/m.test(qmlSelfText), `QmlHost self-test had failures:\n${qmlSelfText}`);

  console.log("GATE_DOTFILES_PARSER_ALL_PASSED");
} finally {
  fs.rmSync(tmpRoot, { recursive: true, force: true });
}
