#!/bin/sh
# Generates test clips into media/ (ignored by git).
#   h264-1080p.mp4      H.264 1080p24, stereo AAC
#   hevc10-4k.mkv       HEVC Main10 4K24 at ~35 Mbit/s, film grain style noise
#   hdr10-4k.mkv        HEVC Main10 4K24 tagged HDR10 (BT.2020, PQ, mastering metadata)
#   av1-1080p.mkv       AV1 10-bit 1080p24
#   tracks.mkv          H.264 1080p, two audio tracks, two subtitle tracks, chapters
set -eu
cd "$(dirname "$0")/.."
mkdir -p media
out=media
ff="ffmpeg -hide_banner -loglevel error -y"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

src_1080="testsrc2=size=1920x1080:rate=24"
src_4k="testsrc2=size=3840x2160:rate=24"
tone="sine=frequency=440:sample_rate=48000"

[ -f $out/h264-1080p.mp4 ] || $ff -f lavfi -i "$src_1080:duration=60" -f lavfi -i "$tone:duration=60" \
  -c:v libx264 -preset veryfast -crf 18 -pix_fmt yuv420p -c:a aac -b:a 160k \
  -movflags +faststart $out/h264-1080p.mp4

[ -f $out/hevc10-4k.mkv ] || $ff -f lavfi -i "$src_4k:duration=60" -f lavfi -i "$tone:duration=60" \
  -vf "noise=alls=6:allf=t,format=yuv420p10le" \
  -c:v libx265 -preset ultrafast -b:v 35M -maxrate 45M -bufsize 70M -x265-params log-level=error \
  -c:a aac -b:a 192k $out/hevc10-4k.mkv

[ -f $out/hdr10-4k.mkv ] || $ff -f lavfi -i "$src_4k:duration=20" -f lavfi -i "$tone:duration=20" \
  -vf "format=yuv420p10le" \
  -c:v libx265 -preset ultrafast -crf 18 \
  -x265-params "log-level=error:hdr10=1:colorprim=bt2020:transfer=smpte2084:colormatrix=bt2020nc:master-display=G(13250,34500)B(7500,3000)R(34000,16000)WP(15635,16450)L(10000000,1):max-cll=1000,400" \
  -color_primaries bt2020 -color_trc smpte2084 -colorspace bt2020nc \
  -c:a aac -b:a 160k $out/hdr10-4k.mkv

[ -f $out/av1-1080p.mkv ] || $ff -f lavfi -i "$src_1080:duration=20" -f lavfi -i "$tone:duration=20" \
  -vf "format=yuv420p10le" -c:v libsvtav1 -preset 10 -crf 30 -c:a libopus -b:a 128k $out/av1-1080p.mkv

if [ ! -f $out/tracks.mkv ]; then
  cat > "$tmp/en.srt" <<'SRT'
1
00:00:01,000 --> 00:00:05,000
The first line of English subtitles.

2
00:00:06,000 --> 00:00:12,000
A second line, a little longer,
split over two rows.

3
00:00:31,000 --> 00:00:40,000
Chapter two starts here.
SRT
  cat > "$tmp/fr.srt" <<'SRT'
1
00:00:01,000 --> 00:00:05,000
La première ligne en français.

2
00:00:06,000 --> 00:00:12,000
Une deuxième ligne, un peu plus longue.
SRT
  cat > "$tmp/chapters.txt" <<'META'
;FFMETADATA1
[CHAPTER]
TIMEBASE=1/1000
START=0
END=30000
title=Opening
[CHAPTER]
TIMEBASE=1/1000
START=30000
END=55000
title=The Middle
[CHAPTER]
TIMEBASE=1/1000
START=55000
END=80000
title=Turn
[CHAPTER]
TIMEBASE=1/1000
START=80000
END=90000
title=Credits
META
  $ff -f lavfi -i "$src_1080:duration=90" \
    -f lavfi -i "sine=frequency=330:sample_rate=48000:duration=90" \
    -f lavfi -i "sine=frequency=550:sample_rate=48000:duration=90" \
    -i "$tmp/en.srt" -i "$tmp/fr.srt" -i "$tmp/chapters.txt" \
    -map 0:v -map 1:a -map 2:a -map 3:s -map 4:s -map_metadata 5 -map_chapters 5 \
    -c:v libx264 -preset veryfast -crf 20 -pix_fmt yuv420p \
    -c:a:0 aac -b:a:0 160k -ac:a:0 2 -c:a:1 ac3 -b:a:1 384k -ac:a:1 6 -c:s srt \
    -metadata:s:a:0 language=eng -metadata:s:a:0 title="Stereo" \
    -metadata:s:a:1 language=jpn -metadata:s:a:1 title="Surround" \
    -metadata:s:s:0 language=eng -metadata:s:s:1 language=fre \
    $out/tracks.mkv
fi
ls -la $out
