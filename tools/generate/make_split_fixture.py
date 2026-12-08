"""Write the C++ test data for the post-processing of a split head.

Reads the raw outputs of a six-output model (box {1, 4, H/s, W/s} and
class {1, nc, H/s, W/s} logits for the strides 8, 16, 32, reg_max 1),
saved as ``o<image>_<output>`` arrays in an .npz from RKNNLite on the
board, and prints ``test/vision/postproc/split_fixture.h`` to stdout
with the detections that
``rk3588_common.model_io.postprocess_raw(split=True)`` returns for them
at the deployment confidence 0.25, for two mappings: the model input
itself and the camera frame (``--frame``, default 2304x1728). The model
input is the whole frame scaled down, so a mapping is one scale (frame
width / model width), no padding.

Only the cells whose best class probability is above 0.01 are stored.
The other cells are rebuilt with box 0 and class logit -20 (probability
2e-9), on both sides, so the C++ input equals the Python input.
Usage: make_split_fixture.py RAW.npz [--frame WxH] > out.h
"""

import argparse
import sys
from pathlib import Path

import numpy as np

from rk3588_common import model_io

BOX_CHANNELS = 4
DEPLOY_CONF = 0.25
STORED_PROBABILITY = 0.01
FILL_LOGIT = -20.0
OUTPUTS = 6
FIRST_STRIDE = 8

_nms_xyxy = model_io.nms_xyxy


def nms_ties_by_anchor(
    boxes: np.ndarray, scores: np.ndarray, iou_thres: float
) -> np.ndarray:
    """Run ``model_io.nms_xyxy`` with equal scores by rising anchor.

    An INT8 output has 256 score levels, so equal scores are common and
    ``scores.argsort()`` of numpy leaves their order open (it depends on
    the numpy build and the CPU). The C++ code takes the rising anchor
    index; the detections equal model_io's whenever no scores are equal.
    The candidates arrive in anchor order, so a stable sort gives that
    order. Distinct keys in that order make ``nms_xyxy`` use it.
    """
    rank = np.argsort(np.argsort(-scores, kind="stable"))
    return _nms_xyxy(boxes, -rank.astype(np.float32), iou_thres)


def number(value: float) -> str:
    """Return a float32 literal that parses back to the same value."""
    return f"{float(np.float32(value)):.9e}F"


def size(text: str) -> tuple[int, int]:
    """Return (width, height) of a WxH argument."""
    width, height = text.split("x")
    return int(width), int(height)


def flatten(outs: list[np.ndarray]) -> tuple[np.ndarray, np.ndarray]:
    """Pack the outputs as boxes (4, A) and logits (nc, A).

    Anchors go by level, then row, then column.
    """
    flat = [o.reshape(o.shape[1], -1) for o in outs]
    return np.concatenate(flat[0::2], axis=1), np.concatenate(
        flat[1::2], axis=1
    )


def main() -> int:
    """Print the header."""
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "raw", type=Path, help=".npz with o<image>_<output> arrays"
    )
    parser.add_argument(
        "--frame", type=size, default=(2304, 1728), help="camera frame WxH"
    )
    args = parser.parse_args()
    raw = np.load(args.raw)
    images = sorted({int(k[1:].split("_")[0]) for k in raw.files})
    first = [raw[f"o{images[0]}_{k}"] for k in range(OUTPUTS)]
    height = first[0].shape[2] * FIRST_STRIDE
    width = first[0].shape[3] * FIRST_STRIDE
    classes = first[1].shape[1]
    channels = BOX_CHANNELS + classes
    frame_w, frame_h = args.frame
    if frame_w * height != frame_h * width:
        raise SystemExit(
            f"frame {frame_w}x{frame_h} has not the proportions"
            f" of {width}x{height}"
        )
    # (scale for C++, meta for model_io: gain, pad left, pad top,
    # image width, image height)
    mappings = [
        (1.0, (1.0, 0, 0, width, height)),
        (frame_w / width, (width / frame_w, 0, 0, frame_w, frame_h)),
    ]
    model_io.nms_xyxy = nms_ties_by_anchor

    rows, counts, boxes, cases = [], [], [], []
    for image in images:
        box, logit = flatten([raw[f"o{image}_{k}"] for k in range(OUTPUTS)])
        keep = 1.0 / (1.0 + np.exp(-logit.max(axis=0))) > STORED_PROBABILITY
        box = np.where(keep, box, 0.0).astype(np.float32)
        logit = np.where(keep, logit, FILL_LOGIT).astype(np.float32)
        anchors = np.flatnonzero(keep)
        counts.append(len(anchors))
        for a in anchors:
            values = ", ".join(number(v) for v in (*box[:, a], *logit[:, a]))
            rows.append(f"    {{{int(a)}, {{{values}}}}},")
        for m, (_, meta) in enumerate(mappings):
            det = model_io.postprocess_raw(
                [box[None], logit[None]],
                meta,
                False,
                split=True,
                conf_thres=DEPLOY_CONF,
                imgsz=(height, width),
            )
            cases.append(
                f"    {{{image}, {m}, {number(DEPLOY_CONF)},"
                f" {len(boxes)}, {len(det)}}},"
            )
            for x1, y1, x2, y2, score, cls in det:
                boxes.append(
                    "    {"
                    + ", ".join(number(v) for v in (x1, y1, x2, y2, score))
                    + f", {int(cls)}}},"
                )

    out = [
        "// Generated by tools/generate/make_split_fixture.py from the raw",
        "// outputs of a six-output INT8 model and rk3588-common model_io."
        " Do not edit.",
        "#ifndef SPLIT_FIXTURE_H",
        "#define SPLIT_FIXTURE_H",
        "",
        "#include <array>",
        "#include <cstddef>",
        "",
        "namespace split_fixture {",
        f"inline constexpr std::size_t channelCount{{{channels}}};",
        f"inline constexpr std::size_t classCount{{{classes}}};",
        f"inline constexpr int modelWidth{{{width}}};",
        f"inline constexpr int modelHeight{{{height}}};",
        f"inline constexpr float fillLogit{{{number(FILL_LOGIT)}}};",
        "struct Mapping {",
        "    double scale;",
        "    int width;",
        "    int height;",
        "};",
        "struct Row {",
        "    int anchor;",
        "    std::array<float, channelCount> values;",
        "};",
        "struct Box {",
        "    float left;",
        "    float top;",
        "    float right;",
        "    float bottom;",
        "    float confidence;",
        "    int classId;",
        "};",
        "struct Case {",
        "    std::size_t image;",
        "    std::size_t mapping;",
        "    float confThreshold;",
        "    std::size_t firstBox;",
        "    std::size_t boxCount;",
        "};",
        "",
        f"inline constexpr std::array<Mapping, {len(mappings)}> mappings{{{{",
        *[
            f"    {{{scale!r}, {meta[3]}, {meta[4]}}},"
            for scale, meta in mappings
        ],
        "}};",
        "",
        f"inline constexpr std::array<std::size_t, {len(counts)}> rowCounts{{",
        "    " + ", ".join(str(c) for c in counts),
        "};",
        "",
        f"inline constexpr std::array<Row, {len(rows)}> rows{{{{",
        *rows,
        "}};",
        "",
        f"inline constexpr std::array<Box, {len(boxes)}> boxes{{{{",
        *boxes,
        "}};",
        "",
        f"inline constexpr std::array<Case, {len(cases)}> cases{{{{",
        *cases,
        "}};",
        "} // namespace split_fixture",
        "",
        "#endif",
    ]
    sys.stdout.write("\n".join(out) + "\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
