/*
 * sbs_split: zero-copy left/right views of an NV12 side-by-side frame.
 * SPDX-License-Identifier: Apache-2.0
 */
#include "sbs_split.h"

void sbs_split_nv12(
  uint8_t * y_base, uint8_t * uv_base, size_t pitch, int sbs_width, int sbs_height,
  NvSbsEyeView * left, NvSbsEyeView * right)
{
  const int eye_w = sbs_width / 2;

  /* Left eye starts at column 0. */
  left->y = y_base;
  left->uv = uv_base;
  left->width = eye_w;
  left->height = sbs_height;
  left->pitch = pitch;

  /* Right eye starts at luma column eye_w. NV12 carries one byte per luma
   * column in both the Y plane and the interleaved UV plane, so the right
   * eye's horizontal byte offset is eye_w in each plane. The views keep the
   * full SBS pitch (we look into the wide buffer, we do not copy). */
  right->y = y_base + eye_w;
  right->uv = uv_base + eye_w;
  right->width = eye_w;
  right->height = sbs_height;
  right->pitch = pitch;
}