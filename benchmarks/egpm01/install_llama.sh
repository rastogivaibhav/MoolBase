#!/usr/bin/env bash
# Verify both b6500 artifacts before extracting either. No model downloads.
set -euo pipefail
: "${GITHUB_ENV:?provide a job environment file}"
root=$(mktemp -d)
cd "$root"
fetch() {
  curl --fail --silent --show-error --location --retry 3 --retry-all-errors \
    --connect-timeout 20 --max-time 180 "$1" -o "$2"
  printf '%s  %s\n' "$3" "$2" | sha256sum --check -
}
fetch https://codeload.github.com/ggml-org/llama.cpp/tar.gz/a7a98e0fffed794396b3fbad4dcdbbc184963645 \
  src.tgz 4d78e6aa4a9124b58dff994416525294fbab2990fe905a640d4cbd26bf563a31
fetch https://github.com/ggml-org/llama.cpp/releases/download/b6500/llama-b6500-bin-ubuntu-x64.zip \
  llama.zip 716803084e565fe779bc2d01ea576c418be141f8fabac97509bc6d7c3cd786b2
mkdir src
tar -xzf src.tgz -C src --strip-components=1
unzip -q llama.zip -d bin
server=$(find "$root/bin" -type f -name llama-server -print -quit)
quant=$(find "$root/bin" -type f -name llama-quantize -print -quit)
test -n "$server" && test -n "$quant"
chmod +x "$server" "$quant"
export LD_LIBRARY_PATH="$(dirname "$server")"
"$server" --version
printf 'LLAMA_SERVER=%s\nLLAMA_QUANTIZE=%s\nLD_LIBRARY_PATH=%s\nLLAMA_SRC=%s\n' \
  "$server" "$quant" "$LD_LIBRARY_PATH" "$root/src" >> "$GITHUB_ENV"
