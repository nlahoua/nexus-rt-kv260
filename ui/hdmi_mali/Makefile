# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
CC ?= gcc
MALI_INC := $(HOME)/mali-test/usr/include/mali
CFLAGS := -O2 -Wall -Wextra -std=c11 -D_POSIX_C_SOURCE=200809L -mcpu=cortex-a53 -I$(MALI_INC) -I$(MALI_INC)/GBM $(shell pkg-config --cflags libdrm)
LDFLAGS := -L$(HOME)/mali-test/lib -Wl,-rpath,$(HOME)/mali-test/lib
LDLIBS := -l:libEGL.so.1 -l:libGLESv2.so.2 -l:libgbm.so.1 $(shell pkg-config --libs libdrm) -lm -lpthread -lrt

SRC := nexus_hdmi_main.c nexus_3d_twin.c drm_kms.c egl_ctx.c dash_gfx.c dash_png.c
TARGET := nexus_hdmi_viz

all: $(TARGET)

$(TARGET): $(SRC)
	$(CC) $(CFLAGS) $(LDFLAGS) $(SRC) -o $(TARGET) $(LDLIBS)

clean:
	rm -f $(TARGET)
