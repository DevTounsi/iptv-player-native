#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd "$SCRIPT_DIR/.." && pwd)"
BUILD_DIR="$REPO_ROOT/build-linux"
DIST_DIR="$REPO_ROOT/dist"

APT_CMD="sudo apt update && sudo apt install -y qt6-base-dev libmpv-dev libsqlite3-dev cmake ninja-build pkg-config g++"

for cmd in cmake ninja pkg-config g++; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "Outil manquant : $cmd"
        echo "Installez les dépendances Debian/Ubuntu avec :"
        echo "  $APT_CMD"
        exit 1
    fi
done

if ! pkg-config --exists Qt6Widgets Qt6OpenGLWidgets Qt6Network mpv sqlite3; then
    echo "Bibliothèques de développement manquantes (Qt6, libmpv ou sqlite3)."
    echo "Installez les dépendances Debian/Ubuntu avec :"
    echo "  $APT_CMD"
    exit 1
fi

echo "[1/3] Configuration et compilation Release dans $BUILD_DIR..."
cmake -S "$REPO_ROOT" -B "$BUILD_DIR" -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build "$BUILD_DIR"

echo "[2/3] Exécution des tests CTest..."
ctest --test-dir "$BUILD_DIR" --output-on-failure

if [[ "${1:-}" == "--deb" ]]; then
    if ! command -v dpkg-deb >/dev/null 2>&1; then
        echo "dpkg-deb est requis pour générer un paquet .deb."
        exit 1
    fi

    ARCH="$(dpkg --print-architecture)"
    PKG_NAME="player-iptv"
    PKG_VERSION="0.1.0"
    STAGE_DIR="$BUILD_DIR/deb_stage"
    DEB_OUT="$DIST_DIR/${PKG_NAME}_${PKG_VERSION}_${ARCH}.deb"

    echo "[3/3] Génération du paquet Debian $DEB_OUT..."
    rm -rf "$STAGE_DIR"
    mkdir -p "$STAGE_DIR/DEBIAN" "$STAGE_DIR/usr/share/applications" "$DIST_DIR"

    cmake --install "$BUILD_DIR" --prefix "$STAGE_DIR/usr"
    cp "$SCRIPT_DIR/player_iptv.desktop" "$STAGE_DIR/usr/share/applications/player_iptv.desktop"

    cat > "$STAGE_DIR/DEBIAN/control" <<EOF
Package: $PKG_NAME
Version: $PKG_VERSION
Section: video
Priority: optional
Architecture: $ARCH
Depends: libqt6widgets6, libqt6openglwidgets6, libqt6network6, libmpv2 | libmpv1, libsqlite3-0
Maintainer: player_iptv
Description: Lecteur IPTV natif leger (Qt6 + libmpv + SQLite FTS5)
EOF

    dpkg-deb --build --root-owner-group "$STAGE_DIR" "$DEB_OUT"
    echo "Paquet créé : $DEB_OUT"
else
    echo "[3/3] Build Linux terminé. Binaire : $BUILD_DIR/player_iptv"
    echo "Astuce : passez --deb pour générer un paquet Debian/Ubuntu."
fi
