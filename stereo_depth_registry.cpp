/*
 * stereo_depth_registry.cpp
 * SPDX-License-Identifier: Apache-2.0
 */
#include "stereo_depth_registry.h"

StereoDepthRegistry & StereoDepthRegistry::instance()
{
  static StereoDepthRegistry r;
  return r;
}

void StereoDepthRegistry::put(
  uint32_t source_id, uint64_t pts, uint32_t w, uint32_t h, float scale, float fx, float cx,
  float cy, float baseline_m, const int16_t * disparity, const uint16_t * confidence)
{
  std::lock_guard<std::mutex> lk(mtx_);
  auto & ring = rings_[source_id];
  if ((int)ring.size() < kRing) ring.resize(kRing);
  int & idx = next_[source_id];
  StereoDepthEntry & e = ring[idx];
  idx = (idx + 1) % kRing;

  size_t n = (size_t)w * h;
  e.pts = pts;
  e.valid = true;
  e.width = w;
  e.height = h;
  e.disparity_scale = scale;
  e.fx = fx;
  e.cx = cx;
  e.cy = cy;
  e.baseline_m = baseline_m;
  e.disparity.assign(disparity, disparity + n);
  if (confidence)
    e.confidence.assign(confidence, confidence + n);
  else
    e.confidence.clear();
}

bool StereoDepthRegistry::get(uint32_t source_id, uint64_t pts, StereoDepthEntry & out) const
{
  std::lock_guard<std::mutex> lk(mtx_);
  auto it = rings_.find(source_id);
  if (it == rings_.end()) return false;
  for (const auto & e : it->second)
    if (e.valid && e.pts == pts) {
      out = e;
      return true;
    }
  return false;
}