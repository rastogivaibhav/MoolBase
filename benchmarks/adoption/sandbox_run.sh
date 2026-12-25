#!/bin/bash
# Run generated code with no network, no Windows drives, an unprivileged user and resource limits.
# Usage: sandbox_run.sh SOURCE_DIR BINARY ARG...   (SOURCE_DIR holds the files to run; ARG paths are relative to it)
set -eu
src=$1; binary=$2; shift 2
work=$(mktemp -d /tmp/p20-sandbox.XXXXXX)
trap 'rm -rf "$work"' EXIT
cp -r "$src"/. "$work"/
cp "$binary" "$work/binary"
chown -R 65534:65534 "$work"; chmod -R u+rwX,go-rwx "$work"
unshare --net --mount --pid --fork --kill-child -- bash -c '
  umount -l /mnt/c 2>/dev/null || true
  for d in /mnt/*; do umount -l "$d" 2>/dev/null || true; done
  mount -t tmpfs -o ro,size=1k tmpfs /mnt
  cd "$1"; shift
  exec setpriv --reuid=65534 --regid=65534 --clear-groups --no-new-privs -- \
    bash -c "ulimit -t 30 -v 2000000 -u 64 -f 20000; export HOME=$PWD PATH=/usr/bin:/bin; exec timeout 60 \"\$@\"" _ "$@"
' _ "$work" "$@"
