#!/usr/bin/env bash
set -euo pipefail
guard="$(dirname "$0")/docker_tag_guard.sh"
curl() {
  [[ ${!#} == "https://hub.docker.com/v2/repositories/vaibhavrastogi90/moolbase/tags/$PUBLISHED_TAG" ]] || return 2
  printf '%s' "$MOCK_STATUS"
  return "${MOCK_EXIT:-0}"
}
export -f curl
export PUBLISHED_TAG=0.6.0-audit.3 MOCK_STATUS=404 MOCK_EXIT=0
bash "$guard"
reject() {
  if bash "$guard" >/dev/null 2>&1; then
    echo "Unexpected approval for tag '$PUBLISHED_TAG', HTTP $MOCK_STATUS, exit $MOCK_EXIT" >&2
    exit 1
  fi
}
for MOCK_STATUS in 200 301 401 403 429 500 000; do reject; done
MOCK_STATUS=404
MOCK_EXIT=28 reject
for PUBLISHED_TAG in '' '.hidden' '-bad' 'one,two' 'a/b' 'tag?x' $'two\nlines' "$(printf '%0129d' 1)"; do reject; done
