#!/bin/sh
set -eu
cd "$(dirname "$0")"
bin="$HOME/.local/bin"
data="${XDG_DATA_HOME:-$HOME/.local/share}"
icon="$data/icons/hicolor/scalable/apps/pinshot.svg"
install -Dm755 pinshot.py "$bin/pinshot"
install -Dm644 pinshot.svg "$icon"
mkdir -p "$data/applications"
cat > "$data/applications/pinshot.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Pinshot
Comment=Capture a screenshot and add numbered labels
Keywords=screenshot;number;annotate;capture;pin;
Exec="$bin/pinshot"
Icon=$icon
Terminal=false
Categories=Graphics;
EOF
