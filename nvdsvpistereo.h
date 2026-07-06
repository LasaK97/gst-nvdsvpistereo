/*
 * nvdsvpistereo: GStreamer DeepStream element for VPI-accelerated stereo depth.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Public GObject/GStreamer type declarations for the nvdsvpistereo element.
 * Camera-agnostic: the element consumes pre-computed binary rectification maps
 * and per-camera intrinsics supplied as element properties; it does not parse
 * any vendor-specific calibration format.
 */
#ifndef __GST_NVDSVPISTEREO_H__
#define __GST_NVDSVPISTEREO_H__

#include <gst/base/gstbasetransform.h>
#include <gst/video/video.h>

#include <cuda_runtime.h>

#include "gstnvdsmeta.h"
#include "nvbufsurface.h"
#include "nvbufsurftransform.h"

/* Details required for plugin_init */
#define PACKAGE "nvdsvpistereo"
#define VERSION "0.1.0"
#define LICENSE "Apache-2.0"
#define DESCRIPTION "VPI stereo-depth element: SBS in, left frame plus depth meta out"
#define BINARY_PACKAGE "NVIDIA VPI stereo disparity DeepStream element"
#define URL "https://github.com/gst-nvdsvpistereo" /* TODO: update to actual repo URL */

G_BEGIN_DECLS

typedef struct _GstNvDsVpiStereo GstNvDsVpiStereo;
typedef struct _GstNvDsVpiStereoClass GstNvDsVpiStereoClass;

/* Standard boilerplate */
#define GST_TYPE_NVDSVPISTEREO (gst_nvdsvpistereo_get_type())
#define GST_NVDSVPISTEREO(obj) \
  (G_TYPE_CHECK_INSTANCE_CAST((obj), GST_TYPE_NVDSVPISTEREO, GstNvDsVpiStereo))
#define GST_NVDSVPISTEREO_CLASS(klass) \
  (G_TYPE_CHECK_CLASS_CAST((klass), GST_TYPE_NVDSVPISTEREO, GstNvDsVpiStereoClass))
#define GST_NVDSVPISTEREO_GET_CLASS(obj) \
  (G_TYPE_INSTANCE_GET_CLASS((obj), GST_TYPE_NVDSVPISTEREO, GstNvDsVpiStereoClass))
#define GST_IS_NVDSVPISTEREO(obj) (G_TYPE_CHECK_INSTANCE_TYPE((obj), GST_TYPE_NVDSVPISTEREO))
#define GST_IS_NVDSVPISTEREO_CLASS(klass) (G_TYPE_CHECK_CLASS_TYPE((klass), GST_TYPE_NVDSVPISTEREO))
#define GST_NVDSVPISTEREO_CAST(obj) ((GstNvDsVpiStereo *)(obj))

struct _GstNvDsVpiStereo
{
  GstBaseTransform base_trans;

  /* Unique element id, used when tagging metadata downstream. */
  guint unique_id;

  /* Frame counter for the current input buffer. */
  guint64 frame_num;

  /* Negotiated input (SBS) video info: full width, height, format, fps. */
  GstVideoInfo in_info;

  /* Input is the full side-by-side frame; output is the left half. */
  gint sbs_width;  /* full side-by-side input width  */
  gint sbs_height; /* full side-by-side input height */
  gint mono_width; /* sbs_width / 2 (one eye width)  */

  /* GPU id the element runs on, and whether this is a Jetson (integrated). */
  guint gpu_id;
  guint is_integrated;

  /* CUDA stream and config for any NvBufSurfTransform work (crop, copy). */
  cudaStream_t cuda_stream;
  NvBufSurfTransformConfigParams transform_config_params;

  /* VPI stereo configuration: maps file path, algorithm parameters, and per-camera intrinsics.
   * conf_path (optional) is a per-camera YAML file that populates maps_path and the four
   * intrinsics below.  Any property set directly on the element takes priority over the file. */
  gchar * conf_path;   /* optional per-camera conf file path */
  gchar * maps_path;   /* rectify maps file (per-eye W,H + 4 float32 maps) */
  guint max_disparity;      /* OFA max disparity (128 or 256) */
  guint downscale_factor;   /* VPI stereo downscale factor (1,2,4) */
  guint disp_scale;         /* multiplier for downscaled->full-res disparity values */
  guint num_passes;         /* VPI stereo numPasses (1 or 2) */
  guint window_size;        /* VPI stereo windowSize (3-19, odd) */
  guint confidence_type;    /* 0=INFERENCE, 1=EXHAUSTIVE */
  guint source_id;          /* matches NvDsFrameMeta.source_id after nvstreammux */
  gdouble baseline_m;  /* stereo baseline (m), for Z = fx*B/d */
  gdouble focal_x;     /* rectified fx (px) */
  gdouble center_x;    /* rectified cx (px) */
  gdouble center_y;    /* rectified cy (px) */

  void * vpi;               /* VpiStereo* (opaque; this header keeps C linkage) */
  gint16 * disp_buf;        /* mono_width*sbs_height S16 scratch */
  guint16 * conf_buf;       /* mono_width*sbs_height U16 scratch */
  GstBufferPool * out_pool; /* recycles the left-frame output surface */
};

struct _GstNvDsVpiStereoClass
{
  GstBaseTransformClass parent_class;
};

GType gst_nvdsvpistereo_get_type(void);

/* Install a probe on the nvstreammux src pad.
 * The probe reads depth from the element's own registry singleton and attaches
 * NvDsVpiStereoMeta (as NvDsUserMeta) to each NvDsFrameMeta. Call once after
 * creating nvstreammux, before setting the pipeline to PLAYING. */
void nvdsvpistereo_install_mux_meta_probe(GstElement * mux);

G_END_DECLS

#endif /* __GST_NVDSVPISTEREO_H__ */