/* Q10C to P010 on the GPU, for libavcodec's V4L2 decoder.
 *
 * The Steam Frame's decoder (Qualcomm iris) gives 10-bit pictures only as
 * Q10C, its UBWC-compressed TP10, which the CPU cannot read. This library
 * reads a capture buffer through Vulkan on the same GPU and writes P010 into
 * host memory. The patched libavcodec (patches/ffmpeg/0005) loads it with
 * dlopen("libmanatee_q10c.so") and calls mt_q10c_api(); the app calls the
 * same to learn whether 10-bit HEVC can go to the hardware. The patch keeps
 * its own copy of these structs: change MT_Q10C_API_VERSION with them. */
#ifndef MANATEE_Q10C_H
#define MANATEE_Q10C_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MT_Q10C_API_VERSION 1

typedef struct MtQ10cFrame {
  /* In: the dequeued capture buffer (single plane) and its format. */
  int v4l2_fd;
  unsigned index;      /* buffer index, for VIDIOC_EXPBUF */
  unsigned length;     /* bytes of the buffer */
  unsigned fmt_width;  /* capture format, aligned by the driver */
  unsigned fmt_height;
  unsigned stride;     /* bytesperline */
  unsigned sizeimage;
  unsigned width;      /* visible picture */
  unsigned height;
  /* Out: P010 planes in a pooled buffer. Give the buffer back with
   * release(buffer) once the frame is done with. */
  uint8_t* data[2];
  int linesize[2];
  void* buffer;
  uint8_t* buffer_data;
  size_t buffer_size;
} MtQ10cFrame;

typedef struct MtQ10cApi {
  unsigned version;
  /* 1 when this GPU and driver can convert; the first call sets up the
   * device and checks it. 0 for good after any failure. Thread safe. */
  int (*available)(void);
  /* A converter for one decoder: keeps the imports of its buffers. NULL
   * when not available. */
  void* (*open)(void);
  /* 0 on success. On failure the converter is off for the process. */
  int (*convert)(void* session, MtQ10cFrame* frame);
  void (*release)(void* buffer);
  /* Before the decoder frees its capture buffers. */
  void (*close)(void* session);
} MtQ10cApi;

const MtQ10cApi* mt_q10c_api(void);

#ifdef __cplusplus
}
#endif

#endif
