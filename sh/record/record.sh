#!/usr/bin/env bash
# Record the camera to an MP4 (H.264 by the VPU).
# Usage: ./record.sh WIDTHxHEIGHT [FILE]    Stop with Ctrl+C.
# Examples: ./record.sh 640x360
#           ./record.sh 1024x768 /tmp/a.mp4
#
# The sensor frame is 4224x3136. The ISP crops it to the ratio of the size
# (16:9 or 4:3) and scales it. Sizes wider than 1920 use the mainpath
# (/dev/video11), the others the selfpath (/dev/video12, 1920 wide at most).
# BPS sets the bit rate (default 20 Mbit/s above 1920 wide, else 8).
set -u

readonly CROP_16_9="top=380,left=0,width=4224,height=2376"
readonly CROP_4_3="top=8,left=32,width=4160,height=3120"
readonly FULL_FRAME="top=0,left=0,width=4224,height=3136"

size="${1:-}"
if [[ ! "${size}" =~ ^[0-9]+x[0-9]+$ ]]; then
  echo "Usage: $0 WIDTHxHEIGHT [FILE]" >&2
  exit 1
fi
width="${size%x*}"
height="${size#*x}"
if ((width * 9 == height * 16)); then
  crop="${CROP_16_9}"
elif ((width * 3 == height * 4)); then
  crop="${CROP_4_3}"
else
  echo "${size} is neither 16:9 nor 4:3" >&2
  exit 1
fi
if ((width > 1920)); then
  node=/dev/video11
  bps="${BPS:-20000000}"
else
  node=/dev/video12
  bps="${BPS:-8000000}"
fi
file="${2:-/tmp/cam_${size}.mp4}"

# The crop stays set after the recording, so every exit gives the full
# frame back.
restore_crop() {
  v4l2-ctl -d "${node}" --set-selection="target=crop,${FULL_FRAME}" \
    >/dev/null 2>&1
}
trap restore_crop EXIT
# Ctrl+C must reach the encoder, which then finishes the file (-e). The
# script ignores it and goes on to the cleanup.
trap ':' INT

v4l2-ctl -d "${node}" --set-selection="target=crop,${crop}" >/dev/null || exit 1
v4l2-ctl -d "${node}" \
  --set-fmt-video="width=${width},height=${height},pixelformat=NV12" \
  >/dev/null || exit 1

echo "Recording ${size} @30 to ${file} (Ctrl+C to stop)"
if [[ "${node}" == /dev/video11 ]]; then
  gst-launch-1.0 -e v4l2src device="${node}" \
    ! "video/x-raw,format=NV12,width=${width},height=${height},framerate=30/1" \
    ! mpph264enc bps="${bps}" ! h264parse ! mp4mux \
    ! filesink location="${file}" >/dev/null 2>&1
else
  # v4l2-ctl captures and keeps the crop above. gst's v4l2src would make
  # the driver reset the crop of the selfpath, so gst only encodes.
  stdbuf -o0 v4l2-ctl -d "${node}" --stream-mmap=4 --stream-to=- 2>/dev/null \
    | gst-launch-1.0 -e fdsrc fd=0 \
      ! rawvideoparse format=nv12 width="${width}" height="${height}" \
        framerate=30/1 \
      ! mpph264enc bps="${bps}" ! h264parse ! mp4mux \
      ! filesink location="${file}" >/dev/null 2>&1
fi

if [[ ! -s "${file}" ]]; then
  echo "${file}: not written" >&2
  exit 1
fi
ffprobe -v error -show_entries stream=width,height,nb_frames,duration \
  -of csv=p=0 "${file}"
du -h "${file}" | cut -f1
