# Desktop studio (Phase E, 2026-11-24)

![Studio with all panels: the toy scene with Keplerian disk and stars, a pixel inspection on the right](images/studio_overview.png)

```text
cmake --preset desktop-release && cmake --build --preset desktop-release
build/desktop-release/gravastar_studio                      # default scene
build/desktop-release/gravastar_studio --scene benchmarks/optics_keplerian_kerr_stars_v1.json
```

The first launch after a build is slow: the GPU driver compiles the tracer
shader, once per maths setting. The Render panel says so until the first rays arrive.

## What you see

The window shows the selected scene traced by the GPU tracer with CPU
fallback (`GPU_TRACER.md`), refined coarse to fine: one ray per 16x16 block,
then 8, 4, 2 and 1. Any change (maths, resolution, camera, emission, scene) cancels
the current job between chunks (2048 rays in Accurate, 32768 in Fast) and starts again; the first blocky
image takes a fraction of a second. The old picture stays up until then, and a
job always shows its first picture before it gives way, so dragging the camera
keeps updating the view. Colours are the chosen look; Plain is the
diagnostic mapping of the linear data (`I/(1+I)`, gamma 1/2.2). None is linear
radiance. A 256x192 image in Plain
takes 7.9 s of GPU time on the RTX 3050 in Accurate and 0.1 s in Fast
(timings in `GPU_TRACER.md`). A kernel's first use adds one-time setup, which
the Render panel shows on its own line.

**Maths.** The Render panel always names the setting in use.

| Setting | Precision and tolerance | Use |
| --- | --- | --- |
| Fast (default) | FP32 at 1e-6, the recorder's preview settings | Flying around |
| Accurate | FP64 at the scene's own tolerance, the reference path | Final images and comparisons |

Fast must not use the scene tolerance: at 1e-10, 63% of the toy scene's FP32
rays fail their null check and go to the CPU. Pixel inspection always
re-traces at the scene tolerance, so near an edge it can differ from a Fast
pixel.

| Panel | Contents |
| --- | --- |
| GravastarLab studio | Device, window extent, frame rate and an ImPlot frame-time plot |
| (all) | **Tab** hides and shows every panel (`--panels off` starts without them); the strip that says what is calculated stays, in two lines. Panels can be moved and folded. Resizing the window puts them back; in a narrow window the right-hand ones start folded |
| Render | Scene preset, maths setting, resolution (96–1080 rows at the scene's aspect), Restart, progress, refinement level, GPU time, CPU time by part, CPU re-trace counts by reason, rays that ended without an answer; the orbit camera (r, theta, phi), Reset camera, bookmarks |
| Look (in Render) | Gold disk, Glass lens, Blue-hot disk, Radio telescope or Plain ([LOOKS.md](LOOKS.md)); a strip at the bottom always names the look, the maths and what is only for looks. "Low, tilted camera" shows the look from close to the disk. "Thick gas" gives the disk real depth in gold and blue; it takes about twice as long |
| Save a picture | Size (1080p, 1440p or 4K), rays per pixel, maths and a time estimate from the views finished so far; then progress and Cancel. Writes a PNG and a note to `~/Pictures/Gravastar` ([LOOKS.md](LOOKS.md)). The view waits meanwhile |
| Effects | Camera and film effects, only for looks: Off, Natural (the look as designed) or Cinematic, and a slider for each. They recolour the picture without tracing again |
| Science status | Family and parameters, core continuation, capture proxy, tolerances; and what the image is not: stability not assessed, prescribed disk motion, artistic star field, diagnostic colours |
| Emission | Disk on/off, ZAMO or Keplerian prograde (refused outside the stable timelike orbits), star background channel on/off |
| Pixel inspection | Right-click a pixel: the CPU tracer re-traces it with its trajectory; outcome, disk intensity and redshift or background, steps, null and invariant drifts, every event and near tangency, r along the ray, and the path in the x-z plane |
| Recording | Points to `gravastar_record` (`RECORDING.md`); the studio itself does not record |

**Camera.** Drag on the image to orbit, scroll to zoom, or edit r, theta and
phi. The camera is the scene's ZAMO observer moved to the new position.
Elevation stops 0.05 rad short of either pole (the launch frame's polar
margin), so the view never flips over the axis; distance stays between 2.5 and
90% of the scene's escape radius. Bookmarks (up to 16) last for the session.

Command-line options for scripted use: `--camera r,theta,phi`,
`--maths fast|accurate`,
`--look gold|glass|blue|radio|plain`, `--view look|low`,
`--gas thin|thick`, `--effects off|natural|cinematic`, `--rows N`, `--until-finished` (closes when
the image is complete and prints timings), `--inspect x,y` (prints the inspection), `--screenshot image.ppm` (the last
presented frame with panels), `--frames N`, `--width`, `--height`.

## How it is built

- Dear ImGui 1.93.0 and ImPlot 1.1, vendored unmodified (`THIRD_PARTY.md`).
- The window renderer copies its compute image to the swapchain image, then
  draws ImGui over it with Vulkan 1.3 dynamic rendering. Captures read the
  compute image, so the calibration smoke test's exact-pixel checks are
  unchanged; `screenshot()` copies the presented frame, overlay included.
- The view shader (`shaders/gravastar_view.comp`) shows an RGBA8 source
  buffer scaled to the window with its aspect kept.
- `tools/studio_render.cpp` runs the progressive render on a worker thread
  that owns one `GpuTracer` per maths setting and colours the traced pixels on
  all CPU threads (pixels are independent, so the image is the same); the UI thread only copies the latest image.
- Ray colour and radiance come from `ray_sample`/`sample_color` in
  `include/gravastar/optics/scene.hpp`, shared with the CPU reports.

## Tests

| CTest | What it does |
| --- | --- |
| `vulkan_studio_smoke` | Calibration pattern, 24 frames, resize, minimize/restore, three exact-pixel captures, at least 20 frames with the ImGui overlay drawn |
| `studio_render_drag` | No window: restarts the render every 2 ms, as a camera drag does, in both maths settings; pictures must keep coming, never be blank and keep their look; the last one must finish. Then the Render button: a saved picture and its note, a refused overwrite, a cancel, the view coming back, and effects that trace nothing |
| `vulkan_studio_render_smoke` | Real render: first image; a long 384-row job cancelled by a quality change (measured 52 ms to the next job, ceiling 3 s); resize; minimize/restore; a camera change; finished image; screenshot with at least 50 colours (measured 638). Runs in Accurate |
| `vulkan_studio_render_smoke_fast` | The same script in Fast |
| `vulkan_studio_render_smoke_look` | The same script in Fast with the gold look, then a look change that must not trace rays again |

**Limits found by the tests.** This Wayland session ignores the program's own
minimize request, so neither smoke test can check that no frames are drawn
while minimized; the render smoke test prints that it was not exercised.
Vulkan validation layers are not installed on this machine, so the overlay's
Vulkan use has not been checked by them.

## Not covered

No time dependence, hotspots or polarization. Bookmarks are not saved between
sessions. Recording is done by `gravastar_record`, not from inside the
studio (no camera-track editor yet). Panels can cover much of a
small window; they can be collapsed or moved.
