#!/usr/bin/env bash
# Compile the LilyGO T-Deck Plus controller and stage it for the Web Flasher.
# The current VERSION is published EXPERIMENTAL; every hardware-tested version in
# firmware/tdeck-plus/tested.json is rebuilt from its recorded commit so the
# tested image stays installable (and preselected) next to newer builds.
set -euo pipefail
ROOT="$(git rev-parse --show-toplevel)"
cd "$ROOT"
VERSION="$(tr -d '\r\n' < firmware/tdeck-plus/VERSION)"
if [[ ! "$VERSION" =~ ^v[0-9]+\.[0-9]+\.[0-9]+$ ]]; then
  echo "::error::Invalid T-Deck firmware version $VERSION"; exit 1
fi
OUT="${MESH_TDECK_OUTPUT_DIR:-$ROOT/_site/flasher/firmware/tdeck-plus}"
mkdir -p "$OUT"

# build TREE: compile firmware/tdeck-plus inside a source tree (a checkout root).
build() {
  local tree="$1"
  if [ -n "${IDF_PATH:-}" ] && command -v idf.py >/dev/null; then
    (cd "$tree/firmware/tdeck-plus" && idf.py set-target esp32s3 >/dev/null && idf.py build)
  else
    docker run --rm -v "$tree:/workspace" -w /workspace/firmware/tdeck-plus espressif/idf:v5.3.2 \
      /bin/bash -lc "set -e; git config --global --add safe.directory '*'; idf.py set-target esp32s3; idf.py build; idf.py size"
  fi
}

# Hardware-tested versions, rebuilt from the exact commit that was tested.
while IFS=' ' read -r tested commit; do
  [ -n "$tested" ] || continue
  [ "$tested" = "$VERSION" ] && continue # Same as the current tree: built below.
  echo "Rebuilding hardware-tested T-Deck Plus $tested from $commit"
  git cat-file -e "$commit^{commit}" 2>/dev/null || git fetch --quiet --depth 1 origin "$commit"
  tree="$(mktemp -d)"
  git archive "$commit" | tar -x -C "$tree"
  build "$tree"
  python3 scripts/write_tdeck_firmware.py --build "$tree/firmware/tdeck-plus/build" \
    --version "$tested" --ref "$commit" --output "$OUT"
done < <(python3 -c 'import json;[print(v,e["commit"]) for v,e in json.load(open("firmware/tdeck-plus/tested.json")).items()]')

build "$ROOT"
python3 scripts/write_tdeck_firmware.py --build firmware/tdeck-plus/build \
  --version "$VERSION" --ref "$(git rev-parse HEAD)" --output "$OUT"
