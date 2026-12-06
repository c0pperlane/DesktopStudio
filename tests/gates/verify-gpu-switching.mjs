import { execFileSync, spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const bin = path.join(root, "bin");
const studioExe = path.join(bin, "Studio.exe");
const runtimeExe = path.join(bin, "Runtime.exe");
const qmlHostExe = path.join(bin, "QmlHost.exe");
const lidFoldExe = path.join(bin, "LidFold.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

function sleep(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

for (const exe of [studioExe, runtimeExe, qmlHostExe, lidFoldExe]) {
  assert(fs.existsSync(exe), `Missing built binary: ${exe}`);
}

// 1. Static & schema checks for Studio GPU mode labels across Windows Widgets & QML Dotfiles
const gpuSettingsPath = path.join(root, "studio", "GpuSettings.cs");
assert(fs.existsSync(gpuSettingsPath), "Missing studio/GpuSettings.cs");
const gpuCs = fs.readFileSync(gpuSettingsPath, "utf8");
assert(gpuCs.includes("iGPU Only"), "GpuSettings.cs missing 'iGPU Only' option");
assert(gpuCs.includes("Use dGPU when available"), "GpuSettings.cs missing 'Use dGPU when available' option");

const inspectorCs = fs.readFileSync(path.join(root, "studio", "Inspector.cs"), "utf8");
const appearanceCs = fs.readFileSync(path.join(root, "studio", "Appearance.cs"), "utf8");
const qmlPageCs = fs.readFileSync(path.join(root, "studio", "QmlShellsPage.cs"), "utf8");
assert(
  inspectorCs.includes("GpuModeInspector") || appearanceCs.includes("GpuModeInspector"),
  "Windows Widgets views missing GpuModeInspector"
);
assert(
  qmlPageCs.includes("GpuModeInspector") || qmlPageCs.includes("Use dGPU when available"),
  "QML Dotfiles view missing GPU mode selector"
);

// 2. Run Studio.exe --self-test (includes GPU mode persistence, validation, sync & UI toggle tests)
execFileSync(studioExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

// 3. Run Runtime.exe --acceptance and verify GPU mode validation + live dGPU <-> iGPU handoff checks
const rtTmp = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-gpu-rt-"));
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
  assert(parsed.gpuModeProfileValidation === true, `Runtime acceptance gpuModeProfileValidation failed: ${raw}`);
  assert(parsed.gpuHandoffAndFallback === true, `Runtime acceptance gpuHandoffAndFallback failed: ${raw}`);
} finally {
  fs.rmSync(rtTmp, { recursive: true, force: true });
}

// 4. Run LidFold.exe --self-test (includes renderer recovery check)
const lidOut = execFileSync(lidFoldExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 60000,
  stdio: ["ignore", "pipe", "pipe"]
});
assert(lidOut.includes("SELF-TEST PASSED"), `LidFold --self-test failed:\n${lidOut}`);

// 5. Live QmlHost.exe in-job GPU handoff test:
//    Verify QmlHost.exe stays alive (same launcher PID, zero broken supervision) while QmlHostCore.exe
//    transfers from "dgpu" -> "igpu" -> "dgpu" live when gpu-mode.json changes!
const qmlTmp = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-gpu-qml-"));
try {
  const shellDir = path.join(qmlTmp, "gpu-test-shell");
  const configDir = path.join(shellDir, "config");
  const gpuStateFile = path.join(qmlTmp, "gpu-mode.json");
  fs.mkdirSync(configDir, { recursive: true });
  fs.mkdirSync(path.join(shellDir, "home"), { recursive: true });

  // Start in "dgpu" ("Use dGPU when available") mode
  fs.writeFileSync(gpuStateFile, JSON.stringify({ gpuMode: "dgpu" }), "utf8");
  fs.writeFileSync(
    path.join(shellDir, "shell.json"),
    JSON.stringify({
      version: 1,
      id: "gpu-test-shell",
      name: "GPU Handoff Test",
      entry: "shell.qml",
      enabled: true,
      acknowledged: true
    }),
    "utf8"
  );
  fs.writeFileSync(
    path.join(configDir, "shell.qml"),
    `import QtQuick\nimport Quickshell\nShellRoot {\n  PanelWindow {\n    anchors { top: true; left: true }\n    implicitWidth: 120\n    implicitHeight: 28\n    exclusionMode: ExclusionMode.Ignore\n    color: "#202020"\n    Rectangle { anchors.fill: parent; color: "#3b82f6" }\n  }\n}\n`,
    "utf8"
  );

  const stopEvent = `DesktopStudio.QmlHost.Stop.GateGpu.${process.pid}.${Date.now()}`;
  const child = spawn(
    qmlHostExe,
    ["--run", shellDir, "--parent", String(process.pid), "--stop-event", stopEvent],
    {
      env: {
        ...process.env,
        QMLHOST_GPU_STATE_FILE: gpuStateFile,
        QMLHOST_NO_GPU_PREF: "1",
        QMLHOST_NO_LOCK_TAKEOVER: "1"
      },
      stdio: ["ignore", "pipe", "pipe"]
    }
  );

  const launcherPid = child.pid;
  let exitedEarly = false;
  let exitCode = null;
  child.on("exit", (code) => {
    exitedEarly = true;
    exitCode = code;
  });

  const statusPath = path.join(shellDir, "status.json");
  const logPath = path.join(shellDir, "logs", "qml.log");

  async function waitForLogMatch(predicate, timeoutMs, label) {
    const deadline = Date.now() + timeoutMs;
    while (Date.now() < deadline) {
      if (exitedEarly) {
        throw new Error(`QmlHost launcher exited unexpectedly (code=${exitCode}) while waiting for ${label}`);
      }
      if (fs.existsSync(statusPath) && fs.existsSync(logPath)) {
        try {
          const st = JSON.parse(fs.readFileSync(statusPath, "utf8"));
          const log = fs.readFileSync(logPath, "utf8");
          if (st.state === "running" && predicate(log, st)) {
            return { st, log };
          }
        } catch {
          // ignore transient partial reads
        }
      }
      await sleep(150);
    }
    const lastLog = fs.existsSync(logPath) ? fs.readFileSync(logPath, "utf8") : "(no qml.log)";
    throw new Error(`Timed out waiting for ${label}. Last log:\n${lastLog}`);
  }

  // Wait for initial boot in dgpu mode
  const firstBoot = await waitForLogMatch(
    (log) => log.includes("gpuMode=dgpu") || log.includes("QMLHOST_GPU=high"),
    25000,
    "initial dgpu boot"
  );
  const firstCorePid = firstBoot.st.pid;
  assert(firstCorePid > 0, "Expected valid initial QmlHostCore PID in status.json");

  // Trigger live transfer to iGPU Only ("igpu"), simulating user toggle / unplug fallback
  fs.writeFileSync(gpuStateFile, JSON.stringify({ gpuMode: "igpu" }), "utf8");

  const switchedToIgpu = await waitForLogMatch(
    (log, st) => st.pid !== firstCorePid && (log.includes("gpuMode=igpu") || log.includes("QMLHOST_GPU=low")),
    25000,
    "live handoff from dgpu to igpu"
  );
  assert(!exitedEarly && child.pid === launcherPid, "QmlHost.exe launcher PID must survive Core GPU handoff");
  const secondCorePid = switchedToIgpu.st.pid;
  assert(secondCorePid !== firstCorePid, "QmlHostCore PID should have refreshed cleanly onto iGPU");

  // Trigger live transfer back to dGPU ("dgpu"), simulating charger reconnect
  fs.writeFileSync(gpuStateFile, JSON.stringify({ gpuMode: "dgpu" }), "utf8");

  await waitForLogMatch(
    (log, st) => st.pid !== secondCorePid && st.state === "running",
    25000,
    "live handoff back to dgpu"
  );
  assert(!exitedEarly && child.pid === launcherPid, "QmlHost.exe launcher PID must survive return handoff to dgpu");

  // Signal stop event via PowerShell EventWaitHandle and verify clean exit 0
  execFileSync(
    "powershell.exe",
    [
      "-NoProfile",
      "-Command",
      `$ev = [System.Threading.EventWaitHandle]::OpenExisting('${stopEvent}'); $ev.Set() | Out-Null`
    ],
    { timeout: 10000 }
  );

  const stopDeadline = Date.now() + 10000;
  while (!exitedEarly && Date.now() < stopDeadline) {
    await sleep(100);
  }
  if (!exitedEarly) {
    child.kill();
    assert(false, "QmlHost.exe did not exit cleanly after stop event was signaled");
  }
  assert(exitCode === 0, `Expected QmlHost.exe clean exit code 0 after GPU handoffs, got ${exitCode}`);
} finally {
  try {
    await sleep(200);
    fs.rmSync(qmlTmp, { recursive: true, force: true, maxRetries: 10, retryDelay: 150 });
  } catch {
    // if child was still shutting down after an assertion failure, let OS temp cleanup handle it
  }
}

console.log("GATE_GPU_SWITCHING_ALL_PASSED");
