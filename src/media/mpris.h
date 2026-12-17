// Media buttons: play, pause, next and previous on Bluetooth headphones and
// on keyboards. The app shows up on D-Bus as a media player (MPRIS 2.2,
// https://specifications.freedesktop.org/mpris-spec/latest/), an object at
// /org/mpris/MediaPlayer2, in two places:
//   session bus  as org.mpris.MediaPlayer2.manatee. Desktop media keys,
//                playerctl and desktop widgets use it.
//   system bus   registered with BlueZ (org.bluez.Media1.RegisterPlayer) on
//                every Bluetooth adapter. BlueZ turns a headphone button
//                into a call on the object, and tells the headphones the
//                status; they choose between Play and Pause from it.
// Mpris owns a thread that does all the D-Bus work. The app hands it a
// State each frame and gets a Command for each button. A bus that is
// missing, refuses or goes away costs one log line; the thread tries again
// now and then.
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace mt::media {

namespace mpris {

enum class Status { Stopped, Paused, Playing };

// The player as the buses see it.
struct State {
  Status status = Status::Stopped;  // Stopped: nothing is loaded
  // Tells one video from the next. Never sent: the bus gets a number.
  std::string key;
  // Sent as they are, so no addresses or tokens in them.
  std::string title;
  std::string artist;   // the show or the channel
  double length = 0;    // seconds, 0 unknown
  double position = 0;  // seconds, below 0 while unknown (the file is opening)
  double volume = 1;    // 0..1
  bool canPlay = false, canPause = false, canNext = false, canPrevious = false, canSeek = false;
};

struct Command {
  enum Kind { Play, Pause, PlayPause, Stop, Next, Previous, Seek, SetPosition, Volume } kind = Play;
  double value = 0;  // Seek: seconds from here; SetPosition: seconds; Volume: 0..1
};

}  // namespace mpris

class Mpris {
 public:
  struct Options {
    // D-Bus addresses; empty leaves that bus out.
    std::string sessionBus, systemBus;
    // The D-Bus thread: a button was pressed.
    std::function<void(const mpris::Command&)> onCommand;
    // Waits between tries after a bus failed: this, then twice as long each
    // time, up to the most.
    int retryMs = 5000, maxRetryMs = 60000;
    // How long a bus may take to answer the first message.
    int helloMs = 10000;
  };
  // The addresses from the environment, else the usual sockets.
  static Options fromEnvironment();

  explicit Mpris(Options o);
  ~Mpris();
  Mpris(const Mpris&) = delete;
  Mpris& operator=(const Mpris&) = delete;

  // Cheap: call it every frame. Only a change wakes the thread. A position
  // that just moves on with playback is no change.
  void setState(mpris::State s);

 private:
  struct Bus;
  using Clock = std::chrono::steady_clock;
  // State plus what goes with it on the bus.
  struct Shown : mpris::State {
    uint64_t track = 0;  // goes up with each new video
    uint64_t jumps = 0;  // goes up when the position jumps
  };
  static bool sameTrack(const Shown& a, const Shown& b);
  static bool same(const Shown& a, const Shown& b);
  Shown shown();
  void wake();
  void run();

  Options o_;
  int wakeFd_ = -1;
  std::mutex mu_;
  bool stop_ = false;  // under mu_
  Shown state_;        // under mu_
  // Where a listener thinks playback is, from what it was last told.
  // Main thread only.
  double heardPos_ = 0;
  Clock::time_point heardAt_;
  std::thread thread_;
};

}  // namespace mt::media
