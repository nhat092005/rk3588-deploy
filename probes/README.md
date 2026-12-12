# Probes

Checks of one piece of hardware, run on the board. Usage is in the header of each file. Success: exit code 0, and a last line `PASS` except for `probe_infer`, `probe_rga_shift` and `probe_tracker`.

| Probe | Checks |
|---|---|
| `device/probe_link` | RGA, MPP and `librknnrt` link and start |
| `device/probe_infer` | Repeated inference of a `.rknn`: time, memory |
| `device/probe_camera` | V4L2 capture: format, FPS, dropped frames |
| `device/probe_dmabuf` | DMA-BUF heaps with RGA, RKNN, MPP |
| `device/probe_fill_heap` | RGA fill on one heap. A `system` buffer with a page above 4 GB fails |
| `device/probe_rga_core` | Each RGA job on the RGA3, the RGA2 and the kernel's choice |
| `device/probe_rga_shift` | Archive: letterbox 640 study |
| `stage/probe_preprocess` | RGA preprocess of a camera frame, then `check_preprocess.py` |
| `stage/probe_jpeg` | RGA copy and MPP JPEG, then `check_jpeg.py` |
| `stage/probe_overlay` | RGA outlines and labels on a 4K frame |
| `stage/probe_file_source` | Video file: frames, pace, held buffers, colour, end of file |
| `stage/probe_h265` | H.265 of 4K frames: time, bitrate, free `lowHeap` |
| `stage/probe_tracker` | Tracker update time (run with `taskset -c 6`) |
| `pipeline/probe_threads` | Thread layouts on real devices |
| `pipeline/probe_output` | Output branch with made-up violations, then `check_output.py` |
| `pipeline/probe_disk_write` | Write, fsync and rename latency while recording |
