#!/bin/sh
# Creates a desktop entry for a native Linux release of VF4 Final Tuned.
# Run it from the extracted release folder (or its builder/tools folder).
set -eu

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
LAUNCHER="$ROOT/vf4ft-launcher"
if [ ! -x "$LAUNCHER" ]; then
    echo "vf4ft-launcher not found or not executable in $ROOT" >&2
    exit 1
fi

# The entry's icon: the picture the launcher's Add to Steam made for the game, if it has been
# made (in the game's folder, or beside the launcher). Without one the entry has no icon line and
# the desktop shows its own picture for a program.
ICON=""
for cand in "$ROOT/game/steam-art/icon.png" "$ROOT/steam-art/icon.png"; do
    if [ -f "$cand" ]; then
        ICON="$cand"
        break
    fi
done

# Exec is a command line by the desktop entry rules: a path with a space in it has to stand in
# double quotes, with \ before each of " ` $ and \ inside them
EXEC="\"$(printf '%s' "$LAUNCHER" | sed 's/[\\"`$]/\\&/g')\""

APPDIR="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
mkdir -p "$APPDIR"
DESKTOP="$APPDIR/vf4ft-launcher.desktop"
cat > "$DESKTOP" <<EOF
[Desktop Entry]
Type=Application
Name=Virtua Fighter 4 Final Tuned
Comment=VF4 Final Tuned recomp (native Linux)
Exec=$EXEC
Path=$ROOT
Terminal=false
Categories=Game;
EOF
if [ -n "$ICON" ]; then
    printf 'Icon=%s\n' "$ICON" >> "$DESKTOP"
fi
chmod +x "$DESKTOP"
echo "wrote $DESKTOP"

# The game's own window: a Wayland desktop takes a window's icon from the entry named as the program is
# (vf4ft), so the game gets an entry too, which the menu does not show
if [ -n "$ICON" ]; then
    GAME="$APPDIR/vf4ft.desktop"
    printf '[Desktop Entry]\nType=Application\nName=Virtua Fighter 4 Final Tuned\nExec=%s\nPath=%s\nTerminal=false\nNoDisplay=true\nIcon=%s\n' \
        "$EXEC" "$ROOT" "$ICON" > "$GAME"
    echo "wrote $GAME"
fi
echo "you may need to log out and back in, or run: update-desktop-database $APPDIR"
