import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const qmlHost = path.join(root, "bin", "QmlHost.exe");
const fixtures = path.join(root, "qmlhost", ".fixtures");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

assert(fs.existsSync(qmlHost), `Missing ${qmlHost}`);

const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-qmlsuite-"));
try {
  // 1. Self-test
  const report = path.join(tmpRoot, "selftest.txt");
  execFileSync(qmlHost, ["--self-test", "--report", report], {
    encoding: "utf8",
    timeout: 180000,
    stdio: ["ignore", "pipe", "pipe"]
  });
  const reportText = fs.readFileSync(report, "utf8");
  assert(/^0 failed/m.test(reportText), `QmlHost self-test failed:\n${reportText}`);

  // 2. Acceptance WITH fixtures enabled
  const accDir = path.join(tmpRoot, "acceptance");
  fs.mkdirSync(accDir, { recursive: true });
  execFileSync(qmlHost, ["--acceptance", accDir], {
    encoding: "utf8",
    timeout: 240000,
    env: { ...process.env, QMLHOST_FIXTURES: fixtures },
    stdio: ["ignore", "pipe", "pipe"]
  });

  const accJsonPath = path.join(accDir, "qmlhost-acceptance.json");
  assert(fs.existsSync(accJsonPath), "Missing qmlhost-acceptance.json");
  const acc = JSON.parse(fs.readFileSync(accJsonPath, "utf8"));
  const cases = acc.cases || [];
  assert(cases.length >= 8, `Expected at least 8 acceptance cases with fixtures, got ${cases.length}`);
  const failed = cases.filter(c => !c.pass);
  assert(failed.length === 0, `Acceptance cases failed: ${JSON.stringify(failed, null, 2)}`);

  const names = new Set(cases.map(c => c.name));
  for (const required of ["hello-bar", "caelestia-lite", "services-demo", "workspaces-demo"]) {
    assert(names.has(required), `Missing sample acceptance case ${required}`);
  }
  if (fs.existsSync(path.join(fixtures, "dots-hyprland"))) {
    assert(names.has("end4-ii"), `Missing end4-ii acceptance case: ${[...names].join(", ")}`);
    assert(names.has("end4-waffle"), `Missing end4-waffle acceptance case: ${[...names].join(", ")}`);
  }

  console.log("GATE_QMLHOST_SUITE_ALL_PASSED");
} finally {
  fs.rmSync(tmpRoot, { recursive: true, force: true });
}
