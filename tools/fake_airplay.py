#!/usr/bin/env python3
"""A stand-in for UxPlay and an iPhone mirroring to it, for testing AirPlay
without a phone.

Run the app with MANATEE_UXPLAY pointing here and MANATEE_AIRPLAY_FAKE_URL
set to the address this listens on for its orders:

    MANATEE_UXPLAY=tools/fake_airplay.py \
    MANATEE_AIRPLAY_FAKE_URL=http://127.0.0.1:8098 ./build/manatee --headless ...

The app starts it with UxPlay's arguments. It reads the -vrtp and -artp
pipelines for the ports, prints the lines UxPlay 1.73 prints, and sends
what UxPlay sends there: H.264 in RTP (no timestamps on the pictures, so
every packet carries the same RTP time, as UxPlay's rtph264pay does) and
L16 stereo at 44.1 kHz in RTP. It never registers on the network.

Orders come over HTTP (the app's airplay-remote script command does this):

    POST /fake/remote {"name": "...", "args": {...}}

    mirror    a phone connects and starts mirroring; args: name (iPhone),
              size (1920x1080, or 888x1920 for a portrait phone), fps (60),
              sound (yes; no sends pictures only)
    size      the phone turns: the picture changes size (args: size)
    stop      the phone stops mirroring
    crash     exits at once with status 1, as a crash would

Every picture carries its number as 16 black or white cells in the top
rows (as media/frames-1080p.mkv does), and with --send-log each one's
number and send time (CLOCK_MONOTONIC, ms) goes to that file, so the app's
frame log can tell how long a picture took to reach the screen.
"""
import json
import os
import re
import signal
import sys
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import numpy as np
import gi

gi.require_version("Gst", "1.0")
from gi.repository import Gst  # noqa: E402


def say(text):
    print(text, flush=True)


class Phone:
    def __init__(self, vport, aport, send_log):
        self.vport, self.aport = vport, aport
        self.send_log = open(send_log, "a") if send_log else None
        self.lock = threading.Lock()
        self.running = False
        self.size = (1920, 1080)
        self.fps = 60
        self.thread = None
        self.n = 0

    def start(self, name, size, fps, sound=True):
        self.stop(quiet=True)
        self.size, self.fps, self.sound = size, fps, sound
        say("Accepted IPv4 client on socket 30, port 7000")
        say("connection request from %s (iPhone15,2) with deviceID = 11:22:33:44:55:66" % name)
        say("Client identified as User-Agent: AirPlay/890.79.5")
        say("ct=8 spf=480 usingScreen=1 isMedia=1  audioFormat=0x1000000")
        say("start audio connection, format AAC-ELD 44100/2")
        say("raop_rtp starting audio")
        say("raop_rtp_mirror starting mirroring")
        self.running = True
        self.thread = threading.Thread(target=self.run, daemon=True)
        self.thread.start()

    def resize(self, size):
        with self.lock:
            self.size = size

    def stop(self, quiet=False):
        if not self.running:
            return
        self.running = False
        if self.thread:
            self.thread.join()
        if not quiet:
            say("raop_rtp_mirror->running is no longer true")
            say("Connection closed on socket 30")

    def pipelines(self, w, h):
        enc = Gst.parse_launch(
            "appsrc name=src is-live=true format=time caps=video/x-raw,format=I420,width=%d,height=%d,framerate=0/1 "
            "! x264enc tune=zerolatency speed-preset=ultrafast key-int-max=100000 bitrate=8000 "
            "! video/x-h264,stream-format=byte-stream,alignment=au,profile=high "
            "! appsink name=out sync=false emit-signals=true" % (w, h))
        # UxPlay's own sending pipeline (renderers/video_renderer.c with -vrtp).
        send = Gst.parse_launch(
            "appsrc name=src is-live=true format=time "
            "caps=video/x-h264,stream-format=byte-stream,alignment=au "
            "! queue ! h264parse ! rtph264pay config-interval=-1 pt=96 ! udpsink host=127.0.0.1 port=%d sync=false"
            % self.vport)
        ssrc = send.get_by_name("src")
        numbers = self.numbers

        def encoded(sink):
            sample = sink.emit("pull-sample")
            buf = sample.get_buffer()
            # x264 keeps the order (no B pictures) but moves the times.
            n = numbers.pop(0) if numbers else -1
            # Out without timestamps, as UxPlay sends them.
            ssrc.emit("push-buffer", Gst.Buffer.new_wrapped(buf.extract_dup(0, buf.get_size())))
            t = time.monotonic()
            if self.first:
                say("Begin streaming to GStreamer video pipeline")
                self.first = False
            if self.send_log and n >= 0:
                self.send_log.write("%d %.3f\n" % (n, t * 1000))
                self.send_log.flush()
            return Gst.FlowReturn.OK

        enc.get_by_name("out").connect("new-sample", encoded)
        send.set_state(Gst.State.PLAYING)
        enc.set_state(Gst.State.PLAYING)
        return enc, send

    def run(self):
        audio = Gst.parse_launch(
            "appsrc name=src is-live=true format=time caps=audio/x-raw,format=S16LE,rate=44100,channels=2,layout=interleaved "
            "! queue ! audioconvert ! audioresample ! audioconvert ! audio/x-raw,format=S16BE,rate=44100,channels=2 "
            "! rtpL16pay pt=97 ! udpsink host=127.0.0.1 port=%d sync=false" % self.aport)
        audio.set_state(Gst.State.PLAYING)
        asrc = audio.get_by_name("src")
        size = None
        enc = send = None
        self.first = True
        self.numbers = []
        start = time.monotonic()
        next_frame = start
        next_audio = start
        samples = 0
        while self.running:
            now = time.monotonic()
            with self.lock:
                want = self.size
            if want != size:
                if enc:
                    enc.set_state(Gst.State.NULL)
                    send.set_state(Gst.State.NULL)
                size = want
                if size[0] % 8 or size[1] % 2:
                    say("fake: width must be a multiple of 8 and height even, not %dx%d" % size)
                    size = ((size[0] + 7) // 8 * 8, (size[1] + 1) // 2 * 2)
                self.numbers = []
                enc, send = self.pipelines(*size)
                esrc = enc.get_by_name("src")
                say("fake: picture %dx%d" % size)
            if now >= next_frame:
                buf = Gst.Buffer.new_wrapped(self.picture(size, self.n).tobytes())
                buf.pts = int((now - start) * Gst.SECOND)
                self.numbers.append(self.n)
                esrc.emit("push-buffer", buf)
                self.n += 1
                next_frame += 1.0 / self.fps
                if next_frame < now:
                    next_frame = now  # fell behind: no burst to catch up
            if now >= next_audio and not self.sound:
                next_audio += 0.01
            elif now >= next_audio:
                # 10 ms of a quiet 440 Hz tone.
                t = (np.arange(441) + samples) / 44100.0
                s = (np.sin(2 * np.pi * 440 * t) * 3000).astype("<i2")
                samples += 441
                asrc.emit("push-buffer", Gst.Buffer.new_wrapped(np.repeat(s, 2).tobytes()))
                next_audio += 0.01
            time.sleep(max(0.0, min(next_frame, next_audio) - time.monotonic()))
        for p in (enc, send, audio):
            if p:
                p.set_state(Gst.State.NULL)

    @staticmethod
    def picture(size, n):
        w, h = size
        y = np.full((h, w), 60, np.uint8)
        # A bar that moves across, so pictures differ.
        x = (n * 8) % w
        y[h // 3:h * 2 // 3, x:x + 40] = 200
        # The frame number: 16 cells 120x40 px in a 1920 px row, scaled.
        cw = w / 16.0
        for i in range(16):
            y[0:max(4, h * 40 // 1080), int(i * cw):int((i + 1) * cw)] = 235 if (n >> i) & 1 else 16
        uv = np.full((h // 2) * (w // 2) * 2, 128, np.uint8)
        return np.concatenate([y.ravel(), uv])


def port_of(pipeline):
    m = re.search(r"port=(\d+)", pipeline or "")
    return int(m.group(1)) if m else 0


def main():
    args = sys.argv[1:]
    vrtp = artp = ""
    name = "UxPlay"
    send_log = None
    i = 0
    while i < len(args):
        a = args[i]
        if a == "-vrtp":
            vrtp, i = args[i + 1], i + 1
        elif a == "-artp":
            artp, i = args[i + 1], i + 1
        elif a == "-n":
            name, i = args[i + 1], i + 1
        elif a == "--send-log":
            send_log, i = args[i + 1], i + 1
        elif a == "-v":
            say("UxPlay version 1.73.7; for help, use option \"-h\"")
            return 0
        i += 1
    send_log = send_log or os.environ.get("FAKE_AIRPLAY_SEND_LOG")
    url = os.environ.get("MANATEE_AIRPLAY_FAKE_URL", "http://127.0.0.1:8098")
    port = int(url.rsplit(":", 1)[1].split("/")[0])

    Gst.init(None)
    phone = Phone(port_of(vrtp), port_of(artp), send_log)
    say("UxPlay 1.73.7: An Open-Source AirPlay mirroring and audio-streaming server.")
    say("*** Audio RTP mode enabled: sending to %s" % artp)
    say("using system MAC address 00:11:22:33:44:55")
    say("Initialized server socket(s)")
    say("fake: %s, video to port %d, audio to port %d, orders on %d" % (name, phone.vport, phone.aport, port))

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *a):
            pass

        def do_POST(self):
            body = json.loads(self.rfile.read(int(self.headers.get("Content-Length", 0))) or b"{}")
            what, a = body.get("name", ""), body.get("args", {})
            size = tuple(int(v) for v in a.get("size", "1920x1080").split("x"))
            if what == "mirror":
                phone.start(a.get("name", "iPhone"), size, int(a.get("fps", 60)), a.get("sound", "yes") != "no")
            elif what == "size":
                phone.resize(size)
            elif what == "stop":
                phone.stop()
            elif what == "crash":
                os._exit(1)
            self.send_response(200)
            self.send_header("Content-Length", "0")
            self.end_headers()

    ThreadingHTTPServer.allow_reuse_address = True
    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)

    def quit(*_):
        say("Stopping RAOP Server...")
        os._exit(0)

    signal.signal(signal.SIGTERM, quit)
    signal.signal(signal.SIGINT, quit)
    server.serve_forever()


if __name__ == "__main__":
    sys.exit(main())
