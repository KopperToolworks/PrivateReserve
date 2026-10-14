#!/usr/bin/env bash
# Copy production firmware from the shop tree into this folder.
# Run from the secret-door repo. Does nothing useful in the published
# GitHub tree (there is no ../../firmware shop copy).
set -euo pipefail

here="$(cd "$(dirname "$0")" && pwd)"
shop="$(cd "$here/../../firmware" && pwd)"

if [[ ! -f "$shop/src/prod/main.cpp" ]]; then
  echo "Shop firmware not found at $shop" >&2
  echo "This script is for the secret-door repo, not the published tree." >&2
  exit 1
fi

mkdir -p "$here/src" "$here/images"

rsync -a --delete --exclude='.git' --exclude='fw_build.h' "$shop/src/prod/" "$here/src/prod/"

for f in bottle_key.cpp bottle_key.h adc_util.cpp adc_util.h \
         as5600.cpp as5600.h as5600_link.h config.h ec11_calibration.h \
         wifi_secrets.h.example; do
  cp "$shop/src/$f" "$here/src/$f"
done

# Public SoftAP defaults only. Never copy the shop wifi_secrets.h (STA).
cp "$here/src/wifi_secrets.h.example" "$here/src/wifi_secrets.h"

# Keep build definitions identical to the authoritative shop production project.
cp "$shop/production.ini" "$here/production.ini"
cp "$shop/partitions_prod.csv" "$here/partitions_prod.csv"
cp "$shop/stamp_build.py" "$here/stamp_build.py"
cat > "$here/platformio.ini" <<'INI'
[platformio]
default_envs = tdisplay_s3_prod_uart
extra_configs = production.ini
INI

# Build the PUBLIC copy, never reuse a stale shop binary or embed shop secrets.
"$shop/../bin/pio" run --project-dir "$here" -e tdisplay_s3_prod_uart
cp "$here/.pio/build/tdisplay_s3_prod_uart/firmware.bin" "$here/images/tdisplay_s3_prod_uart.bin"
# Historical filename remains safe for older handoff instructions.
cp "$here/images/tdisplay_s3_prod_uart.bin" "$here/images/tdisplay_s3_prod.bin"
(cd "$here/images" && sha256sum tdisplay_s3_prod_uart.bin tdisplay_s3_prod.bin > SHA256SUMS)
echo "exported current production UART sources and public binaries from $shop"
