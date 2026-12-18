# Impact Simulator (CUDA)

A 3D GPU particle simulator for large meteor / planet impacts, written in C++17 + CUDA + OpenGL 3.3.
It models shock compression, heating, strength and self-gravity of up to 600,000 SPH particles, and shows
the event either from space or as an interactive cross-section.

![Chicxulub cross-section](shots/chicx_ui_cut.png)
![Moon into Earth](shots/global_ui_cut.png)

## Build

Requirements (as used here):

- Windows x64, NVIDIA GPU with compute capability >= 6.1, CUDA Toolkit 10.1
- MSVC 14.16 (VS 2017 toolset) + Windows 10 SDK
- Python 3 with Pillow (only for converting screenshots PPM -> PNG; optional)

Build with:

```
build.bat
```

The script compiles the CUDA kernels with `nvcc -c` and links with `cl` (no CMake / VS project needed),
producing `build/ImpactSimulator.exe`. Third-party code: ImGui v1.91.8 (vendored in `third_party/imgui`, MIT).
Everything else (Win32 window, WGL 3.3 context, GL loader) is in `src/`.

## Run

```
build\ImpactSimulator.exe
```

Controls:

| Input | Action |
|---|---|
| Right mouse drag | Orbit camera |
| Middle mouse drag | Pan camera |
| Mouse wheel | Zoom |
| Space | Play / pause |
| UI panel | Preset, impactor radius/speed/angle/material, target material, particle count (50k-600k), self-gravity accuracy, Build/Reset, Play/Pause/Step, steps per frame, view mode, color mode, particle size, cross-section axis/position/invert |

Views:

- **Space view** - outside view of the body / surface block.
- **Cross-section** - per-fragment cut plane. Per-axis cut position (default X = 0, through the impact point),
  invertible. Works for every color mode.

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
| Moon into Earth | Moon (1737 km radius, mean lunar density) hits Earth (6371 km, mean density 5514 kg/m^3) at 11 km/s, 45 degrees. Global self-gravitating model with 200k particles, two material layers (Earth, Moon). |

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

- Earth and Moon are filled with 200k particles in total, each with its own Tillotson material
  (granite EOS parameters, mean densities 5514 and 3344 kg/m^3).
- Initial internal energy is the self-gravitating hydrostatic profile of a uniform-density sphere.
- Gravity is pure N-body self-gravity with a dense Barnes-Hut octree (`depth 8`, 19M cells, monopole
  expansion). Three accuracy presets: Fast (theta 0.70, depth 7), Balanced (theta 0.55, depth 8),
  Accurate (theta 0.40, depth 8). Softening = 0.5 * h_min.
- The Moon is placed on an orbit whose impact angle at contact is the requested angle (0 = head-on), at the
  specified speed.

### Shared

- **Equation of state:** Tillotson (granite, iron, basalt, ice; Earth/Moon use the granite parameters with
  their mean densities). Expanded, condensed and mixed branches with the usual cold curve, plus vapor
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
| Moon-Earth, 950 steps, theta 0.55 (t ~ 850 s) | KE 4.44e30 -> 5.7e30 J, IE 6.44e31 -> 6.37e31 J, total drift ~3% of |E_tot| (~90% of impact energy, due to Barnes-Hut force error accumulating over 850 s) |
| Determinism | Two identical 120-step runs agree to ~1e-6 |
| Performance | ~12 ms/step regional 200k, ~26 ms/step global 200k, init ~0.12 s |
| Headless stability | All 4 presets run; no NaN/Inf; max T ~ 100k-340k K, max P ~ 0.1-1 TPa in strong shocks |

Example: `--headless 0 300 200000 report.txt` reproduces the Chicxulub numbers above.

## Approximations and limits

- SPH resolution is coarse (h ~ 1.8 km for 200k particles in the Chicxulub block), so a 5 km-radius impactor
  has fewer than 500 particles; crater morphology and ejecta mass are only approximate.
- Temperature shown is a shock-heating estimate `T = 300 K + max(0, u - u0)/cv`, not a real thermodynamic
  temperature (no ionization, no phase-change latent heat). It can exceed 100,000 K at shock fronts.
- Tillotson EOS is used with single-material parameters; no strength degradation from melting is modeled
  explicitly beyond the thermal softening factor.
- Global mode: only mean-density layers, coarse resolution (h ~ 185 km), no rotation, no tides, monopole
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
ImpactSimulator.exe --shot <scenario> <steps> <colorMode> <out.ppm> [count] [viewMode]
ImpactSimulator.exe --uishot <scenario> <steps> <colorMode> <out.ppm> [count] [viewMode]
```

`viewMode`: 0 = space, 1 = cross-section. `colorMode`: 0 temperature, 1 pressure, 2 density, 3 velocity,
4 material, 5 damage. `accuracy`: 0/1/2 self-gravity accuracy. PPM files can be converted with PIL:
`python -c "from PIL import Image; Image.open('x.ppm').save('x.png')"`.

## Source layout

- `src/materials.h` - material struct
- `src/scenario.h/.cpp` - presets, material table, initial condition builders (host Tillotson mirror)
- `src/sim.h`, `src/sim_cuda.cu` - all CUDA kernels, Barnes-Hut gravity, Sim::Impl
- `src/renderer.h/.cpp`, `src/gl_loader.h/.cpp`, `src/math3d.h` - OpenGL renderer & GL loader
- `src/app.h`, `src/ui.cpp`, `src/main.cpp` - app state, ImGui panel, Win32/WGL window, CLI modes
- `build.bat` - build script
- `third_party/imgui` - Dear ImGui v1.91.8
