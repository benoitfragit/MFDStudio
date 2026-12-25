# MFDStudio

`MFDStudio` is a C++17 / CMake toolkit for authoring and running 2D
multi-function display (MFD) windows from JSON.

The historical technical prefix `mfd` remains in namespaces, targets, folders,
and APIs.

[![PR CI](https://img.shields.io/github/actions/workflow/status/benoitfragit/MFDStudio/ci.yml?label=PR%20CI&style=for-the-badge)](https://github.com/benoitfragit/MFDStudio/actions/workflows/ci.yml)
[![Latest Release](https://img.shields.io/github/v/release/benoitfragit/MFDStudio?display_name=tag&style=for-the-badge)](https://github.com/benoitfragit/MFDStudio/releases/latest)
[![Release Workflow](https://img.shields.io/github/actions/workflow/status/benoitfragit/MFDStudio/release.yml?label=Release%20Workflow&style=for-the-badge)](https://github.com/benoitfragit/MFDStudio/actions/workflows/release.yml)
[![Docs Deploy](https://img.shields.io/github/actions/workflow/status/benoitfragit/MFDStudio/docs-pages.yml?label=Docs%20Deploy&style=for-the-badge)](https://github.com/benoitfragit/MFDStudio/actions/workflows/docs-pages.yml)
[![License](https://img.shields.io/github/license/benoitfragit/MFDStudio?style=for-the-badge)](https://github.com/benoitfragit/MFDStudio/blob/master/LICENSE)
[![Docs Online](https://img.shields.io/badge/Docs-Online-8250df?style=for-the-badge)](https://benoitfragit.github.io/MFDStudio)

![LHLD tactical radar running in MFDStudio](./docs/src/images/lhld/lhld-radar.png)

The shipped examples range from a complete avionics console with a working format menu to a
reusable, live-driven HUD. Browse the [visual gallery](https://benoitfragit.github.io/MFDStudio/gallery.html),
or jump directly to the [LHLD](https://benoitfragit.github.io/MFDStudio/handbook/lhld.html)
and [HUD](https://benoitfragit.github.io/MFDStudio/handbook/hud.html) guides.

## Documentation

The full documentation is published as a site, combining a guide portal (mdBook)
and the C++ API reference (Doxygen). `Latest Release` tracks the published GitHub
release, while `Release Workflow` reflects the most recent `release.yml` run:

**https://benoitfragit.github.io/MFDStudio**

| Step | Page |
| --- | --- |
| 1. First live window | [Quick Start](https://benoitfragit.github.io/MFDStudio/quickstart.html) |
| 2. End-to-end walkthrough | [Getting Started Tutorial](https://benoitfragit.github.io/MFDStudio/getting-started.html) |
| 3. The JSON model | [Concepts](https://benoitfragit.github.io/MFDStudio/concepts.html) |
| 4. Drive from typed C++ | [Generated Client API](https://benoitfragit.github.io/MFDStudio/handbook/generated_api.html) |
| 4a. Author nested layouts | [API LEVEL 1 Containers](./docs/src/handbook/containers.md) |
| 4b. Author reusable controls | [API LEVEL 1 Widgets](./docs/src/handbook/widgets.md) |
| 4c. Display a local GPU producer | [External GPU Streams](./docs/src/handbook/external_stream.md) |
| 5. Run the runtime | [Runtime](https://benoitfragit.github.io/MFDStudio/handbook/runtime.html) |
| 6. Explore the HUD | [HUD](https://benoitfragit.github.io/MFDStudio/handbook/hud.html) |
| 7. Explore the LHLD console | [LHLD](https://benoitfragit.github.io/MFDStudio/handbook/lhld.html) |
| 8. Embed offscreen | [Offscreen Embedding](https://benoitfragit.github.io/MFDStudio/handbook/offscreen.html) |
| 9. Build and contribute | [Development](https://benoitfragit.github.io/MFDStudio/dev/build.html) |
| 10. Browse the public headers | [C++ API Reference (Doxygen)](https://benoitfragit.github.io/MFDStudio/api/index.html) |

Task-focused recipes live in the
[Cookbook](https://benoitfragit.github.io/MFDStudio/cookbook.html), and what you
can safely depend on is in the
[Public API Contract](https://benoitfragit.github.io/MFDStudio/reference/public_contract.html).

The documentation sources live under [`docs/src/`](./docs/src/index.md).
Every GitHub release page also includes a validation summary for the Win32
delivery lane and ships the published documentation as a downloadable ZIP
archive. The GitHub Win32 automation lane excludes a narrow render/offscreen
test subset that passes locally but fails on the hosted `windows-2022` runner.

Editor recovery snapshots preserve the last committed file when autosave fails;
global page/reticle renames roll back handled I/O failures. See the
[recovery and rename guarantees](./docs/src/handbook/editor.md#recovery-snapshots-and-rename-failures).

Editor color controls and generated C++ clients share eight [built-in color presets](./docs/src/reference/colors.md). Click the current-color button to open the RGBA selector, with eight preset shortcuts on its right and immediate preview updates.

## Build

```powershell
cmake --preset vs2022-win32
cmake --build --preset debug-win32 --target mfd_editor mfd_window mfd_framebuffer_stdout_plugin demo_client radar_load_client hud_client lhld_client
```

Requires Visual Studio 2022 with the **Desktop development with C++** workload,
the **MSVC v142** toolset used by the presets, a Windows SDK, CMake 3.25+, and
Python 3.7+. The first configure downloads third-party dependencies and therefore
requires network access unless `USE_LOCAL_PACKAGE=ON` is configured with the
repository's local archive layout. Close a running staged executable before
rebuilding the same target because Windows keeps the deployed `.exe` locked.
See the
[Build page](https://benoitfragit.github.io/MFDStudio/dev/build.html) for presets
and options.

Building `mfd_editor` also builds and stages the API LEVEL 1 container and widget
runtime/editor extension DLLs. Widget DLLs are required only for widget content. No separate ImGui or font installation is required:
the editor uses Segoe UI when available on Windows and keeps a readable bundled
fallback.

The container, widget and external-stream guides each include a build/run
checklist, required DLLs, generated-client wiring and performance limits. Use
those checklists before copying an example into another application.
In the editor, selecting a LEVEL 1 widget, widget definition or container keeps the
Page visible with the selection's gizmo and inspector; double-click (or **Open in
... Studio**) opens an isolated central studio with the same zoom, pan, recenter and
inspector workflow as Reticle Studio, and **Esc** returns to the Page. Container
Studio keeps the selected subtree visible and Widget Studio hands primitive-level
visual edits to Reticle Studio.

## Run

```powershell
.\Scripts\Start-MfdDemo.bat
```

Then launch `demo_client`; it cycles through the simplified demo pages and sends
live updates for blink, strobe and clipping. Press `F1` in `mfd_window` for the
runtime debug overlay.

For the radar load example, launch `.\Scripts\Start-RadarLoad.bat`, then start
`radar_load_client.exe`. It ramps dynamic radar tracks from 10 up to 300 and
prints the current track count and client publish FPS in the runtime view.

For the dedicated HUD, launch the runtime window with
`.\Scripts\Start-HUD.bat`, then start `hud_client.exe`. The HUD publishing
logic lives in the reusable `hud_runtime` DLL/shared library
(`examples/hud/runtime`), which external simulations can link directly; the
HUD asset lives under `examples/hud/assets` and is staged automatically next
to the HUD client together with `hud_runtime.dll`.

For LHLD, launch `.\Scripts\Start-LHLD.bat`. The LHLD client hosts the runtime
offscreen inside its own DX11/ImGui window, so it does not require a separate
`mfd_window` process.

For shared GPU input, build `mfd_stream_demo` and run
`py -3.7-32 examples/external_stream/producer.py --launch` with matching 32-bit
Python, or use a matching x64 build/Python. The new example displays two animated
external streams with MFD overlays and Play/Pause/Stop controls. No Python
packages are required. See the [external stream guide](./docs/src/handbook/external_stream.md)
for Windows/GPU requirements, automatic CPU display fallback, separate launch
and local validation (hardware tests are excluded from hosted CI).
For an existing GPU source or direct rendering without the Python demo DLL,
see [native GPU integration](./docs/src/handbook/external_stream.md#native-gpu-integration).

The runtime and editor share the monochrome MFDStudio identity under
[`branding/`](./branding/README.md). Windows executables embed a
multi-resolution ICO, while the optional PNG supplies the late runtime icon
override. Missing external branding files never prevent either application
from starting.

For heavy live-UDP debug sessions, `mfd_window` and `offscreen_viewer` also
accept `--no-snapshot` to keep earlier commands of one runtime batch applied
when a later command fails. The default remains transactional.

## Build the documentation locally

```powershell
pwsh -File docs/BuildDocsSite.ps1 -Version local
```

The combined site (mdBook portal plus the Doxygen C++ API under `/api/`) is
written to `build/docs/site`. To check the guide portal only:

```powershell
pwsh -File docs/CheckDocs.ps1
```

## Where to go next

- For realtime client allocation and packet-preparation changes, read the
  [optimization measurements](./docs/client-performance.md).
- New to MFDStudio? Start with the published
  [Quick Start](https://benoitfragit.github.io/MFDStudio/quickstart.html) and
  [Getting Started Tutorial](https://benoitfragit.github.io/MFDStudio/getting-started.html).
- Contributing? Read
  [`AGENTS.md`](./AGENTS.md) and the
  [Quality page](https://benoitfragit.github.io/MFDStudio/dev/quality.html).

## Licenses

- project license: [LICENSE](./LICENSE)
- third-party notices: [THIRD_PARTY_NOTICES.md](./THIRD_PARTY_NOTICES.md)
