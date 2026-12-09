#!/bin/sh
# Lays out the Steam depot: the headset bundle built without YouTube
# (BUNDLE=1 YOUTUBE=0 tools/build-aarch64.sh), copied to dist-steam/ with
# the launch script, LICENSE and NOTICE at the top. tools/steam/*.vdf then
# upload it with SteamPipe (see docs/steam-release.md).
#
#   tools/steam-depot.sh            build, then lay out dist-steam/
#   SKIP_BUILD=1 tools/steam-depot.sh   reuse dist-aarch64/ (must be a YOUTUBE=0 build)
set -eu
cd "$(dirname "$0")/.."

if [ "${SKIP_BUILD:-0}" != 1 ]; then
  BUNDLE=1 YOUTUBE=0 tools/build-aarch64.sh
fi

src=dist-aarch64
[ -x "$src/bin/manatee" ] && [ -x "$src/manatee.sh" ] || { echo "no bundle in $src" >&2; exit 1; }
[ -d "$src/lib" ] && [ -n "$(ls "$src/lib")" ] || { echo "$src has no libraries: build with BUNDLE=1" >&2; exit 1; }

# The Steam build must not carry the YouTube features (docs/steam-frame-deploy.md).
if strings "$src/bin/manatee" | grep -qiE 'youtube|innertube|googleusercontent|yt-dlp|deno|lounge|firefox'; then
  echo "$src/bin/manatee has YouTube features: build with YOUTUBE=0" >&2
  exit 1
fi

out=dist-steam
rm -rf "$out"
mkdir -p "$out"
cp -a "$src/." "$out/"
cp -p LICENSE NOTICE "$out/"
# The program reads its licences from share/manatee/licenses/; the copies
# at the top are for anyone looking in the install folder.
[ -f "$out/share/manatee/licenses/NOTICE" ] || { echo "licences missing from the bundle" >&2; exit 1; }

# Steam starts manatee.sh with the arguments set in the launch option
# (--xr); it sets LD_LIBRARY_PATH to lib/ and runs bin/manatee.
chmod 755 "$out/manatee.sh" "$out/bin/manatee"
[ -f "$out/libexec/uxplay" ] && chmod 755 "$out/libexec/uxplay"

files=$(find "$out" -type f | wc -l)
echo "depot in $out: $files files, $(du -sh "$out" | cut -f1)"
