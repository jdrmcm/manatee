#!/bin/sh
# Copies dist-aarch64/ to a headset over SSH. Only changed files go over.
# Also installs the launchers (desktop entries for VR and overlay mode, and
# icons) so the app shows in the Steam menu's bottom bar, and the systemd
# user unit for background downloads (the app writes the same unit itself
# if it is missing). It removes what the old name, matinee, installed: its
# unit, launcher, icons and ~/matinee/app (not the app's folders, which the
# app moves itself).
#   FRAME_HOST       user@host of the headset (required)
#   FRAME_SSH_OPTS   extra ssh options, for example "-i KEY -o IdentitiesOnly=yes"
#   FRAME_DIR        where it goes on the headset (default manatee/app)
#   MEDIA=1          also copy media/ to the parent of FRAME_DIR
#   LAUNCHER=0       leave the launcher alone (test copies)
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
[ -n "$FRAME_HOST" ] || { echo "set FRAME_HOST=user@host" >&2; exit 2; }
dir=${FRAME_DIR:-manatee/app}
ssh="ssh -o BatchMode=yes ${FRAME_SSH_OPTS}"
[ -x "$here/dist-aarch64/bin/manatee" ] || { echo "no dist-aarch64/: run tools/build-aarch64.sh" >&2; exit 1; }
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
    sed \"s|@APPDIR@|\$app|g\" >\"\$data/applications/manatee.desktop\"
    # A second launcher for overlay mode, made from the first.
    sed -e 's|^Name=Manatee\$|Name=Manatee Overlay|' -e 's|^Comment=.*|Comment=Jellyfin player over other VR apps|' \\
      -e 's|--xr\" manatee\$|--overlay\" manatee-overlay|' \\
      \"\$data/applications/manatee.desktop\" >\"\$data/applications/manatee-overlay.desktop\"
    for n in 16 24 32 48 64 96 128 256; do
      mkdir -p \"\$data/icons/hicolor/\${n}x\${n}/apps\"
      cp \"\$app/share/manatee/icons/manatee-\$n.png\" \"\$data/icons/hicolor/\${n}x\${n}/apps/manatee.png\"
    done
    mkdir -p \"\$data/icons/hicolor/scalable/apps\"
    cp \"\$app/share/manatee/icons/manatee.svg\" \"\$data/icons/hicolor/scalable/apps/manatee.svg\"
    # A running Steam looks icons up through GTK, which notices new files
    # only when the theme folder's own time changes (as xdg-icon-resource
    # does it).
    touch \"\$data/icons/hicolor\"
    echo \"launchers: \$data/applications/manatee.desktop, manatee-overlay.desktop\"
    # The same text as media::background::unitText, so the app leaves it.
    units=\${XDG_CONFIG_HOME:-\$HOME/.config}/systemd/user
    mkdir -p \"\$units\"
    printf '%s\\n' '# Written by Manatee: downloads that carry on after the app closes.' '[Unit]' \\
      'Description=Manatee background downloads' '' '[Service]' 'Type=exec' \\
      \"ExecStart=\\\"\$app/manatee.sh\\\" --download-service\" 'Nice=10' 'IOSchedulingClass=best-effort' \\
      'IOSchedulingPriority=7' 'TimeoutStopSec=20' >\"\$units/manatee-downloads.service\"
    systemctl --user daemon-reload || true
    echo \"unit: \$units/manatee-downloads.service\"
    # The app's old name, matinee: its unit, launcher and copy go. Its
    # folders stay; the app moves them on its next start.
    if [ -f \"\$units/matinee-downloads.service\" ]; then
      systemctl --user stop matinee-downloads.service || true
      systemctl --user disable matinee-downloads.service 2>/dev/null || true
      rm -f \"\$units/matinee-downloads.service\"
      systemctl --user daemon-reload || true
      echo \"removed the old unit matinee-downloads.service\"
    fi
    rm -f \"\$data/applications/matinee.desktop\" \"\$data/icons/hicolor/scalable/apps/matinee.svg\"
    for n in 16 24 32 48 64 96 128 256; do rm -f \"\$data/icons/hicolor/\${n}x\${n}/apps/matinee.png\"; done
    if [ -d \"\$HOME/matinee/app\" ] && [ \"\$HOME/matinee/app\" != \"\$app\" ]; then
      if pgrep -f \"\$HOME/matinee/app/bin/matinee\" >/dev/null; then
        echo \"old copy \$HOME/matinee/app still running: left in place\"
      else
        rm -rf \"\$HOME/matinee/app\"
        echo \"removed the old copy \$HOME/matinee/app\"
      fi
    fi
  " <"$here/tools/manatee.desktop.in"
fi
