#!/bin/bash
# ESP32-minimum-S3 の新しい基板に、必要なものをすべて一度に書き込む。
#   ブートローダ(自前) / パーティション表 / boot_app0 / ファームウェア / SoundFont
# 使い方: tools/flash_all.sh [SF2ファイル]   （省略時 data/TimGM6mb.sf2）
#   ポートは PORT=/dev/cu.usbserial-XXXX で変えられる（省略時 platformio.ini の upload_port）
# 前提: 先に `pio run` でビルドしておく（.pio/build/esp32-minimum-s3/ のファームを使う）
# 対応: macOS / Linux（bash）。Windows では README の「ビルドせずに書き込む」の esptool コマンドを使う
set -o pipefail
cd "$(dirname "$0")/.." || exit 1

SF2=${1:-data/TimGM6mb.sf2}
PORT=${PORT:-$(sed -n 's/^upload_port *= *//p' platformio.ini | head -1)}
B=.pio/build/esp32-minimum-s3
BOOT=variants/esp32-minimum-s3/bootloader.bin
APP0=$(ls ~/.platformio/packages/framework-arduinoespressif32*/tools/partitions/boot_app0.bin 2>/dev/null | head -1)

for f in "$BOOT" "$B/partitions.bin" "$APP0" "$B/firmware.bin" "$SF2"; do
  [ -f "$f" ] || { echo "ERROR: $f がない（pio run でビルドしたか確認）"; exit 1; }
done
# sf2data パーティションは 0x1EE0000 = 32,374,784 B
[ "$(wc -c < "$SF2" | tr -d ' ')" -le 32374784 ] || { echo "ERROR: $SF2 が sf2data パーティションより大きい"; exit 1; }

# esptool は 5.x を使う（4.x は 16MB 超の書き込みを下位に重ね書きする）。pio の更新でディレクトリ名が変わるので毎回探す
ET=""
for d in ~/.platformio/packages/tool-esptoolpy*; do
  grep -q '"version": "5\.' "$d/package.json" 2>/dev/null && ET="$d/esptool.py" && break
done
[ -n "$ET" ] || { echo "ERROR: esptool 5.x が見つからない"; exit 1; }

# ポートを開いているソフトがあると書き込めない。作者の環境の tmux シリアルモニタ（serial-monitor）は自動で止める
tmux kill-session -t serial-monitor 2>/dev/null && sleep 0.3

echo "port: $PORT / sf2: $SF2"
if command -v md5sum >/dev/null; then md5sum "$B/firmware.bin" "$SF2"; else md5 -r "$B/firmware.bin" "$SF2"; fi
# --flash-size 32MB は必須（detect だと 16MB 超に書けないことがある）。mode/freq は pio run -t upload と同じ
~/.platformio/penv/bin/python "$ET" --chip esp32s3 --port "$PORT" --baud 3000000 \
  --before default-reset --after hard-reset write-flash -z \
  --flash-mode dio --flash-freq 80m --flash-size 32MB \
  0x0      "$BOOT" \
  0x8000   "$B/partitions.bin" \
  0xe000   "$APP0" \
  0x10000  "$B/firmware.bin" \
  0x120000 "$SF2" 2>&1 | grep -v "Writing at" | grep -E "MAC|Wrote|verified|rror|ail|Hard"
