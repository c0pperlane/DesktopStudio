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

const tmpRoot = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-qml-"));
try {
  // 1. Edge-case QML shell exercising QmlScanner, preprocessor, Name.qml.json, JS/MJS imports,
  //    dynamic Loader subdir, Qt 6.11 compat (id: char, RectangularShadow corner radii),
  //    FileView %20 percent-decoding, custom #version 440 shader under qs:, and Quickshell types/enums.
  const shellDir = path.join(tmpRoot, "edge-shell");
  const cfg = path.join(shellDir, "config");
  fs.mkdirSync(path.join(cfg, "sub"), { recursive: true });
  fs.mkdirSync(path.join(cfg, "localdir"), { recursive: true });
  fs.mkdirSync(path.join(cfg, "dyn"), { recursive: true });
  fs.mkdirSync(path.join(cfg, "shaders"), { recursive: true });
  fs.mkdirSync(path.join(shellDir, "home", ".cache"), { recursive: true });
  fs.mkdirSync(path.join(shellDir, "space dir"), { recursive: true });

  const spaceFile = path.join(shellDir, "space dir", "hello.txt");
  fs.writeFileSync(spaceFile, "SPACE_OK", "utf8");
  const spaceUrl = "file:///" + spaceFile.replace(/\\/g, "/").replace(/ /g, "%20");

  fs.writeFileSync(
    path.join(shellDir, "shell.json"),
    JSON.stringify({ version: 1, id: "edge-shell", name: "Edge Shell", entry: "shell.qml", enabled: false, acknowledged: true }),
    "utf8"
  );

  // Helper MJS module
  fs.writeFileSync(
    path.join(cfg, "helpers.mjs"),
    `export function greet(x) { return "MJS:" + x; }\n`,
    "utf8"
  );

  // Singleton with comments containing '{', semicolon imports, and pragma Singleton AFTER imports!
  fs.writeFileSync(
    path.join(cfg, "sub", "ThemeState.qml"),
    `// Header comment with braces { should: "not end header" }
/* Multi-line block comment {
   also with braces } */
import QtQuick;
pragma Singleton; // trailing comment after semicolon

QtObject {
    readonly property string tag: "SINGLETON_OK"
}
`,
    "utf8"
  );

  // Name.qml.json singleton with backslashes, quotes, newlines, 64-bit numbers, mixed array, and kebab-case nested keys
  fs.writeFileSync(
    path.join(cfg, "sub", "MetaInfo.qml.json"),
    JSON.stringify({
      winPath: "C:\\Users\\Test\\Folder\\",
      multiline: "line1\nline2\t\"quoted\"",
      bigNumber: 5000000000,
      smallInt: 42,
      mixedArray: [1, 2.5, "three"],
      accent: "#336699",
      nestedSpecial: {
        "kebab-key": "KEBAB_OK",
        "0numeric": 99
      }
    }, null, 2),
    "utf8"
  );

  // Single-quoted local directory component
  fs.writeFileSync(
    path.join(cfg, "localdir", "Badge.qml"),
    `import QtQuick
import QtQuick.Effects

Item {
    id: char
    implicitWidth: 60
    implicitHeight: 24
    property alias labelText: label.text

    RectangularShadow {
        anchors.fill: char
        radius: 6
        topLeftRadius: 8
        bottomRightRadius: 4
        blur: 4
        color: "#40000000"
    }

    Text {
        id: label
        text: char.width > 0 ? "CHAR_OK" : "BAD"
        color: "white"
    }
}
`,
    "utf8"
  );

  // Dynamic Loader subdirectory NOT imported in any header
  fs.writeFileSync(
    path.join(cfg, "dyn", "DynData.qml.json"),
    JSON.stringify({ status: "DYN_JSON_OK" }),
    "utf8"
  );
  fs.writeFileSync(
    path.join(cfg, "dyn", "DynCard.qml"),
    `import QtQuick
Rectangle {
    width: 80; height: 24; color: "#224466"
    Text { text: DynData.status; color: "white" }
}
`,
    "utf8"
  );

  // #version 440 fragment shader using texelFetch / modern GLSL 440
  fs.writeFileSync(
    path.join(cfg, "shaders", "tint.frag"),
    `#version 440
layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;
layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
};
void main() {
    ivec2 bits = ivec2(int(qt_TexCoord0.x * 16.0) & 15, 1);
    fragColor = vec4(0.2, 0.5 + float(bits.x) * 0.01, 0.8, 1.0) * qt_Opacity;
}
`,
    "utf8"
  );

  // Root shell.qml exercising //@ if / //@ elif / //@ else / //@ endif, modules, enums, Kirigami, DoubleSpinBox, WindowManager, WlrLayershell, HyprlandWindow
  fs.writeFileSync(
    path.join(cfg, "shell.qml"),
    `// Root header comment { with braces }
import QtQuick; import QtQuick.Controls.Basic as Basic;
import Quickshell
import Quickshell.Io as Io
import Quickshell.Wayland
import Quickshell.Hyprland
import Quickshell.WindowManager
import Quickshell.Services.UPower
import Quickshell.Services.Mpris
import Quickshell.Services.Pipewire
import Quickshell.Networking
import Quickshell.Bluetooth
import org.kde.kirigami as Kirigami
import qs.sub;
import 'localdir'
import "helpers.mjs" as Helpers

ShellRoot {
    id: root
    property string branchPicked: "NONE"
    /* Block comment containing fake directive:
//@ if INVALID_SYNTAX_IN_COMMENT(((
    */
    property string tpl: \`template literal
//@ if INVALID_SYNTAX_IN_TEMPLATE(((
    /* not a comment */ // also not a comment\`

//@ if false
    Component.onCompleted: { root.branchPicked = "IF_WRONG" }
//@ elif true
    Component.onCompleted: {
        root.branchPicked = "ELIF_OK"
        const wmCount = WindowManager.windowsets.length
        const pStr = PowerProfile.toString(PowerProfile.Balanced)
        const uStr = UPowerDeviceState.toString(UPowerDeviceState.Charging)
        const mStr = MprisPlaybackState.toString(MprisPlaybackState.Playing)
        const nStr = NetworkConnectivity.toString(NetworkConnectivity.Full)
        const bStr = BluetoothAdapterState.toString(BluetoothAdapterState.Enabled)
        const cStr = PwAudioChannel.toString(PwAudioChannel.FrontLeft)
        if (!pStr || pStr.indexOf("QMLTYPE") >= 0 || !uStr || !mStr || !nStr || !bStr || !cStr) {
            console.error("ENUM_TOSTRING_BROKEN", pStr, uStr, mStr, nStr, bStr, cStr)
        }
        if (MetaInfo.bigNumber !== 5000000000 || MetaInfo.winPath.indexOf("\\\\") < 0 || MetaInfo.nestedSpecial["kebab-key"] !== "KEBAB_OK") {
            console.error("QML_JSON_BROKEN", MetaInfo.bigNumber, MetaInfo.winPath)
        }
    }
//@ else
    Component.onCompleted: { root.branchPicked = "ELSE_WRONG" }
//@ endif

    Io.FileView {
        id: spaceReader
        path: "${spaceUrl}"
        blockLoading: true
    }

    Io.Process {
        id: envProc
        running: false
        command: ["/usr/bin/env", "jq", ".a"]
    }

    Io.Process {
        id: bashEscProc
        running: false
        command: ["bash", "-c", "echo \\"hello // world\\" && which jq"]
    }

    WlrLayershell {
        id: bar
        anchors { top: true; left: true; right: true }
        implicitHeight: 48
        color: "#181a20"
        HyprlandWindow.opacity: 0.98

        Row {
            anchors.fill: parent
            spacing: Kirigami.Units.smallSpacing

            Badge {
                labelText: Helpers.greet(ThemeState.tag) + ":" + root.branchPicked + ":" + spaceReader.text().trim()
            }

            Basic.DoubleSpinBox {
                width: 90
                height: 28
                value: 50
            }

            Loader {
                source: "dyn/DynCard.qml"
            }

            ShaderEffect {
                width: 32
                height: 32
                fragmentShader: "shaders/tint.frag.qsb"
            }
        }
    }
}
`,
    "utf8"
  );

  // Run --check on edge-shell
  const diagJson = path.join(tmpRoot, "edge-diag.json");
  let checkExit = 0;
  let checkOut = "";
  try {
    checkOut = execFileSync(qmlHost, ["--check", shellDir, "--json", diagJson], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });
  } catch (err) {
    checkExit = err.status ?? 2;
    checkOut = (err.stdout || "") + "\n" + (err.stderr || "");
  }
  assert(checkExit === 0 || checkExit === 1, `--check failed unexpectedly (${checkExit}): ${checkOut}`);
  const diag = JSON.parse(fs.readFileSync(diagJson, "utf8"));

  const cmds = Object.fromEntries((diag.commands || []).map(c => [c.command, c.support]));
  assert(!("/usr/bin/env" in cmds && cmds["/usr/bin/env"] === "missing"), `/usr/bin/env falsely marked missing: ${JSON.stringify(cmds)}`);
  assert(!("" in cmds), `empty command recorded in --check: ${JSON.stringify(cmds)}`);
  assert(cmds["jq"] === "shim", `Expected jq from /usr/bin/env jq to be rated shim, got: ${JSON.stringify(cmds)}`);
  assert(diag.summary.missing === 0, `Expected 0 missing items in edge-shell, got: ${JSON.stringify(diag)}`);

  // Verify qmllstooling wrote singleton entries for ThemeState (pragma Singleton; after import) and MetaInfo (.qml.json)
  const subQmldir = path.join(shellDir, "home", ".cache", "qmlls", "qs", "sub", "qmldir");
  assert(fs.existsSync(subQmldir), `Missing generated qmlls qmldir at ${subQmldir}`);
  const qmldirText = fs.readFileSync(subQmldir, "utf8");
  assert(/^singleton\s+ThemeState\s+1\.0\s+\S*ThemeState\.qml$/m.test(qmldirText), `ThemeState not marked singleton in qmlls qmldir:\n${qmldirText}`);
  assert(/singleton\s+MetaInfo\s+1\.0/.test(qmldirText), `MetaInfo.qml.json not marked singleton in qmlls qmldir:\n${qmldirText}`);

  // Render edge-shell offscreen and ensure 0 load/runtime errors!
  const outPng = path.join(tmpRoot, "edge.png");
  let renderStderr = "";
  try {
    const res = execFileSync(qmlHost, ["--render", shellDir, outPng, "--fake-data", "--size", "800x200"], {
      encoding: "utf8",
      stdio: ["ignore", "pipe", "pipe"]
    });
    renderStderr = res;
  } catch (err) {
    console.error("Edge shell render failed:", err.stdout, err.stderr);
    process.exit(1);
  }
  assert(fs.existsSync(outPng) && fs.statSync(outPng).size > 200, "Rendered PNG missing or empty");
  const logPath = path.join(shellDir, "logs", "qml.log");
  if (fs.existsSync(logPath)) {
    const logText = fs.readFileSync(logPath, "utf8");
    assert(!logText.includes("ENUM_TOSTRING_BROKEN"), `Enum toString failed:\n${logText}`);
    assert(!logText.includes("QML_JSON_BROKEN"), `Name.qml.json failed:\n${logText}`);
    assert(!logText.includes("IF_WRONG") && !logText.includes("ELSE_WRONG"), `Preprocessor branch wrong:\n${logText}`);
  }

  // 2. Negative control: broken QML config MUST report missing module & missing command and exit 1 on --check!
  const badDir = path.join(tmpRoot, "bad-shell");
  fs.mkdirSync(badDir, { recursive: true });
  fs.writeFileSync(
    path.join(badDir, "shell.qml"),
    `import QtQuick
import Bogus.NonExistentModule 1.0
import Quickshell.Io
Item {
    Process { command: ["nonexistent_binary_xyz_999", "--flag"] }
}
`,
    "utf8"
  );
  const badDiagPath = path.join(tmpRoot, "bad-diag.json");
  let badExit = 0;
  try {
    execFileSync(qmlHost, ["--check", badDir, "--json", badDiagPath], { encoding: "utf8", stdio: ["ignore", "pipe", "pipe"] });
  } catch (err) {
    badExit = err.status ?? 0;
  }
  assert(badExit === 1, `Negative control expected --check exit 1, got ${badExit}`);
  const badDiag = JSON.parse(fs.readFileSync(badDiagPath, "utf8"));
  assert(badDiag.summary.missing >= 2, `Negative control expected >= 2 missing items, got ${JSON.stringify(badDiag.summary)}`);

  console.log("GATE_QML_PARSER_ALL_PASSED");
} finally {
  fs.rmSync(tmpRoot, { recursive: true, force: true });
}
