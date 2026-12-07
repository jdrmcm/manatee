#!/bin/sh
# Copies dist-aarch64/ to a headset over SSH. Only changed files go over.
# Also installs the launcher (a desktop entry and icons) so the app shows in
# the Steam menu's bottom bar, and the systemd user unit for background
# downloads (the app writes the same unit itself if it is missing).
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
    for n in 16 24 32 48 64 96 128 256; do
      mkdir -p \"\$data/icons/hicolor/\${n}x\${n}/apps\"
      cp \"\$app/share/matinee/icons/matinee-\$n.png\" \"\$data/icons/hicolor/\${n}x\${n}/apps/matinee.png\"
    done
    mkdir -p \"\$data/icons/hicolor/scalable/apps\"
    cp \"\$app/share/matinee/icons/matinee.svg\" \"\$data/icons/hicolor/scalable/apps/matinee.svg\"
    # A running Steam looks icons up through GTK, which notices new files
    # only when the theme folder's own time changes (as xdg-icon-resource
    # does it).
    touch \"\$data/icons/hicolor\"
    echo \"launcher: \$data/applications/matinee.desktop\"
    # The same text as media::background::unitText, so the app leaves it.
    units=\${XDG_CONFIG_HOME:-\$HOME/.config}/systemd/user
    mkdir -p \"\$units\"
    printf '%s\\n' '# Written by matinee: downloads that carry on after the app closes.' '[Unit]' \\
      'Description=matinee background downloads' '' '[Service]' 'Type=exec' \\
      \"ExecStart=\\\"\$app/matinee.sh\\\" --download-service\" 'Nice=10' 'IOSchedulingClass=best-effort' \\
      'IOSchedulingPriority=7' 'TimeoutStopSec=20' >\"\$units/matinee-downloads.service\"
    systemctl --user daemon-reload || true
    echo \"unit: \$units/matinee-downloads.service\"
  " <"$here/tools/matinee.desktop.in"
fi
