# Gates: Desktop Studio QML Parser, Dotfiles Compatibility, and Production Readiness

OWNS: build.ps1, verify.ps1, .gitignore, README.md, TODO.md, docs/**, installer/**, lidfold/**, panels/**, qmlhost/**, runtime/**, studio/**, tests/**

Scope: Complete the QML and Hyprland dotfiles parsers, fix desktop workspace app launching and standalone settings/apps for end-4 and Caelestia configs, redesign Studio with a top-level Windows Widgets vs QML Dotfiles mode toggler, single-active dotfile selector, and clear subsections, add independent "iGPU Only" vs "Use dGPU when available" GPU compute selection with zero-crash dGPU-to-iGPU hot handoff, fix Live Edit precision drag rail alignment, untiled Z-order, Win+Right-Click resize direction, window border strokes on refocus, and dotfile follow_mouse autofocus, add "Enable Desktop Switch Animation" across Windows Widgets and QML Dotfiles, and make the entire Desktop Studio build and installer production ready.

- [x] G0: gate ledger passes strict oracle lint without warnings
  CHECK: node C:/Users/Promanu/.agents/skills/unlazy/scripts/gate-lint.mjs --strict GATES.md
  EXPECT: LINT OK
  EVIDENCE: automatic-evidence=v1; definition-sha256=baac8ca866c5af43cb2fe2ac773b7ca899163c97bc218c73b497aa7ff457f57e; exit=0; EXPECT=matched; output-sha256=48630b7361dd44ee870917b12c3d19b9d7bdea738aaca16bb04d4cab83b772d2; output-bytes=8; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G1: QML scanner, preprocessor, static checker, shader baker, and Quickshell module types handle valid and edge-case QML configs
  CHECK: node tests/gates/verify-qml-parser.mjs
  EXPECT: GATE_QML_PARSER_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=c1e838743b9b67865b356d853f5a0d911e4e2d479c6761be3de0806cd08c0767; exit=0; EXPECT=matched; output-sha256=2fbbba2f00112bada311debd696a29168d4fc4ce2a1e678f4511f0cd80c2b415; output-bytes=27; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G2: Studio dotfiles importer and Hyprland conf and Lua parsers preserve sibling configs and bind custom rules and shortcuts
  CHECK: node tests/gates/verify-dotfiles-parser.mjs
  EXPECT: GATE_DOTFILES_PARSER_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=c43e4ef3bdbb0b5a632976c43a2a6e81e9bf26a290a4478c925776f458b7a25b; exit=0; EXPECT=matched; output-sha256=cd3de2fa02daf993032fe31e3d0a3bfbc49b6be01dfd815b0998f659ebd387d1; output-bytes=32; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G3: workspace tracking, panel focus handoff, launch-follow routing, and virtual-desktop cloaking keep apps on their target desktop without thrashing
  CHECK: node tests/gates/verify-workspace-launch.mjs
  EXPECT: GATE_WORKSPACE_LAUNCH_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=1b9f9de995b1a56b924274b09c69cfbfce77e75c169d43a24ec4eb90ead903e3; exit=0; EXPECT=matched; output-sha256=cf10e610f4778eca6c7a595839523cdc398f2b9f44372fc6bfea80fa63a29ae4; output-bytes=33; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G4: standalone Quickshell app mode opens end-4 settings and welcome windows cleanly and end-4 and Caelestia runtime commands, themes, and icons resolve without missing-asset errors
  CHECK: node tests/gates/verify-end4-features.mjs
  EXPECT: GATE_END4_FEATURES_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=fb1005da8da3212d34a3718378a7070cf2b8de8147634bbcbc2a6dcb3164f80e; exit=0; EXPECT=matched; output-sha256=94ce79c256ba3c5f473c65ae5e09f27e959fe6b8b65de4d3e895e4d62ae8f86c; output-bytes=30; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G5: QmlHost self-tests and fixture-enabled acceptance renders succeed across bundled samples, Caelestia, and end-4 ii and waffle
  CHECK: node tests/gates/verify-qmlhost-suite.mjs
  EXPECT: GATE_QMLHOST_SUITE_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=2e630f44ebe7fc26de418fd83289ddb3df5f69ba8c2d8b21ca5a594c3ecd8399; exit=0; EXPECT=matched; output-sha256=d6d4af95562d45bac50d94f7eff0b5baf39e07202689d728bcfa8c4c947b1184; output-bytes=30; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G6: full clean production build, version and license audit, signing filter, runtime acceptance, Studio self-tests, lifecycle suites, and installer self-test succeed
  CHECK: node tests/gates/verify-production-build.mjs
  EXPECT: GATE_PRODUCTION_BUILD_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=c70b6e0f5a8db5d47f43a83c59248ff7198edc311a6bcde22fde5b1436e0f5a8; exit=0; EXPECT=matched; output-sha256=fc9e57421b93e3c4abb2be7076facab6e570ec1950c61dc951c5c3cee4075a95; output-bytes=33; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G7: Studio UI separates Windows Widgets and QML Dotfiles via a top-level mode toggler, enforces a single-active dotfile selector with Imported and Custom sections and subsections, and passes self-tests and rendering
  CHECK: node tests/gates/verify-studio-ui.mjs
  EXPECT: GATE_STUDIO_UI_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=a0893d0db306040039b46084080e8734d39d642ca6e5c4a29daa86e67483b691; exit=0; EXPECT=matched; output-sha256=c4ad2eada994949b1da9a69d0d1bfc3a99ecdbebea155df7cb078016f0b6a80d; output-bytes=26; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G8: Studio exposes iGPU Only and Use dGPU when available across Windows Widgets and QML Dotfiles modes, and Runtime, QmlHost, and LidFold transfer cleanly between dGPU and iGPU on unplug or device removal without breaking processes
  CHECK: node tests/gates/verify-gpu-switching.mjs
  EXPECT: GATE_GPU_SWITCHING_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=4033528e319d593ea8167a46dbb326665daeb01bbfa154f5586c90ece990ce11; exit=0; EXPECT=matched; output-sha256=b5d692c7b778f23874d6854903c8fd5441584d815664932dadfd09a4855fdbff; output-bytes=30; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G9: Live Edit precision drag preserves snap rails into corners without falsely unaligning, untiled windows stay above focused tiled windows, Win+Right-Click drag resizes splits in mouse direction from any tile half, DWM window borders survive refocus overwrites across apps, and dotfile follow_mouse autofocus works reliably
  CHECK: node tests/gates/verify-wm-and-drag-fixes.mjs
  EXPECT: GATE_WM_AND_DRAG_FIXES_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=d859b59dd23ed62f2650441f7253c1638ac38d5cd34143b593fb057aa34fe261; exit=0; EXPECT=matched; output-sha256=8e9a22efa1dc9cb753317168fa5297102460da914e2f28d2a7429039357d5a4d; output-bytes=34; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G10: Studio exposes Enable Desktop Switch Animation across Windows Widgets and QML Dotfiles modes with live sidecar sync, Runtime validates and syncs the preference, and QmlHost parses Hyprland workspaces animation curves and renders smooth multi-monitor directional desktop transitions
  CHECK: node tests/gates/verify-desktop-switch-animation.mjs
  EXPECT: GATE_DESKTOP_SWITCH_ANIMATION_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=8b3f94441ebaa238914d78e5fc4088d14e72dc8173a6767179d8f0e485d96256; exit=0; EXPECT=matched; output-sha256=633c573b1ce70ea41855f80542f5bababd00b5e201e8690616d3748364f8f995; output-bytes=41; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G11: QmlHost uses native Windows SwitchDesktopWithAnimation with zero black flicker, Win+N switches without hover/hook lag, bars expand smoothly with real dGPU LUID pinning and 60 FPS default, Nexus and Desktop Studio stay forced on top, and QmlHostWmHelper runs invisibly without a console window
  CHECK: node tests/gates/verify-perf-dgpu-topmost-helper.mjs
  EXPECT: GATE_PERF_DGPU_TOPMOST_HELPER_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=e7e77796791d3952f9679a34db14d17310fe3e9f8bbe5af6a5d786814125dd13; exit=0; EXPECT=matched; output-sha256=2d90fd55bda1f08a8b4110737c841468559f912229c7366ca44f52d712efd815; output-bytes=41; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G12: Full multi-monitor support across Studio, Runtime, Panels, LidFold, and QmlHost (mixed-DPI placement, physical/stable aliases, cross-monitor WM & Discord wide-min split auto-flip, read-only AppBar ABN_POSCHANGED loop guard, per-monitor fullscreen/Island, and internal-only LidFold)
  CHECK: node tests/gates/verify-multimonitor.mjs
  EXPECT: GATE_MULTIMONITOR_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=1b6413b0e1b74638e4b9688feb51ae3430f4aedebb017b7ace5d439fe1471b40; exit=0; EXPECT=matched; output-sha256=701c64da02d3b87b65270e9d57ef3f7dcf8b1d3665e7cc3f92f808ce3c0123f2; output-bytes=29; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=a367c6da23f0/32 entries

- [x] G13: Fresh caelestia import loads bundled Material Symbols/Rubik fonts and the latest upstream workspace address API, so icons render and workspace indicators populate without manual font copies
  CHECK: node tests/gates/verify-caelestia-native.mjs
  EXPECT: GATE_CAELESTIA_NATIVE_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=63174d15396ae430fc0797f06ce2df3b39f95a497455b35b9a27a0ca1ba23f18; exit=0; EXPECT=matched; output-sha256=0d120380c570dcc4621d79ee183e199d3377c4bdfb92eb79b34acfb6f3f8f9f6; output-bytes=33; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=57d92c625517/29 entries

- [x] G14: Switching virtual desktops re-pins/re-shows QML shell surfaces and does not clear an open drawer's focus grab, so the sidebar/bar survive Win+1 -> Win+2 -> Win+1
  CHECK: node tests/gates/verify-desktop-switch-recovery.mjs
  EXPECT: GATE_DESKTOP_SWITCH_RECOVERY_ALL_PASSED
  EVIDENCE: automatic-evidence=v1; definition-sha256=20641695865629eb57d9bf4d16f4249d26e0812dd5ff0ef68223d893601542a7; exit=0; EXPECT=matched; output-sha256=76e5274b7ff499c7ec4905b5a274a56b418013a3fd3a327010586c5c86774e9f; output-bytes=40; shell=C:\WINDOWS\system32\cmd.exe; cwd=D:\DesktopStudio; path=57d92c625517/29 entries