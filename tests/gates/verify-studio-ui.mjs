import { execFileSync } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";

const root = process.cwd();
const bin = path.join(root, "bin");
const studioExe = path.join(bin, "Studio.exe");

function assert(cond, msg) {
  if (!cond) {
    console.error("FAIL:", msg);
    process.exit(1);
  }
}

assert(fs.existsSync(studioExe), `Missing ${studioExe}`);

// 1. Verify top-level mode toggler ("Windows Widgets" vs "QML Dotfiles") in Studio.xaml
const studioXaml = fs.readFileSync(path.join(root, "studio", "Studio.xaml"), "utf8");
assert(studioXaml.includes("Windows Widgets"), "Studio.xaml missing 'Windows Widgets' top-level mode toggle");
assert(studioXaml.includes("QML Dotfiles"), "Studio.xaml missing 'QML Dotfiles' top-level mode toggle");
assert(studioXaml.includes("WidgetsModeTab") && studioXaml.includes("QmlModeTab"), "Studio.xaml missing WidgetsModeTab / QmlModeTab controls");

// 2. Verify Windows Widgets LayoutPages no longer crams "qml" into Layout sub-tabs
const navCs = fs.readFileSync(path.join(root, "studio", "EditorNavigation.cs"), "utf8");
assert(!navCs.includes('"snapping","startup","qml"'), "EditorNavigation.cs still crams qml into Windows Widgets LayoutPages");

// 3. Verify single-active dotfile selector (no per-dotfile Enabled checkboxes) & clear subsections
const qmlPageCs = fs.readFileSync(path.join(root, "studio", "QmlShellsPage.cs"), "utf8");
const qmlShellsCs = fs.readFileSync(path.join(root, "studio", "QmlShells.cs"), "utf8");
assert(!qmlPageCs.includes('CheckBox{Content="Enabled"'), "QmlShellsPage.cs still uses per-dotfile Enabled CheckBox instead of single-active selector");
assert(qmlShellsCs.includes("SetActive("), "QmlShells.cs missing single-active SetActive() enforcement");
assert(qmlPageCs.includes("Imported") && qmlPageCs.includes("Custom"), "QmlShellsPage.cs missing Imported vs Custom categorization");
assert(qmlPageCs.includes("Tiling") && qmlPageCs.includes("Lock"), "QmlShellsPage.cs missing Tiling / Lock subsections");

// 4. Run Studio.exe --self-test (includes mode toggler, single-active selector, subsections, accessibility & WCAG checks)
execFileSync(studioExe, ["--self-test"], {
  encoding: "utf8",
  timeout: 180000,
  stdio: ["ignore", "pipe", "pipe"]
});

// 5. Render QML Dotfiles mode to verify headless visual layout renders cleanly without exceptions
const tmpDir = fs.mkdtempSync(path.join(os.tmpdir(), "ds-gate-studio-ui-"));
try {
  const png = path.join(tmpDir, "qml-dotfiles.png");
  execFileSync(studioExe, ["--render", png, "--render-page", "qml"], {
    encoding: "utf8",
    timeout: 60000,
    stdio: ["ignore", "pipe", "pipe"]
  });
  assert(fs.existsSync(png) && fs.statSync(png).size > 5000, "Rendered QML Dotfiles screenshot is missing or too small");
} finally {
  fs.rmSync(tmpDir, { recursive: true, force: true });
}

console.log("GATE_STUDIO_UI_ALL_PASSED");
