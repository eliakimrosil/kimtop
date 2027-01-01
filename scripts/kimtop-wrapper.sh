#!/bin/bash
# ==============================================================================
# kimtop - Native C11 System Monitor & Task Manager for KimSystem (PRoot Arch)
# ==============================================================================
# @group: System
# @desc: Native C11 real-time system monitor, Adreno GPU/thermal viewer & task manager
# @usage: kimtop [-v tasks|jobs|hw|bridge] [-i sec] [-t theme] [--once|--json]
#
# Interactive Keys:
#   1-4 / Tab   Switch views (Tasks, Jobs, Hardware, Bridge)
#   j/k, ↑/↓    Navigate list (Mouse wheel & click supported)
#   /  s  t     Filter processes, cycle sort column, toggle tree view
#   Enter       Inspect process / tail automation log / read notification
#   x / X / F9  SIGTERM / SIGKILL selected process (protected core guarded)
#   p / r / x   Pause / Resume / Force-run automation (Jobs view)
#   w / c / ?   Toggle Android WakeLock / cycle color theme / full help
# ==============================================================================

exec /usr/local/libexec/kimtop "$@"
