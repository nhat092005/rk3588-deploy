# Tools

Python scripts. Usage is in the docstring of each file. Run them with the `.venv` of the meta-repo unless "board" is noted.

## `check/`: verify an output

| Script | Verifies |
|---|---|
| `nv12_to_png.py` | Converts a raw NV12 frame to PNG |
| `check_preprocess.py` | RGA preprocess of `probe_preprocess` |
| `check_bench_preprocess.py` | Output of `bench_preprocess --dump` |
| `check_jpeg.py` | JPEG of `probe_jpeg` against its NV12 source |
| `check_output.py` | Files of one violation |
| `check_recordings.py` | Archive segments: decode, count frames |

## `generate/`: make an input or test data

| Script | Makes |
|---|---|
| `make_demo_video.py` | Demo videos in the camera format |
| `make_encode_clip.py` | 4K NV12 clip for `bench_encode` and `bench_jpeg` |
| `make_label_font.py` | `label_font.h` |
| `make_split_fixture.py` | Test data of the postprocess |
| `make_tracker_fixture.py` | Test data of the tracker |

Format a fixture before saving it, for example:

```bash
python3 tools/generate/make_split_fixture.py RAW.npz | clang-format --assume-filename=split_fixture.h > test/vision/postproc/split_fixture.h
```

## `accuracy/`: quality of an accelerator

| Script | Measures |
|---|---|
| `run_encode_x265.py` (board) | x265 speed, and PSNR of every stream |
| `check_jpeg_bench.py` | PSNR and tables of the `bench_jpeg` files |

## `plot/`: figures and tables

| Script | Input |
|---|---|
| `plot_bench_preprocess.py`, `plot_bench_draw.py`, `plot_bench_encode.py`, `plot_bench_jpeg.py`, `plot_bench_infer.py` | JSON of the bench of that name |

## Archive: letterbox 640 study

Measures the preprocess before the fixed 4:3 chain (`911b405`). `run_map_board.py` and the frames of `make_coco_nv12.py` need the code of `b20b533` or earlier.

| Step | Scripts |
|---|---|
| Frames | `generate/make_coco_nv12.py`, `generate/make_shift_frames.py` |
| Detection | `accuracy/run_map_board.py` (board), `accuracy/run_map_onnx.py`, `accuracy/run_map_crop.py` (board) |
| mAP | `accuracy/eval_map.py`, `accuracy/boot_map.py`, `accuracy/detect_postprocess.py` |
| RGA checks | `check/check_rga_crop.py`, `check/check_rga_shift.py` |
| Figures | `plot/plot_map.py`, `plot/plot_rga_crop.py` |
| Tests | `accuracy/test_canvas.py`, `accuracy/test_detect_postprocess.py` (`pytest`) |
