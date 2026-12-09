"""Convert videos for the demo: frame size and colours of the camera.

The app runs a demo video through the camera chain unchanged, so the
video must have the frame size of ``source.camera`` in the config
(2304x1728, 4:3); the app refuses any other size. Each video is scaled
to fit that size, keeping its proportions, and centred on grey 114 bars
(the padding value of model_io.preprocess and of the training
letterbox). A 1920x1080 video becomes 2304x1296 with bars of 216 rows
at the top and the bottom. A video above 30 fps (the camera rate) is
brought down to 30 fps; a slower one keeps its rate, so no frame is
repeated. H.264 (libx264, CRF 18, 8-bit 4:2:0), BT.601 matrix and full
range like the camera: the JPEG encoder of the violation evidence takes
full range only. Primaries and transfer stay those of the source. No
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
from fractions import Fraction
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


def frame_rate(video: Path) -> Fraction | None:
    """Return the frame rate of the video stream, None if unknown."""
    result = subprocess.run(
        [
            "ffprobe",
            "-v",
            "error",
            "-select_streams",
            "v:0",
            "-show_entries",
            "stream=r_frame_rate",
            "-of",
            "csv=p=0",
            str(video),
        ],
        capture_output=True,
        text=True,
        check=False,
    )
    try:
        return Fraction(result.stdout.strip())
    except (ValueError, ZeroDivisionError):
        return None


def convert(video: Path, out: Path, width: int, height: int) -> bool:
    """Run ffmpeg on one video, return whether it succeeded."""
    rate = frame_rate(video)
    if rate is None:
        print(f"{video}: frame rate unknown")
        return False
    scale = (
        f"scale={width}:{height}"
        ":force_original_aspect_ratio=decrease:flags=bicubic"
        ":out_color_matrix=bt601:out_range=pc"
    )
    pad = f"pad={width}:{height}:(ow-iw)/2:(oh-ih)/2:color={BAR_GREY}"
    fps = f"fps={FPS}," if rate > FPS else ""
    command = [
        "ffmpeg",
        "-hide_banner",
        "-loglevel",
        "error",
        "-y",
        "-i",
        str(video),
        "-vf",
        f"{fps}{scale},{pad},format=yuv420p",
        "-an",
        "-c:v",
        "libx264",
        "-crf",
        str(CRF),
        "-preset",
        "medium",
        "-colorspace",
        "smpte170m",
        "-color_range",
        "pc",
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
        print(f"{video} -> {out} {width}x{height}: {state}")
        failed += 0 if ok else 1
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
