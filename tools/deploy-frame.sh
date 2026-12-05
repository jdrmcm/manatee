#!/bin/sh
# Copies dist-aarch64/ to a headset over SSH. Only changed files go over.
#   FRAME_HOST       user@host of the headset (required)
#   FRAME_SSH_OPTS   extra ssh options, for example "-i KEY -o IdentitiesOnly=yes"
#   FRAME_DIR        where it goes on the headset (default matinee/app)
#   MEDIA=1          also copy media/ to the parent of FRAME_DIR
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
[ -n "$FRAME_HOST" ] || { echo "set FRAME_HOST=user@host" >&2; exit 2; }
dir=${FRAME_DIR:-matinee/app}
ssh="ssh -o BatchMode=yes ${FRAME_SSH_OPTS}"
[ -x "$here/dist-aarch64/bin/matinee" ] || { echo "no dist-aarch64/: run tools/build-aarch64.sh" >&2; exit 1; }
$ssh "$FRAME_HOST" "mkdir -p '$dir'"
rsync -a --delete --info=stats0,name1 -e "$ssh" "$here/dist-aarch64/" "$FRAME_HOST:$dir/"
if [ "$MEDIA" = 1 ]; then
  rsync -a --info=name1 -e "$ssh" "$here/media/" "$FRAME_HOST:$(dirname "$dir")/media/"
fi
