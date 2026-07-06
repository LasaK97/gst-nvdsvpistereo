# nvdsvpistereo plugin build
#
# Requirements: DeepStream 7.x, VPI 3.x, CUDA 12.x, JetPack 6.x (Jetson AGX Orin)
#
# Build:   CUDA_VER=12.6 make
# Inspect: GST_PLUGIN_PATH=$PWD gst-inspect-1.0 nvdsvpistereo
# Install: sudo make install

CUDA_VER ?= 12.6
ifeq ($(CUDA_VER),)
$(error "CUDA_VER is not set")
endif

CXX := g++

NVDS_VERSION      := 7.1
DS_ROOT           := /opt/nvidia/deepstream/deepstream-$(NVDS_VERSION)
DS_INCLUDES       := $(DS_ROOT)/sources/includes
LIB_INSTALL_DIR   ?= $(DS_ROOT)/lib/
GST_INSTALL_DIR   ?= $(DS_ROOT)/lib/gst-plugins/
HEADER_INSTALL_DIR ?= /usr/local/include/nvdsvpistereo

VPI_DIR ?= /opt/nvidia/vpi3

SRCS := nvdsvpistereo.cpp sbs_split.cpp stereo_depth_registry.cpp nvds_stereo_meta.cpp vpi_stereo.cpp
INCS := $(wildcard *.h)
LIB  := libnvdsgst_vpistereo.so
OBJS := $(SRCS:.cpp=.o)

CFLAGS += -fPIC -std=c++17 -DDS_VERSION=\"7.1.0\" \
	-I /usr/local/cuda-$(CUDA_VER)/include \
	-I $(DS_INCLUDES) \
	-I $(VPI_DIR)/include

LIBS := -shared -Wl,-no-undefined \
	-L /usr/local/cuda-$(CUDA_VER)/lib64/ -lcudart -ldl \
	-L $(LIB_INSTALL_DIR) -lnvdsgst_helper -lnvdsgst_meta -lnvds_meta -lnvdsbufferpool \
	-lnvbufsurface -lnvbufsurftransform \
	-L $(VPI_DIR)/lib/aarch64-linux-gnu -lnvvpi \
	-Wl,-rpath,$(LIB_INSTALL_DIR)

PKGS := gstreamer-1.0 gstreamer-base-1.0 gstreamer-video-1.0
CFLAGS += $(shell pkg-config --cflags $(PKGS))
LIBS   += $(shell pkg-config --libs $(PKGS))

.PHONY: all install clean

all: $(LIB)

%.o: %.cpp $(INCS) Makefile
	$(CXX) -c -o $@ $(CFLAGS) $<

$(LIB): $(OBJS)
	$(CXX) -o $@ $(OBJS) $(LIBS)

install: $(LIB)
	install -D -m 755 $(LIB) $(GST_INSTALL_DIR)/$(LIB)
	install -d $(HEADER_INSTALL_DIR)
	install -m 644 nvdsvpistereo_probe.h nvds_stereo_meta.h $(HEADER_INSTALL_DIR)

clean:
	rm -rf $(OBJS) $(LIB)
