#!/bin/bash
# Run generated code with no network, no Windows drives or interop, an unprivileged user,
# resource limits, a hard timeout and capped output.
# Usage: sandbox_run.sh SOURCE_DIR BINARY ARG...   (SOURCE_DIR holds the files to run; ARG paths are relative to it)
set -eu
src=$1; binary=$2; shift 2
work=$(mktemp -d /tmp/p20-sandbox.XXXXXX)
trap 'rm -rf "$work"' EXIT
cp -r "$src"/. "$work"/
cp "$binary" "$work/binary"
chown -R 65534:65534 "$work"; chmod -R u+rwX,go-rwx "$work"
timeout -k 5 100 unshare --net --mount --pid --fork --kill-child -- bash -c '
  set -eu
  for d in /mnt/*; do umount -l "$d" 2>/dev/null || true; done
  mount -t tmpfs -o ro,size=1k tmpfs /mnt
  mount -t tmpfs -o ro,size=1k tmpfs /run          # hides the WSL interop sockets
  [ -e /init ] && mount --bind /dev/null /init      # the interop handler for copied Windows programs
  mount --bind "$1" /media                          # the work folder, away from /tmp
  mount -t tmpfs -o ro,size=1k tmpfs /tmp           # private /tmp: hides the X11 and other sockets
  shift; cd /media
  exec env -i HOME=/media PATH=/usr/bin:/bin setpriv --reuid=65534 --regid=65534 --clear-groups --no-new-privs -- \
    bash -c "ulimit -t 30 -v 2000000 -u 64 -f 20000; exec timeout -k 5 60 \"\$@\"" _ "$@"
' _ "$work" "$@" 2> >(head -c 100000 >&2) | head -c 1000000
exit "${PIPESTATUS[0]}"
