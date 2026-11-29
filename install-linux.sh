#!/bin/sh
# Установка стенда для текущего пользователя: программа, иконка, ярлык в меню.
set -e
cd "$(dirname "$0")"
BIN="$HOME/.local/bin"
ICONS="$HOME/.local/share/icons/hicolor"
APPS="$HOME/.local/share/applications"

mkdir -p "$BIN" "$APPS"
install -m 755 bench-gui "$BIN/bench-gui"

for s in 16 24 32 48 64 128 256; do
    mkdir -p "$ICONS/${s}x${s}/apps"
    install -m 644 "icons/bench-$s.png" "$ICONS/${s}x${s}/apps/org.kirill.bench.png"
done
mkdir -p "$ICONS/scalable/apps"
install -m 644 icons/bench.svg "$ICONS/scalable/apps/org.kirill.bench.svg"

cat > "$APPS/org.kirill.bench.desktop" <<DESK
[Desktop Entry]
Type=Application
Name=Стенд ET5410A+ / RD6018
Comment=Электронная нагрузка и лабораторный БП
Exec=$BIN/bench-gui
Icon=org.kirill.bench
Terminal=false
Categories=Utility;Electronics;
StartupWMClass=org.kirill.bench
DESK

update-desktop-database -q "$APPS" 2>/dev/null || true
echo "Готово: $BIN/bench-gui, ярлык в меню приложений."
