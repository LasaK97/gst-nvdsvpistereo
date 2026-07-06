/*
 * vpi_stereo.h
 * SPDX-License-Identifier: Apache-2.0
 *
 * PIMPL wrapper around the VPI rectify + stereo-disparity pipeline.
 * All VPI headers are confined to vpi_stereo.cpp; consumers need only
 * nvbufsurface.h (for NvBufSurface) and this header.
 */
#ifndef VPI_STEREO_H
#define VPI_STEREO_H

#include <cstdint>
#include <string>

struct NvBufSurface;

/* Runtime parameters for VpiStereo::init().  All fields have defaults that
 * match the element's property defaults; override as needed before calling init(). */
struct VpiStereoParams {
  int max_disparity    = 128; /* OFA backend: must be 128 or 256; CUDA backend: 0-256 continuous; VPI default: 64 */
  int downscale_factor = 2;   /* output resolution divisor: 1, 2, 4, or 8; OFA+PVA+VIC and OFA only; CUDA supports 1 only; VPI default: 1 */
  int disp_scale       = 1;   /* integer multiplier applied when upscaling disparity to full resolution */
  int num_passes       = 1;   /* stereo estimation passes: 1, 2, or 3; 1=fast/real-time, 3=quality (VPI default) */
  int window_size      = 5;   /* OFA+PVA+VIC backend only: valid values are 1, 3, 5, or 7; VPI default: 5 */
  int confidence_type  = 0;   /* 0=VPI_STEREO_CONFIDENCE_ABSOLUTE (VPI default), 1=RELATIVE, 2=INFERENCE (OFA+PVA+VIC only) */
};

/* Rectify + stereo-disparity pipeline on a live NV12 side-by-side NvBufSurface.
 * Returns S16 disparity and U16 confidence maps in the rectified left-eye frame.
 * All VPI state is hidden in the Impl struct (PIMPL) so the GStreamer element
 * need not include any VPI headers. */
class VpiStereo
{
 public:
  VpiStereo();
  ~VpiStereo();

  /* Load rectify maps (header W,H then mapLx,mapLy,mapRx,mapRy float32, all in
   * per-eye/mono width) and build all VPI payloads + images. The SBS input is
   * 2*W wide. Returns false on any error (logged to stderr). */
  bool init(const std::string &maps_path, const VpiStereoParams &params);

  /* One frame: wrap the SBS surface as an EGLImage, rectify both eyes, run
   * stereo, copy results into disparity_out / confidence_out (each W*H).
   * confidence_out may be null. Returns false on any error. */
  bool process(NvBufSurface *sbs, int16_t *disparity_out, uint16_t *confidence_out);

  int width() const;   /* mono (rectified) width  */
  int height() const;  /* height                  */

 private:
  struct Impl;
  Impl *p_;
  VpiStereo(const VpiStereo &) = delete;
  VpiStereo &operator=(const VpiStereo &) = delete;
};

#endif /* VPI_STEREO_H */
