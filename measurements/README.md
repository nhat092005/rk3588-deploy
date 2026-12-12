# Measurements

Results of the benches in `bench/`, kept as evidence for the numbers in docs and reports. Only this README is tracked: keep a copy of any result that a report quotes.

```text
measurements/
├── <stage>/<YYYY-MM-DD>_<tag>/<name>.json     one folder per run on the board
└── summary/                                   figures, tables and report text
```

- Two runs compare only if both have `locked: true` before and after.
- Each JSON holds the OpenCV build, the clock state before and after, the sizes, the runs and the result of every method.
- `<date>_figures/` folders hold `tables.md`, made by `tools/plot/plot_bench_<stage>.py`. Their PNG and captions are merged into `summary/figures/report/`.

Unless noted, the latency runs of stages 1, 2 and 4 are 300 runs after 30 warmup with the frequencies locked and the NPU idle.

## Stage 1: preprocess

### `preprocess/2026-11-22_full-range/`

`bench_preprocess --sweep source --json sweep_source.json` and `--sweep output --json sweep_output.json`. Gradient frame, 3840x2160 for the output sweep, 640x640 for the source sweep.

### `preprocess/2026-11-22_fps-npu-after-reboot/`

`bench_preprocess --sweep fps --seconds 10`, 3840x2160 into 640x640, at 10, 30, 60, 120 FPS and as fast as possible, gradient frame. `fps_rest.json` is without NPU. `fps_npu.json` is with `--npu resource/rknn/best-rk3588.rknn` (back to back, cores auto, one inference run alone first as baseline). Board idle after a restart.

`preprocess/2026-11-22_fps-npu/` is the same before the restart: a kernel thread (`ksoftirqd`) made its `system_cpu_percent` about 12.5 points too high. Do not use it.

### `preprocess/2026-11-22_patterns/`

`bench_preprocess --size 3840x2160 --target 640 --pattern gradient|bars|noise --runs 30 --warmup 5 --json <pattern>.json`: pixel difference of each method per pattern.

### `preprocess/2026-11-23_map/`

mAP, not latency: COCO val2017 (5000 pictures) with the reference input and the six methods, detectors run on the NPU.

| Folder | Content |
|---|---|
| `int8/` | `tools/accuracy/run_map_board.py`, 3 shards, one NPU core each: 4 INT8 models of `rknn_model_zoo` v2.3.2 |
| `fp32/` | `tools/accuracy/run_map_onnx.py`: the same models in FP32 on the PC |
| `eval/` | `map.json`, `map.md` of `tools/accuracy/eval_map.py` |
| `fig5/` | Figure of `tools/plot/plot_map.py` |

The frames come from `tools/generate/make_coco_nv12.py`. Three pictures (long side 640, height 638) that the RGA refuses are left out for every input.

### `preprocess/2026-11-24_map4k/`

The same on 4K frames: 2000 COCO pictures (500 of a seed 0 sample, 1500 more of seed 1, ids in `ids4k.txt`), each enlarged to fill 3840x2160 (4.5 times for 640x480, centred on grey 114), so the preprocess scales down about 6 times as for the camera.

| Method | mAP change against the reference | 95% interval |
|---|---|---|
| cv1 | +0.07 | |
| R2 | +0.07 | -0.08 to +0.17 |
| RGA3 | -0.32 | -0.52 to -0.14 |

- Reference: the CPU `model_io.preprocess` on the decoded 4K frame, not the ground truth.
- Run: `run_map_board.py --canvas 3840x2160`, 14 batches of 150 (3 shards each). The board was rebooted between batches: after about 330 frames the `reserved` CMA heap failed (`cma_alloc ... ret: -16`) and the RGA refused R2, then every method (cause unverified).
- Files: `eval_4k/` (`map.json`, `map.md`), `fig6/` (`plot_map.py --canvas`), `boot2000.json` (100 paired bootstrap resamples for ref, cv1, R2, R30, from `boot.py`, which is not in the repo).
- `first500/` is the first 500 pictures alone: too few to tell a loss of 0.3 point from none.

### `preprocess/2026-11-24_endurance/`, `preprocess/2026-11-26_rga3-crop/`

Endurance run, and the RGA3 source rectangle crop test. Described in `summary/preprocess.md`.

## Stage 2: draw

### `draw/2026-11-27_draw/`

`bench_draw --sweep boxes --json boxes.json` (3840x2160, 1 to 128 boxes) and `--sweep source --json source.json` (12 boxes, 1280x720 to 7680x4320). Gradient frame, `reserved` heap. The frames of the three methods were equal byte for byte at every point.

`boxes_fresh.json`, `source_fresh.json`: the same with `--frame fresh` (untouched picture put back before every run, not timed). Against the reused frame, cv1 and cv8 change by at most 14% (cv1 at most 2%), R2 by up to -49% (1 box) and +44% (7680x4320). The figures use the fresh frame.

## Stage 3: encode

### `encode/2026-11-27_encode/`

90-frame 3840x2160 clip of `tools/generate/make_encode_clip.py` (COCO mosaic, 8 pixels per frame). Frequencies locked on both sides.

| Side | Command |
|---|---|
| MPP | `bench_encode --input clip4k.nv12 --out mpp.h265 --json mpp.json`: 20 Mbps, 30 FPS, key frame every 30, 3 runs after 1 warmup |
| x265 | `tools/accuracy/run_encode_x265.py clip4k.nv12 x265.json --runs 2 --stream mpp=mpp.h265`: `ultrafast:8`, `ultrafast:1`, `veryfast:8`, PSNR of every stream |

## Stage 4: JPEG

### `jpeg/2026-11-27_jpeg/`

MPP and libjpeg-turbo on the stage 3 clip, 8 images, step 11. Commands in `run_all.sh`.

| File | Run |
|---|---|
| `jpeg4k_big.json` | `taskset -c 7`, qualities 50, 75, 90, 99 |
| `jpeg4k_little.json` | `taskset -c 0`, quality 90 |
| `jpeg4k_free_N.json` | Unpinned, quality 90, three times |
| `jpeg4k_core1.json` | Core 1, quality 90 (run with stage 5) |
| `jpeg720_big.json` | `taskset -c 7`, 1280x720 copy (`ffmpeg scale=1280:720:flags=bilinear`) |
| `check4k.json`, `check720.json` | PSNR and tables, `tools/accuracy/check_jpeg_bench.py` |

## Stage 5: inference

### `infer/2026-11-27_infer/`

`bench_infer --model ppe6-960-rk3588.rknn` (YOLOv8s INT8, 960x960, 6 classes; the app model at that time), constant input, back to back: 300 runs after 30 warmup, frequencies locked. Commands in `run_all.sh`.

- `--cores auto` under `taskset -c 7`, `-c 0`, `-c 1`, and unpinned three times.
- `--cores 012` under `taskset -c 7` and `-c 0`.
- `perf_detail.txt`: per-operator table of the RKNN runtime (`RKNN_FLAG_COLLECT_PERF_MASK`, a temporary build).
