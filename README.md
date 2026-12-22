# Impact Simulator (CUDA)

A 3D GPU particle simulator for large meteor / planet impacts, written in C++17 + CUDA + OpenGL 3.3.
It models shock compression, heating, strength and self-gravity of up to 10,000,000 SPH particles, and shows
the event either from space or as an interactive cross-section.

![Chicxulub cross-section](shots/chicx_ui_cut.png)
![Moon into Earth](shots/global_ui_cut.png)

## Build

Requirements (as used here):

- Windows x64, NVIDIA GPU with compute capability >= 6.1 (Pascal or newer), CUDA Toolkit 10.1
  (kernels are built for sm_61, sm_70 and sm_75, plus PTX 6.1 for newer GPUs via driver JIT)
- MSVC 14.16 (VS 2017 toolset) + Windows 10 SDK
- Python 3 with Pillow (only for converting screenshots PPM -> PNG; optional)

Build with:

```
build.bat
```

The script compiles the CUDA kernels with `nvcc -c` and links with `cl` (no CMake / VS project needed),
producing `build/ImpactSimulator.exe`. Third-party code: ImGui v1.91.8 (vendored in `third_party/imgui`, MIT).
Everything else (Win32 window, WGL 3.3 context, GL loader) is in `src/`.

## Installer

`installer\ImpactSimulator.iss` makes a per-user Windows installer with Inno Setup 6:

```
powershell -ExecutionPolicy Bypass -File installer\make_icon.ps1
ISCC.exe installer\ImpactSimulator.iss
```

Output: `dist\ImpactSimulator-Setup.exe`. It installs the exe, `ffmpeg.exe` (for `--movie`) and the
VC++ runtime DLLs into `%LOCALAPPDATA%\Programs\ImpactSimulator`, with a Start menu shortcut and an
optional desktop shortcut. No admin rights are needed. Uninstall from Windows Settings > Apps.

## Run

```
build\ImpactSimulator.exe
```

Controls:

| Input | Action |
|---|---|
| Left or right mouse drag | Orbit camera (all angles) |
| Middle mouse drag | Pan camera |
| Mouse wheel, `+` / `-`, or Zoom buttons | Zoom in / out |
| Arrow keys | Orbit camera |
| Home | Reset camera |
| Space | Play / pause |
| UI panel | Preset, object sizes (impactor radius and target block width in impactor radii; or Moon radius and Earth radius in the Moon-Earth preset), impact speed/angle/material, target material, particle count (50k-10M), self-gravity accuracy, Build/Reset, Play/Pause/Step, steps per frame, camera (Zoom in/out, Reset, Front/Side/Top, Auto-orbit), view mode, color mode, split 6 views (all color modes side by side with the same camera and cut plane), particle size, cut plane (X/Y/Z presets, yaw/tilt for any orientation, position, invert side, show plane outline) |

Views:

- **Space view** - outside view of the body / surface block.
- **Cross-section** - per-fragment cut plane with any orientation. Quick X/Y/Z plane buttons, or set the
  normal with Plane yaw and Plane tilt. Cut position moves the plane along the normal, Invert flips which side
  stays visible, and Show plane draws the plane outline and grid in the 3D view. Works for every color mode.
- **Camera** - orbit with left/right drag or the arrow keys, pan with middle drag, zoom with the wheel, `+`/`-`
  or the buttons. Front/Side/Top give standard directions, Auto-orbit slowly turns around the target.

Color modes: Temperature, Pressure, Density, Velocity, Material, Damage (fracture). The color scale explanation
for the selected mode is shown in the panel.

Readouts: sim time, dt, steps, step time, FPS, kinetic / internal / potential / total energy, energy drift,
momentum, impactor mass & speed, impact energy, ejected and escaped mass, max shock temperature, max pressure,
max speed.

### Presets

| Preset | Setup |
|---|---|
| Chicxulub (10 km stony) | 10 km diameter granite asteroid, 20 km/s, 45 degrees, into granite. Regional block 140 x 140 x 50 km. |
| Stony asteroid (1 km) | 1 km granite impactor, 20 km/s, 45 degrees. Regional block 14 x 14 x 5 km. |
| Iron asteroid (100 m) | 100 m iron impactor, 20 km/s, 45 degrees into granite. Regional block 1.4 x 1.4 x 0.5 km. (In reality this size breaks up in the atmosphere; the sim treats it as a ground impact.) |
| Moon into Earth | Moon (1737 km radius, mean lunar density) hits Earth (6371 km) at 11 km/s, 45 degrees. Earth has an iron core (0.546 R, iron EOS) and a silicate mantle (granite EOS), with radial density, hydrostatic pressure and temperature profiles. Global self-gravitating model with 200k particles. |

## Physics model

### Regional mode (Chicxulub, 1 km, 100 m)

- SPH with a cubic-spline kernel, fixed per-particle smoothing length `h` (pair `h_ij = 0.5 (h_i + h_j)`),
  adaptive particle mass so the total mass of target block and impactor is exact.
- Target block is built with a hydrostatic pressure profile, mapped to internal energy by inverting the
  Tillotson EOS (so the undisturbed ground is in equilibrium at t = 0). Gravity is vertically varying
  (central point mass, `M_Earth`, surface gravity 9.8 m/s^2). Bottom two particle layers are held fixed.
- Impactor is a sphere with geometry-derived particle count (~120-500 particles) and radius `0.6 h_target`
  smoothing, placed so that it reaches the surface at the requested speed and angle.

### Global mode (Moon into Earth)

- Earth and Moon are filled with 200k particles in total. The Moon is a uniform silicate sphere (granite EOS
  parameters, mean density 3344 kg/m^3).
- Earth is layered like a simplified PREM: an iron core below 0.546 R (density 12800 kg/m^3 at the centre
  falling to 11000 kg/m^3 at the core edge, temperature 6000 K falling to 4200 K, iron Tillotson EOS) and a
  silicate mantle above (density 5500 kg/m^3 at the core edge falling to 3300 kg/m^3 at the surface,
  temperature 4200 K falling to 300 K, granite EOS). Total Earth mass equals 5.972e24 kg (scaled with radius).
- Each Earth particle gets its mass from the density profile. Internal energy `u` is solved from the Tillotson
  EOS so the initial pressure equals the hydrostatic pressure integrated from the profile (about 360 GPa at
  the centre, ~136 GPa at the core-mantle boundary). `u0` is offset so the displayed temperature
  `300 + (u - u0)/cv` starts at the profile temperature: hot core, cooler mantle, 300 K surface.
- Gravity is pure N-body self-gravity with a dense Barnes-Hut octree (`depth 8`, 19M cells, monopole
  expansion). Three accuracy presets: Fast (theta 0.70, depth 7), Balanced (theta 0.55, depth 8),
  Accurate (theta 0.40, depth 8). Softening = 0.5 * h_min.
- The Moon is placed on an orbit whose impact angle at contact is the requested angle (0 = head-on), at the
  specified speed.

### Shared

- **Equation of state:** Tillotson (granite, iron, basalt, ice; Earth mantle and Moon use the granite parameters
  with reference densities 3300 and 3344 kg/m^3, Earth core uses iron). Expanded, condensed and mixed branches with the usual cold curve, plus vapor
  branch above `Ecv`. Pressure is clamped to `-min(Y, 1 MPa)` to avoid uncontrolled tensile instability.
- **Strength / fracture:** Jaumann objective deviatoric stress rate, von Mises yield, thermal softening,
  damage growth under plastic strain; strength `Y = (1 - D) * min(Y0 + mu*P, Ymax) * thermal_factor`.
  Plastic work heats the particle. Fully damaged particles behave as a liquid (D -> 1).
- **Artificial viscosity:** Monaghan form, `alpha = 1.5`, `beta = 2.0`, Balsara-like bulk treatment via
  the standard `mu` formula, converting shock kinetic energy into heat (conservative pairwise).
- **Integration:** kick-drift-kick leapfrog, adaptive CFL time step (`0.30 * h / (c + |v|)`) plus an
  acceleration limit and a maximum step. Fixed step per frame count in the UI.
- **Sound speed:** finite difference of the EOS.
- **Rendering:** instanced camera-facing sphere impostors with exact sphere depth in the fragment shader,
  per-fragment cut plane, HDR-like color maps, emissive hot particles. Rendering does not modify physics.

## Verification performed

Numbers from `--headless` runs on the dev machine (GTX 1080, 200k particles unless noted):

| Test | Result |
|---|---|
| Regional energy conservation (Chicxulub, 300 steps, t = 3.5 s) | Total energy drift +5.3e21 J = 1.9% of impact energy (2.8e23 J), drift is a slight gain from surface/cold-curve artifacts, not a loss |
| Regional momentum (same run) | x-momentum conserved; z transfers to the fixed base |
| Isolated test (gravity off, fixed boundary off, cold target) | Momentum conserved to 1e-6; energy within +3.4% (cold-curve / surface) |
| Strength off / CFL x 1/4 / equal h / AV beta = 0 tests | Shock heating split unchanged within a few %, confirming the earlier 30% "loss" was the misplaced fixed boundary (fixed) |
| Moon-Earth, 950 steps, theta 0.55 (t ~ 1100 s) | KE 4.44e30 -> 3.13e30 J, IE 3.88e31 -> 4.04e31 J, total drift 0.053% of |E_tot|. Initial layered Earth: max T 6000 K and |P| 381 GPa at the centre; pre-impact (80 steps, t = 144 s) max T still ~5900 K (no runaway core heating) |
| Determinism | Two identical 120-step runs agree to ~1e-6 |
| Performance | ~12 ms/step regional 200k, ~130 ms/step global 200k (Balanced gravity), init ~0.2 s |
| Headless stability | All 4 presets run; no NaN/Inf; max T ~ 100k-340k K, max P ~ 0.1-1 TPa in strong shocks |

Example: `--headless 0 300 200000 report.txt` reproduces the Chicxulub numbers above.

## Approximations and limits

- SPH resolution is coarse (h ~ 1.8 km for 200k particles in the Chicxulub block), so a 5 km-radius impactor
  has fewer than 500 particles; crater morphology and ejecta mass are only approximate.
- Temperature shown is an estimate `T = 300 K + max(0, u - u0)/cv`: it starts at the initial profile
  temperature (300 K surface, up to 6000 K in the Earth core) and grows with shock heating, not a real
  thermodynamic temperature (no ionization, no phase-change latent heat). It can exceed 100,000 K at shock fronts.
- Tillotson EOS is used with single-material parameters; no strength degradation from melting is modeled
  explicitly beyond the thermal softening factor.
- Global mode: Earth has a 2-layer iron-core / silicate-mantle profile and the Moon is uniform; resolution is coarse (h ~ 185 km), no rotation, no tides, monopole
  Barnes-Hut gravity breaks momentum conservation slightly and slowly heats the system; expect a few
  percent drift in total energy over ~1000 s. Use "Accurate" gravity to reduce the force error at ~2x cost.
- Regional fixed base absorbs z-momentum; the block is not a real planet cross-section (no spherical geometry),
  so this mode is best for the first seconds of an impact and crater formation, not for global debris dynamics.
- Ejected mass counts non-fixed particles above the initial surface (global: above the initial planet radius);
  escaped mass counts non-fixed particles with positive specific total energy (kinetic + gravitational potential).
- Screenshots in `--shot` / `--uishot` mode are read back from the GL back buffer; the live window was smoke
  tested (starts, renders, exits) but interaction was not automated in a browser-like test.

## Command line

```
ImpactSimulator.exe                                  launch GUI
ImpactSimulator.exe --headless <scenario 0-3> <steps> [count] [outfile] [accuracy]
ImpactSimulator.exe --shot <scenario> <steps> <colorMode> <out.ppm> [count] [viewMode] [cutYaw] [cutTilt] [cutOffsetKm]
ImpactSimulator.exe --uishot <scenario> <steps> <colorMode> <out.ppm> [count] [viewMode] [cutYaw] [cutTilt] [cutOffsetKm]
ImpactSimulator.exe --movie <scenario> <steps> <colorMode> <outPrefix> [count] [viewMode] [fps] [frameEvery] [cutYaw] [cutTilt] [cutOffsetKm]
```

`viewMode`: 0 = space, 1 = cross-section. `colorMode`: 0 temperature, 1 pressure, 2 density, 3 velocity,
4 material, 5 damage. `accuracy`: 0/1/2 self-gravity accuracy. PPM files can be converted with PIL:
`python -c "from PIL import Image; Image.open('x.ppm').save('x.png')"`.

## Movie export

`--movie` renders every simulation step as one video frame (set `frameEvery` > 1 to take fewer frames) and
encodes two H.264 MP4 files with ffmpeg:

- `<outPrefix>_full.mp4` - 1920x1080, quality CRF 18 (clean 3D view, no UI panel).
- `<outPrefix>_small.mp4` - 640x360, bitrate chosen from the clip length so the file targets about 9.5 MB
  (about 10 MB, small enough to mail).

It also writes `<outPrefix>_movie.txt` with frame count, bitrate and final file sizes. ffmpeg is needed only for
this mode: put `ffmpeg.exe` in `tools\ffmpeg\bin\`, next to the exe, or on `PATH`, or set the `FFMPEG`
environment variable to its full path. Example:

```
build\ImpactSimulator.exe --movie 3 950 0 movies\moon_into_earth 200000 0 30 1
```

Optional `[cutYaw] [cutTilt] [cutOffsetKm]` set the cut plane when `viewMode = 1` (cross-section).

### Record from the app

The Playback section has a **Record movie** button. While it runs, the app records the window exactly as
rendered in real time: your camera angle, zoom, cut plane, color mode and the UI panel. Press
**Stop recording** to finish; encoding continues in the background and the status line shows the saved
files. The **Save every Nth frame** slider (1-30, locked while recording) writes only 1 of every N captured
frames and sets the movie frame rate to 30/N fps, so the movie length stays the same but recording is lighter
and the file is smaller (N = 2 gives 15 fps, N = 3 gives 10 fps, N = 5 gives 6 fps). Output goes to `movies\`
next to the exe (`build\movies\` in the source tree):

- `<timestamp>_full.mp4` - the window size at the moment recording starts, quality CRF 18.
- `<timestamp>_small.mp4` - 640 px wide (same aspect ratio), about 1200 kbps (about 9 MB per minute, for mailing).
- `<timestamp>_movie.txt` - frame count, frame rate, saved-every-N value, duration and file sizes.

The `--movie` command line mode is separate: it renders an offscreen 1920x1080 view without the panel, one
frame per simulation step.

## Source layout

- `src/materials.h` - material struct
- `src/scenario.h/.cpp` - presets, material table, initial condition builders (host Tillotson mirror)
- `src/sim.h`, `src/sim_cuda.cu` - all CUDA kernels, Barnes-Hut gravity, Sim::Impl
- `src/renderer.h/.cpp`, `src/gl_loader.h/.cpp`, `src/math3d.h` - OpenGL renderer & GL loader
- `src/app.h`, `src/ui.cpp`, `src/main.cpp` - app state, ImGui panel, Win32/WGL window, CLI modes
- `build.bat` - build script
- `third_party/imgui` - Dear ImGui v1.91.8
