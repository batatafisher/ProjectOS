#!/bin/sh
set -e

DISK_IMG="projectOS_drive.img"
BIN_DIR="sysroot/bin"

debugfs -w "$DISK_IMG" -R "mkdir /bin" 2>/dev/null || true

for file in "$BIN_DIR"/*.elf; do
  [ -e "$file" ] || continue
  name=$(basename "$file")

  debugfs -w "$DISK_IMG" -R "rm /bin/$name" 2>/dev/null || true
  debugfs -w "$DISK_IMG" -R "write $file /bin/$name"
done
