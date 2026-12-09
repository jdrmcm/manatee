#!/bin/sh
# Builds the demo library for store screenshots: Blender open movies,
# public-domain films and public-domain episodes of The Beverly Hillbillies
# (see docs/demo-library.md), served by Jellyfin in a container.
#
#   tools/demo-library.sh fetch    download the films (about 8 GB)
#   tools/demo-library.sh start    start Jellyfin on port 8096, set it up once
#   tools/demo-library.sh fixup    after the scan: original-release posters
#                                  for the public-domain films, the series'
#                                  art, and the Blender films as the newest
#   tools/demo-library.sh stop     stop the container (its data stays)
#   tools/demo-library.sh session  write a dev-session file for --dev-session
#
# Everything lives in $DEMO (default ~/manatee-demo). Downloads are data
# only: nothing in that folder is ever run. Zip archives are read with
# unzip -p into a named file. Needs curl, unzip and docker (or podman).
set -eu

DEMO=${DEMO:-$HOME/manatee-demo}
PORT=${PORT:-8096}
NAME=manatee-demo-jellyfin
IMAGE=${IMAGE:-docker.io/jellyfin/jellyfin:10.10.7}
USER_NAME=demo
USER_PASS=demo
DOCKER=$(command -v podman || command -v docker)

BLENDER=https://download.blender.org
IA=https://archive.org/download

movies="$DEMO/media/Movies"
shows="$DEMO/media/Shows"

# get URL DEST: download once, through a .part file.
get() {
  [ -s "$2" ] && return 0
  mkdir -p "$(dirname "$2")"
  echo "fetch $2"
  curl -fL --retry 5 --retry-delay 5 -C - -o "$2.part" "$1"
  mv "$2.part" "$2"
}

# getzip URL DEST: a zip holding one video; keeps only the video.
getzip() {
  [ -s "$2" ] && return 0
  tmp="$DEMO/zips/$(basename "$1")"
  get "$1" "$tmp"
  entry=$(unzip -Z1 "$tmp" | grep -iE '\.(mov|mkv|mp4|webm)$' | head -n 1)
  mkdir -p "$(dirname "$2")"
  unzip -p "$tmp" "$entry" > "$2.part"
  mv "$2.part" "$2"
  rm -f "$tmp"
}

movie() {  # movie "Title (Year)" ext url [zip]
  dest="$movies/$1/$1.$2"
  if [ "${4:-}" = zip ]; then getzip "$3" "$dest"; else get "$3" "$dest"; fi
}

fetch() {
  mkdir -p "$movies" "$shows"
  # Blender open movies (CC BY).
  movie "Sintel (2010)" mkv "$BLENDER/durian/movies/Sintel.2010.1080p.mkv"
  movie "Tears of Steel (2012)" mov "$BLENDER/demo/movies/ToS/tears_of_steel_1080p.mov.zip" zip
  movie "Big Buck Bunny (2008)" mov "$BLENDER/peach/bigbuckbunny_movies/big_buck_bunny_1080p_h264.mov.zip" zip
  movie "Elephants Dream (2006)" mov "$BLENDER/ED/elephantsdream-1024-h264-st-aac.mov"
  movie "Spring (2019) [tmdbid-593048]" mkv "$IA/spring_blenderopenmovie/Spring%20-%20Blender%20Open%20Movie%20-%20YouTube.mkv"
  movie "Cosmos Laundromat (2015)" mp4 "$IA/CosmosLaundromatFirstCycle/Cosmos%20Laundromat%20-%20First%20Cycle%20(1080p).mp4"
  movie "Sprite Fright (2021)" mkv "$IA/sprite-fright-2021/Sprite%20Fright%20(2021).mkv"
  movie "Coffee Run (2020)" mp4 "$IA/coffee-run/Coffee%20Run.mp4"
  # Public-domain films (see docs/demo-library.md for the basis of each).
  movie "Night of the Living Dead (1968)" mp4 "$IA/night-of-the-living-dead-1968-english/Night%20of%20the%20Living%20Dead%20(1968)%20English.mp4"
  movie "Nosferatu (1922)" mp4 "$IA/Nosferatu1922/Nosferatu.mp4"
  movie "The General (1926)" mp4 "$IA/TheGeneral1926/The_General_1926_720p.mp4"
  movie "The Immigrant (1917)" mp4 "$IA/CharlieChaplinTheImmigrant1917HD/Charlie%20Chaplin-The%20Immigrant%20(1917)%20HD.mp4"
  movie "His Girl Friday (1940)" mp4 "$IA/his_girl_friday/his_girl_friday.mp4"
  # The Beverly Hillbillies, season 1 (1962), episodes 1 to 6.
  bh="$IA/TheBeverlyHillbillies/The%20Beverly%20Hillbillies%2FSeason%201%2FThe%20Beverly%20Hillbillies%20-%20"
  dir="$shows/The Beverly Hillbillies (1962)/Season 01"
  for e in "S01E01 - The Clampetts Strike Oil" "S01E02 - Getting Settled" "S01E03 - Meanwhile, Back at the Cabin" \
           "S01E04 - The Clampetts Meet Mrs. Drysdale" "S01E05 - Jed Buys Stock" "S01E07 - The Servants"; do
    url="$bh$(printf %s "$e" | sed 's/ /%20/g; s/,/%2C/g').mp4"
    get "$url" "$dir/The Beverly Hillbillies - $e.mp4"
  done
  rmdir "$DEMO/zips" 2>/dev/null || true
  du -sh "$DEMO/media"
}

api() {  # api METHOD PATH [JSON]
  curl -fsS -X "$1" "http://127.0.0.1:$PORT$2" -H 'Content-Type: application/json' \
    -H "Authorization: MediaBrowser Client=\"demo-library\", Device=\"script\", DeviceId=\"${DEVICE:-demo-library-script}\", Version=\"1\"${TOKEN:+, Token=\"$TOKEN\"}" \
    ${3:+--data "$3"}
}

start() {
  mkdir -p "$DEMO/jellyfin/config" "$DEMO/jellyfin/cache"
  if "$DOCKER" container inspect "$NAME" >/dev/null 2>&1; then
    "$DOCKER" start "$NAME" >/dev/null
  else
    "$DOCKER" run -d --name "$NAME" -p "127.0.0.1:$PORT:8096" \
      -v "$DEMO/jellyfin/config:/config" -v "$DEMO/jellyfin/cache:/cache" \
      -v "$DEMO/media:/media:ro" "$IMAGE" >/dev/null
  fi
  printf 'waiting for Jellyfin'
  until curl -fs "http://127.0.0.1:$PORT/System/Info/Public" >/dev/null 2>&1; do printf .; sleep 2; done
  echo
  done=$(curl -fs "http://127.0.0.1:$PORT/System/Info/Public" | grep -o '"StartupWizardCompleted":[a-z]*' | cut -d: -f2)
  [ "$done" = true ] && { echo "Jellyfin at http://127.0.0.1:$PORT"; return; }
  # First start: the wizard's steps, then the two libraries.
  api POST /Startup/Configuration '{"UICulture":"en-US","MetadataCountryCode":"US","PreferredMetadataLanguage":"en"}'
  api GET /Startup/User >/dev/null
  api POST /Startup/User "{\"Name\":\"$USER_NAME\",\"Password\":\"$USER_PASS\"}"
  api POST /Startup/RemoteAccess '{"EnableRemoteAccess":true,"EnableAutomaticPortMapping":false}'
  api POST /Startup/Complete
  TOKEN=$(api POST /Users/AuthenticateByName "{\"Username\":\"$USER_NAME\",\"Pw\":\"$USER_PASS\"}" |
    sed 's/.*"AccessToken":"\([^"]*\)".*/\1/')
  api POST "/Library/VirtualFolders?name=Movies&collectionType=movies&refreshLibrary=false" \
    '{"LibraryOptions":{"PathInfos":[{"Path":"/media/Movies"}],"EnableChapterImageExtraction":true,"ExtractChapterImagesDuringLibraryScan":true}}'
  api POST "/Library/VirtualFolders?name=Shows&collectionType=tvshows&refreshLibrary=false" \
    '{"LibraryOptions":{"PathInfos":[{"Path":"/media/Shows"}]}}'
  api POST /Library/Refresh
  echo "Jellyfin at http://127.0.0.1:$PORT (user $USER_NAME, password $USER_PASS); the scan runs in the background"
}

login() {
  TOKEN=$(api POST /Users/AuthenticateByName "{\"Username\":\"$USER_NAME\",\"Pw\":\"$USER_PASS\"}" |
    sed 's/.*"AccessToken":"\([^"]*\)".*/\1/')
}

# itemid NAME: the movie or series with exactly that name.
itemid() {
  api GET "/Items?Recursive=true&IncludeItemTypes=Movie,Series&searchTerm=$(printf %s "$1" | sed 's/ /%20/g')" |
    python3 -I -c 'import json,sys; n=sys.argv[1]; print(next((i["Id"] for i in json.load(sys.stdin)["Items"] if i["Name"]==n), ""))' "$1"
}

# poster NAME TMDB_FILE: the item's poster from that TMDb image.
poster() {
  id=$(itemid "$1")
  [ -n "$id" ] || { echo "not found: $1" >&2; return; }
  api POST "/Items/$id/RemoteImages/Download?type=Primary&imageUrl=https://image.tmdb.org/t/p/original/$2"
  echo "poster: $1"
}

# TMDb's first poster for an old film is often a modern one (a home video
# cover or a restoration's) with its own copyright. These are the posters
# from the films' own release, which are as old as the films.
fixup() {
  login
  poster "The General" 2IqFPt9lHF7xLbtDw6DttXQXeet.jpg
  poster "The Immigrant" 4BTo3k5pt2SKoV5G4sznGYIgWaf.jpg
  poster "Nosferatu" nG4v5d3MtWTWdKOQ4UCbwgNrRuN.jpg
  poster "Night of the Living Dead" waKazni9YIDUC0F5OgjlvVRthcU.jpg
  poster "His Girl Friday" 9Mck1JjxbkvaLYkH252WEusLBdq.jpg
  # The series' backdrops are colour publicity photos from later seasons
  # and its logo is a modern one: a still from S01E01 and the plain title
  # instead.
  id=$(itemid "The Beverly Hillbillies")
  [ -n "$id" ] || return 0
  n=$(api GET "/Items?ids=$id&Fields=BackdropImageTags" |
    python3 -I -c 'import json,sys; print(len(json.load(sys.stdin)["Items"][0].get("BackdropImageTags", [])))')
  while [ "$n" -gt 0 ]; do api DELETE "/Items/$id/Images/Backdrop/0"; n=$((n - 1)); done
  api DELETE "/Items/$id/Images/Logo" 2>/dev/null || true
  api POST "/Items/$id/RemoteImages/Download?type=Backdrop&imageUrl=https://image.tmdb.org/t/p/original/efzjNm2G1k1pShzZkzJWRirQNN6.jpg"
  echo "backdrop: The Beverly Hillbillies"
  # Home's hero and Recently Added show the newest first: make that the
  # Blender films, Spring at the front.
  uid=$(api GET /Users/Me | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["Id"])')
  day=1
  for t in "Big Buck Bunny" "Elephants Dream" "Coffee Run" "Tears of Steel" "Cosmos Laundromat" "Sprite Fright" \
           "Sintel" "Spring"; do
    id=$(itemid "$t")
    [ -n "$id" ] || continue
    body=$(api GET "/Users/$uid/Items/$id" |
      python3 -I -c 'import json,sys; d=json.load(sys.stdin); d["DateCreated"]="2030-01-%02dT12:00:00.0000000Z" % int(sys.argv[1]); print(json.dumps(d))' "$day")
    api POST "/Items/$id" "$body"
    day=$((day + 1))
  done
  echo "order: the Blender films first"
}

# Jellyfin keeps one token per device id: the app's session has its own,
# so the script signing in again does not end it.
session() {
  DEVICE=manatee-demo
  TOKEN=$(api POST /Users/AuthenticateByName "{\"Username\":\"$USER_NAME\",\"Pw\":\"$USER_PASS\"}")
  uid=$(printf %s "$TOKEN" | sed 's/.*"User":{[^}]*"Id":"\([^"]*\)".*/\1/')
  tok=$(printf %s "$TOKEN" | sed 's/.*"AccessToken":"\([^"]*\)".*/\1/')
  out="$DEMO/dev-session.json"
  printf '{"jellyfin_url":"http://127.0.0.1:%s","user_id":"%s","access_token":"%s","device_id":"manatee-demo"}\n' \
    "$PORT" "$uid" "$tok" > "$out"
  chmod 600 "$out"
  echo "$out"
}

case "${1:-}" in
  fetch) fetch ;;
  start) start ;;
  stop) "$DOCKER" stop "$NAME" >/dev/null && echo stopped ;;
  session) session ;;
  fixup) fixup ;;
  *) sed -n '2,14p' "$0"; exit 2 ;;
esac
