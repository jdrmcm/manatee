#!/bin/sh
# Copies dist-aarch64/ to a headset over SSH. Only changed files go over.
# Also installs the launcher (a desktop entry and icons) so the app shows in
# the Steam menu's bottom bar.
#   FRAME_HOST       user@host of the headset (required)
#   FRAME_SSH_OPTS   extra ssh options, for example "-i KEY -o IdentitiesOnly=yes"
#   FRAME_DIR        where it goes on the headset (default matinee/app)
#   MEDIA=1          also copy media/ to the parent of FRAME_DIR
#   LAUNCHER=0       leave the launcher alone (test copies)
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
if [ "${LAUNCHER:-1}" = 1 ]; then
  # The entry needs the absolute path of the app on the headset.
  $ssh "$FRAME_HOST" "
    set -e
    case '$dir' in /*) app='$dir' ;; *) app=\"\$HOME/$dir\" ;; esac
    data=\${XDG_DATA_HOME:-\$HOME/.local/share}
    mkdir -p \"\$data/applications\"
    sed \"s|@APPDIR@|\$app|g\" >\"\$data/applications/matinee.desktop\"
    for n in 48 64 128 256; do
      mkdir -p \"\$data/icons/hicolor/\${n}x\${n}/apps\"
      cp \"\$app/share/matinee/icons/matinee-\$n.png\" \"\$data/icons/hicolor/\${n}x\${n}/apps/matinee.png\"
    done
    echo \"launcher: \$data/applications/matinee.desktop\"
  " <"$here/tools/matinee.desktop.in"
fi
