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

The first four trace out to r = 60 instead of 10, with steps up to 1 and an
affine budget of 300. The object, its spin and the disk's motion stay the
scene's. A Kerr scene shows a black hole in the same looks.

Their stars and clouds are very far away. `optics::distant_sky` follows each
ray from r = 60 to infinity with the exact Kerr light equations (an integral
over 1/r), and g is the shift against an emitter at rest there. Test `looks`:
the direction agrees within 1e-5 with the same rays traced out to r = 1e7. Until
2027-01-01 the sky was painted on the sphere r = 60, which put light up to 0.32
off and, in the low view, drew the bright ring of stretched stars with a radius
of 23.4 deg instead of 26.9 deg. `plain` still shows the scene's own sky, a
sphere at the escape radius ([EMISSION.md](EMISSION.md)).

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
  Stars fade in over the outer 2% of the picture, or a bright one crossing the
  border of a film would flash for a single frame.
- **Clouds and streaks** are value noise. Detail finer than a pixel fades out.
  The streaks are wound up by the real orbital speeds: gas further in has run
  ahead, so they trail behind the rotation. The `looks` test checks the side.
- **Edges:** pixels whose neighbours ended differently get four extra rays.
  `plain` has none.
- **Glow and tone:** four blurs, then a filmic curve. `radio` uses one blur
  scaled to the brightest point.
- Changing the look moves to that look's view, which is a new trace. With "Keep
  my camera and disk when I change look" only the colours are redone. The one
  exception is leaving `plain`, which also traces the missing edge rays.

## Effects

Camera and film tricks on the finished colours, after the tracer: **only for
looks, none of it physics.** They change no ray, redshift or intensity, and
changing one traces nothing again. `plain` and `radio` have none. Code:
`src/rendering/effects.cpp`.

| Slider | What it does |
| --- | --- |
| Exposure | More or less light, in camera stops |
| Glow, Haze | Light bleeding around bright gas; a very wide, faint version of it |
| Gas detail | Finer streaks in the disk |
| Sparks | Bright made-up specks that lie in the disk and are bent and dimmed like it |
| Sky clouds | Brightness of the clouds behind |
| Contrast | Deeper blacks |
| One colour, Colour | Pull every colour towards one hue |
| Colour fringes, Dark corners, Film grain | Flaws of real lenses and film |

Natural is every look as designed, with no effect added. Off removes the glow too. Cinematic is a strong preset.

"Low, tilted camera" puts the camera at r = 24, theta = 84.3 deg, turned 9 deg,
with a disk from 3 to 16. Rays are traced for that camera; it is not a crop.

## Thick gas

"Thick gas" in Gold disk and Blue-hot disk (`--gas thick`) replaces the flat
disk with gas that has height. The same light paths are traced, and along each
one the tracer adds up

    I = sum of g^4 S (1 - e^(-dtau)) e^(-tau),   dtau = opacity * density * (distance seen by the gas)

so the gas glows, and it hides what lies behind it.

- **Calculated:** that sum along the bent path, and the redshift g of gas on
  circular Kerr orbits at each point (also used above and below the midplane,
  which is an approximation for thin disks).
- **Invented:** where the gas sits, how thick, clumpy, opaque and bright it is.
- **Left out:** gas lighting other gas (scattering), and its self-gravity and
  pressure. The gas never changes a light path.

Values: height 0.035 of the radius, samples every 0.05 along the path, each ray
starting at its own fixed offset so that steps show as fine grain, not bands.
The GPU build is `shaders/gravastar_gas.glsl`; rays redone on the CPU use its
twin, `src/rendering/gas.cpp`.

A ray ends once the gas in front lets less than 0.3% of the light behind through
(`gas_opaque`). In the low gold view that is 45% of the rays, and it halves the
number of integration steps. Sparks sit where the path itself meets the
midplane, not at the nearest sample, so they keep still from frame to frame.

Measured on llvmpipe, gold, low camera, Fast, 640x360 with 4 rays per pixel and
Cinematic effects: 9.3 s, against 11.4 s before rays could end early and 6.5 s
with the flat disk. Runs on that machine vary by a tenth or more. Test
`gas_gpu_vs_cpu`, 1,296 rays in FP64: GPU and CPU gas light differ by 9e-5 at
the 99th percentile and 0.019 at most, where the brightest ray has 10. At the
midplane the gas radius and redshift match the flat disk's, from separate code,
within 1e-5 for 95% of rays.

## Saving a picture

The studio's **Render picture** button and `gravastar_still` make the same
picture of any size with 1 to 64 rays per pixel, averaged before the glow:

```
gravastar_still --out gold.png --shot low --effects cinematic --maths fast
gravastar_still --out big.png --look blue --size 3840x2160 --rays 2
```

`--help` lists the rest. Beside `gold.png` comes `gold.json`: the scene, camera,
maths, effects, and what is calculated and what is only for looks. A picture is
never overwritten, and a cancelled one leaves no file. One that needs more
memory than is free is refused before it starts: 4K with 16 rays per pixel needs
9.5 GB. Maths can also be **careful**: fast maths, with the rays at edges and around
stars redone in accurate maths ([how close it gets](EDGE_STUDY.md)). It can't
draw thick gas. `gravastar_still` uses Accurate maths unless told otherwise; the studio
starts with Fast and shows an estimate, because Accurate takes far longer on
most cards.

## Measured

Mesa llvmpipe, a software Vulkan driver on 4 CPU threads. **Not RTX 3050
timings.** Fast maths, 1280x720:

| Look | Wall time | Final colour step | Edge rays |
| --- | ---: | ---: | ---: |
| gold | 14.4 s | 0.49 s | 69,968 |
| glass | 12.3 s | 0.77 s | 180 |
| blue | 12.3 s | 0.42 s | 48,456 |
| radio | 11.1 s | 0.05 s | 35,280 |

Unfinished images are coloured without stars, only where rays have been
traced, and stretched to full size. That work is held to about a tenth of the
elapsed time.

Time outside the GPU, gold at 1920x1080 with Fast maths on the same machine,
before and after the changes below (one run each; the GPU part is software here
and varies between runs):

| | Before | After |
| --- | ---: | ---: |
| Whole image | 20.9 s | 15.2 s |
| GPU part | 9.4 s | 9.0 s |
| Everything else | 11.5 s | 6.2 s |

- `disk_emission` no longer computes the curvature, which it never used, and
  `star_intensity` sums only the stars near the ray's direction: 4.3 to 1.8
  microseconds per ray on one thread. Both give the same numbers bit for bit
  (`emission` and `background` tests).
- Unfinished images cost a quarter or less of what they did.
- GPU results are read from cached memory where the driver offers it. This
  machine has only one kind of memory, so that gain shows only on a real card.

On an RTX 3050 laptop (one run each, 2027-01-01) the same gold view went from
10.2 s to 4.7 s. The GPU's own share stayed the same (1.73 s and 1.71 s), so
the whole gain is outside it. Of the 4.7 s, light took 0.79 s and colours
0.90 s. Which change helped most was not measured there.

The Render panel and the line printed on exit list this time: light (aiming
rays, redshift, brightness), colours, and CPU re-traces.

A saved picture on the same machine, 1920x1080 with 4 rays per pixel, low
camera, Cinematic, Fast: 33.1 s for 8,553,520 rays (GPU part 20.2 s, light 5.7 s,
colours 2.4 s, re-traces 0.8 s).

Fast against Accurate, gold at 682x384: 1.0% of pixels differ, 22 of 261,888 by
more than 8 levels, largest 34.

The far camera lies outside the r <= 10 validation box of `MODEL.md`. The
exterior there is exact Kerr. On the CPU, 192x108 gold-view rays at tolerance
1e-9 (step up to 1) and 1e-11 (step up to 0.2) had the same outcome for all
20,736 rays, with disk radius within 4.3e-5 and sky direction within 5.3e-6.
That is self-convergence, not an independent reference.

A few rays per million circle the gravastar until their affine budget of 300
runs out: 3 of 921,600 in the gold view at 1280x720, none in the low view, edge
rays not counted. They are drawn black and the Render panel counts them. Which rays these are changes
with the tolerance, as expected for light that is nearly trapped.

## Tests

`looks`: star position, magnification and g^4 on known maps; plain equals the
diagnostic mapping; the thread count does not change an image; every look's
view resolves every ray for both the gravastar and the black hole; every effect
slider changes the image, never the light data, and nothing when switched off;
the tilted and shifted camera.
`studio_render_drag`: saved pictures, cancel, and effects without new rays.
`still_tool`: one small picture from the command line.
`gas_gpu_vs_cpu`: thick gas on the GPU against the CPU, against the flat disk's
redshift, invisible without opacity, and no light path changed.
`vulkan_studio_render_smoke_look`: the studio lifecycle in gold, then a look
change that must not trace again.

## Not covered

The flat disk does not turn in a video; only thick gas does
([recording](RECORDING.md), "Look"). Colour is not spectral: it is a tint driven by redshift and radius.
