import { execFileSync } from "node:child_process";
import crypto from "node:crypto";
import fs from "node:fs";
import path from "node:path";

const root = process.cwd();
const bin = path.join(root, "bin");
const dist = path.join(root, "dist");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

// 1. Check build outputs, SHA-256 manifest, and build-manifest.json
const versionFile = path.join(bin, "version.txt");
const setupExe = path.join(dist, "DesktopStudioSetup.exe");
const shaManifestPath = path.join(dist, "DesktopStudioSetup.sha256.json");
const buildManifestPath = path.join(dist, "build-manifest.json");

for (const p of [versionFile, setupExe, shaManifestPath, buildManifestPath]) {
  assert(fs.existsSync(p), `Missing build output: ${p}`);
}

const version = fs.readFileSync(versionFile, "utf8").trim();
const shaManifest = JSON.parse(fs.readFileSync(shaManifestPath, "utf8").replace(/^\uFEFF/, ""));
const buildManifest = JSON.parse(fs.readFileSync(buildManifestPath, "utf8").replace(/^\uFEFF/, ""));
assert(shaManifest.version === version, `sha256 manifest version ${shaManifest.version} != ${version}`);
assert(buildManifest.version === version, `build manifest version ${buildManifest.version} != ${version}`);

const actualSetupSha = crypto.createHash("sha256").update(fs.readFileSync(setupExe)).digest("hex").toLowerCase();
assert(actualSetupSha === shaManifest.sha256.toLowerCase(), `Setup SHA256 mismatch: ${actualSetupSha} != ${shaManifest.sha256}`);

// 2. Check required licenses in bin/licenses
const requiredLicenses = [
  "DesktopStudio.txt",
  "LLVM-MinGW.txt",
  "Quickshell.txt",
  "Caelestia.txt",
  "M3Shapes.txt",
  "MaterialColorUtilities.txt",
  path.join("Qt", "README.txt")
];
for (const lic of requiredLicenses) {
  const lp = path.join(bin, "licenses", lic);
  assert(fs.existsSync(lp) && fs.statSync(lp).size > 20, `Missing or empty license file: ${lp}`);
}

// 3. Check zero control-character corruptions & zero personal dev paths in docs and source
const checkFiles = [
  path.join(root, "README.md"),
  path.join(root, "TODO.md"),
  path.join(root, "docs", "quickshell-plan.md"),
  path.join(root, "qmlhost", "README.md"),
  path.join(root, "qmlhost", "CONTRACT.md"),
  path.join(root, "qmlhost", "spike", "README.md"),
  path.join(root, "studio", "QmlShells.cs")
];
for (const f of checkFiles) {
  const raw = fs.readFileSync(f);
  for (let i = 0; i < raw.length; i++) {
    const b = raw[i];
    if (b < 0x20 && b !== 0x09 && b !== 0x0a && b !== 0x0d) {
      assert(false, `Control byte 0x${b.toString(16)} found in ${f} at byte ${i}`);
    }
  }
  const text = raw.toString("utf8");
  assert(!text.includes("C:\\Users\\Promanu"), `Personal path found in ${f}`);
  assert(!text.includes("D:\\DesktopStudio\\qmlhost\\out"), `Hardcoded dev path found in ${f}`);
}
const contractMd = fs.readFileSync(path.join(root, "qmlhost", "CONTRACT.md"), "utf8");
assert(!/[^n]ative-lock-state\.txt/.test(contractMd) && contractMd.includes("qmlhost\\native-lock-state.txt"), "CONTRACT.md still has split native-lock-state.txt");

// 4. Check build.ps1 Set-BuildSignature does not use broken -LiteralPath -Include over all Qt DLLs
const buildPs1 = fs.readFileSync(path.join(root, "build.ps1"), "utf8");
assert(!buildPs1.includes("Get-ChildItem -LiteralPath $bin -Recurse -File -Include *.exe,*.dll"), "build.ps1 still has broken Set-BuildSignature target glob");

// 5. Run verify.ps1, lifecycle tests, SDK publish test, and installer --self-test!
const pwsh = path.join(process.env.WINDIR || "C:\\Windows", "System32", "WindowsPowerShell", "v1.0", "powershell.exe");
const compiler = path.join(root, ".tools", "llvm-mingw-20250430-ucrt-x86_64", "bin", "clang++.exe");

function runPs(script, extraArgs = [], timeout = 300000) {
  execFileSync(pwsh, ["-NoProfile", "-ExecutionPolicy", "Bypass", "-File", script, ...extraArgs], {
    encoding: "utf8",
    timeout,
    stdio: ["ignore", "pipe", "pipe"]
  });
}

runPs(path.join(root, "verify.ps1"), ["-Bin", bin], 300000);
runPs(path.join(root, "tests", "tray-lifecycle.ps1"), ["-Bin", bin, "-Compiler", compiler], 180000);
runPs(path.join(root, "tests", "native-taskbar-lifecycle.ps1"), ["-Bin", bin, "-Compiler", compiler], 180000);
runPs(path.join(root, "sdk", "test-publish.ps1"), ["-Bin", bin], 180000);

execFileSync(setupExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 600000,
  stdio: ["ignore", "pipe", "pipe"]
});

console.log("GATE_PRODUCTION_BUILD_ALL_PASSED");
