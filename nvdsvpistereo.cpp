/*
 * nvdsvpistereo: GStreamer DeepStream element for VPI-accelerated stereo depth.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Accepts a stereo side-by-side (SBS) NV12/NVMM frame, crops the left half via
 * VIC, runs VPI rectify + stereo disparity on the OFA, and publishes the result
 * to the process-wide StereoDepthRegistry keyed by (source_id, PTS).  A probe
 * installed on the nvstreammux src pad (see nvdsvpistereo_probe.h) transfers the
 * result into NvDsUserMeta on every downstream NvDsFrameMeta.
 */
#include "nvdsvpistereo.h"

#include "gstnvdsbufferpool.h"
#include "nvds_stereo_meta.h"
#include "sbs_split.h"
#include "stereo_depth_registry.h"
#include "vpi_stereo.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <vector>

GST_DEBUG_CATEGORY_STATIC(gst_nvdsvpistereo_debug);
#define GST_CAT_DEFAULT gst_nvdsvpistereo_debug

enum {
  PROP_0,
  PROP_UNIQUE_ID,
  PROP_GPU_ID,
  PROP_CONF_PATH,
  PROP_MAPS_PATH,
  PROP_MAX_DISPARITY,
  PROP_DOWNSCALE_FACTOR,
  PROP_DISP_SCALE,
  PROP_NUM_PASSES,
  PROP_WINDOW_SIZE,
  PROP_CONFIDENCE_TYPE,
  PROP_SOURCE_ID,
  PROP_BASELINE_M,
  PROP_FOCAL_X,
  PROP_CENTER_X,
  PROP_CENTER_Y,
};

#define DEFAULT_UNIQUE_ID 15
#define DEFAULT_GPU_ID 0
#define DEFAULT_MAX_DISPARITY 128
#define DEFAULT_DOWNSCALE_FACTOR 2
#define DEFAULT_DISP_SCALE 1
#define DEFAULT_NUM_PASSES 1
#define DEFAULT_WINDOW_SIZE 5
#define DEFAULT_CONFIDENCE_TYPE 0
#define DEFAULT_SOURCE_ID 0
/* Camera intrinsics have no universal defaults; all four must be set per camera.
 * Leaving them at 0.0 causes set_caps to return FALSE with a clear error log. */
#define DEFAULT_BASELINE_M 0.0
#define DEFAULT_FOCAL_X    0.0
#define DEFAULT_CENTER_X   0.0
#define DEFAULT_CENTER_Y   0.0

#define NVDSVPISTEREO_CAPS                                        \
  "video/x-raw(memory:NVMM), format=(string)NV12, "               \
  "width=(int)[ 1, 2147483647 ], height=(int)[ 1, 2147483647 ], " \
  "framerate=(fraction)[ 0/1, 2147483647/1 ]"

static GstStaticPadTemplate gst_nvdsvpistereo_sink_template = GST_STATIC_PAD_TEMPLATE(
  "sink", GST_PAD_SINK, GST_PAD_ALWAYS, GST_STATIC_CAPS(NVDSVPISTEREO_CAPS));

static GstStaticPadTemplate gst_nvdsvpistereo_src_template =
  GST_STATIC_PAD_TEMPLATE("src", GST_PAD_SRC, GST_PAD_ALWAYS, GST_STATIC_CAPS(NVDSVPISTEREO_CAPS));

#define gst_nvdsvpistereo_parent_class parent_class
G_DEFINE_TYPE(GstNvDsVpiStereo, gst_nvdsvpistereo, GST_TYPE_BASE_TRANSFORM);

static void gst_nvdsvpistereo_set_property(GObject *, guint, const GValue *, GParamSpec *);
static void gst_nvdsvpistereo_get_property(GObject *, guint, GValue *, GParamSpec *);
static void gst_nvdsvpistereo_finalize(GObject *);
static gboolean gst_nvdsvpistereo_start(GstBaseTransform *);
static gboolean gst_nvdsvpistereo_stop(GstBaseTransform *);
static gboolean gst_nvdsvpistereo_set_caps(GstBaseTransform *, GstCaps *, GstCaps *);
static GstCaps * gst_nvdsvpistereo_transform_caps(
  GstBaseTransform *, GstPadDirection, GstCaps *, GstCaps *);
static GstFlowReturn gst_nvdsvpistereo_prepare_output_buffer(
  GstBaseTransform *, GstBuffer *, GstBuffer **);
static GstFlowReturn gst_nvdsvpistereo_transform(GstBaseTransform *, GstBuffer *, GstBuffer *);

static void gst_nvdsvpistereo_class_init(GstNvDsVpiStereoClass * klass)
{
  GObjectClass * gobject_class = G_OBJECT_CLASS(klass);
  GstElementClass * element_class = GST_ELEMENT_CLASS(klass);
  GstBaseTransformClass * bt = GST_BASE_TRANSFORM_CLASS(klass);

  gobject_class->set_property = gst_nvdsvpistereo_set_property;
  gobject_class->get_property = gst_nvdsvpistereo_get_property;
  gobject_class->finalize = gst_nvdsvpistereo_finalize;

  g_object_class_install_property(
    gobject_class, PROP_UNIQUE_ID,
    g_param_spec_uint(
      "unique-id", "Unique ID", "Unique id for the element, used to tag metadata downstream", 0,
      G_MAXUINT, DEFAULT_UNIQUE_ID, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_GPU_ID,
    g_param_spec_uint(
      "gpu-id", "GPU Device ID", "GPU device id to use", 0, G_MAXUINT, DEFAULT_GPU_ID,
      (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_CONF_PATH,
    g_param_spec_string(
      "conf-path", "Camera conf file",
      "Path to a per-camera YAML conf file supplying maps_path, focal_x, center_x, "
      "center_y, baseline_m.  Properties set directly on the element take priority.",
      NULL, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_MAPS_PATH,
    g_param_spec_string(
      "maps-path", "Rectify maps",
      "Path to the rectification maps file (W,H then mapLx,mapLy,mapRx,mapRy float32)", NULL,
      (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_MAX_DISPARITY,
    g_param_spec_uint(
      "max-disparity", "Max disparity",
      "Maximum disparity range. OFA/OFA+PVA+VIC: must be 128 or 256. CUDA: 0-256 continuous. VPI default: 64",
      1, 256, DEFAULT_MAX_DISPARITY, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_DOWNSCALE_FACTOR,
    g_param_spec_uint(
      "downscale-factor", "Downscale factor",
      "Disparity output resolution divisor: 1, 2, 4, or 8. OFA+PVA+VIC and OFA backends only; CUDA supports 1 only. VPI default: 1",
      1, 8, DEFAULT_DOWNSCALE_FACTOR, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_DISP_SCALE,
    g_param_spec_uint(
      "disp-scale", "Disparity scale",
      "Multiplier applied when upscaling disparity to full resolution", 1, 16,
      DEFAULT_DISP_SCALE, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_NUM_PASSES,
    g_param_spec_uint(
      "num-passes", "Num passes",
      "Stereo estimation passes: 1, 2, or 3. 1=real-time (~27fps SVGA), 3=quality (VPI default, ~14fps SVGA)",
      1, 3, DEFAULT_NUM_PASSES, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_WINDOW_SIZE,
    g_param_spec_uint(
      "window-size", "Window size",
      "Matching window size. OFA+PVA+VIC backend: valid values are 1, 3, 5, or 7. Ignored on CUDA (uses 9x7) and OFA backends. VPI default: 5",
      1, 7, DEFAULT_WINDOW_SIZE, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_CONFIDENCE_TYPE,
    g_param_spec_uint(
      "confidence-type", "Confidence type",
      "0 = ABSOLUTE (default, portable), 1 = RELATIVE, 2 = INFERENCE (OFA+PVA+VIC only; on Jetson Orin offloads to PVA, fastest)", 0, 2,
      DEFAULT_CONFIDENCE_TYPE, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_SOURCE_ID,
    g_param_spec_uint(
      "source-id", "Source id", "Camera source id (must match the nvstreammux pad index)", 0,
      G_MAXUINT, DEFAULT_SOURCE_ID, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_BASELINE_M,
    g_param_spec_double(
      "baseline", "Baseline (m)", "Stereo baseline in metres", 0.0, 10.0, DEFAULT_BASELINE_M,
      (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_FOCAL_X,
    g_param_spec_double(
      "focal-x", "Focal x (px)", "Rectified focal length fx in pixels", 0.0, 100000.0,
      DEFAULT_FOCAL_X, (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_CENTER_X,
    g_param_spec_double(
      "center-x", "Center x (px)", "Rectified principal point cx", 0.0, 100000.0, DEFAULT_CENTER_X,
      (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));
  g_object_class_install_property(
    gobject_class, PROP_CENTER_Y,
    g_param_spec_double(
      "center-y", "Center y (px)", "Rectified principal point cy", 0.0, 100000.0, DEFAULT_CENTER_Y,
      (GParamFlags)(G_PARAM_READWRITE | G_PARAM_STATIC_STRINGS)));

  bt->set_caps = GST_DEBUG_FUNCPTR(gst_nvdsvpistereo_set_caps);
  bt->transform_caps = GST_DEBUG_FUNCPTR(gst_nvdsvpistereo_transform_caps);
  bt->prepare_output_buffer = GST_DEBUG_FUNCPTR(gst_nvdsvpistereo_prepare_output_buffer);
  bt->transform = GST_DEBUG_FUNCPTR(gst_nvdsvpistereo_transform);
  bt->start = GST_DEBUG_FUNCPTR(gst_nvdsvpistereo_start);
  bt->stop = GST_DEBUG_FUNCPTR(gst_nvdsvpistereo_stop);

  gst_element_class_set_metadata(
    element_class, "NvDsVpiStereo", "Filter/Effect/Video",
    "VPI stereo disparity: stereo SBS in, left frame plus depth meta out", "gst-nvdsvpistereo contributors");

  gst_element_class_add_pad_template(
    element_class, gst_static_pad_template_get(&gst_nvdsvpistereo_sink_template));
  gst_element_class_add_pad_template(
    element_class, gst_static_pad_template_get(&gst_nvdsvpistereo_src_template));
}

static void gst_nvdsvpistereo_init(GstNvDsVpiStereo * self)
{
  self->unique_id = DEFAULT_UNIQUE_ID;
  self->gpu_id = DEFAULT_GPU_ID;
  self->frame_num = 0;
  self->sbs_width = self->sbs_height = self->mono_width = 0;
  self->cuda_stream = NULL;
  self->conf_path = NULL;
  self->maps_path = NULL;
  self->max_disparity = DEFAULT_MAX_DISPARITY;
  self->downscale_factor = DEFAULT_DOWNSCALE_FACTOR;
  self->disp_scale = DEFAULT_DISP_SCALE;
  self->num_passes = DEFAULT_NUM_PASSES;
  self->window_size = DEFAULT_WINDOW_SIZE;
  self->confidence_type = DEFAULT_CONFIDENCE_TYPE;
  self->source_id = DEFAULT_SOURCE_ID;
  self->baseline_m = DEFAULT_BASELINE_M;
  self->focal_x = DEFAULT_FOCAL_X;
  self->center_x = DEFAULT_CENTER_X;
  self->center_y = DEFAULT_CENTER_Y;
  self->vpi = NULL;
  self->disp_buf = NULL;
  self->conf_buf = NULL;
  self->out_pool = NULL;
  gst_base_transform_set_passthrough(GST_BASE_TRANSFORM(self), FALSE);
}

static void gst_nvdsvpistereo_finalize(GObject * object)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(object);
  g_free(self->conf_path);
  self->conf_path = NULL;
  g_free(self->maps_path);
  self->maps_path = NULL;
  G_OBJECT_CLASS(parent_class)->finalize(object);
}

static void gst_nvdsvpistereo_set_property(
  GObject * object, guint prop_id, const GValue * value, GParamSpec * pspec)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(object);
  switch (prop_id) {
    case PROP_UNIQUE_ID:
      self->unique_id = g_value_get_uint(value);
      break;
    case PROP_GPU_ID:
      self->gpu_id = g_value_get_uint(value);
      break;
    case PROP_CONF_PATH:
      g_free(self->conf_path);
      self->conf_path = g_value_dup_string(value);
      break;
    case PROP_MAPS_PATH:
      g_free(self->maps_path);
      self->maps_path = g_value_dup_string(value);
      break;
    case PROP_MAX_DISPARITY:
      self->max_disparity = g_value_get_uint(value);
      break;
    case PROP_DOWNSCALE_FACTOR:
      self->downscale_factor = g_value_get_uint(value);
      break;
    case PROP_DISP_SCALE:
      self->disp_scale = g_value_get_uint(value);
      break;
    case PROP_NUM_PASSES:
      self->num_passes = g_value_get_uint(value);
      break;
    case PROP_WINDOW_SIZE:
      self->window_size = g_value_get_uint(value);
      break;
    case PROP_CONFIDENCE_TYPE:
      self->confidence_type = g_value_get_uint(value);
      break;
    case PROP_SOURCE_ID:
      self->source_id = g_value_get_uint(value);
      break;
    case PROP_BASELINE_M:
      self->baseline_m = g_value_get_double(value);
      break;
    case PROP_FOCAL_X:
      self->focal_x = g_value_get_double(value);
      break;
    case PROP_CENTER_X:
      self->center_x = g_value_get_double(value);
      break;
    case PROP_CENTER_Y:
      self->center_y = g_value_get_double(value);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
      break;
  }
}

static void gst_nvdsvpistereo_get_property(
  GObject * object, guint prop_id, GValue * value, GParamSpec * pspec)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(object);
  switch (prop_id) {
    case PROP_UNIQUE_ID:
      g_value_set_uint(value, self->unique_id);
      break;
    case PROP_GPU_ID:
      g_value_set_uint(value, self->gpu_id);
      break;
    case PROP_CONF_PATH:
      g_value_set_string(value, self->conf_path);
      break;
    case PROP_MAPS_PATH:
      g_value_set_string(value, self->maps_path);
      break;
    case PROP_MAX_DISPARITY:
      g_value_set_uint(value, self->max_disparity);
      break;
    case PROP_DOWNSCALE_FACTOR:
      g_value_set_uint(value, self->downscale_factor);
      break;
    case PROP_DISP_SCALE:
      g_value_set_uint(value, self->disp_scale);
      break;
    case PROP_NUM_PASSES:
      g_value_set_uint(value, self->num_passes);
      break;
    case PROP_WINDOW_SIZE:
      g_value_set_uint(value, self->window_size);
      break;
    case PROP_CONFIDENCE_TYPE:
      g_value_set_uint(value, self->confidence_type);
      break;
    case PROP_SOURCE_ID:
      g_value_set_uint(value, self->source_id);
      break;
    case PROP_BASELINE_M:
      g_value_set_double(value, self->baseline_m);
      break;
    case PROP_FOCAL_X:
      g_value_set_double(value, self->focal_x);
      break;
    case PROP_CENTER_X:
      g_value_set_double(value, self->center_x);
      break;
    case PROP_CENTER_Y:
      g_value_set_double(value, self->center_y);
      break;
    default:
      G_OBJECT_WARN_INVALID_PROPERTY_ID(object, prop_id, pspec);
      break;
  }
}

/* Load a per-camera YAML conf file and populate any element fields that have not
 * already been set via a direct property.  Direct properties always take priority.
 *
 * Supported conf file format (one key: value pair per line, # for comments):
 *   maps_path:  /path/to/rectify_maps.bin
 *   focal_x:    368.529
 *   center_x:   480.78
 *   center_y:   302.00
 *   baseline_m: 0.119998
 */
static void nvdsvpistereo_load_conf(GstNvDsVpiStereo * self)
{
  if (!self->conf_path || !self->conf_path[0]) return;

  std::FILE * f = std::fopen(self->conf_path, "r");
  if (!f) {
    GST_ERROR_OBJECT(self, "conf-path: cannot open '%s'", self->conf_path);
    return;
  }

  char line[512];
  while (std::fgets(line, (int)sizeof(line), f)) {
    char * p = line;
    while (*p == ' ' || *p == '\t') p++;
    if (*p == '#' || *p == '\0' || *p == '\n' || *p == '\r') continue;

    char key[64], val[448];
    if (std::sscanf(p, "%63[^:]: %447[^\n]", key, val) != 2) continue;

    /* trim trailing whitespace from value */
    char * end = val + std::strlen(val) - 1;
    while (end >= val && (*end == ' ' || *end == '\n' || *end == '\r' || *end == '\t'))
      *end-- = '\0';
    if (end < val) continue; /* value was all whitespace */

    if (std::strcmp(key, "maps_path") == 0 && !self->maps_path) {
      self->maps_path = g_strdup(val);
    } else if (std::strcmp(key, "focal_x") == 0 && self->focal_x == 0.0) {
      self->focal_x = std::strtod(val, nullptr);
    } else if (std::strcmp(key, "center_x") == 0 && self->center_x == 0.0) {
      self->center_x = std::strtod(val, nullptr);
    } else if (std::strcmp(key, "center_y") == 0 && self->center_y == 0.0) {
      self->center_y = std::strtod(val, nullptr);
    } else if (std::strcmp(key, "baseline_m") == 0 && self->baseline_m == 0.0) {
      self->baseline_m = std::strtod(val, nullptr);
    }
  }
  std::fclose(f);
  GST_INFO_OBJECT(
    self,
    "conf loaded: %s  maps=%s focal_x=%.3f cx=%.3f cy=%.3f baseline=%.6f",
    self->conf_path,
    self->maps_path ? self->maps_path : "(not set)",
    self->focal_x, self->center_x, self->center_y, self->baseline_m);
}

static gboolean gst_nvdsvpistereo_start(GstBaseTransform * btrans)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(btrans);
  nvdsvpistereo_load_conf(self);
  self->frame_num = 0;
  if (cudaStreamCreate(&self->cuda_stream) != cudaSuccess) {
    GST_ERROR_OBJECT(self, "cudaStreamCreate failed");
    return FALSE;
  }
  self->transform_config_params.compute_mode = NvBufSurfTransformCompute_VIC;
  self->transform_config_params.gpu_id = self->gpu_id;
  self->transform_config_params.cuda_stream = self->cuda_stream;
  GST_INFO_OBJECT(self, "started (unique-id=%u gpu-id=%u)", self->unique_id, self->gpu_id);
  return TRUE;
}

static gboolean gst_nvdsvpistereo_stop(GstBaseTransform * btrans)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(btrans);
  if (self->vpi) {
    delete (VpiStereo *)self->vpi;
    self->vpi = NULL;
  }
  if (self->disp_buf) {
    g_free(self->disp_buf);
    self->disp_buf = NULL;
  }
  if (self->conf_buf) {
    g_free(self->conf_buf);
    self->conf_buf = NULL;
  }
  if (self->out_pool) {
    gst_buffer_pool_set_active(self->out_pool, FALSE);
    gst_object_unref(self->out_pool);
    self->out_pool = NULL;
  }
  if (self->cuda_stream) {
    cudaStreamDestroy(self->cuda_stream);
    self->cuda_stream = NULL;
  }
  return TRUE;
}

static gboolean gst_nvdsvpistereo_set_caps(
  GstBaseTransform * btrans, GstCaps * incaps, GstCaps * outcaps)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(btrans);
  if (!gst_video_info_from_caps(&self->in_info, incaps)) {
    GST_ERROR_OBJECT(self, "failed to parse input caps");
    return FALSE;
  }
  self->sbs_width = GST_VIDEO_INFO_WIDTH(&self->in_info);
  self->sbs_height = GST_VIDEO_INFO_HEIGHT(&self->in_info);
  self->mono_width = self->sbs_width / 2;
  GST_INFO_OBJECT(
    self, "input SBS %dx%d, left output %dx%d", self->sbs_width, self->sbs_height, self->mono_width,
    self->sbs_height);

  if (!self->vpi && self->maps_path && self->maps_path[0]) {
    if (self->focal_x <= 0.0 || self->baseline_m <= 0.0) {
      GST_ERROR_OBJECT(
        self, "invalid intrinsics: focal-x=%.3f baseline=%.5f (both must be > 0)", self->focal_x,
        self->baseline_m);
      return FALSE;
    }
    VpiStereo * vs = new VpiStereo();
    VpiStereoParams vparams;
    vparams.max_disparity    = (int)self->max_disparity;
    vparams.downscale_factor = (int)self->downscale_factor;
    vparams.disp_scale       = (int)self->disp_scale;
    vparams.num_passes       = (int)self->num_passes;
    vparams.window_size      = (int)self->window_size;
    vparams.confidence_type  = (int)self->confidence_type;
    if (!vs->init(self->maps_path, vparams)) {
      GST_ERROR_OBJECT(self, "VpiStereo init failed (maps=%s)", self->maps_path);
      delete vs;
      return FALSE;
    }
    if (vs->width() != self->mono_width || vs->height() != self->sbs_height) {
      GST_ERROR_OBJECT(
        self, "maps %dx%d != mono %dx%d (wrong maps-path or recalibrate)", vs->width(),
        vs->height(), self->mono_width, self->sbs_height);
      delete vs;
      return FALSE;
    }
    self->vpi = vs;
    size_t npix = (size_t)vs->width() * vs->height();
    self->disp_buf = (gint16 *)g_malloc0(npix * sizeof(gint16));
    self->conf_buf = (guint16 *)g_malloc0(npix * sizeof(guint16));
    GST_INFO_OBJECT(
      self, "VPI stereo ready (%dx%d, src=%u)", vs->width(), vs->height(), self->source_id);
  }
  if (self->out_pool) {
    gst_buffer_pool_set_active(self->out_pool, FALSE);
    gst_object_unref(self->out_pool);
    self->out_pool = NULL;
  }
  self->out_pool = gst_nvds_buffer_pool_new();
  {
    GstStructure * cfg = gst_buffer_pool_get_config(self->out_pool);
    gst_buffer_pool_config_set_params(cfg, outcaps, sizeof(NvBufSurface), 4, 8);
    gst_structure_set(
      cfg, "memtype", G_TYPE_UINT, NVBUF_MEM_DEFAULT, "gpu-id", G_TYPE_UINT, self->gpu_id,
      "batch-size", G_TYPE_UINT, 1, NULL);
    if (
      !gst_buffer_pool_set_config(self->out_pool, cfg) ||
      !gst_buffer_pool_set_active(self->out_pool, TRUE)) {
      GST_ERROR_OBJECT(self, "output buffer pool setup failed");
      return FALSE;
    }
  }
  return TRUE;
}

/* Halve the width when going sink->src, double it src->sink. Handles a fixed
 * int width and an int range (the template advertises a range). */
static void adjust_width(GstStructure * st, GstPadDirection direction)
{
  const GValue * wv = gst_structure_get_value(st, "width");
  if (!wv) return;
  if (G_VALUE_HOLDS_INT(wv)) {
    gint w = g_value_get_int(wv);
    gint nw = (direction == GST_PAD_SINK) ? w / 2 : w * 2;
    gst_structure_set(st, "width", G_TYPE_INT, nw, NULL);
  } else if (GST_VALUE_HOLDS_INT_RANGE(wv)) {
    gint mn = gst_value_get_int_range_min(wv);
    gint mx = gst_value_get_int_range_max(wv);
    if (direction == GST_PAD_SINK) {
      mn = MAX(1, mn / 2);
      mx = mx / 2;
    } else {
      mn = (mn > G_MAXINT / 2) ? G_MAXINT : mn * 2;
      mx = (mx > G_MAXINT / 2) ? G_MAXINT : mx * 2;
    }
    gst_structure_set(st, "width", GST_TYPE_INT_RANGE, mn, mx, NULL);
  }
}

static GstCaps * gst_nvdsvpistereo_transform_caps(
  GstBaseTransform * btrans, GstPadDirection direction, GstCaps * caps, GstCaps * filter)
{
  /* Copy the caps so the memory:NVMM feature is preserved, then adjust width
   * on each structure in place. Building with new_empty + append_structure
   * would drop the feature and break NVMM negotiation. */
  GstCaps * res = gst_caps_copy(caps);
  for (guint i = 0; i < gst_caps_get_size(res); i++) {
    adjust_width(gst_caps_get_structure(res, i), direction);
  }
  if (filter) {
    GstCaps * tmp = gst_caps_intersect_full(filter, res, GST_CAPS_INTERSECT_FIRST);
    gst_caps_unref(res);
    res = tmp;
  }
  return res;
}

static GstFlowReturn gst_nvdsvpistereo_prepare_output_buffer(
  GstBaseTransform * btrans, GstBuffer * inbuf, GstBuffer ** outbuf)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(btrans);
  if (!self->out_pool) {
    GST_ERROR_OBJECT(self, "output pool not ready");
    return GST_FLOW_ERROR;
  }
  GstFlowReturn fr = gst_buffer_pool_acquire_buffer(self->out_pool, outbuf, NULL);
  if (fr != GST_FLOW_OK || !*outbuf) {
    GST_ERROR_OBJECT(self, "acquire from output pool failed");
    return fr;
  }
  gst_buffer_copy_into(
    *outbuf, inbuf, (GstBufferCopyFlags)(GST_BUFFER_COPY_FLAGS | GST_BUFFER_COPY_TIMESTAMPS), 0, 0);
  return GST_FLOW_OK;
}

/* Median of the central window, in pixels (disparity is S16 Q10.5). */
static float central_median_disp(const gint16 * disp, int W, int H, int half)
{
  std::vector<float> v;
  int cy = H / 2, cx = W / 2;
  for (int y = cy - half; y < cy + half; y++)
    for (int x = cx - half; x < cx + half; x++) {
      float d = disp[(size_t)y * W + x] / 32.0f;
      if (d > 0) v.push_back(d);
    }
  if (v.empty()) return -1.0f;
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

static inline double el_now_ms()
{
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

static GstFlowReturn gst_nvdsvpistereo_transform(
  GstBaseTransform * btrans, GstBuffer * inbuf, GstBuffer * outbuf)
{
  GstNvDsVpiStereo * self = GST_NVDSVPISTEREO(btrans);
  GstFlowReturn ret = GST_FLOW_OK;
  static const bool eprof = getenv("NVDSVPISTEREO_PROFILE") != nullptr;
  double t0 = 0, t_map = 0, t_crop = 0, t_proc = 0;
  GstMapInfo in_map, out_map;

  self->frame_num++;
  if (eprof) t0 = el_now_ms();

  if (!gst_buffer_map(inbuf, &in_map, GST_MAP_READ)) return GST_FLOW_ERROR;
  if (!gst_buffer_map(outbuf, &out_map, GST_MAP_WRITE)) {
    gst_buffer_unmap(inbuf, &in_map);
    return GST_FLOW_ERROR;
  }
  if (eprof) t_map = el_now_ms();

  NvBufSurface * in_surf = (NvBufSurface *)in_map.data;
  NvBufSurface * out_surf = (NvBufSurface *)out_map.data;

  NvBufSurfTransformRect src_rect = {0, 0, (guint)self->mono_width, (guint)self->sbs_height};
  NvBufSurfTransformRect dst_rect = {0, 0, (guint)self->mono_width, (guint)self->sbs_height};
  NvBufSurfTransformParams tparams = {};
  tparams.transform_flag = NVBUFSURF_TRANSFORM_CROP_SRC | NVBUFSURF_TRANSFORM_CROP_DST;
  tparams.transform_flip = NvBufSurfTransform_None;
  tparams.transform_filter = NvBufSurfTransformInter_Default;
  tparams.src_rect = &src_rect;
  tparams.dst_rect = &dst_rect;

  NvBufSurfTransformSetSessionParams(&self->transform_config_params);
  if (NvBufSurfTransform(in_surf, out_surf, &tparams) != NvBufSurfTransformError_Success) {
    GST_ERROR_OBJECT(self, "NvBufSurfTransform (left crop) failed");
    ret = GST_FLOW_ERROR;
  }
  out_surf->numFilled = 1;
  if (eprof) t_crop = el_now_ms();

  if (ret == GST_FLOW_OK && self->vpi) {
    VpiStereo * vs = (VpiStereo *)self->vpi;
    if (vs->process(in_surf, self->disp_buf, self->conf_buf)) {
      guint64 pts = GST_BUFFER_PTS(inbuf);
      StereoDepthRegistry::instance().put(
        self->source_id, pts, (uint32_t)vs->width(), (uint32_t)vs->height(), 1.0f / 32.0f,
        (float)self->focal_x, (float)self->center_x, (float)self->center_y, (float)self->baseline_m,
        self->disp_buf, self->conf_buf);
      if ((self->frame_num % 60) == 1) {
        float med = central_median_disp(self->disp_buf, vs->width(), vs->height(), 50);
        GST_INFO_OBJECT(
          self,
          "depth f=%" G_GUINT64_FORMAT " src=%u pts=%" G_GUINT64_FORMAT
          " centralMedianDisp=%.2f px",
          self->frame_num, self->source_id, pts, med);
      }
    } else {
      GST_WARNING_OBJECT(self, "VPI depth failed on frame %" G_GUINT64_FORMAT, self->frame_num);
    }
  }
  if (eprof) t_proc = el_now_ms();

  gst_buffer_unmap(inbuf, &in_map);
  gst_buffer_unmap(outbuf, &out_map);

  if (eprof && (self->frame_num % 60) == 1) {
    fprintf(
      stderr, "[nvdsvpistereo] map=%.1f  crop=%.1f  process=%.1f  total=%.1f ms\n", t_map - t0,
      t_crop - t_map, t_proc - t_crop, el_now_ms() - t0);
  }
  return ret;
}

/* The mux src-pad probe must live in this .so so it shares the StereoDepthRegistry
 * singleton with the transform function.  Two separate RTLD_LOCAL loads produce two
 * independent registry instances; keeping the probe here collapses that to one. */

static GstPadProbeReturn mux_meta_probe_cb(
  GstPad * /*pad*/, GstPadProbeInfo * info, gpointer /*user_data*/)
{
  GstBuffer * buf = GST_PAD_PROBE_INFO_BUFFER(info);
  if (!buf) return GST_PAD_PROBE_OK;

  NvDsBatchMeta * batch_meta = gst_buffer_get_nvds_batch_meta(buf);
  if (!batch_meta) return GST_PAD_PROBE_OK;

  for (NvDsMetaList * l = batch_meta->frame_meta_list; l; l = l->next) {
    auto * fm = static_cast<NvDsFrameMeta *>(l->data);
    if (!fm) continue;

    StereoDepthEntry entry;
    if (!StereoDepthRegistry::instance().get(fm->source_id, fm->buf_pts, entry)) continue;

    NvDsVpiStereoMeta * sm = nvds_vpi_stereo_meta_new(entry.width, entry.height);
    if (!sm) continue;

    sm->source_id       = fm->source_id;
    sm->pts             = fm->buf_pts;
    sm->width           = entry.width;
    sm->height          = entry.height;
    sm->disparity_scale = entry.disparity_scale;
    sm->fx              = entry.fx;
    sm->cx              = entry.cx;
    sm->cy              = entry.cy;
    sm->baseline_m      = entry.baseline_m;

    const size_t n = static_cast<size_t>(entry.width) * entry.height;
    std::memcpy(sm->disparity, entry.disparity.data(), n * sizeof(int16_t));
    if (!entry.confidence.empty())
      std::memcpy(sm->confidence, entry.confidence.data(), n * sizeof(uint16_t));
    else if (sm->confidence)
      std::memset(sm->confidence, 0, n * sizeof(uint16_t));

    NvDsUserMeta * user_meta = nvds_acquire_user_meta_from_pool(batch_meta);
    if (!user_meta) { nvds_vpi_stereo_meta_free(sm); continue; }

    user_meta->user_meta_data         = sm;
    user_meta->base_meta.meta_type    = nvds_vpi_stereo_meta_type();
    user_meta->base_meta.copy_func    = nvds_vpi_stereo_meta_copy;
    user_meta->base_meta.release_func = nvds_vpi_stereo_meta_release;
    nvds_add_user_meta_to_frame(fm, user_meta);
  }
  return GST_PAD_PROBE_OK;
}

void nvdsvpistereo_install_mux_meta_probe(GstElement * mux)
{
  GstPad * src = gst_element_get_static_pad(mux, "src");
  if (!src) {
    g_printerr("nvdsvpistereo_install_mux_meta_probe: no src pad on mux\n");
    return;
  }
  gst_pad_add_probe(src, GST_PAD_PROBE_TYPE_BUFFER, mux_meta_probe_cb, nullptr, nullptr);
  gst_object_unref(src);
}

static gboolean nvdsvpistereo_plugin_init(GstPlugin * plugin)
{
  GST_DEBUG_CATEGORY_INIT(gst_nvdsvpistereo_debug, "nvdsvpistereo", 0, "nvdsvpistereo element");
  return gst_element_register(plugin, "nvdsvpistereo", GST_RANK_PRIMARY, GST_TYPE_NVDSVPISTEREO);
}

GST_PLUGIN_DEFINE(
  GST_VERSION_MAJOR, GST_VERSION_MINOR, nvdsgst_vpistereo, DESCRIPTION, nvdsvpistereo_plugin_init,
  VERSION, LICENSE, BINARY_PACKAGE, URL)