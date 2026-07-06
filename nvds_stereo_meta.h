/*
 * nvds_stereo_meta.h
 * SPDX-License-Identifier: Apache-2.0
 *
 * NvDsUserMeta payload carrying one frame of VPI stereo depth.
 *
 * Data flow:
 *   - nvdsvpistereo runs before nvstreammux, where no NvDsFrameMeta exists yet,
 *     so depth cannot be attached to a frame inside the element itself.
 *   - The element pushes computed depth into a process-wide StereoDepthRegistry
 *     keyed by (source_id, pts); see stereo_depth_registry.h.
 *   - A probe on the nvstreammux src pad looks up depth by
 *     (NvDsFrameMeta.source_id, NvDsFrameMeta.buf_pts) and attaches it as the
 *     NvDsUserMeta defined here.  See nvdsvpistereo_probe.h.
 *   - Downstream consumers iterate frame_user_meta_list, matching entries with
 *     nvds_vpi_stereo_meta_type().  The registry is an internal transport;
 *     NvDsUserMeta is the public contract.
 *
 * All spatial coordinates are in the rectified left-eye image frame.
 */
#ifndef NVDS_STEREO_META_H
#define NVDS_STEREO_META_H

#include <cstdint>
#include "nvdsmeta.h"

/* Descriptor passed to nvds_get_user_meta_type() to mint a unique type id. */
#define NVDS_VPI_STEREO_META_NAME "COM.NVDSVPISTEREO.STEREO_DEPTH_META"

/* One frame of stereo depth, rectified-left coordinates.
 * disparity is VPI S16 fixed-point: pixels = raw * disparity_scale (1/32).
 * Metric depth at a pixel: Z = fx * baseline_m / (disparity_px). */
typedef struct NvDsVpiStereoMeta
{
  uint32_t source_id; /* matches NvDsFrameMeta.source_id */
  uint64_t pts;       /* matches NvDsFrameMeta.buf_pts   */

  uint32_t width; /* disparity/confidence map dims   */
  uint32_t height;

  float disparity_scale; /* raw S16 -> pixels; VPI Q10.5 => 1.0f/32.0f */

  /* Rectified intrinsics + baseline, bundled so the extractor needs nothing else. */
  float fx;
  float cx;
  float cy;
  float baseline_m;

  int16_t * disparity;   /* width*height, owned by this struct */
  uint16_t * confidence; /* width*height, owned; may be NULL   */
} NvDsVpiStereoMeta;

/* Registered user-meta type id (computed once, cached). */
NvDsMetaType nvds_vpi_stereo_meta_type(void);

/* Allocate a payload with host buffers sized w*h (disparity + confidence). */
NvDsVpiStereoMeta * nvds_vpi_stereo_meta_new(uint32_t w, uint32_t h);
void nvds_vpi_stereo_meta_free(NvDsVpiStereoMeta * m);

/* NvDsUserMeta deep-copy / release callbacks. */
gpointer nvds_vpi_stereo_meta_copy(gpointer data, gpointer user_data);
void nvds_vpi_stereo_meta_release(gpointer data, gpointer user_data);

#endif /* NVDS_STEREO_META_H */