# Options of `rk3588_deploy`

`app_config.json` holds every option. A flag on the command line wins over it.

```
./rk3588_deploy                                     # the file only
./rk3588_deploy --camera-rotation 180 --archive true # the file, two flags on top
./rk3588_deploy --config other.json                 # another file (it must exist)
```

The file follows the data: `source` (where the frames come from), `model` and `classes` (what looks at them), `rule` (when a person violates), `output` (what is written) and `run` (how long and how often to log).

## Rules

- Order: defaults of the code, then the file, then the command line. The last one wins.
- The file is read from the folder that holds `bin/`, whatever the current folder.
- A relative `model` and a relative `source.demo.path` of the file are relative to that folder. On the command line they are relative to the current folder.
- A missing default file is fine, a broken one stops the app.
- Every key is optional except `model` and the frame size (`source.camera.width`, `source.camera.height`), which the file or the command line must give.
- `classes` is a list, not a group, and has no flag (see Classes below).
- An unknown key or group, a key in the wrong group, a wrong kind of value or a value out of range stops the app and names the key (`source.camera.width`).
- Every flag takes a value, `--archive` and `--stream` too (`--archive false`), so a flag can turn off what the file turned on.
- Groups go three levels deep at most: `output.violation.clip.enabled`. The switch of a group is its `enabled`; `output.violation.image` is a switch itself.
- `--config` and `--help` have no key. `--help` lists the flags.
- `min_free_gb`: free space that the disk of the folder keeps. Below it, violation and archive delete their oldest files, the demo file stops growing. 0 turns it off. The defaults (2, 3, 3 GB) put video before evidence. The clips delete theirs 1 GB above the floor of the violations.

## Frame size

`source.camera.width` and `source.camera.height` are the size of every frame, for the camera and the demo alike: the camera delivers it (the ISP scales its crop of the sensor to it), the model input is scaled from it, and every output stores it (violation images and clips, archive, demo file, stream). There is no other size to set.

| Rule | Why |
|---|---|
| Required, no default | The size is chosen in one place, the file (`2304x1728`) |
| 4:3: `width * 3 == height * 4` | The camera crop and the model input are 4:3, so nothing is padded or stretched |
| Each side a multiple of 16, 16 to 16384 | The H.265 and JPEG encoders and the RGA |

A size that breaks a rule stops the app before it opens the camera, and the log names the rule and gives `2304x1728` as an example. A smaller size such as `1152x864` gives smaller files at the same `output.video_kbps`.

## Keys

| Key | Flag | Default | Kind, range |
|---|---|---|---|
| `source.type` | `--source` | `camera` | `camera` or `demo`, see Demo from videos |
| `source.camera.node` | `--camera-node` | `/dev/video11` | string, not used with `demo` |
| `source.camera.width` | `--camera-width` | none | number, see Frame size |
| `source.camera.height` | `--camera-height` | none | number, see Frame size |
| `source.camera.rotation` | `--camera-rotation` | 0 | 0, 90, 180 or 270 degrees clockwise, not used with `demo` (a video file is upright) |
| `source.demo.path` | `--demo-path` | none | string, a `.mp4` file or a folder of them, required with `demo` |
| `source.demo.output_dir` | `--demo-output-dir` | `/data/demo` | string, created if missing, the output video of each demo video |
| `source.demo.min_free_gb` | `--demo-min-free-gb` | 3.0 | number, 0 to 100000 (0: off) |
| `model` | `--model` | none | string, required |
| `classes` | none | the 6 classes below | list of `{name, role}`, see Classes |
| `rule.hold_seconds` | `--hold-seconds` | 1.0 | number, above 0 to 86400 |
| `rule.gap_seconds` | `--gap-seconds` | 0.5 | number, 0 to 86400 |
| `rule.cooldown_seconds` | `--cooldown-seconds` | 60.0 | number, 0 to 86400 (0: off), seconds after a report in which the same person (track) is not reported again |
| `rule.link_seconds` | `--link-seconds` | 2.0 | number, 0 to 60 (0: off), see Repeat reports |
| `rule.link_overlap` | `--link-overlap` | 0.4 | number, above 0 to 1 (IoU), see Repeat reports |
| `rule.min_confidence` | `--min-confidence` | 0.25 | number, 0 to 1, lowest confidence of a head or body box (seen and drawn) |
| `output.video_kbps` | `--video-kbps` | 20000 | number, 1 to 200000 |
| `output.jpeg_quality` | `--jpeg-quality` | 90 | number, 1 to 99 |
| `output.file_format` | `--file-format` | `h265` | `h265` or `mp4` |
| `output.violation.enabled` | `--violation` | `true` | `true` or `false` |
| `output.violation.output_dir` | `--violation-output-dir` | `/data/violations` | string, must exist when enabled; the camera only (a demo uses `<source.demo.output_dir>/violations`) |
| `output.violation.max_storage_gb` | `--max-storage-gb` | 4.0 | number, above 0 to 100000 |
| `output.violation.keep_days` | `--keep-days` | 30 | number, 1 to 3650 |
| `output.violation.min_free_gb` | `--violation-min-free-gb` | 2.0 | number, 0 to 100000 (0: off) |
| `output.violation.image` | `--violation-image` | `true` | `true` or `false` |
| `output.violation.clip.enabled` | `--violation-clip` | `false` | `true` or `false`, see Violation clips |
| `output.violation.clip.pre_seconds` | `--violation-clip-pre-seconds` | 5.0 | number, 0 to 15 (kept in RAM) |
| `output.violation.clip.post_seconds` | `--violation-clip-post-seconds` | 5.0 | number, 0 to 60 (not both 0 while the clip is on) |
| `output.violation.clip.max_storage_gb` | `--violation-clip-max-storage-gb` | 3.0 | number, above 0 to 100000, apart from `output.violation.max_storage_gb` |
| `output.archive.enabled` | `--archive` | `false` | `true` or `false` |
| `output.archive.output_dir` | `--archive-output-dir` | `/data/archive` | string |
| `output.archive.segment_seconds` | `--archive-segment-seconds` | 60 | number, above 0 to 3600 |
| `output.archive.max_storage_gb` | `--archive-max-storage-gb` | 5.0 | number, above 0 to 100000 |
| `output.archive.keep_days` | `--archive-keep-days` | 7 | number, 1 to 3650 |
| `output.archive.min_free_gb` | `--archive-min-free-gb` | 3.0 | number, 0 to 100000 (0: off) |
| `output.stream.enabled` | `--stream` | `false` | `true` or `false` |
| `output.stream.url` | `--stream-url` | `rtsp://127.0.0.1:8554/live` | string, `rtsp://host[:port]/path` |
| `run.max_frames` | `--max-frames` | 0 | number, 0 to 10^12 (0: no limit) |
| `run.log_every_seconds` | `--log-every-seconds` | 10.0 | number, above 0 to 3600 |
| `run.log_level` | `--log-level` | `info` | string, `error`, `warn`, `info`, `debug` or `verbose` |

## Classes

`classes` lists the classes of the model in the order of its output: the position is the class index. Each one has a `name` (shown in the label) and a `role`. A class without a `role` is drawn as the model gives it, every box above `rule.min_confidence`.

```json
"classes": [
  {"name": "Helmet", "role": "helmet"},
  {"name": "NoHelmet", "role": "no_helmet"},
  {"name": "NoVest", "role": "no_vest"},
  {"name": "Vest", "role": "vest"},
  {"name": "RegularHat", "role": "no_helmet"},
  {"name": "Person", "role": "person"}
]
```

| Role | What the app does with it |
|---|---|
| `person` | The boxes that are tracked. A violation belongs to a person |
| `helmet` | The head of a person, in order |
| `no_helmet` | The head of a person, a missing helmet |
| `vest` | The body of a person, in order |
| `no_vest` | The body of a person, a missing vest |

- Each person shows one head and one body: the head classes (`helmet`, `no_helmet`) and the body classes (`vest`, `no_vest`) vote over time, so one wrong frame does not change what is shown (see Pipeline in the deploy README). The rule reports a person whose shown head is `no_helmet` or shown body is `no_vest` for `rule.hold_seconds`.
- `person` is given to exactly one class (the tracker follows it). `helmet`, `no_helmet`, `vest` and `no_vest` are given to at least one class each and may be given to several, such as NoHelmet and RegularHat that both mean a head without a helmet; a class has one role at most. A missing role stops the app at start: without a `helmet` or `vest` class nothing in the head or the body would vote against a wrong NoHelmet or NoVest box. A name is 1 to 10 characters: letters, digits, `_` or `-` (a label is `! #id name 100%` in 24 characters).
- Without `classes` the six classes above are used. A model with another class count needs its own list: the app stops at start, before it opens the camera, when the count of the model and the list differ.
- The name of a role is not stored in the violation: `event.json` keeps `NoHelmet`, `NoVest` and `NoHelmetNoVest` whatever the names are.
- Colours follow the roles: Person white, every `no_helmet` class red, every `no_vest` class orange. The other classes take green, teal and purple in the order of their index, gray after that.

## Violation switches

| | Folder of one violation |
|---|---|
| default | `event.json`, `original.jpg`, `marked.jpg` |
| `output.violation.clip.enabled` true | also `clip.json`, which names the video (Violation clips) |
| `output.violation.image` false | no JPEG, no copy of the frame, no JPEG encoder |
| both false | `event.json` alone (time, `clock_synchronized`, kind, box, `repeat_of`) |
| `output.violation.enabled` false | nothing is stored and `output_dir` need not exist. The rule and the boxes in the video go on, so the stream and the archive still show who violates |

`image` and `clip` do nothing while `output.violation.enabled` is false.

## Clock

The times come from the clock of the board. `event.json` says whether NTP kept it right:

```json
"clock_synchronized": true
```

- `false`: the time of the violation, in `event.json` and in the name of its folder, may be wrong. The app does not wait for the clock, so no violation is missed, and it says so in the log at the start.
- It is the answer of `timedatectl` ("System clock synchronized"). Without a network it turns `false` about 9 hours after the last answer of NTP, when the clock is still close.
- The age (`output.violation.keep_days`) does not remove such a violation, and removes none while the clock is not synchronized: a wrong clock could remove everything. Only the space does (`max_storage_gb`, `min_free_gb`), so on a site without a network `keep_days` does nothing. The archive and the clips go by the name of the file and the clock as it is.

## Repeat reports

The tracker can lose a person and find it again as a new track, which is then reported again. Such a report is kept whole, and its `event.json` names the first one:

```json
"repeat_of": "2026-12-10/101530_id12_NoHelmet"
```

- `null`: a first report. The number of incidents is the number of reports with `null`; the first report and all that name it are one incident.
- A new track is taken for a reported person when that person is not in the frame, was lost at most `rule.link_seconds` before, and the new box overlaps the last one of the person by at least `rule.link_overlap` (IoU: the shared area over the area of both). It is a guess from the place and the time, so a moving camera or a crowd can put two people in one incident: look at every report of it.
- A report joins the incident when the last report of the person is less than `rule.cooldown_seconds` old. With 0 every report is a first one.
- The limits can remove the first report before the ones that name it.

## Violation clips

Off by default: the two images prove the violation. `output.violation.clip.enabled` true also keeps the video around it.

```
/data/violations/2026-12-10/101530_id12_NoHelmet/   event.json, original.jpg, marked.jpg, clip.json
/data/violations/clips/2026-12-10/101524.mp4        the video
```

`clip.json` gives the file, from the violation folder of the config, and the place of the violation in it:

```json
{"file": "clips/2026-12-10/101524.mp4", "offset_seconds": 5.400}
```

- One recording, from the key frame at or before `pre_seconds` before a violation to the first key frame after `post_seconds` after it. A violation in the meantime makes it longer, so people who violate together share one video. A new file starts every 60 s, and where frames were lost.
- The recording starts when the violation is reported, not when its images are on the disk, so a disk that stalls for seconds costs no video.
- The clips have their own thread and their own limit (`max_storage_gb`, the `keep_days` of the violations, and 1 GB more free space than the violations). They cannot slow down or push out a violation.
- A violation without `clip.json` has no video (a full disk, a run that ended before its frame), counted at the end of the run. A `clip.json` whose file is gone: the limits have removed the video.
- The files are always fragmented MP4, flushed every second. After a power cut the next start with the clips on gives an unfinished one its name; it plays up to the last second or two.
- `pre_seconds` waits in RAM, up to 15 s: about 3.8 MB for each second at 20000 kbps, on top of about 45 MB.

## File format

`output.file_format` chooses how the video files are stored: the archive and the demo file (one key for both). A violation clip is always `mp4`; the live stream and the JPEG images are not files of this kind. Same video, same codec (H.265), only the wrapper differs.

| `file_format` | File | What it is | Plays when cut short |
|---|---|---|---|
| `h265` (default) | `.h265` | The encoder's bytes as they are. No time in the file | Yes |
| `mp4` | `.mp4` | Fragmented MP4: one fragment for each key frame (every second), with the time of every frame | Yes, up to the last complete fragment |

- `mp4` is written fragmented on purpose. A plain MP4 keeps its index at the end of the file, so a power cut or a killed app leaves a file that cannot be opened. A fragmented one has an index for every second. Measured on the board: an app killed with `kill -9` left an MP4 of 270 frames (9 s) that `ffprobe` read and `ffmpeg` decoded without error.
- Time of an `mp4` file is the time of the frames, so players show the length and let you seek, and a gap (a full queue) would show as a pause (that follows from the times and was not tried with a real gap). A raw `.h265` has no time: ffmpeg assumes 25 fps.
- What a power cut loses: the frames since the last key frame that reached the disk, about 1 to 2 s in both formats. An `mp4` holds the frames of the current second in memory until the next key frame (a few MB).
- The tag is `hvc1`, the one that Apple players expect (playback in QuickTime or Safari was not tried). The size is read from the SPS of the stream.
- An `mp4` file is about 0.03 % larger than the same `.h265` (measured: 24 373 624 against 24 366 965 bytes in 15 s).
- Names: `<HHMMSS>.mp4`. A temporary file of the archive is `.<HHMMSS>.mp4.tmp`. The retention of the archive counts and removes `.h265` and `.mp4` files, so the format can change between runs and the folder keeps both.
- Join the segments of an archive (tried on the board with three segments: 300 frames in, 300 out): `for f in <day>/*.mp4; do echo "file '$f'"; done > list.txt; ffmpeg -f concat -safe 0 -i list.txt -c copy day.mp4`. For `h265`: `cat <day>/*.h265 > day.h265`.
- The value is checked when the app starts: any other (`MP4`, `mkv`, empty) stops it with exit code 2 and names the key.
- Writing `mp4` costs no time in the writer thread (measured before the fixed frame size, with an archive at 1080 and a run file at 720, 900 frames: encode 5.6 ms for `mp4` and 5.7 ms for `h265`, no frame dropped, no gap).

## Encoding

One H.265 encoder at the frame size feeds every video output: the violation clips, the archive, the demo file and the stream. It runs only when one of them is on. Measured on the board at 2304x1728 (2026-12-07, 20000 kbps, a camera clip): 118 frames per second encode only, 8.4 ms per frame (median), CPU 0.9 ms. The JPEG images of a violation at that size: 10.7 ms each (quality 90, about 176 KB).

The live view (`output.stream.*`) is in `deploy/README.md`.

## Demo from videos

`source.type` `demo` runs `.mp4` videos instead of the camera; each one gives a video with the boxes in `source.demo.output_dir`, named after it. Nothing else has to be turned on. With `output.violation.enabled` the violations are stored in `<source.demo.output_dir>/violations` (made if missing, same limits as the camera folder), never in `output.violation.output_dir`, so the retention of a demo cannot remove evidence of the camera. A video must have the frame size and the full range of the camera (convert it first; the JPEG encoder of the violation images takes full range only). How: `../../README.md`, section Demo from videos.
