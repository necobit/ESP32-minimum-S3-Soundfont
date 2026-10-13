#!/bin/sh
# 16MB超キャッシュ対応ブートローダをビルドして、本体のバリアントへコピーする
set -e
cd "$(dirname "$0")"
pio run
cp .pio/build/bootloader-32mb/bootloader.bin ../../variants/esp32-minimum-s3/bootloader.bin
echo "copied -> variants/esp32-minimum-s3/bootloader.bin"
