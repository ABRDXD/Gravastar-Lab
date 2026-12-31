# FP32 with FP64 edge re-traces (2026-12-31)

**Question.** Can an image traced in FP32, with only its risky pixels traced
again in FP64, stand in for a full FP64 image at 1080p?

**Result.** On nine 1920×1080 views, yes to within 8 of 255 colour levels:
no ray outcome differed from full FP64 and no pixel was more than 8 levels
off. It needed 2.2 to 3.3% of the FP64 work. It is not bit-identical, and
nothing in the studio or the recorder uses it yet.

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

## Limits

- Run on a software GPU (Mesa llvmpipe), so this measures correctness, not
  speed. "FP64 work" is the share of right-hand-side calls, not of time. The
  FP32 pass comes on top.
- One ray per pixel, the plain studio colours and stationary cameras between
  r = 6.5 and 8. Several rays per pixel, brighter looks with glow, and motion
  between frames are untested. A steady 3-level error could still flicker.
- Two scenes. A new scene or a farther camera needs its own run.

## Commands

```sh
build/desktop-release/gravastar_edge_study --timing            # speed, no reference
build/desktop-release/gravastar_edge_study --view edge_on      # scored against FP64
```

The scored run traces the whole image in FP64 and is slow. `--timing` runs the
chosen rule for real, re-tracing only what it flags.
