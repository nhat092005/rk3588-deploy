"""Convert videos for the demo: the frame size of the config, 30 fps.

The app runs a demo video through the camera chain unchanged, so the
video must have the frame size of ``source.camera`` in the config
(2304x1728, 4:3); the app refuses any other size. Each video is scaled
to fit that size, keeping its proportions, and centred on grey 114 bars
(the padding value of model_io.preprocess and of the training
letterbox), at 30 fps like the camera. A 1920x1080 video becomes
2304x1296 with bars of 216 rows at the top and the bottom. H.264
(libx264, CRF 18, 8-bit 4:2:0, BT.709 limited range as the source), no
audio.

Usage: make_demo_video.py VIDEO [VIDEO ...] --output-dir DIR
[--config resource/config/app_config.json]
Writes DIR/<video name>.mp4. Needs ffmpeg. Exit code 0 when every video
was converted, 1 when one failed, 2 on a bad command line.
"""

import argparse
import json
import subprocess
import sys
from pathlib import Path

DEFAULT_CONFIG = (
    Path(__file__).resolve().parents[2] / "resource/config/app_config.json"
)
FPS = 30
BAR_GREY = "0x727272"  # RGB 114, 114, 114
CRF = 18
EXIT_USAGE = 2


def parse_args() -> argparse.Namespace:
    """Return the command line arguments."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "videos", type=Path, nargs="+", help="videos to convert"
    )
    parser.add_argument(
        "--output-dir", type=Path, required=True, help="folder to write"
    )
    parser.add_argument(
        "--config", type=Path, default=DEFAULT_CONFIG, help="app_config.json"
    )
    return parser.parse_args()


def frame_size(config: Path) -> tuple[int, int]:
    """Return (width, height) of source.camera in the config."""
    camera = json.loads(config.read_text())["source"]["camera"]
    return int(camera["width"]), int(camera["height"])


def convert(video: Path, out: Path, width: int, height: int) -> bool:
    """Run ffmpeg on one video, return whether it succeeded."""
    scale = (
        f"scale={width}:{height}"
        ":force_original_aspect_ratio=decrease:flags=bicubic"
    )
    pad = f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:color={BAR_GREY}"
    command = [
        "ffmpeg",
        "-hide_banner",
        "-loglevel",
        "error",
        "-y",
        "-i",
        str(video),
        "-vf",
        f"fps={FPS},{scale},{pad},format=yuv420p",
        "-an",
        "-c:v",
        "libx264",
        "-crf",
        str(CRF),
        "-preset",
        "medium",
        "-colorspace",
        "bt709",
        "-color_primaries",
        "bt709",
        "-color_trc",
        "bt709",
        "-color_range",
        "tv",
        "-movflags",
        "+faststart",
        str(out),
    ]
    result = subprocess.run(command, check=False)
    return result.returncode == 0


def main() -> int:
    """Convert every video, return the exit code."""
    args = parse_args()
    width, height = frame_size(args.config)
    if not args.output_dir.is_dir():
        print(f"{args.output_dir}: not a folder")
        return EXIT_USAGE
    failed = 0
    for video in args.videos:
        out = args.output_dir / f"{video.stem}.mp4"
        if out.resolve() == video.resolve():
            print(f"{video}: the output would replace the input")
            failed += 1
            continue
        ok = convert(video, out, width, height)
        state = "ok" if ok else "FAILED"
        print(f"{video} -> {out} {width}x{height} {FPS} fps: {state}")
        failed += 0 if ok else 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
