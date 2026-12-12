# Libraries

`library/<group>/<library>/`. A group depends only on the groups above it: `base`, then `hardware` and `vision`, then `storage`, then `runtime`. `../test/` has the same folders.

## `base`: no board hardware, no application logic

| Library | Role |
|---|---|
| `logger` | Logger passed by the caller |
| `os` | fd, mmap and signal handles, `Mailbox`, CPU pinning, systemd notify and heartbeat |
| `process` | Command-line arguments |
| `config` | JSON and text file reader, folder of the executable |
| `stats` | `StageStats`: timing per thread |

## `hardware`: the board and its drivers

| Library | Role |
|---|---|
| `dmabuf` | DMA-BUF from a dma-heap |
| `frame` | `FrameSource`, the interface of the frames; frame time, stall guard |
| `camera` | V4L2 capture (a `FrameSource`) |
| `decode` | `FileSource`: H.264 and H.265 video file through MPP (a `FrameSource`) |
| `rga` | Preprocess, rotation, `RgaOverlay` (outlines), `RgaLabels` (text) |
| `label` | 8x16 font, label bitmap and placement |
| `npu` | RKNN model, zero-copy input from a `DmaBuf` |
| `mpp` | `MppSource`: a DMA-BUF imported into MPP |
| `jpeg` | Hardware JPEG of an NV12 frame |
| `video` | `VideoEncoder`: hardware H.265, constant bitrate |

## `vision`: software only

| Library | Role |
|---|---|
| `postproc` | YOLO output to detections |
| `tracker` | BoT-SORT without ReID and camera motion compensation. Port of Ultralytics (AGPL-3.0), with `lapjv` of lap (BSD-2-Clause) |
| `rule` | `ClassMap` (class roles), `PartState` (head and body of each person), `ViolationRule`, `IncidentLink` (which reports are of one person whose track broke) |

## `storage`: what goes to disk, within limits

| Library | Role |
|---|---|
| `store` | `ViolationStore` writes a violation, `ViolationRetention` keeps the folder within its limits |
| `clip` | `ClipWriter`: one recording around the violations, and the `clip.json` of each. `ClipInbox`: the saved violations on their way to it |
| `mux` | `Mp4Writer`: H.265 into fragmented MP4. Cross-compile only |
| `record` | `SegmentWriter` and `RecordingRetention` (archive), `DemoVideoWriter`, `PacketQueue` |

## `runtime`: the parts of the app

| Library | Role |
|---|---|
| `options` | Config file and flags, list of the demo videos |
| `pipeline` | `Pipeline` and its threads: frames, model, hand-over to `output` and `sinks` |
| `output` | `OutputBranch` (copy, boxes, labels, H.265), `EvidenceWorker` and `EvidenceHub` (JPEG of a violation) |
| `sinks` | `RecordWorker` (archive), `DemoVideoWorker` |
| `stream` | `StreamWorker`, `ChildProcess`: packets to an `ffmpeg` that publishes RTSP |

## New library

1. Create `library/<group>/<name>/` with a `CMakeLists.txt` that makes `<name>_lib`.
2. Add `add_subdirectory(<name>)` to `library/<group>/CMakeLists.txt`.
3. Put its tests in `test/<group>/<name>/` and their switches in `cmake/build_config.cmake`.
