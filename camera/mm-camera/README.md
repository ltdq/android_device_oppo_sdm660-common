# R11 and R11s media controller modules

Soong builds the ARM32 camera modules directly from this directory. A fresh
checkout contains all IFACE and PP sources. The original camera HAL stays
in `../QCamera2`. It exports the camera types and OPPO stream layout through
`oppo_camera_headers`.

| Directory | Responsibility |
| --- | --- |
| `iface/` | `libmmcamera2_iface_modules`, including AXI, ISPIF, HVX, stream events, VFE queues and native buffer handling |
| `pp_buf_mgr/` | `libmmcamera2_pp_buf_mgr`, including the native queues embedded in CPP and C2D, kernel buffer management and cache operations |
| `buffers/` | Shared ARM32 frame layout, fd-based ION allocations and dma-buf synchronization |
| `include/` | Private controller, module, sensor, tuning and HVX headers for IFACE |
| `mct/` | Make rule for the stock MCT shim and the selected product's stats library |
| `tests/` | Cross-module buffer tests and an optional offline ABI check |

The IFACE2 source and its headers come from
[android_vendor_qcom_proprietary at 39c82425](https://github.com/Sushrut1101/android_vendor_qcom_proprietary/tree/39c82425849dc674f9e65a45fa3df3065f527652).
The import retains each file's original notices. The next commit adapts
the source to the OPPO C.19 event tables and ARM32 data layouts. Keep
`include/mct/r11_abi.h` private to the controller. Its metadata and format
values differ from the HAL's native enums.

The ISP, MCT, sensor, stats, CPP and C2D libraries remain vendor components.
The imglib ION shim and sensor property callbacks have separate build rules
under `../compat/imglib` and `../compat/sensor`.

## Static checks

From this directory, run the following command against each stock firmware
dump. It reads the original 32-bit libraries with GNU readelf and Python.

```sh
python3 tests/check_abi.py /path/to/stock/R11/vendor/lib
python3 tests/check_abi.py /path/to/stock/R11s/vendor/lib
```

This checks event ordering, source coverage and symbol names. The ARM32
layout assertions in `iface/r11.c`, `buffers/camera_buffers.c` and the PP
sources take effect during the Android build. Check the final ELF exports
and run `oppo_camera_buffers_test` and `oppo_pp_buf_mgr_test` on device.
Exercise preview, still capture, dual camera, EIS video, offline reprocessing
and repeated stream start and stop on both models.
