# Benches

Hardware accelerator against the CPU, one bench per pipeline stage. Cross-compile only.

| Bench | Stage | Compares |
|---|---|---|
| `bench_preprocess` | 1. Rotate, scale, NV12 to RGB | OpenCV (1 and 8 threads) and RGA2, RGA3 |
| `bench_draw` | 2. Draw box outlines (labels not measured) | OpenCV (1 and 8 threads) and RGA2 |
| `bench_encode` | 3. H.265 encode | MPP. The CPU side (x265) is `tools/accuracy/run_encode_x265.py` |
| `bench_jpeg` | 4. JPEG encode | MPP and libjpeg-turbo (1 thread) |
| `bench_infer` | 5. NPU inference | CPU cost only, no CPU path to compare |

- Lock the frequencies first: `sh/env/lock_freq.sh`.
- Options and method: the header of each file in `stage/`.
- `--json FILE` saves the result. Keep it in `measurements/<stage>/`, see [`../measurements/README.md`](../measurements/README.md).
- Fix the CPU core with `taskset -c N` for `bench_jpeg` and `bench_infer`: their time depends on it.
- Draw the figures with `tools/plot/plot_bench_<stage>.py`.
