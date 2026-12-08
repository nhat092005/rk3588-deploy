"""Check the dump of bench_preprocess against a numpy reference.

``bench_preprocess --dump DIR`` writes ``frame.nv12`` (the input) and
one ``<label>.rgb`` (target width x height x 3, raw) per method. The
reference is the NV12 frame in full range (what the camera reports), to
BGR with the colour of each 2x2 block repeated (as the CPU method does,
unlike the linear scaling of check_preprocess.py), rotated 180 degrees,
then ``cv2.resize`` (INTER_LINEAR) to the target: the frame has the
proportions of the target, so there is no padding.

Per method it prints the difference: mean, max and the share of values
that differ by more than BIG_DIFF, and the channel order.

Usage: check_bench_preprocess.py DIR width height target_width
target_height
Exit code 0 when the channel order of every method is RGB, 1 otherwise,
2 when a file is missing.
"""

import argparse
import sys
from pathlib import Path

import cv2
import numpy as np
from check_preprocess import BIG_DIFF

ROTATION = cv2.ROTATE_180  # camera.rotation of app_config.json
FRAME = "frame.nv12"
EXIT_MISSING = 2


def parse_args() -> argparse.Namespace:
    """Return the command line arguments."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("dump", type=Path, help="folder of --dump")
    parser.add_argument("width", type=int, help="frame width")
    parser.add_argument("height", type=int, help="frame height")
    parser.add_argument("target_width", type=int, help="model input width")
    parser.add_argument("target_height", type=int, help="model input height")
    return parser.parse_args()


def nv12_full_to_bgr(yuv: np.ndarray) -> np.ndarray:
    """Convert NV12 (rows = 3/2 height) to BGR, BT.601 full range.

    The Cb Cr of each 2x2 block is repeated for its four pixels.
    """
    height = yuv.shape[0] * 2 // 3
    luma = yuv[:height].astype(np.float32)
    chroma = yuv[height:].reshape(height // 2, -1, 2)
    chroma = chroma.repeat(2, axis=0).repeat(2, axis=1).astype(np.float32)
    blue_diff = chroma[..., 0] - 128.0
    red_diff = chroma[..., 1] - 128.0
    red = luma + 1.402 * red_diff
    green = luma - 0.344136 * blue_diff - 0.714136 * red_diff
    blue = luma + 1.772 * blue_diff
    bgr = np.stack([blue, green, red], axis=2)
    return np.clip(np.rint(bgr), 0, 255).astype(np.uint8)


def reference_output(args: argparse.Namespace) -> np.ndarray:
    """Return the expected (target height, width, 3) RGB image."""
    raw = np.fromfile(args.dump / FRAME, dtype=np.uint8)
    rows = args.height * 3 // 2
    yuv = raw[: rows * args.width].reshape(rows, args.width)
    bgr = cv2.rotate(nv12_full_to_bgr(yuv), ROTATION)
    size = (args.target_width, args.target_height)
    small = cv2.resize(bgr, size, interpolation=cv2.INTER_LINEAR)
    return small[..., ::-1]


def stats(expected: np.ndarray, actual: np.ndarray) -> str:
    """Return mean, max and the big-difference share of the values."""
    diff = np.abs(expected.astype(int) - actual.astype(int))
    big = float((diff > BIG_DIFF).mean() * 100)
    return (
        f"mean {diff.mean():6.3f} max {int(diff.max()):3d}"
        f" >{BIG_DIFF} {big:6.3f}%"
    )


def check(label: str, expected: np.ndarray, actual: np.ndarray) -> bool:
    """Print the result of one method, return whether it is RGB."""
    straight = float(np.abs(expected.astype(int) - actual).mean())
    swapped = float(np.abs(expected.astype(int) - actual[..., ::-1]).mean())
    order_ok = straight <= swapped
    print(
        f"{label:4s} {stats(expected, actual)}"
        f" | {'RGB' if order_ok else 'BGR (swap channels)'}"
    )
    return order_ok


def main() -> int:
    """Check every method of the dump, return the exit code."""
    args = parse_args()
    files = sorted(args.dump.glob("*.rgb"))
    if not (args.dump / FRAME).is_file() or not files:
        print(f"{args.dump}: needs {FRAME} and at least one .rgb file")
        return EXIT_MISSING
    expected = reference_output(args)
    shape = (args.target_height, args.target_width, 3)
    passed = True
    for path in files:
        actual = np.fromfile(path, dtype=np.uint8).reshape(shape)
        passed &= check(path.stem, expected, actual)
    print("PASS" if passed else "FAIL")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
