# Options of `rk3588_deploy`

`app_config.json` holds every option. A command-line flag wins over it.

```bash
./rk3588_deploy                                      # the file only
./rk3588_deploy --camera-rotation 180 --archive true # two flags on top
./rk3588_deploy --config other.json                  # another file (it must exist)
./rk3588_deploy --help                               # every flag
```

| Group | Content |
|---|---|
| `source` | Where the frames come from: camera or demo videos |
| `model`, `classes` | What looks at them |
| `rule` | When a person violates |
| `output` | What is written |
| `run` | How long to run, how much to log |

## Rules

- Order: defaults of the code, then the file, then the command line. The last one wins.
- Required: `model`, `source.camera.width`, `source.camera.height`. The rest is optional.
- Every flag takes a value, switches too (`--archive false`).
- A relative `model` or `source.demo.path` in the file starts at the folder that holds `bin/`. On the command line it starts at the current folder.
- An unknown key, a wrong kind or a value out of range stops the app and names the key. A missing default file is fine, a broken one is not.
- `min_free_gb` is the free space the disk keeps. Below it, violations and archive delete their oldest files, and the demo file stops growing. The clips delete theirs 1 GB above the floor of the violations.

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
| `output.draw_details` | `--draw-details` | `true` | `true` or `false`. `false`: every box is drawn, but the only text is the number of each person, with `! ` before a violator's. Applies to every video and to `marked.jpg` |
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

## Frame size

`source.camera.width` and `height` are the size of every frame and of every stored output, for the camera and the demo alike.

| Rule | Why |
|---|---|
| 4:3 (`width * 3 == height * 4`) | The camera crop and the model input are 4:3: nothing is padded or stretched |
| Each side a multiple of 16, from 16 to 16384 | The encoders and the RGA |

`app_config.json` sets `1536x1152`, twice the model input. A size that breaks a rule stops the app before the camera opens.

## Classes

The classes of the model, in the order of its output. `name` is shown in the label, `role` drives the rule.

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

| Role | Meaning | Number of classes |
|---|---|---|
| `person` | Tracked. A violation belongs to a person | exactly 1 |
| `helmet`, `no_helmet` | Head: in order, missing helmet | at least 1 each |
| `vest`, `no_vest` | Body: in order, missing vest | at least 1 each |
| none | Drawn as the model gives it | any |

- A class has one role at most, a role may have several classes (`NoHelmet` and `RegularHat`).
- The list must have as many classes as the model. A wrong count or a missing role stops the app at start.
- A name has 1 to 10 characters: letters, digits, `_`, `-`.
- `event.json` always stores `NoHelmet`, `NoVest` or `NoHelmetNoVest`, whatever the names are.
- Colours: person white, `no_helmet` red, `no_vest` orange. The others take green, teal, purple, then gray.

## Violation files

| Setting | Files of one violation |
|---|---|
| default | `event.json`, `original.jpg`, `marked.jpg` |
| `output.violation.clip.enabled` true | Also `clip.json`, which names the video, see Violation clips |
| `output.violation.image` false | No JPEG |
| both false | `event.json` only (time, `clock_synchronized`, kind, box, `repeat_of`) |
| `output.violation.enabled` false | Nothing. The boxes still show in the stream and the archive |

In a demo, the folder is `<source.demo.output_dir>/violations`, so its retention cannot remove camera evidence.

## Clock

The times come from the clock of the board. `event.json` says whether NTP kept it right:

```json
"clock_synchronized": true
```

- `false`: the time of the violation, in `event.json` and in the name of its folder, may be wrong. The app does not wait for the clock, so no violation is missed, and it says so in the log at the start.
- It is the answer of `timedatectl` ("System clock synchronized"). Without a network it turns `false` about 9 hours after the last answer of NTP, when the clock is still close.
- The age (`output.violation.keep_days`) does not remove such a violation, and removes none while the clock is not synchronized: a wrong clock could remove everything. Only the space does (`max_storage_gb`, `min_free_gb`), so on a site without a network `keep_days` does nothing. The archive and the clips follow the same rule: no age removal while the clock is not synchronized, and a file named before NTP answered is not removed for its age. The app keeps that second fact in memory only, so after a restart such a file goes by its name again.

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

`output.file_format` applies to the archive and the demo file. A violation clip is always `mp4`. Same H.265 video, only the wrapper differs.

| Value | File | Time of each frame | Cut short (power loss) |
|---|---|---|---|
| `h265` (default) | Encoder bytes | No (players assume 25 fps) | Plays |
| `mp4` | Fragmented MP4, one fragment a second | Yes, seekable | Plays up to the last full fragment |

- Both lose 1 to 2 s in a power cut. Checked: an MP4 cut by `kill -9` (270 frames) decoded without error.
- `mp4` is about 0.03 % larger. Encoding time was the same in a test before the fixed frame size (5.6 ms against 5.7 ms for `h265`).
- The format may change between runs: the archive retention counts both.
- Join the segments of an `mp4` archive:

  ```bash
  for f in <day>/*.mp4; do echo "file '$f'"; done > list.txt
  ffmpeg -f concat -safe 0 -i list.txt -c copy day.mp4
  ```

## Encoding cost

Measured on the board at 2304x1728 (2026-12-07, 20000 kbps):

| Output | Time | CPU |
|---|---|---|
| H.265 frame | 8.4 ms (median), 118 fps encode only | 0.9 ms |
| JPEG image, quality 90 | 10.7 ms, about 176 KB | - |

One encoder feeds every video output. It runs only when one of them is on.
