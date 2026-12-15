// One picture from the middle of a video file, for the Files page. Opens the
// file with libavformat, seeks to the keyframe at or before the middle,
// decodes that one picture in software and scales it down. Blocking: runs
// on a worker thread (video/still_cache.h).
#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <vector>

#include "video/video_layout.h"

namespace mt {

struct VideoStill {
  int width = 0, height = 0;
  std::vector<uint8_t> rgb;  // sRGB, top row first, no padding
  // What opening the file told, also set when no picture came out.
  double duration = 0;                  // seconds, 0 if unknown
  int videoWidth = 0, videoHeight = 0;  // the whole frame, as it is turned
};

// Where in a video of `duration` seconds the still comes from: the middle,
// or the start when the duration is not known.
double stillTime(double duration);

// The part of a w x h frame the still shows (from the top left) and the
// still's size: one eye's picture at the shape it should look, within
// maxW x maxH and never larger than the video. `sar` is the shape of one
// pixel (width over height).
struct StillShape {
  PixelRect crop;
  int width = 0, height = 0;
};
StillShape stillShape(const VideoLayout& l, int w, int h, double sar, int maxW, int maxH);

// Scene light in nits to what an SDR screen shows (1 is its white): as it
// is up to the knee, then eased so that `peak` lands on 1.
float toneMap(float x, float peak);

// The video decoders a still may use, by name. Software only: a hardware
// one is never in it.
const std::vector<std::string>& stillDecoders();

// Makes the still. `layout` is the layout picked for the file in the
// player ("" for none). Setting `cancel` ends it at the next read or
// packet. False with `error` set when there is no picture.
bool makeStill(const std::string& path, const std::string& layout, const std::atomic<bool>& cancel, VideoStill& out,
               std::string& error);

}  // namespace mt
