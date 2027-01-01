# FP32 with FP64 edge re-traces (2026-12-31)

**Question.** Can an image traced in FP32, with only its risky pixels traced
again in FP64, stand in for a full FP64 image at 1080p?

**Result.** On nine 1920×1080 views, yes to within 8 of 255 colour levels:
no ray outcome differed from full FP64 and no pixel was more than 8 levels
off. It needed 2.2 to 3.3% of the FP64 work. It is not bit-identical.

**In the glowing looks (2027-01-01), nearly:** every ray ends where FP64 says,
but the edge rule alone leaves up to 42 pixels of a 1280×720 picture more than
8 levels off, nearly all of them stars. The light rule below leaves none in gold,
blue or glass from the looks' own cameras at that size, for 8 to 12% of the FP64
work. It is not perfect from every camera, so this improves Fast pictures, and
Accurate pictures keep FP64 for every ray. The reusable forms are
`rendering::trace_careful` (`rendering/careful.hpp`) and, for the looks,
`rendering::trace_careful_light` (`rendering/careful_looks.hpp`). The
studio's Render button and `gravastar_still` offer it as a third kind of maths
for saved pictures ("Saved pictures" below). The live view and the recorder do
not use it.

## The rule

`gravastar_edge_study` (`src/experiments/edge_study.cpp`) traces every pixel in
FP32 at tolerance 1e-6. It then traces a pixel again in FP64, at the scene
tolerance, when any of these holds:

1. its outcome (disk, sky or limit) differs from one of its eight neighbours;
2. it and a neighbour both hit the disk, but more than 0.5 apart in affine
   parameter, so they belong to different images of the disk;
3. its FP32 ray is among the 0.2% that needed the most right-hand-side calls.

Rules 1 and 2 are applied again to the updated image until nothing new is
flagged. That took one or two passes.

**Why rule 3 is needed.** The longest rays wind around the object before they
leave, so FP32 error grows most there. Such a pixel can be wrong while matching
all its neighbours. Without rule 3, three of the nine views kept 17, 14 and 37
pixels more than 8 levels off, the worst by 235, and two of them kept 4 and 8
wrong outcomes. An earlier version flagged rays above 1.5 times the median cost
instead; it re-traced about 40% of some views, so a fixed share is used.

## Results

One ray per pixel, compared with full FP64 at the scene tolerance. Pixels off
are counted by their largest channel difference.

| View (r, inclination) | FP32 alone: outcomes wrong / over 8 levels | Re-traced | FP64 work | After: outcomes wrong / over 8 / over 2 levels | Worst | PSNR |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| `default` (8, 60°) | 46 / 65 | 1.57% | 2.31% | 0 / 0 / 125 | 5 | 64.8 dB |
| `low_close` (6.5, 80°) | 53 / 62 | 1.47% | 2.23% | 0 / 0 / 217 | 5 | 63.8 dB |
| `edge_on` (8, 89°) | 186 / 233 | 3.00% | 3.29% | 0 / 0 / 2,395 | 8 | 60.5 dB |
| `near_pole` (8, 20°) | 62 / 188 | 2.06% | 3.04% | 0 / 0 / 38 | 5 | 65.6 dB |
| `kerr_edge_on` (8, 89°) | 3 / 14 | 1.45% | 2.25% | 0 / 0 / 0 | 1 | 84.4 dB |
| `check_mid` (7.2, 40°) | 66 / 153 | 2.02% | 2.59% | 0 / 0 / 29 | 5 | 63.5 dB |
| `check_south` (7.5, 106°) | 73 / 88 | 1.55% | 2.32% | 0 / 0 / 990 | 8 | 62.6 dB |
| `unseen_high` (6.8, 29°) | 91 / 266 | 2.24% | 2.81% | 0 / 0 / 56 | 7 | 64.4 dB |
| `unseen_low` (7.8, 83°) | 130 / 170 | 2.25% | 3.18% | 0 / 0 / 1,600 | 8 | 61.6 dB |

The last two views were first run after the rule had been fixed. Star scenes
are `optics_keplerian_stars_v1`; `kerr_edge_on` is
`optics_keplerian_kerr_stars_v1`.

**Edge-on views keep the most small differences:** up to 2,395 pixels (0.12%)
are 3 to 8 levels off. Also re-tracing pixels that differ from a neighbour by
more than 24 levels lowers that to 1,344 in `edge_on`, for 10.0% of the FP64
work instead of 3.3%.

## In the looks, with several rays per pixel, and between frames

`gravastar_look_study`, from each look's own camera (r = 28). "Over 8" counts
pixels of the developed picture that differ from full FP64 by more than 8 of
255 levels; "rays" counts wrong outcomes. All numbers in this section and the
next two were measured again after the stars moved to infinity (0d53a3c), except
where stated.

| Picture | FP32 alone: rays / over 8 | Careful edges: rays / over 8 | Worst | FP64 work |
| --- | ---: | ---: | ---: | ---: |
| gold, 1280×720 | 14 / 55 | 0 / 15 | 23 | 5.0% |
| blue, 1280×720 | 5 / 24 | 0 / 16 | 117 | 3.8% |
| glass, 1280×720 | 29 / 93 | 0 / 42 | 82 | 0.8% |
| radio, 1280×720 | 10 / 0 | 0 / 0 | 1 | 2.5% |
| gold, 960×540, 2×2 rays per pixel | 47 / 61 | 0 / 13 | 23 | 3.8% |
| glass, 960×540, 2×2 rays per pixel | 37 / 35 | 0 / 28 | 35 | 0.7% |

**Why stars remain.** The looks draw stars as points placed by the directions
of neighbouring rays, so a small direction error moves a bright star by part
of a pixel or changes whether it is drawn. With stars switched off, careful
edges left 10 pixels over 8 levels in glass (worst 15) and none in gold or
blue (before the stars moved).

**Flicker with the edge rule.** Six frames at 640×360, the camera turning
0.0105 rad per frame. The error changed by more than 8 levels between two frames
in at most 9 pixels (gold) and 33 (glass), against 24 and 52 with FP32 alone.
The real motion changes about 10,500 and 7,600 pixels by that much.

## The light rule: stars and fine sky detail

**Where the wrong stars come from.** Rays that stay outside the shell leave the
FP32 pass with a typical direction error of 3e-7 rad, far below a pixel
(1e-3 rad). Rays that pass through the object are off by about 1e-4 rad, and up
to 1e-2 near its rim, where the lens also enlarges the error. FP64 at the same
1e-6 tolerance is still off by about half as much, so much of this is step size,
not rounding. Ending steps exactly at the shell's two radii was tried in the GPU
kernel: it cut the FP64 error about tenfold at tolerance 1e-7 (99th percentile),
but FP32 at 1e-6 by only a tenth, so it was not kept.

`risky_light()` therefore names, after the edge rule, the sky rays whose
direction shows in the picture:

1. both sides of a fold, where neighbouring triangles of rays see the sky the
   other way round. Star images appear and vanish there in pairs. Triangles
   wider than 0.2, which hold no stars, count as a different side too;
2. the four rays around every star image whose peak is at least 0.01 in the
   look's linear light;
3. neighbouring sky pixels more than 16 levels apart with the stars off.

It repeats until nothing new is named, two or three rounds.

| Picture | Edge rule: over 8 / worst | With the light rule: over 8 / worst | FP64 work |
| --- | ---: | ---: | ---: |
| gold, 1280×720 | 15 / 23 | 0 / 6 | 5.0% → 9.3% |
| blue, 1280×720 | 16 / 117 | 0 / 2 | 3.8% → 7.9% |
| glass, 1280×720 | 42 / 82 | 0 / 4 | 0.8% → 12.2% |
| radio, 1280×720 (rule not needed) | 0 / 1 | 0 / 1 | 2.5% |
| gold, 960×540, 2×2 rays per pixel | 13 / 23 | 0 / 2 | 3.8% → 6.3% |
| glass, 960×540, 2×2 rays per pixel | 28 / 35 | 0 / 4 | 0.7% → 8.8% |

The thresholds were chosen on the first three. These cameras were run only
after that, at 1280×720:

| Look, r, inclination | Edge rule: over 8 / worst | With the light rule: over 8 / worst | FP64 work |
| --- | ---: | ---: | ---: |
| gold, 20, 34° | 41 / 53 | 0 / 4 | 12.2% |
| glass, 18, 52° | 236 / 111 | 2 / 15 | 17.0% |
| blue, 22, 87° | 27 / 56 | 0 / 7 | 11.4% |
| gold, 15, 115° | 81 / 110 | 0 / 7 | 12.5% |

**Flicker with the light rule:** in the same six frames, no pixel's error changed
by more than 8 levels in gold or glass. At 640×360 it took 15 to 17% of the FP64
work: small pictures have more stars and edges per ray. Nobody has watched a
video of it.

## Saved pictures

`render_still()` takes an FP64 tracer for careful maths. Every ray of the grid
goes through `trace_careful_light`. The extra rays at edges, four per edge ray,
go straight to FP64. Scored against the same picture with every ray in FP64,
4 rays per pixel, natural effects unless stated, on llvmpipe:

| Picture | Fast: pixels over 8 levels (worst) | Careful (worst) | Rays in FP64 | Seconds fast / careful / accurate |
| --- | ---: | ---: | ---: | ---: |
| gold 1920×1080 | 160 (55) | 0 (4) | 4.6% | 42 / 80 / 187 |
| glass 1920×1080 | 325 (192) | 7 (20) | 3.1% | 47 / 74 / 225 |
| glass 960×540 | 59 (35) | 0 (4) | 5.6% | 10 / 16 / 50 |
| gold 960×540, cinematic effects | 86 (45) | 16 (29) | 8.7% | 12 / 22 / 50 |

The seconds come from a software GPU. They say nothing about a real card, where FP64 costs far more: on an
RTX 3050 expect most of the time to go into the FP64 rays.

- **Edge rays.** Leaving them in FP32 kept 5 of 5 wrong pixels in a small gold
  picture. Redoing only edge pixels whose four rays disagree left 1 at 960×540
  with one ray per pixel; sending all of them to FP64 left 0 (before the stars
  moved).
- **Large glass** keeps 7 pixels, with the worst 20 levels off. Before the stars
  moved it kept none, so expect a few such pixels from some views.
- **Cinematic effects** keep a few wrong pixels. The sparks amplify small
  errors in where a ray hits the disk. Also redoing sharp detail on the disk
  took 2.4 times the FP64 rays and still left 6 (before the stars moved), so it was
  not kept.
- **Thick gas is refused.** Its FP32 errors are spread over the whole disk: with
  36% of the rays redone, a 480×270 gold picture still had 888 pixels over 8
  levels, against 1,497 in Fast.
- The studio's time estimate assumes that 20% of half a million rays are redone,
  that the share halves for four times as many rays, and that each costs twice
  an average FP64 ray. Measured shares stay just below that.

## Speed on an RTX 3050

`gravastar_edge_study --timing` at commit dc5026b, 1920×1080, RTX 3050 6GB
Laptop GPU, run by Abhinav on 2027-01-01. One run per view.

| View | FP32 pass: all / on the GPU | Redone in FP64 | Edges: all / on the GPU | Total |
| --- | ---: | ---: | ---: | ---: |
| `default` | 14.91 / 1.51 s | 32,523 (1.57%) | 14.82 / 6.33 s | 29.73 s |
| `low_close` | 18.17 / 3.99 s | 30,620 (1.48%) | 6.04 / 5.47 s | 24.21 s |
| `edge_on` | 15.17 / 4.08 s | 62,619 (3.02%) | 12.41 / 11.50 s | 27.58 s |
| `near_pole` | 16.15 / 4.06 s | 42,643 (2.06%) | 10.85 / 10.15 s | 27.01 s |
| `kerr_edge_on` | 6.04 / 1.45 s | 30,186 (1.46%) | 4.10 / 3.86 s | 10.14 s |
| `check_mid` | 14.20 / 3.64 s | 41,996 (2.03%) | 10.83 / 10.07 s | 25.03 s |
| `check_south` | 18.24 / 3.91 s | 32,174 (1.55%) | 6.14 / 5.76 s | 24.37 s |
| `unseen_high` | 13.78 / 3.74 s | 46,469 (2.24%) | 13.62 / 12.78 s | 27.40 s |
| `unseen_low` | 15.98 / 3.15 s | 46,929 (2.26%) | 9.43 / 8.71 s | 25.41 s |

**Against full FP64, about 9 to 17 times faster, as an estimate.** Full FP64
was not timed. Dividing each view's FP64 GPU time by its share of the FP64 work
in the first table gives about 3 to 8 minutes per picture.

**These totals are too high.** That version of the tool worked out the colour of
every pixel on one CPU thread. At 960×540 on the cloud machine, that took 3.1 s
of the 4.3 s spent outside the GPU in `default`, 2.2 of 3.4 s in `edge_on` and
0.8 of 1.6 s in `kerr_edge_on`: the same order as on the laptop (13.4, 11.1 and
4.6 s at 1080p). Reading results back from the GPU costs every view the same, so
it can explain at most the 4.6 s seen in `kerr_edge_on`. `--timing` now times
`trace_careful` itself, which uses every CPU thread and redoes the same rays.
**It has not been run on the RTX 3050 yet.**

The `default` view came first and spent 8.5 s of its edge pass outside the GPU;
the others spent under 1 s. Preparing the FP64 kernel, once per start, is the
likely cause. `setup_s` now shows it.

## Limits

- Colours and outcomes were compared on a software GPU (Mesa llvmpipe) only.
  The RTX 3050 run timed the pictures but did not score them.
- "FP64 work" is the share of right-hand-side calls, not of time. The FP32 pass
  comes on top.
- The first table is one ray per pixel in the plain colours, with cameras
  between r = 6.5 and 8. The light rule's own tables leave out the extra edge
  rays and the effects; "Saved pictures" includes them.
- The light rule has not been timed on the RTX 3050. It costs more FP64 work than
  the edge rule timed above.
- Two scenes. A new scene or a farther camera needs its own run.

## Commands

```sh
build/desktop-release/gravastar_edge_study --timing            # speed, no reference
build/desktop-release/gravastar_edge_study --view edge_on      # scored against FP64
build/desktop-release/gravastar_look_study --look glass --width 1280 --height 720
build/desktop-release/gravastar_look_study --look gold --width 640 --height 360 --frames 6
build/desktop-release/gravastar_look_study --look gold --width 1920 --height 1080 --timing
```

The scored run traces the whole image in FP64 and is slow. `--timing` times
`trace_careful`, which re-traces only what the rule flags.
