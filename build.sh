#!/usr/bin/env bash
#
# Build PokeLinkSim-artless.gba using the official devkitPro devkitARM Docker image.
# Requires only Docker. The image already contains devkitARM + libtonc.
#
set -euo pipefail
IMG="devkitpro/devkitarm:20241104"

echo ">> Building with $IMG ..."
docker run --rm \
  --user "$(id -u):$(id -g)" \
  -v "$(pwd)":/project \
  "$IMG" \
  bash -c 'cd /project && make rebuild STAMP=0'

# the container may lack Python: stamp on the host (same step the Makefile runs)
python3 -I tools/stamp_app_crc.py PokeLinkSim-artless.gba

echo ">> Done. Output: $(pwd)/PokeLinkSim-artless.gba"
