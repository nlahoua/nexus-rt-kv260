# Third-Party Notices

`NEXUS-RT` itself is licensed under the **PolyForm Noncommercial License 1.0.0** (`PolyForm-Noncommercial-1.0.0`; see [`LICENSE`](LICENSE) and [`NOTICE`](NOTICE), 0 GPL components). The following unmodified or minimally configured open-source MIT components are vendored:

1. **ThrowTheSwitch Unity `v2.6.1`** (`third_party/unity/`) — MIT License.
2. **FreeRTOS Kernel `V10.6.1`** (`firmware/freertos/`) — MIT License.
   - Added clean-room `FreeRTOSConfig.h` and `port_r5_nexus.c` hooking `traceTASK_SWITCHED_OUT`, `traceTASK_SWITCHED_IN`, and `vApplicationIdleHook` to the `200 MHz` AXI-Lite FPGA Hardware Profiler (`0x8000_0000`).
3. **Three.js** (`web/static/vendor/three.min.js`) — MIT License (bundled offline for zero-CDN operation on isolated lab networks).
4. **Author-authored Linux DRM/KMS/GBM/EGL & font atlas helpers** (`ui/hdmi_mali/drm_kms.*`, `egl_ctx.*`, `dash_gfx.*`, `dash_png.*`, `dash_font_atlas.h`) — distributed under this repository's `PolyForm-Noncommercial-1.0.0` license.
