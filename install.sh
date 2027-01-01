#!/bin/bash
# ==============================================================================
# kimtop Installer for KimSystem (Native C11 System Monitor & Task Manager)
# ==============================================================================

set -euo pipefail

GREEN='\033[0;32m'
BLUE='\033[0;34m'
RED='\033[0;31m'
BOLD='\033[1m'
NC='\033[0m'

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"

echo -e "${BLUE}${BOLD}============================================================${NC}"
echo -e "${BLUE}${BOLD}               KIMTOP (C11) INSTALLER                       ${NC}"
echo -e "${BLUE}${BOLD}============================================================${NC}"

echo -e "${BLUE}[1/3] Checking C11 toolchain...${NC}"
for cmd in gcc make; do
    if ! command -v "$cmd" >/dev/null 2>&1; then
        echo -e "${RED}Error: '$cmd' is not installed.${NC}"
        exit 1
    fi
done
echo -e "  ${GREEN}✓${NC} $(gcc --version | head -n 1)"

echo -e "${BLUE}[2/3] Building kimtop...${NC}"
make -C "$SCRIPT_DIR" clean
make -C "$SCRIPT_DIR" -j"$(nproc 2>/dev/null || echo 4)"
echo -e "  ${GREEN}✓${NC} Built $(du -h "$SCRIPT_DIR/kimtop" | cut -f1) native $(uname -m) binary"

echo -e "${BLUE}[3/3] Installing to /usr/local/libexec/kimtop & /usr/local/bin/kimtop...${NC}"
if [ "${EUID:-$(id -u)}" -ne 0 ] && command -v sudo >/dev/null 2>&1; then
    sudo make -C "$SCRIPT_DIR" install
else
    make -C "$SCRIPT_DIR" install
fi
echo -e "  ${GREEN}✓${NC} Installed kimtop"

if command -v kimsystem-toast >/dev/null 2>&1; then
    kimsystem-toast "kimtop installed!" 2>/dev/null || true
fi

echo ""
echo -e "${GREEN}${BOLD}Done! Run 'kimtop' (or 'kimtop --once' / 'kimtop --json').${NC}"
