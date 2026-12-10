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
const tmp = fs.mkdtempSync(path.join(os.tmpdir(), "ds-switch-recovery-"));
try {
  const report = path.join(tmp, "selftest.txt");
  // A locked/secure desktop can make the unrelated ScreencopyView GPU probe fail; the switch
  // checks are pure. Require them explicitly and reject failures in the areas this gate covers.
  try {
    execFileSync(qmlHost, ["--self-test", "--report", report], {
      encoding: "utf8",
      timeout: 240000,
      stdio: ["ignore", "pipe", "pipe"]
    });
  } catch {
    // Report is still written; assert the gate's own lines below.
  }
  assert(fs.existsSync(report), "QmlHost self-test wrote no report");
  const text = fs.readFileSync(report, "utf8");
  for (const line of [
    "PASS focus grab: a virtual-desktop switch does not clear the grab (sidebar survives), later focus still does",
    "PASS panel recovery: hidden QML stays hidden; switch re-pins and re-shows hidden/cloaked surfaces"
  ]) {
    assert(text.includes(line), `Missing self-test evidence: ${line}`);
  }
  const ownFailures = text.split(/\r?\n/).filter(line => line.startsWith("FAIL") &&
    /focus grab|panel recovery|fonts load/i.test(line));
  assert(ownFailures.length === 0, `Self-test failures in the switch/font gates:\n${ownFailures.join("\n")}`);
  console.log("GATE_DESKTOP_SWITCH_RECOVERY_ALL_PASSED");
} finally {
  fs.rmSync(tmp, { recursive: true, force: true });
}
