// Feed one captured SBS frame through the element's real VpiStereo path and
// dump the disparity (float px) and confidence (float 0..1) maps for compare.
#include "vpi_stereo.h"

#include <opencv2/opencv.hpp>
#include "nvbufsurface.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <vector>

int main(int argc, char ** argv)
{
  if (argc < 5) {
    fprintf(
      stderr, "usage: %s <sbs_png> <maps.bin> <out_disp.f32> <out_conf.f32> [u v]\n", argv[0]);
    return 2;
  }
  const char * img_path = argv[1];
  const char * maps_path = argv[2];
  const char * disp_out = argv[3];
  const char * conf_out = argv[4];
  const int maxdisp = 128;

  cv::Mat sbs = cv::imread(img_path, cv::IMREAD_COLOR);
  if (sbs.empty()) {
    fprintf(stderr, "cannot read %s\n", img_path);
    return 1;
  }
  cv::Mat gray;
  cv::cvtColor(sbs, gray, cv::COLOR_BGR2GRAY);
  const int Wsbs = gray.cols, Hsbs = gray.rows;

  NvBufSurfaceCreateParams p = {};
  p.gpuId = 0;
  p.width = (uint32_t)Wsbs;
  p.height = (uint32_t)Hsbs;
  p.size = 0;
  p.isContiguous = true;
  p.colorFormat = NVBUF_COLOR_FORMAT_NV12;
  p.layout = NVBUF_LAYOUT_PITCH;
  p.memType = NVBUF_MEM_DEFAULT;

  NvBufSurface * surf = NULL;
  if (NvBufSurfaceCreate(&surf, 1, &p) != 0 || !surf) {
    fprintf(stderr, "NvBufSurfaceCreate failed\n");
    return 1;
  }
  surf->numFilled = 1;

  if (NvBufSurfaceMap(surf, 0, -1, NVBUF_MAP_READ_WRITE) != 0) {
    fprintf(stderr, "NvBufSurfaceMap failed\n");
    return 1;
  }
  NvBufSurfaceSyncForCpu(surf, 0, -1);
  NvBufSurfaceParams & sp = surf->surfaceList[0];
  uint8_t * yp = (uint8_t *)sp.mappedAddr.addr[0];
  uint32_t ypitch = sp.planeParams.pitch[0];
  for (int r = 0; r < Hsbs; r++) memcpy(yp + (size_t)r * ypitch, gray.ptr(r), Wsbs);
  uint8_t * uvp = (uint8_t *)sp.mappedAddr.addr[1];
  uint32_t uvpitch = sp.planeParams.pitch[1];
  for (int r = 0; r < Hsbs / 2; r++) memset(uvp + (size_t)r * uvpitch, 128, Wsbs);
  NvBufSurfaceSyncForDevice(surf, 0, -1);
  NvBufSurfaceUnMap(surf, 0, -1);

  VpiStereo vs;
  if (!vs.init(maps_path, maxdisp)) {
    fprintf(stderr, "VpiStereo init failed\n");
    return 1;
  }
  const int W = vs.width(), H = vs.height();
  std::vector<int16_t> disp(W * H);
  std::vector<uint16_t> conf(W * H);
  if (!vs.process(surf, disp.data(), conf.data())) {
    fprintf(stderr, "VpiStereo process failed\n");
    return 1;
  }

  std::vector<float> fdisp(W * H), fconf(W * H);
  for (size_t i = 0; i < disp.size(); i++) {
    fdisp[i] = disp[i] / 32.0f;
    fconf[i] = conf[i] / 65535.0f;
  }
  std::ofstream(disp_out, std::ios::binary)
    .write((const char *)fdisp.data(), (std::streamsize)fdisp.size() * sizeof(float));
  std::ofstream(conf_out, std::ios::binary)
    .write((const char *)fconf.data(), (std::streamsize)fconf.size() * sizeof(float));

  if (argc >= 7) {
    int u = atoi(argv[5]), v = atoi(argv[6]), half = 7;
    std::vector<float> w;
    for (int y = std::max(0, v - half); y < std::min(H, v + half); y++)
      for (int x = std::max(0, u - half); x < std::min(W, u + half); x++) {
        float d = fdisp[(size_t)y * W + x];
        if (d > 0) w.push_back(d);
      }
    float med = -1.0f;
    if (!w.empty()) {
      std::sort(w.begin(), w.end());
      med = w[w.size() / 2];
    }
    fprintf(stderr, "smoke: disp@(%d,%d) window-median = %.2f px (n=%zu)\n", u, v, med, w.size());
  }

  if (const char * be = getenv("BENCH")) {
    int N = atoi(be);
    if (N <= 0) N = 100;
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
    for (int i = 0; i < N; i++) vs.process(surf, disp.data(), conf.data());
    clock_gettime(CLOCK_MONOTONIC, &t1);
    double ms = ((t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6) / N;
    fprintf(
      stderr, "bench: %.2f ms/frame -> %.1f fps ceiling (VpiStereo::process only, N=%d)\n", ms,
      1000.0 / ms, N);
  }

  NvBufSurfaceDestroy(surf);
  fprintf(stderr, "wrote %s + %s (%dx%d)\n", disp_out, conf_out, W, H);
  return 0;
}