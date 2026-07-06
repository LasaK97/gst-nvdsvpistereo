/*
 * vpi_stereo.cpp
 * SPDX-License-Identifier: Apache-2.0
 *
 * Implementation of the VpiStereo PIMPL class.
 * Loads binary rectification maps, builds VPI warp payloads for both eyes,
 * and runs the full rectify + stereo-disparity pipeline each frame.
 */
#include "vpi_stereo.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <vector>

#include "nvbufsurface.h"

#include <vpi/Image.h>
#include <vpi/Status.h>
#include <vpi/Stream.h>
#include <vpi/WarpMap.h>
#include <vpi/algo/ConvertImageFormat.h>
#include <vpi/algo/Remap.h>
#include <vpi/algo/StereoDisparity.h>

#define VLOG(...) fprintf(stderr, "[vpi_stereo] " __VA_ARGS__)

#define VCHK(call)                                                           \
  do {                                                                       \
    VPIStatus s_ = (call);                                                   \
    if (s_ != VPI_SUCCESS) {                                                 \
      char b_[256];                                                          \
      vpiGetLastStatusMessage(b_, sizeof(b_));                               \
      VLOG("%s:%d %s (%s)\n", __FILE__, __LINE__, vpiStatusGetName(s_), b_); \
      return false;                                                          \
    }                                                                        \
  } while (0)

static inline double now_ms()
{
  struct timespec t;
  clock_gettime(CLOCK_MONOTONIC, &t);
  return t.tv_sec * 1000.0 + t.tv_nsec / 1e6;
}

struct VpiStereo::Impl
{
  int W = 0, H = 0;   /* full (rectified) dims */
  int dW = 0, dH = 0; /* downscaled disparity dims */
  int ds = 2;
  int disp_scale = 1;
  uint64_t backends = VPI_BACKEND_OFA | VPI_BACKEND_PVA | VPI_BACKEND_VIC;

  VPIStream stream = NULL;
  VPIPayload remapL = NULL, remapR = NULL, stereo = NULL;

  VPIImage full = NULL;
  VPIImage rectL = NULL, rectR = NULL;
  VPIImage slL = NULL, slR = NULL;
  VPIImage disp = NULL, conf = NULL; /* at downscaled dims */

  VPIWarpMap wmL{}, wmR{};
  bool wmL_alloc = false, wmR_alloc = false;

  VPIConvertImageFormatParams conv{};
  VPIStereoDisparityEstimatorParams sparams{};
};

VpiStereo::VpiStereo() : p_(new Impl)
{
}

VpiStereo::~VpiStereo()
{
  Impl & m = *p_;
  if (m.full) vpiImageDestroy(m.full);
  if (m.rectL) vpiImageDestroy(m.rectL);
  if (m.rectR) vpiImageDestroy(m.rectR);
  if (m.slL) vpiImageDestroy(m.slL);
  if (m.slR) vpiImageDestroy(m.slR);
  if (m.disp) vpiImageDestroy(m.disp);
  if (m.conf) vpiImageDestroy(m.conf);
  if (m.remapL) vpiPayloadDestroy(m.remapL);
  if (m.remapR) vpiPayloadDestroy(m.remapR);
  if (m.stereo) vpiPayloadDestroy(m.stereo);
  if (m.wmL_alloc) vpiWarpMapFreeData(&m.wmL);
  if (m.wmR_alloc) vpiWarpMapFreeData(&m.wmR);
  if (m.stream) vpiStreamDestroy(m.stream);
  delete p_;
}

int VpiStereo::width() const
{
  return p_->W;
}
int VpiStereo::height() const
{
  return p_->H;
}

static bool build_warp_map(
  VPIWarpMap * wm, const float * mapx, const float * mapy, int W, int H, float xoff)
{
  memset(wm, 0, sizeof(*wm));
  wm->grid.numHorizRegions = 1;
  wm->grid.numVertRegions = 1;
  wm->grid.regionWidth[0] = (int16_t)W;
  wm->grid.regionHeight[0] = (int16_t)H;
  wm->grid.horizInterval[0] = 1;
  wm->grid.vertInterval[0] = 1;
  if (vpiWarpMapAllocData(wm) != VPI_SUCCESS) return false;
  for (int j = 0; j < wm->numVertPoints; j++) {
    VPIKeypointF32 * row =
      (VPIKeypointF32 *)((uint8_t *)wm->keypoints + (size_t)j * wm->pitchBytes);
    int sy = (j < H) ? j : H - 1;
    for (int i = 0; i < wm->numHorizPoints; i++) {
      int sx = (i < W) ? i : W - 1;
      row[i].x = mapx[(size_t)sy * W + sx] + xoff;
      row[i].y = mapy[(size_t)sy * W + sx];
    }
  }
  return true;
}

bool VpiStereo::init(const std::string & maps_path, const VpiStereoParams & params)
{
  Impl & m = *p_;

  std::ifstream mf(maps_path, std::ios::binary);
  if (!mf) {
    VLOG("cannot open maps %s\n", maps_path.c_str());
    return false;
  }
  int32_t W = 0, H = 0;
  mf.read((char *)&W, 4);
  mf.read((char *)&H, 4);
  if (W <= 0 || H <= 0) {
    VLOG("bad maps header %dx%d\n", W, H);
    return false;
  }
  size_t n = (size_t)W * H;
  std::vector<float> mapLx(n), mapLy(n), mapRx(n), mapRy(n);
  mf.read((char *)mapLx.data(), n * 4);
  mf.read((char *)mapLy.data(), n * 4);
  mf.read((char *)mapRx.data(), n * 4);
  mf.read((char *)mapRy.data(), n * 4);
  if (!mf) {
    VLOG("maps file truncated\n");
    return false;
  }
  m.W = W;
  m.H = H;
  m.ds = params.downscale_factor;
  m.disp_scale = params.disp_scale;
  m.dW = W / m.ds;
  m.dH = H / m.ds;

  VCHK(vpiStreamCreate(0, &m.stream));

  if (!build_warp_map(&m.wmL, mapLx.data(), mapLy.data(), W, H, 0.0f)) return false;
  m.wmL_alloc = true;
  if (!build_warp_map(&m.wmR, mapRx.data(), mapRy.data(), W, H, (float)W)) return false;
  m.wmR_alloc = true;
  VCHK(vpiCreateRemap(VPI_BACKEND_CUDA, &m.wmL, &m.remapL));
  VCHK(vpiCreateRemap(VPI_BACKEND_CUDA, &m.wmR, &m.remapR));

  const VPIImageFormat slFmt = VPI_IMAGE_FORMAT_Y8_ER_BL;
  VPIStereoDisparityEstimatorCreationParams cp;
  VCHK(vpiInitStereoDisparityEstimatorCreationParams(&cp));
  cp.maxDisparity = params.max_disparity;
  cp.downscaleFactor = m.ds;
  VCHK(vpiCreateStereoDisparityEstimator(m.backends, W, H, slFmt, &cp, &m.stereo));

  VCHK(vpiImageCreate(2 * W, H, VPI_IMAGE_FORMAT_Y8_ER, 0, &m.full));
  VCHK(vpiImageCreate(W, H, VPI_IMAGE_FORMAT_Y8_ER, 0, &m.rectL));
  VCHK(vpiImageCreate(W, H, VPI_IMAGE_FORMAT_Y8_ER, 0, &m.rectR));
  VCHK(vpiImageCreate(W, H, slFmt, 0, &m.slL));
  VCHK(vpiImageCreate(W, H, slFmt, 0, &m.slR));
  VCHK(vpiImageCreate(m.dW, m.dH, VPI_IMAGE_FORMAT_S16, 0, &m.disp));
  VCHK(vpiImageCreate(m.dW, m.dH, VPI_IMAGE_FORMAT_U16, 0, &m.conf));

  VCHK(vpiInitConvertImageFormatParams(&m.conv));
  VCHK(vpiInitStereoDisparityEstimatorParams(&m.sparams));
  m.sparams.windowSize = params.window_size;
  m.sparams.confidenceType =
    (params.confidence_type == 1) ? VPI_STEREO_CONFIDENCE_EXHAUSTIVE
                                  : VPI_STEREO_CONFIDENCE_INFERENCE;
  m.sparams.numPasses = params.num_passes;

  VLOG(
    "init ok: mono %dx%d, sbs %dx%d, disp %dx%d (ds=%d), maxDisp %d, "
    "winSize=%d, numPasses=%d, confType=%d, dispScale=%d\n",
    W, H, 2 * W, H, m.dW, m.dH, m.ds, params.max_disparity,
    params.window_size, params.num_passes, params.confidence_type, params.disp_scale);
  return true;
}

/* upscale (replicate) the downscaled disparity to full res, scaling values to full-res px */
static bool upscale_disp_s16(
  VPIImage img, int16_t * out, int dW, int dH, int fullW, int ds, int valScale)
{
  VPIImageData d;
  memset(&d, 0, sizeof(d));
  VPIStatus s = vpiImageLockData(img, VPI_LOCK_READ, VPI_IMAGE_BUFFER_HOST_PITCH_LINEAR, &d);
  if (s != VPI_SUCCESS) {
    char b[256];
    vpiGetLastStatusMessage(b, sizeof(b));
    VLOG("disp lock: %s (%s)\n", vpiStatusGetName(s), b);
    return false;
  }
  const VPIImagePlanePitchLinear & pl = d.buffer.pitch.planes[0];
  for (int y = 0; y < dH; y++) {
    const int16_t * srow = (const int16_t *)((const uint8_t *)pl.data + (size_t)y * pl.pitchBytes);
    int16_t * drow0 = out + (size_t)(y * ds) * fullW;
    for (int x = 0; x < dW; x++) {
      int16_t v = (int16_t)(srow[x] * valScale);
      int16_t * o = drow0 + (size_t)x * ds;
      for (int ox = 0; ox < ds; ox++) o[ox] = v;
    }
    for (int oy = 1; oy < ds; oy++)
      memcpy(out + (size_t)(y * ds + oy) * fullW, drow0, (size_t)fullW * sizeof(int16_t));
  }
  vpiImageUnlock(img);
  return true;
}

static bool upscale_conf_u16(VPIImage img, uint16_t * out, int dW, int dH, int fullW, int ds)
{
  VPIImageData d;
  memset(&d, 0, sizeof(d));
  VPIStatus s = vpiImageLockData(img, VPI_LOCK_READ, VPI_IMAGE_BUFFER_HOST_PITCH_LINEAR, &d);
  if (s != VPI_SUCCESS) {
    char b[256];
    vpiGetLastStatusMessage(b, sizeof(b));
    VLOG("conf lock: %s (%s)\n", vpiStatusGetName(s), b);
    return false;
  }
  const VPIImagePlanePitchLinear & pl = d.buffer.pitch.planes[0];
  for (int y = 0; y < dH; y++) {
    const uint16_t * srow =
      (const uint16_t *)((const uint8_t *)pl.data + (size_t)y * pl.pitchBytes);
    uint16_t * drow0 = out + (size_t)(y * ds) * fullW;
    for (int x = 0; x < dW; x++) {
      uint16_t v = srow[x];
      uint16_t * o = drow0 + (size_t)x * ds;
      for (int ox = 0; ox < ds; ox++) o[ox] = v;
    }
    for (int oy = 1; oy < ds; oy++)
      memcpy(out + (size_t)(y * ds + oy) * fullW, drow0, (size_t)fullW * sizeof(uint16_t));
  }
  vpiImageUnlock(img);
  return true;
}

bool VpiStereo::process(NvBufSurface * sbs, int16_t * disparity_out, uint16_t * confidence_out)
{
  Impl & m = *p_;
  if (!m.stream) {
    VLOG("process before init\n");
    return false;
  }
  static const bool prof = getenv("VPISTEREO_PROFILE") != nullptr;
  double tA = 0, tB = 0, tC = 0, tD = 0;
  if (prof) tA = now_ms();

  if (NvBufSurfaceMapEglImage(sbs, 0) != 0) {
    VLOG("NvBufSurfaceMapEglImage failed\n");
    return false;
  }
  VPIImageData wd;
  memset(&wd, 0, sizeof(wd));
  wd.bufferType = VPI_IMAGE_BUFFER_EGLIMAGE;
  wd.buffer.egl = (EGLImageKHR)sbs->surfaceList[0].mappedAddr.eglImage;
  VPIImage vsbs = NULL;
  VPIStatus s = vpiImageCreateWrapper(&wd, NULL, VPI_BACKEND_CUDA | VPI_BACKEND_VIC, &vsbs);
  if (s != VPI_SUCCESS) {
    char b[256];
    vpiGetLastStatusMessage(b, sizeof(b));
    VLOG("wrap EGLImage failed: %s (%s)\n", vpiStatusGetName(s), b);
    NvBufSurfaceUnMapEglImage(sbs, 0);
    return false;
  }
  if (prof) tB = now_ms();
  double tlast = tB;

  bool ok = false;

#define STEP(label, call)                                                       \
  do {                                                                          \
    VPIStatus st_ = (call);                                                     \
    if (st_ != VPI_SUCCESS) {                                                   \
      char bb_[256];                                                            \
      vpiGetLastStatusMessage(bb_, sizeof(bb_));                                \
      VLOG("step '%s' failed: %s (%s)\n", (label), vpiStatusGetName(st_), bb_); \
      goto done;                                                                \
    }                                                                           \
    if (prof) {                                                                 \
      vpiStreamSync(m.stream);                                                  \
      double tn_ = now_ms();                                                    \
      fprintf(stderr, "      %-22s %5.1f ms\n", (label), tn_ - tlast);          \
      tlast = tn_;                                                              \
    }                                                                           \
  } while (0)

  STEP(
    "nv12->luma(VIC)",
    vpiSubmitConvertImageFormat(m.stream, VPI_BACKEND_VIC, vsbs, m.full, &m.conv));
  STEP(
    "remapL(CUDA)", vpiSubmitRemap(
                      m.stream, VPI_BACKEND_CUDA, m.remapL, m.full, m.rectL, VPI_INTERP_LINEAR,
                      VPI_BORDER_ZERO, 0));
  STEP(
    "remapR(CUDA)", vpiSubmitRemap(
                      m.stream, VPI_BACKEND_CUDA, m.remapR, m.full, m.rectR, VPI_INTERP_LINEAR,
                      VPI_BORDER_ZERO, 0));
  STEP(
    "rectL->slL(VIC)",
    vpiSubmitConvertImageFormat(m.stream, VPI_BACKEND_VIC, m.rectL, m.slL, &m.conv));
  STEP(
    "rectR->slR(VIC)",
    vpiSubmitConvertImageFormat(m.stream, VPI_BACKEND_VIC, m.rectR, m.slR, &m.conv));
  STEP(
    "stereo(OFA|PVA|VIC)",
    vpiSubmitStereoDisparityEstimator(
      m.stream, m.backends, m.stereo, m.slL, m.slR, m.disp, m.conf, &m.sparams));
  STEP("sync", vpiStreamSync(m.stream));
#undef STEP
  if (prof) tC = now_ms();

  if (!upscale_disp_s16(m.disp, disparity_out, m.dW, m.dH, m.W, m.ds, m.disp_scale)) goto done;
  if (confidence_out && !upscale_conf_u16(m.conf, confidence_out, m.dW, m.dH, m.W, m.ds)) goto done;
  ok = true;

done:
  if (prof) tD = now_ms();
  vpiImageDestroy(vsbs);
  NvBufSurfaceUnMapEglImage(sbs, 0);
  if (prof)
    fprintf(
      stderr, "[vpi_stereo] wrap=%.1f  compute+sync=%.1f  copy=%.1f  total=%.1f ms\n", tB - tA,
      tC - tB, tD - tC, now_ms() - tA);
  return ok;
}