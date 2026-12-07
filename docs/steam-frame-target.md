# Steam Frame as a native target

What the Steam Frame offers a native Linux ARM64 OpenXR app, as far as public sources show in December 2026. Each item is marked:

- **Tested**: seen on a Steam Frame (December 2026, SteamOS with SteamVR/OpenXR 2.19.3). See `steam-frame-deploy.md`.
- **Confirmed**: stated by Valve, or listed in the Khronos OpenXR runtime inventory.
- **Reported**: from press or third parties, not from Valve.
- **Unknown**: no source found.

## Platform

| Item | Status | Notes |
|---|---|---|
| SoC and OS | Confirmed | Snapdragon 8 Gen 3 (Arm64), SteamOS (Arch based). [Valve compatibility page][compat] |
| Native Linux ARM64 apps | Confirmed | Valve suggests "either targeting Android 10 or Linux Arm64" for custom engines and deploying Linux ARM64 builds with the SteamOS Devkit Client. [Valve custom engines][custom] |
| OpenXR | Confirmed | Valve recommends OpenXR. The runtime is SteamVR. [Valve custom engines][custom] |
| Native graphics API | Confirmed | Valve calls Vulkan "Steam Frame's native graphics API". [Valve compatibility page][compat] |
| OpenGL on device | Tested | GL 4.6 core and GLES 3.2 from Mesa 26.3, renderer `zink Vulkan 1.4(Turnip Adreno (TM) 750)`. |

## OpenXR runtime (SteamVR on Steam Frame)

From the [Khronos runtime extension matrix][matrix], column "SteamVR (Steam Frame)":

| Extension | Steam Frame | SteamVR Linux x64 |
|---|---|---|
| `XR_KHR_opengl_enable` | yes | yes |
| `XR_KHR_opengl_es_enable` | yes | yes |
| `XR_MNDX_egl_enable` | yes | yes |
| `XR_KHR_vulkan_enable2` | yes | yes |
| `XR_KHR_composition_layer_cylinder` | **no** (tested: listed, and works) | no |
| `XR_KHR_composition_layer_equirect2` | no | no |
| `XR_KHR_composition_layer_depth` | yes | yes |
| `XR_EXT_hand_tracking` | yes | yes |
| `XR_EXT_hand_interaction` | yes | yes |
| `XR_EXT_dpad_binding` | yes | yes |
| `XR_FB_display_refresh_rate` | yes | yes |
| `XR_FB_foveation` (+ configuration, vulkan) | yes | no |
| `XR_FB_passthrough` | no | no |
| Blend mode `ALPHA_BLEND` | yes | no |

Notes:

- **GL is accepted (tested).** An EGL context binds through `XrGraphicsBindingEGLMNDX`, GL (runtime wants 4.3 to 4.6) or GLES. The context runs on Zink.
- **Cylinder layers (tested).** The device runtime lists `XR_KHR_composition_layer_cylinder` although the inventory says no, and a curved screen shows as a cylinder layer. matinee still draws a mesh in the projection layer when a runtime lacks it.
- **Passthrough** comes through the `ALPHA_BLEND` environment blend mode, not `XR_FB_passthrough` (tested: two blend modes offered, alpha blend among them, and the room shows). SteamOS 0.5.8 beta notes describe alpha blend for streamed OpenXR apps, and the matrix lists it for the device runtime. A later beta adds chroma key passthrough. The built-in cameras give monochrome passthrough. [vr.org on 0.5.8][passthrough]
- Desktop SteamVR 2.19.6 on Linux x64 lists `XR_KHR_composition_layer_cylinder`, `XR_EXT_hand_interaction` and `XR_VALVE_frame_controller_interaction` when asked directly, although the inventory says no cylinder layers for Linux x64. The inventory may be out of date for the Frame too. matinee checks at run time and uses cylinder layers when listed.
- **Hand tracking**: `XR_EXT_hand_tracking` and `XR_EXT_hand_interaction` are listed. `XR_EXT_hand_interaction` gives a pinch pose and pinch value, which matinee uses for the pinch ray.

## Controller

- Interaction profile: `/interaction_profiles/valve/frame_controller_valve`, enabled by `XR_VALVE_frame_controller_interaction`. (Confirmed, [Valve input page][input]. Tested: the runtime lists the extension and binds this profile on both hands; the per-button bindings are not yet checked.)
- Right hand: `a`, `b`, `menu`, `system`, `bumper`, `squeeze` (click, value), `trigger` (click, value), `thumbstick` (click, x, y), `grip/pose`, `aim/pose`, `output/haptic`.
- Left hand: `dpad_up/down/left/right` (click), `view`, `system`, `bumper`, `squeeze`, `trigger`, `thumbstick`, `grip/pose`, `aim/pose`, `output/haptic`.
- The page also lists `x` and `y` under the right hand, and SteamVR's `frame_controller_profile.json` has them too (A bottom, B right, X left, Y top). matinee binds `y`; if the runtime refuses it, matinee suggests the profile again without it.
- Without a Frame binding, SteamVR falls back to a generic controller binding, then Oculus Touch, and remaps it. matinee suggests bindings for Frame, Index, Touch and the KHR simple controller.
- The extension is not in the Khronos matrix, so matinee enables it only when the runtime lists it.

## Hardware video decode

| Item | Status | Notes |
|---|---|---|
| Decoder hardware | Reported | Qualcomm video block, exposed on the SteamOS host as a V4L2 memory-to-memory node `/dev/video-dec0` (Iris driver). HEVC Main and Main10 decode in hardware worked in a modified container. [mixed-news][decode] |
| Android apps (Lepton) | Reported | The stock Lepton container does not pass the decoder through. Valve tracks the work item. [mixed-news][decode] |
| Native Linux apps | Tested | The `video` group can open `/dev/video-dec0` (`iris_driver`). It takes H.264, HEVC and VP9. 8-bit HEVC and H.264 play in hardware in matinee (patched libavcodec, `v4l2m2m-copy`) at 16 to 18% of a core. Details in `steam-frame-deploy.md`. |
| 10-bit output | Tested: Q10C only, read on the GPU | For a 10-bit stream the decoder lists only Q10C (UBWC-compressed TP10); NV12 is accepted but gets clipped 10-bit values, and there is no P010 on this kernel (SteamOS 0.5.9). GL through Zink cannot import Q10C, but Turnip's Vulkan reads it through TP10 texture descriptors (the FramePlayerX method). matinee converts each picture to P010 that way: HEVC Main10 plays in hardware at about 19% of a core at 4K and 16% at 1080p (software: 199% and 65%), bit-exact against software decoding. Decoded pictures are padded (1920x1088 for 1080p); the patched libavcodec crops them to the driver's compose rectangle. [SteamOS#2946][p010] tracks P010 output; mainline Linux 7.2 Iris has it. |
| Vulkan Video | Tested: no | Turnip does not offer `VK_KHR_video_decode_queue`. |
| VA-API | Unknown | Not expected on Qualcomm. |
| AV1 | Tested: no hardware | The decoder node lists no AV1. Software (dav1d) plays 1080p 10-bit at 40% of one core. |

## What this means for matinee

GL plus libmpv is not ruled out:

1. The runtime takes an EGL GL/GLES context (`XR_MNDX_egl_enable`), so the libmpv OpenGL render API can draw straight into OpenXR swapchain images.
2. Hardware decode goes through V4L2 M2M: FFmpeg's `hevc_v4l2m2m` and friends, selected in mpv with `hwdec=v4l2m2m-copy` (tested: works for 8-bit with the patched libavcodec, and for HEVC Main10 with the Q10C converter, `video/q10c/`). Capture buffers export as dmabufs, and Zink imports dmabufs, but mpv's zero-copy DRM path is for stateless decoders, so the copy path is what runs.
3. If GL turns out too slow or broken on Zink, the fallback is a Vulkan renderer with libplacebo, or GL rendering into images shared with a Vulkan swapchain. The code keeps the graphics binding (`src/platform/xr/graphics_binding.h`) and the video backend (`src/video/video_backend.h`) behind small interfaces so either can change without touching the screen, UI or input code.

Things to test first on a device:

- `xrGetOpenGLESGraphicsRequirementsKHR` / EGL binding succeeds and the GL version reported (tested: yes, GL and GLES).
- mpv with `hwdec=v4l2m2m-copy` on a 4K HEVC Main10 file (tested: wrong picture with stock FFmpeg, as the decoder has no usable plain 10-bit output; right with the patched libavcodec and the Q10C converter).
- mpv with `hwdec=drm` (tested: the bundled mpv says `Unsupported hwdec: drm`, and `drm-copy` the same; its DRM path is for stateless decoders, and Iris is stateful).
- Whether `XR_VALVE_frame_controller_interaction` is listed by the device runtime (tested: yes).
- Refresh rates offered by `XR_FB_display_refresh_rate` (tested: one rate at a time, 120 or 72 Hz).

## Sources

- [Valve: Steam Frame compatibility][compat]
- [Valve: custom engines][custom]
- [Valve: Steam Frame input][input]
- [Khronos OpenXR runtime extension matrix][matrix]
- [mixed-news: Lepton hardware video decode work item][decode]
- [vr.org: SteamOS 0.5.8 beta, alpha blend passthrough][passthrough]
- [SteamOS issue 2946: P010 output from the video decoder][p010]
- [FramePlayerX: Q10C through TP10 descriptors](https://github.com/remotesojourner/frameplayerx)
- [The Register: Arch Linux ARM64 for Steam Frame](https://theregister.com/os-platforms/2026/07/21/valves-steam-frame-pushes-arch-linux-toward-official-arm64-support/5275459)

[compat]: https://partner.steamgames.com/doc/steamhardware/steamframe/compatibility
[custom]: https://partner.steamgames.com/doc/steamhardware/steamframe/engines/custom
[input]: https://partner.steamgames.com/doc/steamhardware/steamframe/input
[matrix]: https://github.khronos.org/OpenXR-Inventory/runtime_extension_support.html
[decode]: https://mixed-news.com/en/valve-steam-frame-lepton-hardware-video-decoder-work-item/
[passthrough]: https://vr.org/articles/steam-frame-steamos-0-5-8-beta-passthrough-pc-vr-openxr-alpha-blend-x-plane-12-2026
[p010]: https://github.com/ValveSoftware/SteamOS/issues/2946
