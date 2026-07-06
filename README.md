<p align="center">
  <img src="https://img.shields.io/badge/License-Apache%202.0-blue.svg" alt="License">
  <img src="https://img.shields.io/badge/JetPack-6.x-orange" alt="JetPack">
  <img src="https://img.shields.io/badge/DeepStream-7.1-green" alt="DeepStream">
  <img src="https://img.shields.io/badge/VPI-3.2.4-lightgrey" alt="VPI">
  <img src="https://img.shields.io/badge/GStreamer-1.20+-blue" alt="GStreamer">
  <img src="https://img.shields.io/badge/CUDA-12.6-red" alt="CUDA">
  <img src="https://img.shields.io/badge/Python-3.8+-yellow" alt="Python">
</p>

# gst-nvdsvpistereo

<p align="center">
  <img src="https://img.shields.io/badge/Platform-Jetson%20Orin%20%7C%20dGPU-1793D3?style=for-the-badge&logo=nvidia" alt="Platform">
  <img src="https://img.shields.io/badge/Backend-VPI%20OFA%2BPVA%2BVIC%20%7C%20CUDA-76B900?style=for-the-badge&logo=linux" alt="Backend">
</p>

A camera-agnostic **GStreamer DeepStream element** that performs **VPI-accelerated stereo depth estimation** on side-by-side (SBS) NV12 NVMM frames. The element rectifies both eyes using pre-computed maps, runs VPI stereo disparity on the OFA+PVA+VIC or CUDA backend, and attaches the resulting depth data as `NvDsVpiStereoMeta` for downstream DeepStream consumers.

> **Disclaimer:** This is not an official NVIDIA product. It uses the NVIDIA DeepStream SDK and NVIDIA Vision Programming Interface (VPI) under their respective licenses.

---

<p align="center">
  <img src="https://img.shields.io/badge/Table%20of%20Contents-Overview%20%7C%20Build%20%7C%20Usage%20%7C%20Properties%20%7C%20More-green?style=flat-square" alt="Table of Contents">
</p>

- [gst-nvdsvpistereo](#gst-nvdsvpistereo)
  - [Features](#features)
  - [Preview](#preview)
  - [Requirements](#requirements)
  - [Build \& Install](#build--install)
  - [Usage](#usage)
    - [Via conf file (recommended)](#via-conf-file-recommended)
    - [Via direct element properties](#via-direct-element-properties)
    - [Attaching depth metadata downstream](#attaching-depth-metadata-downstream)
    - [Reading depth metadata](#reading-depth-metadata)
    - [Performance tip (Jetson Orin)](#performance-tip-jetson-orin)
  - [Element Properties](#element-properties)
    - [Properties Reference](#properties-reference)
  - [Performance](#performance)
  - [Generating Rectification Maps (ZED X)](#generating-rectification-maps-zed-x)
  - [Configuration File Format](#configuration-file-format)
    - [Key Descriptions](#key-descriptions)
  - [Binary Maps File Format](#binary-maps-file-format)
  - [Known Issues](#known-issues)
  - [Contributing](#contributing)
  - [License](#license)
  - [Acknowledgments](#acknowledgments)
  - [References](#references)

---

## Features

<p align="left">
  <img src="https://img.shields.io/badge/Drop--in-Single%20Element-2EA44F" alt="Drop-in">
  <img src="https://img.shields.io/badge/Multi--Camera-Up%20to%20N%20Pairs-blue" alt="Multi-Camera">
  <img src="https://img.shields.io/badge/Backend-Switchable-brightgreen" alt="Backend">
</p>

| Feature | Description |
|---|---|
| **Drop-in Element** | Single-element addition to any DeepStream SBS stereo pipeline |
| **Dual Backend** | VPI OFA+PVA+VIC (Jetson Orin) and CUDA (dGPU, experimental) |
| **Per-Camera Config** | `.conf` file for calibration parameters; direct element properties take priority |
| **Multi-Camera** | Supports up to N simultaneous stereo cameras via one element instance per pair, shared `StereoDepthRegistry` keyed by `(source_id, PTS)` |
| **Tunable Parameters** | Five tunable VPI algorithm parameters exposed as GObject properties |
| **Map Generator** | Companion `tools/gen_maps.py` for generating binary rectification maps from ZED X calibration files |

---

## Preview

<p align="center">
  <img src="./disparity.png" alt="Disparity Map Preview" width="600">
</p>

---

## Requirements

The versions below were used for development and testing. Other combinations within the same major versions should work.

| Component | Tested Version | Badge | Notes |
|---|---|---|---|
| **NVIDIA JetPack** | 6.x (R36 rev 4.7) | <img src="https://img.shields.io/badge/JetPack-6.x-76B900?style=flat" alt="JetPack"> | Jetson Orin series |
| **NVIDIA DeepStream** | 7.1 | <img src="https://img.shields.io/badge/DeepStream-7.1-76B900?style=flat" alt="DeepStream"> | Provides `nvbufsurface.h`, `gstnvdsmeta.h` |
| **NVIDIA VPI** | 3.2.4 | <img src="https://img.shields.io/badge/VPI-3.2.4-76B900?style=flat" alt="VPI"> | `libnvvpi3` |
| **CUDA** | 12.6 | <img src="https://img.shields.io/badge/CUDA-12.6-76B900?style=flat" alt="CUDA"> | Required for NVMM buffer handling |
| **GStreamer** | 1.20+ | <img src="https://img.shields.io/badge/GStreamer-1.20+-blue?style=flat" alt="GStreamer"> | Standard JetPack install |
| **Python 3** | 3.8+ | <img src="https://img.shields.io/badge/Python-3.8+-3776AB?style=flat&logo=python" alt="Python"> | `tools/gen_maps.py` only |
| **numpy** | any recent | <img src="https://img.shields.io/badge/numpy-47ABFF?style=flat&logo=numpy" alt="numpy"> | `tools/gen_maps.py` only |
| **opencv-python** | any recent | <img src="https://img.shields.io/badge/OpenCV-5C3EE8?style=flat&logo=opencv" alt="OpenCV"> | `tools/gen_maps.py` only |

---

## Build & Install

```bash
git clone https://github.com/LasaK97/gst-nvdsvpistereo.git
cd gst-nvdsvpistereo

# Set CUDA_VER to match your JetPack installation
CUDA_VER=12.6 make -j$(nproc)

# Install the plugin
sudo make install
```

The Makefile expects the DeepStream SDK headers under `/opt/nvidia/deepstream/deepstream/` and VPI headers under `/opt/nvidia/vpi3/`. Both are standard JetPack install locations.

The shared library `libnvdsgst_vpistereo.so` is installed to `/opt/nvidia/deepstream/deepstream/lib/gst-plugins/` and the public headers (`nvds_stereo_meta.h`, `nvdsvpistereo_probe.h`) to `/usr/local/include/nvdsvpistereo/`.

**Verify the install:**

```bash
gst-inspect-1.0 nvdsvpistereo
```

<p align="left">
  <img src="https://img.shields.io/badge/BUILD-passing-brightgreen?style=flat-square&logo=github" alt="Build Passing">
  <img src="https://img.shields.io/badge/INSTALL-tested-success" alt="Install Tested">
</p>

---

## Usage

### Via conf file (recommended)

Create one small `.conf` file per camera containing the rectification maps path and calibration values:

```ini
# Camera: front (serial XXXXXXX), SVGA
maps_path:  /etc/cameras/front_maps.bin
focal_x:    368.5375
center_x:   486.0200
center_y:   312.2710
baseline_m: 0.120003
```

Then reference it from the pipeline:

```bash
gst-launch-1.0 \
  zedsrc camera-sn=XXXXXXX camera-resolution=4 camera-fps=30 ! \
  nvdsvpistereo conf-path=/etc/cameras/front.conf source-id=0 ! \
  nvstreammux name=mux batch-size=1 width=960 height=600 \
              batched-push-timeout=33333 ! \
  fakesink
```

### Via direct element properties

All calibration parameters can also be set directly on the element. Direct properties **take priority** over values in the conf file, so you can use a conf file as a base and override individual values per-run:

```bash
gst-launch-1.0 \
  zedsrc camera-sn=XXXXXXX camera-resolution=4 camera-fps=30 ! \
  nvdsvpistereo \
    maps-path=/path/to/front_maps.bin \
    focal-x=368.5375 \
    center-x=486.0200 \
    center-y=312.2710 \
    baseline=0.120003 \
    source-id=0 ! \
  nvstreammux name=mux batch-size=1 width=960 height=600 \
              batched-push-timeout=33333 ! \
  fakesink
```

### Attaching depth metadata downstream

The element stores computed depth in a process-wide `StereoDepthRegistry`. A probe on the `nvstreammux` src pad reads the registry and attaches the metadata as `NvDsUserMeta` to each `NvDsFrameMeta`. Install the probe once before setting the pipeline to PLAYING:

```cpp
#include <nvdsvpistereo/nvdsvpistereo_probe.h>

GstElement *mux = gst_bin_get_by_name(GST_BIN(pipeline), "mux");
nvdsvpistereo_install_mux_meta_probe(mux);
gst_object_unref(mux);
```

### Reading depth metadata

```cpp
#include <nvdsvpistereo/nvds_stereo_meta.h>

// Inside a pad probe or appsink callback, after nvstreammux:
NvDsBatchMeta *batch_meta = gst_buffer_get_nvds_batch_meta(buf);
for (NvDsFrameMetaList *fl = batch_meta->frame_meta_list; fl; fl = fl->next) {
    NvDsFrameMeta *frame = (NvDsFrameMeta *)fl->data;
    for (NvDsUserMetaList *ul = frame->frame_user_meta_list; ul; ul = ul->next) {
        NvDsUserMeta *umeta = (NvDsUserMeta *)ul->data;
        if (umeta->base_meta.meta_type != nvds_vpi_stereo_meta_type()) continue;

        NvDsVpiStereoMeta *dm = (NvDsVpiStereoMeta *)umeta->user_meta_data;
        // disparity in pixels:  dm->disparity[y*dm->width + x] * dm->disparity_scale
        // depth in metres:      dm->fx * dm->baseline_m / disparity_px
    }
}
```

### Performance tip (Jetson Orin)

<p align="left">
  <img src="https://img.shields.io/badge/TIP-Set%20confidence--type%3D2%20for%20max%20throughput-FFD700?style=flat-square" alt="Performance Tip">
</p>

On Jetson Orin, setting `confidence-type=2` (INFERENCE) offloads confidence computation to the PVA accelerator, running in parallel with OFA stereo disparity. This is the **fastest configuration** on Jetson Orin:

```bash
nvdsvpistereo conf-path=front.conf confidence-type=2 source-id=0
```

---

## Element Properties

```
Factory Details:
  Rank                     primary (256)
  Long-name                NvDsVpiStereo
  Klass                    Filter/Effect/Video
  Description              VPI stereo disparity: stereo SBS in, left frame plus depth meta out
  Author                   gst-nvdsvpistereo contributors

Plugin Details:
  Name                     nvdsgst_vpistereo
  Description              VPI stereo-depth element: SBS in, left frame plus depth meta out
  Filename                 /home/path to plugin/libnvdsgst_vpistereo.so
  Version                  0.1.0
  License                  Apache-2.0
  Source module            nvdsvpistereo
  Binary package           NVIDIA VPI stereo disparity DeepStream element
  Origin URL               https://github.com/LasaK97/gst-nvdsvpistereo

GObject
 +----GInitiallyUnowned
       +----GstObject
             +----GstElement
                   +----GstBaseTransform
                         +----GstNvDsVpiStereo

Pad Templates:
  SINK template: 'sink'
    Availability: Always
    Capabilities:
      video/x-raw(memory:NVMM)
                 format: NV12
                  width: [ 1, 2147483647 ]
                 height: [ 1, 2147483647 ]
              framerate: [ 0/1, 2147483647/1 ]

  SRC template: 'src'
    Availability: Always
    Capabilities:
      video/x-raw(memory:NVMM)
                 format: NV12
                  width: [ 1, 2147483647 ]
                 height: [ 1, 2147483647 ]
              framerate: [ 0/1, 2147483647/1 ]

Element has no clocking capabilities.
Element has no URI handling capabilities.

Pads:
  SINK: 'sink'
    Pad Template: 'sink'
  SRC: 'src'
    Pad Template: 'src'

Element Properties:
  baseline            : Stereo baseline in metres
                        flags: readable, writable
                        Double. Range:               0 -              10 Default:  0
  center-x            : Rectified principal point cx
                        flags: readable, writable
                        Double. Range:               0 -          100000 Default:  0
  center-y            : Rectified principal point cy
                        flags: readable, writable
                        Double. Range:               0 -          100000 Default:  0
  conf-path           : Path to a per-camera YAML conf file supplying maps_path, focal_x, center_x, center_y, baseline_m.  Properties set directly on the element take priority.
                        flags: readable, writable
                        String. Default: null
  confidence-type     : 0 = ABSOLUTE (default, portable), 1 = RELATIVE, 2 = INFERENCE (OFA+PVA+VIC only; on Jetson Orin offloads to PVA, fastest)
                        flags: readable, writable
                        Unsigned Integer. Range: 0 - 2 Default: 0
  disp-scale          : Multiplier applied when upscaling disparity to full resolution
                        flags: readable, writable
                        Unsigned Integer. Range: 1 - 16 Default: 1
  downscale-factor    : Disparity output resolution divisor: 1, 2, 4, or 8. OFA+PVA+VIC and OFA backends only; CUDA supports 1 only. VPI default: 1
                        flags: readable, writable
                        Unsigned Integer. Range: 1 - 8 Default: 2
  focal-x             : Rectified focal length fx in pixels
                        flags: readable, writable
                        Double. Range:               0 -          100000 Default:  0
  gpu-id              : GPU device id to use
                        flags: readable, writable
                        Unsigned Integer. Range: 0 - 4294967295 Default: 0
  maps-path           : Path to the rectification maps file (W,H then mapLx,mapLy,mapRx,mapRyfloat32)
                        flags: readable, writable
                        String. Default: null
  max-disparity       : Maximum disparity range. OFA/OFA+PVA+VIC: must be 128 or 256. CUDA: 0-256 continuous. VPI default: 64
                        flags: readable, writable
                        Unsigned Integer. Range: 1 - 256 Default: 128
  name                : The name of the object
                        flags: readable, writable, 0x2000
                        String. Default: "nvdsvpistereo0"
  num-passes          : Stereo estimation passes: 1, 2, or 3. 1=real-time (~27fps SVGA), 3=quality (VPI default, ~14fps SVGA)
                        flags: readable, writable
                        Unsigned Integer. Range: 1 - 3 Default: 1
  parent              : The parent of the object
                        flags: readable, writable, 0x2000
                        Object of type "GstObject"
  qos                 : Handle Quality-of-Service events
                        flags: readable, writable
                        Boolean. Default: false
  source-id           : Camera source id (must match the nvstreammux pad index)
                        flags: readable, writable
                        Unsigned Integer. Range: 0 - 4294967295 Default: 0
  unique-id           : Unique id for the element, used to tag metadata downstream
                        flags: readable, writable
                        Unsigned Integer. Range: 0 - 4294967295 Default: 15
  window-size         : Matching window size. OFA+PVA+VIC backend: valid values are 1, 3, 5, or 7. Ignored on CUDA (uses 9x7) and OFA backends. VPI default: 5
                        flags: readable, writable
                        Unsigned Integer. Range: 1 - 7 Default: 5
```

### Properties Reference

| Property | Type | Default | Range | Description |
|---|---|---|---|---|
| `conf-path` | string | `null` | -- | Path to per-camera conf file. Direct properties take priority over values in this file. |
| `maps-path` | string | `null` | -- | Path to binary rectification maps file. |
| `focal-x` | double | `0.0` | 0-100000 | Rectified focal length fx in pixels. |
| `center-x` | double | `0.0` | 0-100000 | Rectified principal point cx in pixels. |
| `center-y` | double | `0.0` | 0-100000 | Rectified principal point cy in pixels. |
| `baseline` | double | `0.0` | 0-10 | Stereo baseline in metres. |
| `source-id` | uint | `0` | 0-MAX | Camera source id; must match the nvstreammux pad index for correct metadata routing. |
| `max-disparity` | uint | `128` | 1-256 | Maximum disparity range. OFA/OFA+PVA+VIC: must be 128 or 256. CUDA: 0-256. VPI default: 64. |
| `downscale-factor` | uint | `2` | 1-8 | Disparity output resolution divisor: 1, 2, 4, or 8. OFA+PVA+VIC and OFA only; CUDA supports 1 only. VPI default: 1. |
| `disp-scale` | uint | `1` | 1-16 | Integer multiplier applied when upscaling disparity to full resolution. |
| `num-passes` | uint | `1` | 1-3 | Stereo estimation passes. 1 = real-time (~27 fps SVGA on Orin), 3 = best quality (~14 fps). VPI default: 3. |
| `window-size` | uint | `5` | 1-7 | OFA+PVA+VIC only: matching window size. Valid values: 1, 3, 5, or 7. Ignored on CUDA (uses 9x7) and OFA backends. VPI default: 5. |
| `confidence-type` | uint | `0` | 0-2 | 0 = ABSOLUTE (portable default), 1 = RELATIVE, 2 = INFERENCE (OFA+PVA+VIC; on Jetson Orin offloads to PVA, fastest). |
| `unique-id` | uint | `15` | 0-MAX | Element unique id for tagging metadata downstream. |
| `gpu-id` | uint | `0` | 0-MAX | GPU device id. |

---

## Performance

Tested on **Jetson Orin**, ZED X SVGA (960x600), 30 fps input, single camera, `downscale-factor=2`, `max-disparity=128`, `window-size=5`.

<p align="left">
  <img src="https://img.shields.io/badge/Max%20Throughput-%7E26%20FPS%20(Orin)-brightgreen?style=flat-square" alt="Max Throughput">
  <img src="https://img.shields.io/badge/Min%20Throughput-%7E14%20FPS%20(High%20Quality)-orange?style=flat-square" alt="Min Throughput">
</p>

| `num-passes` | `confidence-type` | Throughput | Badge | Notes |
|---|---|---|---|---|
| 1 | 0 (ABSOLUTE) | ~21 fps | <img src="https://img.shields.io/badge/21%20FPS-orange" alt="21 FPS"> | Portable; works on CUDA backend |
| 1 | 2 (INFERENCE) | ~26 fps | <img src="https://img.shields.io/badge/26%20FPS-green" alt="26 FPS"> | **Recommended** for Jetson Orin; PVA offload |
| 3 | 0 (ABSOLUTE) | ~14 fps | <img src="https://img.shields.io/badge/14%20FPS-yellow" alt="14 FPS"> | Maximum quality; matches VPI library default |

> Throughput is the element processing rate. Input frames arriving faster than the element can process are dropped by GStreamer.

---

## Generating Rectification Maps (ZED X)

The element requires a binary rectification maps file generated from your camera's calibration data. For ZED X and ZED X Mini cameras, use the provided tool:

```bash
# The ZED SDK writes a per-unit calibration file to /usr/local/zed/settings/
python3 tools/gen_maps.py \
  --calib /usr/local/zed/settings/SN4XXXXXXX.conf \
  --resolution SVGA \
  --output /etc/cameras/front_maps.bin
```

The tool prints the calibration values ready to paste into the camera conf file:

```
Written: /etc/cameras/front_maps.bin  (9000.0 KB)
  size:       960 x 600
  focal_x:    368.5375
  ...

Paste these values into your camera .conf file:
  maps_path:  /etc/cameras/front_maps.bin
  focal_x:    368.5375
  center_x:   486.0200
  center_y:   312.2710
  baseline_m: 0.120003
```

**Supported ZED X resolutions:**

| Resolution | Dimensions | Badge |
|---|---|---|
| `VGA` | 672x376 | <img src="https://img.shields.io/badge/VGA-672x376-blue" alt="VGA"> |
| `SVGA` | 960x600 | <img src="https://img.shields.io/badge/SVGA-960x600-blue" alt="SVGA"> |
| `HD1080` | 1920x1080 | <img src="https://img.shields.io/badge/HD1080-1920x1080-blue" alt="HD1080"> |
| `HD1200` | 1920x1200 | <img src="https://img.shields.io/badge/HD1200-1920x1200-blue" alt="HD1200"> |

> **Other cameras:** The map-building logic (`build_rectify_maps`, `write_maps`) is camera-agnostic OpenCV. To add support for a different camera type, implement a loader that produces `CameraIntrinsics` and `StereoExtrinsics` objects and call those two functions. Contributions welcome.

---

## Configuration File Format

Each camera uses a flat `key: value` text file. Lines starting with `#` are comments. Whitespace around the colon and value is ignored.

```ini
# Camera: front (serial 4XXXXXXX), SVGA
maps_path:  /etc/cameras/front_maps.bin
focal_x:    368.5375
center_x:   486.0200
center_y:   312.2710
baseline_m: 0.120003
```

### Key Descriptions

| Key | Description |
|---|---|
| `maps_path` | Path to the binary rectification maps file |
| `focal_x` | Rectified focal length fx in pixels |
| `center_x` | Rectified principal point cx in pixels |
| `center_y` | Rectified principal point cy in pixels |
| `baseline_m` | Stereo baseline in metres |

> Direct element properties (set on the pipeline) **take priority** over conf file values. This allows a shared base conf file with per-run overrides.

---

## Binary Maps File Format

The `.bin` file produced by `gen_maps.py` and consumed by the element:

| Offset | Type | Count | Description |
|---|---|---|---|
| 0 | int32 LE | 1 | Image width (W) |
| 4 | int32 LE | 1 | Image height (H) |
| 8 | float32 LE | W x H | Left eye remap X (mapLx) |
| 8+4WH | float32 LE | W x H | Left eye remap Y (mapLy) |
| 8+8WH | float32 LE | W x H | Right eye remap X (mapRx) |
| 8+12WH | float32 LE | W x H | Right eye remap Y (mapRy) |

**Total file size:** `8 + 4 * 4 * W * H` bytes (9000 KB for 960x600).

Maps are OpenCV `CV_32FC1` undistort-rectify maps computed with `cv2.stereoRectify` + `cv2.initUndistortRectifyMap` at `alpha=0.0` (crop to valid pixels only).

---

## Known Issues

<p align="left">
  <img src="https://img.shields.io/badge/Issues-1%20Known-red?style=flat-square" alt="Known Issues">
</p>

- **Repeated `set_caps` on bad maps-path:** When the maps file cannot be opened, `set_caps` returns `FALSE` and GStreamer's BaseTransform retries caps negotiation several times before the pipeline stops with `not-negotiated`. The error message is clear and the pipeline terminates cleanly; the retry loop is cosmetic noise.
  - **Fix:** Post `GST_ELEMENT_ERROR` from `set_caps` to abort negotiation immediately.

---

## Contributing

<p align="left">
  <img src="https://img.shields.io/badge/PRs-welcome-brightgreen?style=flat-square&logo=github" alt="PRs Welcome">
  <img src="https://img.shields.io/badge/Issues-Open-anothergrey?style=flat-square&logo=github" alt="Issues">
</p>

Contributions are welcome! Areas that would benefit from help:

- `gen_maps.py` loaders for other camera types (RealSense, ZED 2, OpenCV YAML stereo calibration)
- CUDA backend validation on dGPU hardware
- Multi-camera integration tests
- Python bindings for reading `NvDsVpiStereoMeta`

Please open an issue before starting large changes.

---

## License

<p align="left">
  <img src="https://img.shields.io/github/license/LasaK97/gst-nvdsvpistereo?style=flat-square" alt="License">
</p>

Apache License 2.0. See [LICENSE](LICENSE).

---

## Acknowledgments

This element builds on the following NVIDIA technologies:

| Technology | Badge | Role |
|---|---|---|
| [NVIDIA DeepStream SDK](https://developer.nvidia.com/deepstream-sdk) | <img src="https://img.shields.io/badge/NVIDIA-76B900?style=flat&logo=nvidia" alt="NVIDIA"> | Metadata framework, NVMM buffer management, GStreamer plugin infrastructure |
| [NVIDIA VPI](https://developer.nvidia.com/embedded/vpi) | <img src="https://img.shields.io/badge/VPI-76B900?style=flat&logo=nvidia" alt="VPI"> | Hardware-accelerated stereo disparity estimation (OFA, PVA, VIC, CUDA backends) |
| [NVIDIA JetPack SDK](https://developer.nvidia.com/embedded/jetpack) | <img src="https://img.shields.io/badge/JetPack-76B900?style=flat&logo=nvidia" alt="JetPack"> | Jetson platform runtime (CUDA, cuDNN, TensorRT) |

---

## References

| Resource | Description |
|---|---|
| [DeepStream SDK Documentation](https://docs.nvidia.com/metropolis/deepstream/dev-guide/) | Official DeepStream developer guide |
| [VPI Stereo Disparity Estimator API](https://docs.nvidia.com/vpi/group__VPI__StereoDisparityEstimator.html) | VPI stereo disparity API reference |
| [VPI Algorithm Notes: Stereo Disparity](https://docs.nvidia.com/vpi/algo_stereo_disparity.html) | VPI stereo disparity algorithm details |
| [GStreamer Plugin Writer's Guide](https://gstreamer.freedesktop.org/documentation/plugin-development/) | GStreamer plugin development documentation |
| [DeepStream Custom Plugin Development](https://docs.nvidia.com/metropolis/deepstream/dev-guide/text/DS_plugin_gst-nvdspreprocess.html) | DeepStream custom plugin guide |
| [NVIDIA JetPack Release Notes](https://developer.nvidia.com/embedded/jetpack-sdk-60) | JetPack 6.0 release notes |

---

<p align="center">

  <img src="https://img.shields.io/badge/Author-Lasantha%20Kulasooriya-blue?style=for-the-badge" alt="Author">

  [![GitHub](https://img.shields.io/badge/GitHub-LasaK97-181717?style=for-the-badge&logo=github)](https://github.com/LasaK97)
  [![LinkedIn](https://img.shields.io/badge/LinkedIn-Lasantha%20Kulasooriya-0A66C2?style=for-the-badge&logo=linkedin)](https://www.linkedin.com/in/lasantha-kulasooriya/)

</p>