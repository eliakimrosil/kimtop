#!/bin/bash
# ==============================================================================
# Build (and optionally install) a native Debian/Ubuntu .deb package for kimtop
# Requires only: build-essential (gcc, make) + dpkg-deb (preinstalled on Debian/Ubuntu)
#
# Usage:
#   ./deb/build-deb.sh            # Builds deb/kimtop_<ver>_<arch>.deb
#   ./deb/build-deb.sh --install  # Builds and installs via apt (like makepkg -si)
# ==============================================================================

set -euo pipefail

DO_INSTALL=false
for arg in "$@"; do
    case "$arg" in
        -i|--install) DO_INSTALL=true ;;
        -h|--help)
            echo "Usage: $0 [--install]"
            exit 0
            ;;
        *)
            echo "Unknown option: $arg" >&2
            exit 2
            ;;
    esac
done

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
REPO_DIR="$(cd "$SCRIPT_DIR/.." && pwd)"

for cmd in gcc make dpkg-deb; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo "Error: '$cmd' is required. On Debian/Ubuntu run: sudo apt install build-essential" >&2
        exit 1
    fi
done

PKGNAME="kimtop"
PKGVER="$(sed -n 's/^#define KIMTOP_VERSION "\(.*\)"/\1/p' "$REPO_DIR/src/kimtop.h" | head -n 1)"
PKGVER="${PKGVER:-1.1.0}"
PKGREL="1"

if command -v dpkg >/dev/null 2>&1; then
    ARCH="$(dpkg --print-architecture)"
else
    case "$(uname -m)" in
        x86_64)  ARCH="amd64" ;;
        i?86)    ARCH="i386" ;;
        aarch64) ARCH="arm64" ;;
        armv7*)  ARCH="armhf" ;;
        *)       ARCH="$(uname -m)" ;;
    esac
fi

STAGE_DIR="$SCRIPT_DIR/stage"
DEB_OUT="$SCRIPT_DIR/${PKGNAME}_${PKGVER}-${PKGREL}_${ARCH}.deb"

echo "==> Building ${PKGNAME} ${PKGVER}-${PKGREL} (${ARCH})..."
make -C "$REPO_DIR" clean
make -C "$REPO_DIR" -j"$(nproc 2>/dev/null || echo 4)"

rm -rf "$STAGE_DIR"
mkdir -p "$STAGE_DIR/DEBIAN"
make -C "$REPO_DIR" DESTDIR="$STAGE_DIR" PREFIX=/usr LIBEXEC=/usr/lib/kimtop install
install -Dm644 "$REPO_DIR/LICENSE"   "$STAGE_DIR/usr/share/doc/${PKGNAME}/copyright"
install -Dm644 "$REPO_DIR/README.md" "$STAGE_DIR/usr/share/doc/${PKGNAME}/README.md"

INSTALLED_KB="$(du -sk "$STAGE_DIR/usr" | cut -f1)"

cat > "$STAGE_DIR/DEBIAN/control" <<EOF
Package: ${PKGNAME}
Version: ${PKGVER}-${PKGREL}
Section: utils
Priority: optional
Architecture: ${ARCH}
Depends: libc6
Installed-Size: ${INSTALLED_KB}
Maintainer: Eliakim Rosil <eliakimrosilarts@gmail.com>
Homepage: https://github.com/eliakimrosil/kimtop
Description: Native C11 TUI system monitor & task manager for KimSystem and Linux
 Lightweight, zero-dependency C11 system monitor, GPU/thermal telemetry
 dashboard, and interactive task manager with 24-bit TrueColor rendering,
 responsive terminal layouts, SGR mouse support, and --once/--json modes.
EOF

chmod 0755 "$STAGE_DIR/DEBIAN"
chmod 0644 "$STAGE_DIR/DEBIAN/control"

dpkg-deb --root-owner-group --build "$STAGE_DIR" "$DEB_OUT" >/dev/null 2>&1 \
    || dpkg-deb --build "$STAGE_DIR" "$DEB_OUT"
rm -rf "$STAGE_DIR"

echo "==> Built package: $DEB_OUT"

if [ "$DO_INSTALL" = true ]; then
    echo "==> Installing $DEB_OUT via apt..."
    if [ "${EUID:-$(id -u)}" -ne 0 ] && command -v sudo >/dev/null 2>&1; then
        sudo apt install -y "$DEB_OUT"
    else
        apt install -y "$DEB_OUT"
    fi
    echo "==> Done! Run 'kimtop' (uninstall later with: sudo apt remove kimtop)."
else
    echo "Install with: sudo apt install ./$(basename "$DEB_OUT")"
fi
