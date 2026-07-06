/*
 * nvdsvpistereo_probe.h
 * SPDX-License-Identifier: Apache-2.0
 *
 * Public API for installing the nvstreammux src-pad depth-metadata probe.
 * Consumers can include only this header; it does not pull in cuda_runtime.h
 * or any other heavy SDK headers.
 */
#ifndef NVDSVPISTEREO_PROBE_H_
#define NVDSVPISTEREO_PROBE_H_

#include <gst/gst.h>

G_BEGIN_DECLS

/* Install a buffer probe on the nvstreammux src pad.
 * The probe runs inside the element .so, reads from the element's own
 * StereoDepthRegistry singleton, and attaches NvDsVpiStereoMeta to each
 * NvDsFrameMeta.  Call once after creating nvstreammux, before PLAYING. */
void nvdsvpistereo_install_mux_meta_probe(GstElement * mux);

G_END_DECLS

#endif /* NVDSVPISTEREO_PROBE_H_ */
