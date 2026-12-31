# Looks (2026-12-31)

A look turns the light data of a traced image into colours. It is a separate
switch from Maths (Fast or Accurate), and it never changes a light path,
redshift or intensity. Code: `src/rendering/looks.cpp`, C++20 on the CPU.

| Look | Key | Starting camera r, theta, field of view | Disk |
| --- | --- | --- | --- |
| Gold disk (default) | `gold` | 28, 80 deg, 38 deg | 3 to 11 |
| Glass lens | `glass` | 28, 72 deg, 32 deg | off |
| Blue-hot disk | `blue` | 28, 48 deg, 36 deg | 3 to 9 |
| Radio telescope | `radio` | 28, 20 deg, 32 deg | 3 to 6 |
| Plain | `plain` | the scene's own | the scene's own |

The first four move the escape sphere (the sky) from r = 10 to r = 60, with
steps up to 1 and an affine budget of 300. The object, its spin and the disk's
motion stay the scene's. A Kerr scene shows a black hole in the same looks.

## What is real and what is not

- **Calculated:** light paths, redshift g, and brightness (`g^4 (r_in/r)^3` for
  the disk, `g^4` for the sky, lensing magnification for stars).
- **Theory:** the gravastar. None has been observed.
- **Project choice:** a see-through shell, the continuation of the core, the
  disk's size and prescribed motion.
- **Just for looks:** all colours, the glow, disk streaks and the soft outer
  edge, every star and cloud. The cloud band is placed so that it shows through
  the centre. In `radio`, the colour and blur are chosen by eye; it is not a
  simulated telescope.

The studio always shows these labels in a strip at the bottom.

## How it works

- `LightSample` keeps, per ray: outcome, redshift, disk intensity and hit
  point, or sky direction. `plain` is the old diagnostic colour, byte for byte.
- **Stars** are points. Each triangle of neighbouring sky rays maps to a patch
  of sky, and a star in that patch is drawn at the matching image point with
  magnification = image area / sky area. The cap (60) is a display choice,
  because magnification diverges on caustics. Where neighbouring rays land more
  than about 0.2 rad apart the map is not resolved and stars are left out.
- **Clouds and streaks** are value noise. Detail finer than a pixel fades out.
- **Edges:** pixels whose neighbours ended differently get four extra rays.
  `plain` has none.
- **Glow and tone:** four blurs, then a filmic curve. `radio` uses one blur
  scaled to the brightest point.
- Changing the look moves to that look's view, which is a new trace. With "Keep
  my camera and disk when I change look" only the colours are redone. The one
  exception is leaving `plain`, which also traces the missing edge rays.

## Measured

Mesa llvmpipe, a software Vulkan driver on 4 CPU threads. **Not RTX 3050
timings.** Fast maths, 1280x720:

| Look | Wall time | Final colour step | Edge rays |
| --- | ---: | ---: | ---: |
| gold | 14.4 s | 0.49 s | 69,968 |
| glass | 12.3 s | 0.77 s | 180 |
| blue | 12.3 s | 0.42 s | 48,456 |
| radio | 11.1 s | 0.05 s | 35,280 |

Unfinished images are coloured without stars, and that work is held to about a
fifth of the elapsed time.

Fast against Accurate, gold at 682x384: 1.0% of pixels differ, 22 of 261,888 by
more than 8 levels, largest 34.

The far camera lies outside the r <= 10 validation box of `MODEL.md`. The
exterior there is exact Kerr. On the CPU, 192x108 gold-view rays at tolerance
1e-9 (step up to 1) and 1e-11 (step up to 0.2) had the same outcome for all
20,736 rays, with disk radius within 4.3e-5 and sky direction within 5.3e-6.
That is self-convergence, not an independent reference.

## Tests

`looks`: star position, magnification and g^4 on known maps; plain equals the
diagnostic mapping; the thread count does not change an image; every look's
view resolves every ray for both the gravastar and the black hole.
`vulkan_studio_render_smoke_look`: the studio lifecycle in gold, then a look
change that must not trace again.

## Not covered

`gravastar_record` still writes the plain colours, so videos have no looks yet.
Colour is not spectral: it is a tint driven by redshift and radius.
