// AirPlay from an iPhone or iPad, through UxPlay (https://github.com/FDH2/UxPlay).
//
// UxPlay is GPL-3, so it runs as a separate program that the app starts
// and stops; none of its code is built into manatee. It answers the phone
// (Bonjour, pairing, decryption) and forwards what it gets to the app
// instead of showing it: the mirror stream's H.264 pictures as RTP
// (-vrtp), and the sound, decoded, as 16-bit stereo RTP (-artp).
//
// UxPlay's RTP packets carry no useful times (every picture has the same
// RTP timestamp), and the phone sends a key picture only when mirroring
// starts or the picture changes size. So a relay sits between UxPlay and
// mpv: it stamps each picture with its arrival time, keeps everything from
// the stream's start until mpv listens, and then hands it all over, so mpv
// always begins at the key picture. mpv plays the two streams from an SDP
// file like any video, decoded in software (see mpv_backend.cpp).
//
// Here: UxPlay's command line, its output read as events, the SDP, the RTP
// details, the state of a mirror session (no network, no threads), the
// relay and the receiver that runs UxPlay. No GL, no UI.
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace mt::media {

namespace airplay {

// The UxPlay release the app is built and tested with.
constexpr const char* kUxplayVersion = "1.73.7";

// UDP ports on 127.0.0.1: UxPlay sends to the relay's `*In`; mpv listens
// on `*Out` (and the port above each, for RTCP, which nothing sends).
struct Ports {
  int videoIn = 0, audioIn = 0;
  int videoOut = 0, audioOut = 0;
};

// RTP payload types in the SDP and on UxPlay's command line.
constexpr int kVideoPayload = 96, kAudioPayload = 97;

// UxPlay's command line: advertised as `name`, no host name added, a new
// phone may take over from the one connected (-nohold), up to 60 pictures
// a second, H.264 and the decoded sound forwarded as RTP to the relay.
std::vector<std::string> uxplayArgs(const std::string& program, const std::string& name, const Ports& p);

// The SDP mpv opens: H.264 on videoOut, L16 stereo 44.1 kHz on audioOut.
std::string sdp(const Ports& p);

// What a line of UxPlay's output says (UxPlay 1.73; the lines are its own
// log text, so a new release may need these checked).
enum class Kind {
  None,
  Version,      // "UxPlay 1.73.7: ..." (text: the version)
  Ready,        // the AirPlay service is up
  Client,       // a phone asks to connect (phone, model)
  MirrorStart,  // mirroring begins
  Picture,      // the first picture of a stream reached UxPlay's pipeline
  MirrorStop,   // mirroring ended
  Lost,         // the phone went quiet: UxPlay reset the connection
  Failed,       // UxPlay cannot run: a missing GStreamer part, a bad option
  // Not from output: the receiver started or lost the program.
  Started,
  Exited,
};

struct Event {
  Kind kind = Kind::None;
  std::string phone, model;  // Client
  std::string text;          // Version, Failed: the line
  int code = 0;              // Exited: the exit status, -1 for a signal
};

Event parseLine(std::string_view line);

// RTP, H.264 (RFC 6184). The type of the NAL unit a packet starts with:
// a single unit, the first in a STAP-A, or the start of an FU-A. -1 for a
// packet that continues a unit or is not RTP.
int h264NalType(const uint8_t* pkt, size_t n);
// True when the packet holds a sequence parameter set (also inside a STAP-A).
bool h264HasSps(const uint8_t* pkt, size_t n);
bool rtpMarker(const uint8_t* pkt, size_t n);
void setRtpTimestamp(uint8_t* pkt, size_t n, uint32_t ts);

// Keeps the sound going for mpv. mpv's clock follows the sound, so if no
// sound came (a phone may send none while silent) the picture would stop.
// UxPlay's L16 packets are renumbered onto a clock of this stream's own,
// and a gap of more than 100 ms is filled with silence in 10 ms packets
// until sound comes again.
class SoundFill {
 public:
  static constexpr int64_t kGapNs = 100'000'000, kStepNs = 10'000'000;
  static constexpr int kStepFrames = 441;  // 10 ms at 44.1 kHz
  // mpv listens from now on: silence at once unless sound comes.
  void start(int64_t nowNs);
  // A packet from UxPlay, rewritten in place to carry on the stream.
  void restamp(uint8_t* pkt, size_t n, int64_t nowNs);
  // The silence packets due by now, stamped.
  std::vector<std::vector<uint8_t>> silence(int64_t nowNs);
  bool silent() const { return silent_; }

 private:
  std::vector<uint8_t> header(size_t payloadBytes);
  uint16_t seq_ = 0;
  uint32_t ts_ = 0;
  int64_t lastNs_ = 0, nextNs_ = 0;
  bool silent_ = false;
};

// The UxPlay to run: `override` (MANATEE_UXPLAY) if set, else
// <exe>/../libexec/uxplay (the headset bundle), <exe>/uxplay (a build
// folder), then each folder on `path`. Empty when there is none.
std::string findUxplay(const std::string& override, const std::string& exeDir, const std::string& path);

// Environment for a bundled UxPlay: its GStreamer plugins in
// <program>/../lib/gstreamer-1.0 and nowhere else, and a registry of its
// own under `cacheDir`, so the system's GStreamer is never mixed in. Empty
// when the program has no bundled plugins.
std::vector<std::string> bundleEnv(const std::string& program, const std::string& cacheDir);

// A mirror session as the app sees it. Fed the receiver's events, it says
// when to open the player on the phone's picture and when to close it.
class Session {
 public:
  enum class Phase { Off, Starting, Ready, Mirroring };
  enum class Do { Nothing, Open, Close };

  Do event(const Event& e);
  // The app stopped watching (Back, another video, the headset off): the
  // receiver restarts UxPlay, which drops the phone.
  Do dropped();

  Phase phase() const { return phase_; }
  bool mirroring() const { return phase_ == Phase::Mirroring; }
  // The name of the phone that connected last (it can be "").
  const std::string& phone() const { return phone_; }
  // The text for the notice when mirroring starts.
  std::string connectedNotice() const;

 private:
  Phase phase_ = Phase::Off;
  std::string phone_, model_;
  int mirrors_ = 0;  // starts less stops: with -nohold a new phone's start can come before the old one's end
};

const char* phaseName(Session::Phase p);

}  // namespace airplay

// Takes UxPlay's RTP and hands it to mpv (see the top of this file). One
// thread; the calls are safe from any thread.
class AirplayRelay {
 public:
  AirplayRelay();
  ~AirplayRelay();
  AirplayRelay(const AirplayRelay&) = delete;
  AirplayRelay& operator=(const AirplayRelay&) = delete;

  // Binds the ports and starts the thread.
  bool open(std::string* error);
  const airplay::Ports& ports() const { return ports_; }
  // mpv listens now: send what was kept since the stream began, then
  // everything as it comes.
  void attach();
  // Stop sending and forget the stream; wait for the next one to begin.
  void detach();

  struct Stats {
    uint64_t videoPackets = 0, audioPackets = 0;  // received
    uint64_t sent = 0;                             // handed to mpv
    uint64_t kept = 0;                             // bytes waiting for mpv
    bool attached = false;
    bool streaming = false;  // a stream began and mpv can start on it
  };
  Stats stats() const;

  // Most bytes kept while mpv is not listening (about 20 s of a mirror).
  static constexpr size_t kKeepLimit = 32u << 20;

 private:
  void run();
  void onVideo(uint8_t* pkt, size_t n, int64_t nowNs);
  void replay();
  void clearKept();
  void send(int port, const uint8_t* pkt, size_t n);

  airplay::Ports ports_;
  airplay::SoundFill sound_;
  int videoSock_ = -1, audioSock_ = -1, outSock_ = -1, wake_ = -1;
  std::thread thread_;
  std::atomic<bool> quit_{false};
  mutable std::mutex mu_;
  // Thread state, read by stats() under mu_.
  bool attached_ = false, wantAttach_ = false, wantDetach_ = false;
  bool keeping_ = false;        // a stream began; its packets are kept
  bool auStart_ = true;         // the next video packet begins a picture
  bool auSps_ = false;          // the picture in progress carried an SPS
  size_t auKeptStart_ = 0;      // where it starts in kept_
  int64_t baseNs_ = -1;         // arrival of the first packet
  uint32_t auTs_ = 0;
  bool auTsSet_ = false;        // auTs_ holds the previous picture's time
  uint16_t videoSeq_ = 0;
  std::vector<std::vector<uint8_t>> kept_;
  size_t keptBytes_ = 0;
  Stats stats_;
};

// Runs UxPlay while AirPlay is wanted, restarts it when it dies (after 1,
// 2, 4 ... up to 60 s), stops it when turned off, after the app has been
// hidden for a while (five minutes, like the cast sessions), and with the
// app. Its output goes to airplay.log beside the app's log; each line is
// also read for events. It also runs the MdnsAnnouncer (mdns.h) that
// announces AirPlay for a bundled UxPlay, and withdraws the announcements
// when UxPlay ends. One thread; the calls are safe from any thread.
class AirplayReceiver {
 public:
  struct Options {
    std::string program;     // UxPlay; empty when not installed
    std::string name = "Manatee";
    std::string logDir;      // airplay.log goes here (none if empty)
    std::string sdpPath;     // written once the ports are known
    std::vector<std::string> env;
    int hiddenStopS = 300;
    std::function<void(const airplay::Event&)> onEvent;  // on the receiver's thread
    std::function<void()> onChange;
  };
  explicit AirplayReceiver(Options o);
  ~AirplayReceiver();

  void setWanted(bool on);
  void setHidden(bool hidden);
  // Restarts UxPlay at once, which drops the phone.
  void drop();

  struct Status {
    bool installed = false;
    bool running = false;
    std::string error;
  };
  Status status() const;
  // Goes up when the status changes.
  uint64_t version() const { return version_.load(); }
  AirplayRelay& relay() { return relay_; }
  const AirplayRelay& relay() const { return relay_; }
  const std::string& sdpPath() const { return opts_.sdpPath; }

 private:
  void run();
  void changed();
  void emit(const airplay::Event& e);

  Options opts_;
  AirplayRelay relay_;
  bool relayOpen_ = false;
  std::thread thread_;
  mutable std::mutex mu_;
  std::condition_variable cv_;
  bool quit_ = false, wanted_ = false, hidden_ = false, dropNow_ = false;
  int64_t hiddenSinceMs_ = 0;
  Status status_;
  std::atomic<uint64_t> version_{1};
};

}  // namespace mt::media
