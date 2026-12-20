#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

if [[ ! ${PUBLISHED_TAG:-} =~ ^[a-zA-Z0-9_][a-zA-Z0-9_.-]{0,127}$ ]]; then
  echo 'Invalid Docker tag. Supply a single explicit tag.' >&2
  exit 1
fi

url="https://hub.docker.com/v2/repositories/vaibhavrastogi90/moolbase/tags/$PUBLISHED_TAG"
status=$(curl --silent --show-error --max-time 30 --output /dev/null --write-out '%{http_code}' "$url") || {
  echo 'Docker Hub lookup failed. Refusing publication.' >&2
  exit 1
}
case "$status" in
  404) echo "Tag $PUBLISHED_TAG is available." ;;
  200) echo "Tag $PUBLISHED_TAG already exists. Refusing overwrite." >&2; exit 1 ;;
  *) echo "Cannot confirm tag availability (HTTP $status)." >&2; exit 1 ;;
esac
