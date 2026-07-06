
/*
 * sbs_split: zero-copy left/right views of an NV12 side-by-side frame.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Pure pointer arithmetic over the NV12 planes; no copy, no DeepStream
 * dependency.  The offset math is self-contained and unit-testable.
 */
#ifndef NVDSVPISTEREO_SBS_SPLIT_H_
#define NVDSVPISTEREO_SBS_SPLIT_H_

#include <cstddef>
#include <cstdint>

/* A zero-copy view of one eye of an NV12 side-by-side frame. The pointers
 * alias the input buffer; pitch is the row stride of the full SBS frame. */
struct NvSbsEyeView
{
  uint8_t * y;  /* top-left of this eye's Y plane  */
  uint8_t * uv; /* top-left of this eye's UV plane */
  int width;    /* eye width  = sbs_width / 2      */
  int height;   /* eye height = sbs_height         */
  size_t pitch; /* row stride in bytes (same as the SBS frame) */
};

/* Split an NV12 SBS frame into left and right eye views.
 *   y_base, uv_base : plane base pointers of the SBS frame
 *   pitch           : row stride in bytes
 *   sbs_width/height: full side-by-side dimensions (sbs_width must be even)
 * Writes the two views; no allocation, no copy. */
void sbs_split_nv12(
  uint8_t * y_base, uint8_t * uv_base, size_t pitch, int sbs_width, int sbs_height,
  NvSbsEyeView * left, NvSbsEyeView * right);

#endif /* NVDSVPISTEREO_SBS_SPLIT_H_ */