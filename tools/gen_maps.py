#!/usr/bin/env python3
# SPDX-License-Identifier: Apache-2.0
"""
gen_maps.py -- generate stereo rectification maps for gst-nvdsvpistereo

Camera support: ZED X / ZED X Mini (Stereolabs SDK .conf format).
Each ZED camera ships a per-unit .conf file (SNxxxxxxxx.conf) containing
intrinsics and stereo extrinsics for every supported resolution.  This script
reads that file and writes the binary rectification maps the element needs.

Other cameras: the map-building logic (build_rectify_maps / write_maps) is
camera-agnostic OpenCV.  To add support for a different camera, implement a
new loader that produces CameraIntrinsics + StereoExtrinsics objects and call
those two functions.  Contributions welcome.

Output binary format (little-endian):
  int32  width
  int32  height
  float32[width*height]  left_map_x
  float32[width*height]  left_map_y
  float32[width*height]  right_map_x
  float32[width*height]  right_map_y

Usage:
  python3 gen_maps.py --calib SN41911351.conf --resolution SVGA --output front_maps.bin
  python3 gen_maps.py --calib SN41911351.conf --width 960 --height 600 --output front_maps.bin

Requirements: numpy, opencv-python (cv2)
"""

from __future__ import annotations
import argparse
import configparser
import os
import struct
import sys
from dataclasses import dataclass

import cv2
import numpy as np

# ---------------------------------------------------------------------------
# ZED X resolution table
# ZED X / ZED X Mini supported resolutions and their .conf section suffixes.
# Other ZED models (ZED 2, ZED Mini) use different resolutions and suffixes
# (HD, HD2K) -- add a separate loader for those if needed.
# ---------------------------------------------------------------------------

ZED_RESOLUTIONS: dict[str, tuple[int, int]] = {
    "VGA":    (672,  376),
    "SVGA":   (960,  600),
    "HD1080": (1920, 1080),
    "HD1200": (1920, 1200),
}

# Suffix used in the ZED X .conf section names (e.g. LEFT_CAM_SVGA, LEFT_CAM_FHD)
_CONF_SUFFIX: dict[str, str] = {
    "VGA":    "VGA",
    "SVGA":   "SVGA",
    "HD1080": "FHD",
    "HD1200": "FHD1200",
}

# ---------------------------------------------------------------------------
# Calibration parsing (ZED SDK .conf / INI format)
# ---------------------------------------------------------------------------

_MM_TO_M = 1.0e-3


@dataclass(frozen=True)
class CameraIntrinsics:
    fx: float
    fy: float
    cx: float
    cy: float
    distortion: np.ndarray

    @property
    def K(self) -> np.ndarray:
        return np.array(
            [[self.fx, 0.0, self.cx],
             [0.0,     self.fy, self.cy],
             [0.0,     0.0,    1.0]],
            dtype=np.float64,
        )


@dataclass(frozen=True)
class StereoExtrinsics:
    baseline_m: float
    T: np.ndarray
    rvec: np.ndarray


@dataclass(frozen=True)
class Calibration:
    resolution: str
    width: int
    height: int
    left: CameraIntrinsics
    right: CameraIntrinsics
    stereo: StereoExtrinsics


def _parse_intrinsics(parser: configparser.ConfigParser, section: str) -> CameraIntrinsics:
    if section not in parser:
        raise KeyError(f"section [{section}] not found in calibration file")
    s = parser[section]
    return CameraIntrinsics(
        fx=float(s["fx"]),
        fy=float(s["fy"]),
        cx=float(s["cx"]),
        cy=float(s["cy"]),
        distortion=np.array(
            [float(s["k1"]), float(s["k2"]), float(s["p1"]),
             float(s["p2"]), float(s["k3"])],
            dtype=np.float64,
        ),
    )


def load_zed_calibration(conf_path: str, suffix: str) -> tuple[CameraIntrinsics, CameraIntrinsics, StereoExtrinsics]:
    parser = configparser.ConfigParser()
    parser.optionxform = str
    if not parser.read(conf_path):
        raise FileNotFoundError(f"calibration file not found: {conf_path}")

    left  = _parse_intrinsics(parser, f"LEFT_CAM_{suffix}")
    right = _parse_intrinsics(parser, f"RIGHT_CAM_{suffix}")

    if "STEREO" not in parser:
        raise KeyError("section [STEREO] not found in calibration file")
    st = parser["STEREO"]
    baseline_mm = float(st["Baseline"])
    T = np.array(
        [baseline_mm, float(st.get("TY", "0")), float(st.get("TZ", "0"))],
        dtype=np.float64,
    ) * _MM_TO_M
    rvec = np.array(
        [float(st.get(f"RX_{suffix}", "0")),
         float(st.get(f"CV_{suffix}", "0")),
         float(st.get(f"RZ_{suffix}", "0"))],
        dtype=np.float64,
    )
    extrinsics = StereoExtrinsics(
        baseline_m=baseline_mm * _MM_TO_M,
        T=T,
        rvec=rvec,
    )
    return left, right, extrinsics


# ---------------------------------------------------------------------------
# Rectification map computation (OpenCV)
# ---------------------------------------------------------------------------

def build_rectify_maps(
    left: CameraIntrinsics,
    right: CameraIntrinsics,
    extrinsics: StereoExtrinsics,
    image_size: tuple[int, int],
    alpha: float = 0.0,
) -> tuple[np.ndarray, np.ndarray, np.ndarray, np.ndarray]:
    """Returns (map_lx, map_ly, map_rx, map_ry) as float32 arrays of shape (H, W)."""
    K1, K2   = left.K, right.K
    d1       = left.distortion.reshape(1, 5)
    d2       = right.distortion.reshape(1, 5)
    R        = cv2.Rodrigues(extrinsics.rvec)[0]
    T        = extrinsics.T.copy()
    T[0]     = -abs(T[0])

    R1, R2, P1, P2, _Q, _roi1, _roi2 = cv2.stereoRectify(
        K1, d1, K2, d2, image_size, R, T.reshape(3, 1),
        flags=cv2.CALIB_ZERO_DISPARITY, alpha=alpha,
    )
    m_lx, m_ly = cv2.initUndistortRectifyMap(K1, d1, R1, P1, image_size, cv2.CV_32FC1)
    m_rx, m_ry = cv2.initUndistortRectifyMap(K2, d2, R2, P2, image_size, cv2.CV_32FC1)
    return m_lx, m_ly, m_rx, m_ry


# ---------------------------------------------------------------------------
# Binary maps file writer
# ---------------------------------------------------------------------------

def write_maps(
    output_path: str,
    width: int,
    height: int,
    m_lx: np.ndarray,
    m_ly: np.ndarray,
    m_rx: np.ndarray,
    m_ry: np.ndarray,
) -> None:
    os.makedirs(os.path.dirname(os.path.abspath(output_path)), exist_ok=True)
    with open(output_path, "wb") as f:
        f.write(struct.pack("<ii", width, height))
        f.write(m_lx.astype(np.float32).ravel().tobytes())
        f.write(m_ly.astype(np.float32).ravel().tobytes())
        f.write(m_rx.astype(np.float32).ravel().tobytes())
        f.write(m_ry.astype(np.float32).ravel().tobytes())


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def main() -> None:
    parser = argparse.ArgumentParser(
        description="Generate stereo rectification maps for gst-nvdsvpistereo (ZED X / ZED X Mini)",
        formatter_class=argparse.RawDescriptionHelpFormatter,
        epilog="\n".join([
            "Examples:",
            "  python3 gen_maps.py --calib SN41XXXXXX.conf --resolution SVGA --output front_maps.bin",
            "  python3 gen_maps.py --calib SN41XXXXXX.conf --width 960 --height 600 --output front_maps.bin",
            "",
            f"Supported --resolution values (ZED X): {', '.join(ZED_RESOLUTIONS)}",
            "",
            "For other camera types, implement a custom loader and call build_rectify_maps() + write_maps().",
        ]),
    )
    parser.add_argument("--calib",      required=True,  help="ZED SDK calibration file (.conf)")
    parser.add_argument("--output",     required=True,  help="Output binary maps file (.bin)")
    parser.add_argument("--resolution", default=None,   help=f"Named resolution ({', '.join(ZED_RESOLUTIONS)})")
    parser.add_argument("--width",      type=int, default=None, help="Image width in pixels (overrides --resolution)")
    parser.add_argument("--height",     type=int, default=None, help="Image height in pixels (overrides --resolution)")
    parser.add_argument("--alpha",      type=float, default=0.0,
                        help="stereoRectify alpha (0.0=crop to valid pixels, 1.0=full sensor, default: 0.0)")
    args = parser.parse_args()

    # Resolve width/height
    if args.width and args.height:
        width, height = args.width, args.height
        suffix = None
        for res, (w, h) in ZED_RESOLUTIONS.items():
            if w == width and h == height:
                suffix = _CONF_SUFFIX[res]
                break
        if suffix is None:
            # Non-standard size: try to infer closest ZED .conf suffix or fall back to SVGA
            print(f"Warning: {width}x{height} does not match a known ZED resolution; "
                  f"trying SVGA calibration section. Use --resolution to override.", file=sys.stderr)
            suffix = "SVGA"
    elif args.resolution:
        if args.resolution not in ZED_RESOLUTIONS:
            print(f"Error: unknown resolution '{args.resolution}'. "
                  f"Choose from: {', '.join(ZED_RESOLUTIONS)}", file=sys.stderr)
            sys.exit(1)
        width, height = ZED_RESOLUTIONS[args.resolution]
        suffix = _CONF_SUFFIX[args.resolution]
    else:
        print("Error: provide --resolution or both --width and --height.", file=sys.stderr)
        sys.exit(1)

    # Load calibration
    try:
        left, right, extrinsics = load_zed_calibration(args.calib, suffix)
    except (FileNotFoundError, KeyError) as e:
        print(f"Error: {e}", file=sys.stderr)
        sys.exit(1)

    # Build maps
    m_lx, m_ly, m_rx, m_ry = build_rectify_maps(
        left, right, extrinsics, (width, height), alpha=args.alpha
    )

    # Write output
    write_maps(args.output, width, height, m_lx, m_ly, m_rx, m_ry)

    size_kb = os.path.getsize(args.output) / 1024
    print(f"Written: {args.output}  ({size_kb:.1f} KB)")
    print(f"  size:       {width} x {height}")
    print(f"  focal_x:    {left.fx:.4f}")
    print(f"  center_x:   {left.cx:.4f}")
    print(f"  center_y:   {left.cy:.4f}")
    print(f"  baseline_m: {extrinsics.baseline_m:.6f}")
    print()
    print("Paste these values into your camera .conf file:")
    print(f"  maps_path:  {os.path.abspath(args.output)}")
    print(f"  focal_x:    {left.fx:.4f}")
    print(f"  center_x:   {left.cx:.4f}")
    print(f"  center_y:   {left.cy:.4f}")
    print(f"  baseline_m: {extrinsics.baseline_m:.6f}")


if __name__ == "__main__":
    main()
