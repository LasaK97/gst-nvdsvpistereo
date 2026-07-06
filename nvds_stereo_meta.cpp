/*
 * nvds_stereo_meta.cpp
 * SPDX-License-Identifier: Apache-2.0
 *
 * Allocation, deep-copy, and release helpers for NvDsVpiStereoMeta.
 * See nvds_stereo_meta.h for the data-flow rationale.
 */
#include "nvds_stereo_meta.h"
#include <cstdlib>
#include <cstring>

NvDsMetaType nvds_vpi_stereo_meta_type(void)
{
  /* C++11 guarantees thread-safe init of this function-local static. */
  static NvDsMetaType t = nvds_get_user_meta_type((gchar *)NVDS_VPI_STEREO_META_NAME);
  return t;
}

NvDsVpiStereoMeta * nvds_vpi_stereo_meta_new(uint32_t w, uint32_t h)
{
  NvDsVpiStereoMeta * m = (NvDsVpiStereoMeta *)calloc(1, sizeof(*m));
  if (!m) return NULL;
  m->width = w;
  m->height = h;
  m->disparity_scale = 1.0f / 32.0f; /* VPI Q10.5 */
  size_t n = (size_t)w * h;
  m->disparity = (int16_t *)malloc(n * sizeof(int16_t));
  m->confidence = (uint16_t *)malloc(n * sizeof(uint16_t));
  if (!m->disparity || !m->confidence) {
    nvds_vpi_stereo_meta_free(m);
    return NULL;
  }
  return m;
}

void nvds_vpi_stereo_meta_free(NvDsVpiStereoMeta * m)
{
  if (!m) return;
  free(m->disparity);
  free(m->confidence);
  free(m);
}

/* NvDsUserMeta deep-copy: clone the payload incl. its host buffers, so the
 * frame's copy is independent of the registry slot it came from. */
gpointer nvds_vpi_stereo_meta_copy(gpointer data, gpointer /*user_data*/)
{
  NvDsUserMeta * um = (NvDsUserMeta *)data;
  if (!um || !um->user_meta_data) return NULL;
  NvDsVpiStereoMeta * src = (NvDsVpiStereoMeta *)um->user_meta_data;
  NvDsVpiStereoMeta * dst = nvds_vpi_stereo_meta_new(src->width, src->height);
  if (!dst) return NULL;
  int16_t * keep_d = dst->disparity;
  uint16_t * keep_c = dst->confidence;
  *dst = *src;             /* copy scalar fields */
  dst->disparity = keep_d; /* restore our own buffers */
  dst->confidence = keep_c;
  size_t n = (size_t)src->width * src->height;
  memcpy(dst->disparity, src->disparity, n * sizeof(int16_t));
  if (src->confidence) memcpy(dst->confidence, src->confidence, n * sizeof(uint16_t));
  return dst;
}

void nvds_vpi_stereo_meta_release(gpointer data, gpointer /*user_data*/)
{
  NvDsUserMeta * um = (NvDsUserMeta *)data;
  if (um && um->user_meta_data) {
    nvds_vpi_stereo_meta_free((NvDsVpiStereoMeta *)um->user_meta_data);
    um->user_meta_data = NULL;
  }
}