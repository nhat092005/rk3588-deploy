# rk3588-deploy

C++ app for the Orange Pi 5 (RK3588): camera, NPU detection, tracking, violation rule, H.265 and JPEG evidence, live view.

| Document | Content |
|---|---|
| [`resource/config/README.md`](resource/config/README.md) | Every option and flag |
| [`library/README.md`](library/README.md) | The libraries |
| [`bench/`](bench/README.md), [`probes/`](probes/README.md), [`tools/`](tools/README.md) | Benches, hardware probes, scripts |
| [`measurements/README.md`](measurements/README.md) | Bench results |
| [`CODING_STANDARD.md`](CODING_STANDARD.md) | C++ rules. The other rules: `STANDARDS.md` of the meta-repo |

## Quick start

```bash
# PC, in deploy/
make                      # cross build into build-arm/
make format tidy          # clang-format, clang-tidy

# PC, in the meta-repo root
make sync-board           # build and copy to the board
make check-board          # run every test on the board

# Board, in ~/rk3588-board/deploy/bin
./rk3588_deploy                                        # options of app_config.json
./rk3588_deploy --camera-rotation 180 --archive true   # flags win over the file
```

## Layout

| Path | Content |
|---|---|
| `app/` | `rk3588_deploy`, the executable |
| `library/` | Libraries, in 5 groups |
| `test/` | Tests, same folders as `library/` |
| `bench/`, `probes/` | Benches, hardware probes |
| `resource/` | `config/` (tracked), `rknn/` model and `demo/` videos (not tracked) |
| `sh/` | Board scripts: `env/` setup, `stream/` live view, `record/` MP4 capture |
| `tools/` | Python scripts |
| `cmake/` | Build switches, toolchain, SDK finder |
| `measurements/` | Bench results (not tracked) |

## Build switches

Set `ON` or `OFF` in `cmake/build_config.cmake`, then `make`.

| Switch | Builds |
|---|---|
| `BUILD_APP` | The app |
| `BUILD_TEST_<NAME>` | `test_<name>` |
| `BUILD_PROBE_<NAME>` | `probe_<name>` |
| `BUILD_BENCH_<NAME>` | `bench_<name>` |

- The file wins over `-D`. A missing line stops the configure and names it.
- `OFF` leaves the old binary in `build-arm/` until `make distclean`.
- `cmake --install build-arm --prefix <dir>` writes the tree that goes to the board (`bin/`, `bin/test/`, `bin/probes/`, `bin/bench/`). Whatever is built is installed.
- Native build: `make TOOLCHAIN= BUILD_DIR=build`. It skips the probes and the tests that need the board.

## Pipeline

```text
camera -> preprocess (RGA) -> NPU -> tracker -> parts -> rule -> draw -> H.265
                                                           \-> JPEG, clip (violation)
```

| Stage | Size | Set by |
|---|---|---|
| Sensor | 4224x3136 | Read from the camera |
| ISP crop | 4160x3120, centred | Largest crop with the frame proportions, sides a multiple of 16 |
| Frame, every stored output | 1536x1152 | `source.camera.width`, `height` |
| Model input | 768x576 | The model. Whole frame scaled down, no padding |

### Model

- File: `resource/rknn/anc1-slim-768x576-rk3588.rknn` (ANC1_Slim, not in git).
- Same proportions as the upright frame, and no larger. Otherwise the app stops at start.
- Split head of six outputs: box `{1,4,H/s,W/s}` (reg_max 1) and class logits `{1,nc,H/s,W/s}` for the strides 8, 16, 32. Decoded on the CPU. A one-output head is refused.
- NMS: IoU 0.6 per class. Tracker: BoT-SORT without ReID and camera motion compensation.

### Violation rule

| Step | Behavior |
|---|---|
| Parts | Each tracked person keeps one head and one body, voted over time (0.33 s), so one wrong frame changes nothing. A lasting change shows after about 0.3 s |
| Report | After the part shows a violation for `rule.hold_seconds` (1 s) |
| Short loss | A gap up to `rule.gap_seconds` (0.5 s) does not report twice |
| Cooldown | The same track is not reported again for `rule.cooldown_seconds` (60 s) |
| Drawing | A violator is yellow while a violating part is shown and the violation is reported or held back by the cooldown |

Constants of the vote: `library/vision/rule/part_state.h`.

### Threads

| Thread | Core | Work |
|---|---|---|
| camera | 6 (big) | Frame from the source, RGA preprocess |
| NPU | 5 (big) | Inference, decode, tracker, parts, rule |
| writer | 4 (big) | Upright copy, boxes, labels, H.265 |
| evidence | 7 (big) | JPEGs. A second thread on the same core writes them, `event.json` and the retention, so a slow disk does not hold up the images (up to 64 frames wait in RAM, about 1.4 MB each). Only with violations on |
| clip | 3 | The video around the violations. Only with `--violation-clip true` |
| archive | 3 | Segment files. Only with `--archive true` |
| stream | 2 | Packets to `ffmpeg`. Only with `--stream true` |
| demo video | 1 | The output file of a demo. Only with `--source demo` |

No thread waits for the next one: a full queue drops the frame and counts it.

## Board setup

```bash
# Board, once: let the app open /dev/dma_heap/reserved, which the RGA2 needs
sudo bash ~/rk3588-board/deploy/sh/env/install_udev_rules.sh
```

## Run at boot

```bash
# Board, once
sudo bash ~/rk3588-board/deploy/sh/env/install_service.sh
sudo systemctl enable --now rk3588-deploy      # start now and at every boot
journalctl -u rk3588-deploy -f                 # log
sudo systemctl stop rk3588-deploy              # before a manual run: both need the camera and the NPU
```

systemd restarts the app when it fails or hangs.

## Live view

RTSP copy of the recorded H.265 stream (about 20 Mbit/s), no extra encoding.

```bash
# Board, in ~/rk3588-board
bash deploy/sh/env/install_mediamtx.sh         # once
bash deploy/sh/stream/run_mediamtx.sh          # before the app, again after every reboot
deploy/bin/rk3588_deploy --stream true

# PC
ffplay -fflags nobuffer -flags low_delay -rtsp_transport tcp rtsp://<board>:8554/live
```

- At start the app checks the address, `ffmpeg` and the server. A failed check stops it with exit code 1.
- A failure while running gives one warning. Detection, archive and clips go on.
- A slow viewer loses packets until the next key frame (every second). The pipeline never waits.
- Only the board may publish. Anyone on the network may watch, no password (`sh/stream/mediamtx.yml`).

## Placing the camera

The evidence has to show the violation, not who the person is. How much of a person a viewer can make out depends on the pixels per metre where the person stands, which is 2304 (the width of the frame) over the width of the scene there, in metres:

| A viewer can | Pixels per metre (IEC 62676-4:2025) | Scene at most this wide |
|---|---|---|
| Tell a person from a vehicle or an animal (discern) | 80 | 28.8 m |
| See the type of person, the gait and the behaviour (characterise) | 250 | 9.2 m |
| Confirm a known person (validate) | 500 | 4.6 m |

- Measure the width of the scene at the farthest place where violations matter.
- The levels are for a person who looks at the image. They are not limits of the detector, and no violation is dropped for its size.

## Demo from videos

Runs the real pipeline on `.mp4` files instead of the camera.

1. Put the videos in `resource/original/` on the PC and convert them to the camera format:

   ```bash
   python3 tools/generate/make_demo_video.py resource/original/* --output-dir resource/demo
   ```

2. Copy them with `make sync-board` (it sends `resource/demo/`, not `resource/original/`).
3. Run on the board:

   ```bash
   ./rk3588_deploy --source demo --file-format mp4
   ```

| Topic | Behavior |
|---|---|
| Output | `/data/demo/<video name>.mp4`, violations in `/data/demo/violations/` (never `/data/violations`). A rerun overwrites |
| Order | One video at a time, by name. The path may also be one file |
| Pace | Real time. Frames the NPU cannot follow are dropped (`skipped` in the log) |
| Interrupted | Leaves only `<name>.mp4.part` |
| Bad video | Skipped, the others run, exit code 1 at the end |
| Not supported | 10-bit, above 4K, size change inside a video, rotation flag of the file |

## Stored video

| | Archive (`--archive true`) | Demo (`--source demo`) |
|---|---|---|
| File | `/data/archive/<YYYY-MM-DD>/<HHMMSS>.h265`, 60 s each | `/data/demo/<video name>.h265`, one per video |
| Limit | Oldest deleted over 5 GB or 7 days | None |
| Disk below 3 GB free | Oldest deleted | File closed, one warning |
| Power cut | Loses the open segment | Loses 1 to 2 s |

- 20 Mbit/s is about 9 GB an hour and `/data` is the 29 GB system card. For a long run, mount a bigger disk.
- Smaller files: lower `--video-kbps`.
- Join segments: `cat <day>/*.h265 > day.h265`. For `mp4`, see [`resource/config/README.md`](resource/config/README.md#file-format).

## Conventions

- Every module gets a `Logger` from its caller. No global logger.
- New library: [`library/README.md`](library/README.md#new-library).
- New test, probe or bench: add its `set(BUILD_..._<NAME> ON)` line to `cmake/build_config.cmake`.
