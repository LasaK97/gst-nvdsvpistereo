/*
 * stereo_depth_registry.h
 * SPDX-License-Identifier: Apache-2.0
 *
 * Process-wide bridge that carries per-frame depth across the nvstreammux
 * boundary.  nvdsvpistereo (pre-mux) writes results; the nvstreammux src-pad
 * probe (post-mux) reads by (source_id, buf_pts) and attaches NvDsUserMeta.
 * Thread-safe; one fixed ring of slots per source avoids steady-state allocation.
 */
#ifndef STEREO_DEPTH_REGISTRY_H
#define STEREO_DEPTH_REGISTRY_H

#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <vector>

struct StereoDepthEntry
{
  uint64_t pts = 0;
  bool valid = false;
  uint32_t width = 0, height = 0;
  float disparity_scale = 1.0f / 32.0f;
  float fx = 0, cx = 0, cy = 0, baseline_m = 0;
  std::vector<int16_t> disparity;
  std::vector<uint16_t> confidence;
};

class StereoDepthRegistry
{
public:
  static StereoDepthRegistry &instance();
  /* Copy depth into the next ring slot for source_id. */
  void put(
    uint32_t source_id, uint64_t pts, uint32_t w, uint32_t h, float scale, float fx, float cx,
    float cy, float baseline_m, const int16_t * disparity, const uint16_t * confidence);

  /* Find the slot matching (source_id, pts); copy it out. True if found. */
  bool get(uint32_t source_id, uint64_t pts, StereoDepthEntry & out) const;

private:
  StereoDepthRegistry() = default;
  static constexpr int kRing = 8;
  mutable std::mutex mtx_;
  std::unordered_map<uint32_t, std::vector<StereoDepthEntry>> rings_;
  std::unordered_map<uint32_t, int> next_;
};

#endif /* STEREO_DEPTH_REGISTRY_H */