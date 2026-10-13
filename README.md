# ESP32-minimum-S3 GM Sound Module

[ESP32-minimum-S3 SoM](../../KiCad_Private/ESP32-minimum-S3)（無印ESP32-S3 + 外付けQSPIフラッシュ32MB + PCM5102A）で動く
SoundFont GM音源。前版 [ESP32-minimum-Soundfont](../ESP32-minimum-Soundfont)（ESP32-S3-PICO-1、内蔵8MB）からの派生で、
**音源エンジン・ピン割当・MIDI仕様は同じ**。違いはフラッシュまわりと SoundFont だけ。

| | 前版 ESP32-minimum-Soundfont | この版 |
|---|---|---|
| MCU | ESP32-S3-PICO-1（フラッシュ8MB内蔵） | 無印ESP32-S3（フラッシュ/PSRAMなし） |
| フラッシュ | 内蔵8MB | 外付け GD25Q256E 32MB（QSPI） |
| PSRAM | 8MB Octal（音源では未使用） | なし |
| SoundFont | TimGM6mb（約5.7MB、GPL-2） | **GeneralUser GS v2.0.3**（約30.8MB） |
| sf2data の位置 | 0x190000 | **0x120000** |
| ブートローダ | Arduino既製品 | **自前ビルド**（16MB超のキャッシュ対応） |

## ハード構成

ピン割当は前版と同じ（基板の `README.md` 参照）。

| 機能 | GPIO | 備考 |
|------|------|------|
| I2S BCK | 5 | → PCM5102A BCK |
| I2S LRCK | 6 | → PCM5102A LRCK |
| I2S DOUT | 7 | → PCM5102A DIN |
| MIDI IN | 18 | UART1 RX, 31250bps（J2 pin6） |
| MIDI OUT | 17 | UART1 TX（J2 pin5、現状未使用） |
| コンソール | 43 / 44 | UART0 TXD0/RXD0, 115200bps（J1） |

PCM5102A は SCK=GND の BCK PLL モードなので **MCLK は出力しない**。

## 32MBフラッシュの扱い（前版からの変更点）

GeneralUser GS は 32,319,396 B あり、フラッシュの16MBを超える位置まで置く。
エンジンは SF2 をフラッシュ mmap でゼロコピー参照するので、**16MBを超える領域をキャッシュ経由で読める必要がある**。

ESP32-S3 + Quad Flash でこれをするには ESP-IDF の**実験的機能**
`CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` が要る（`CONFIG_IDF_EXPERIMENTAL_FEATURES` 必須）。
ESP-IDF の32bitアドレス対応リストに GD25Q256 / W25Q256 がある。

```mermaid
flowchart LR
    A["platformio.ini<br/>custom_sdkconfig"] -->|Arduinoライブラリを再ビルド| B["アプリ<br/>firmware.bin"]
    C["tools/bootloader-32mb<br/>ESP-IDFプロジェクト"] -->|make_bootloader.sh| D["variants/esp32-minimum-s3/<br/>bootloader.bin"]
    D -->|書き込み時に使われる| E["0x0"]
    B --> F["0x10000"]
```

- **アプリ側**: `platformio.ini` の `custom_sdkconfig` で設定する。pioarduino が Arduino の IDF ライブラリを
  この設定で再ビルドする（初回約3分）。
- **ブートローダ側**: 16MB超のキャッシュ設定（`bootloader_flash_32bits_address_map_enable`）は
  **ブートローダの中でしか行われない**。Arduino の既製ブートローダはこの設定が無効なので、
  `tools/bootloader-32mb/`（ESP-IDF だけの空プロジェクト）でビルドしたものを `variants/esp32-minimum-s3/bootloader.bin`
  に置いてある。Arduino のビルドはバリアントに `bootloader.bin` があるとそれを書き込む。
  作り直すときは `tools/bootloader-32mb/make_bootloader.sh`。
- **起動時の確認**: `main.cpp` は mmap した SF2 の末尾16バイトを `esp_partition_read`（キャッシュを通らない直読み）
  と比べ、違えば止まる。キャッシュの32bitアドレスが効いていないと、16MB超の読み出しが正しいデータにならない可能性があるため。
- **MMU**: SF2 はパーティション全体ではなく RIFF ヘッダのサイズ分だけ mmap する。64KBページ512枚（32MB）のうち
  SF2が約494枚、アプリのコード/定数が約6枚。

> **注意: 実機では未検証。** 実験的機能なので、基板ができたら最初に `[3] sf2data mmap OK` まで進むこと、
> 高いプログラム番号（SF2の後ろの方に入っているサンプル）が正しく鳴ることを確認する。

### パーティション（`custom_partitions.csv`）

| 名前 | オフセット | サイズ | 内容 |
|---|---|---|---|
| nvs | 0x9000 | 0x5000 | |
| app0 | 0x10000 | 0x110000（1,088KB） | ファーム（現状約360KB） |
| sf2data | 0x120000 | 0x1EE0000（末尾まで） | GeneralUser GS（余り約54KB） |

### 共有ライブラリの書き換えに注意

`custom_sdkconfig` を使うと pioarduino は `~/.platformio/packages/framework-arduinoespressif32-libs` を
この設定で作り直したもので**置き換える**。`custom_sdkconfig` の無いプロジェクト（前版など）をビルドすると、
pioarduino がそれを検知して元のライブラリを再インストールする。交互にビルドすると毎回ダウンロード/再ビルドが走る。

ビルド時にプロジェクト直下へ `CMakeLists.txt` `sdkconfig.defaults` `sdkconfig.esp32-minimum-s3`
`managed_components/` `dependencies.lock` が生成される（`.gitignore` 済み）。

## ビルドと書き込み

```bash
pio run                      # ビルド（初回はライブラリ再ビルドで約3分）
pio run -t upload            # ブートローダ(自前) + パーティション + ファーム

# SF2は別途 0x120000 へ。32MBあるので 460800bps で十数分かかる見込み（前版の6MBで約2分半）
python3 ~/.platformio/packages/tool-esptoolpy/esptool.py --chip esp32s3 \
  --port /dev/cu.usbserial-D309SBCM --baud 460800 \
  write_flash 0x120000 data/GeneralUser-GS.sf2
```

書き込みは FLINT ESP Programmer R3 経由。基板のピンヘッダ列間が 15.0 → 18.0 mm に変わったため、
前版用の `prog-adapter` はそのままは挿さらない。

## SoundFont: GeneralUser GS v2.0.3

- 入手元: https://github.com/mrbumpy409/GeneralUser-GS （`data/GeneralUser-GS.sf2` は上流と同一。git blob `298b552d`）
- ライセンス: `data/GeneralUser-GS_LICENSE.txt`。自分の音楽制作には商用も含めて制限なし、
  ソフトへの組み込み・改変も可。TimGM6mb（GPL-2）と違い、鳴らした音の扱いが明記されている
- エンジン側の制約（前版と同じ。PC版ソフトシンセで聴き比べ済み）
  - フィルタ・モジュレーションエンベロープ・LFOのジェネレータは読むだけで使っていない
    （GeneralUser GS はフィルタを多用しているので、本来より明るめに鳴る）
  - バンクは `(CC0<<7)|CC32`。GSのバリエーション音色（CC0=8など）は bank 0 にフォールバックする
- RAM: サンプルヘッダ（shdr）だけRAMへコピーする。TimGM6mb 23.9KB → GeneralUser GS 42.3KB

## 性能（前版 ESP32-minimum + TimGM6mb での実機実測）

> **この基板と GeneralUser GS ではまだ測っていない。** エンジンとCPUは同じだが、
> GeneralUser GS は1ノートで鳴るボイス数（レイヤー）が TimGM6mb と違うので、同じ曲でもボイス数が変わる。
> 実機ができたら最悪条件を測り直すこと。


ESP32-S3 @240MHz / 48kHz / 256フレーム = **予算 5,333µs/ブロック**。
**最大128ボイス**。ボイスの計算は Core0 と Core1 で半分ずつ分担している（2コアレンダ）。

ストリングス（1ノートが2〜3ボイスに展開される音色）で測定。render は1ブロックの計算時間。

| 条件 | 72ボイス | 112ボイス | 128ボイス |
|---|---:|---:|---:|
| 1ch・リバーブ | 1,755 µs (33%) | 2,519 µs (47%) | 2,848 µs (53%) |
| 15chに分散・リバーブ | 2,402 µs (45%) | 3,323 µs (62%) | 3,657 µs (69%) |
| 高音域・15chに分散・リバーブ+コーラス（最悪条件） | — | 3,815 µs（100ボイス, 72%） | **4,440 µs (83%)**、最大 4,554 µs |

チャンネルに音がばらけるほど、またコーラスを使うほど重くなる。最悪条件でも予算の85%に収まる。

### 速くするためにしたこと

1コア・64ボイスの旧実装（1ch・リバーブで 4,147µs）から、次の3つで約2.8倍にした。

1. **送り(リバーブ/コーラス)をまとめて掛ける**: 以前はボイスごと・サンプルごとに送りバッファへ
   書いていて、1ボイスの時間の約4割がそこに消えていた。チャンネル内で送り量の同じボイスを
   作業バッファに足してから、組ごとに1回だけ振り分ける（`Soundfont::renderVoices`）。
2. **2コアレンダ**: `prepareRender` → Core0/Core1 が偶数/奇数番のボイスを計算 → `finishRender`
   でエフェクトと出力。送りをまとめる前は、両コアの書き込みが競合して1.6倍しか伸びなかった。
3. **コーラスの読み出し位置の計算を L/R で共用**: 1ブロック約680µs → 約370µs。

出力は旧実装と比べて最大1LSBの違い（浮動小数点の足し算の順番の差）。

### 試して効果がなかったこと

- **SF2 を PSRAM へコピー**（前版で試験。この基板はPSRAM非搭載）: フラッシュ mmap より Octal PSRAM のほうが帯域は広いが、
  速度は約1%しか変わらなかった。サンプル読み出しは律速になっていない。

### 1コアでの比較

コンソールの `m` で1コアレンダに切り替えられる（比較測定用）。
1コアでは128ボイスが予算に収まらない（1ch・リバーブで 5,133µs）ので、常用は2コアのまま。

## コンソール操作（115200bps）

| キー | 動作 |
|------|------|
| `?` | チップ情報・設定の表示 |
| `d` | MIDIイベントログの ON/OFF（既定OFF） |
| `t` | テストノート C4 |
| `x` | 全チャンネル音停止 |
| `m` | 1コア/2コアレンダの切り替え（比較測定用、既定は2コア） |
| `R` | 全チャンネルと出力段を初期値へ（GM System On と同じ） |
| `r` | 再起動 |

**このポートへ生MIDIバイトを書けば演奏もできる。** ステータスバイトが 0x80 以上、
ASCIIコマンドが 0x7F 以下であることを利用して自動で振り分けている。
MIDI機材なしで動作確認する場合に使う。

> **注意**: `d` でMIDIログをONにしたまま演奏すると、115200bps のシリアル出力が
> オーディオタスクを止めて音切れの原因になる。切り分け時だけONにすること。

## 構成

| パス | 内容 |
|------|------|
| `lib/ESP32Soundfont/` | 音源エンジン（Cardputer版がベース。2コアレンダ対応。M5依存なし） |
| `src/audio_out.{h,cpp}` | オーディオ出力のHAL。ESP-IDF `i2s_std` を直接使う |
| `src/main.cpp` | MIDI受信・オーディオタスク・コンソール |
| `include/config.h` | ピン配置とオーディオ設定 |
| `test/` | ホストで走る検証（リバーブ、ドラムの個別設定） |
| `tools/` | SF2エンベロープ編集（CLI/GUI）、GM音源マップ生成 |

`audio_out.h` の2関数の裏にハード依存を閉じ込めてあるので、M5Stack製ボードへ
載せ替える場合はこのファイルを `M5.Speaker` で実装し直せばよい
（M5Unified の `speaker_config_t` は生のI2Sピンを公開しているので、
M5製品以外でも汎用I2S出力層として使える）。

## MIDI仕様

GM標準のコントロールチェンジに加えて、実機チューニング用の非標準CCがある。
詳細は [Cardputer-ADV-Soundfont の README](../Cardputer-ADV-Soundfont/README.md) を参照。

| CC# | 機能 | 既定 |
|-----|------|------|
| 85 | SF2ゾーン別センド率の適用量 | 0 |
| 86 | コーラス出力→リバーブ送り | 0 |
| 87 | マスターボリューム（64=0dB、±24dB） | 64 |
| 89 | ドライレベル | 64 |
| 90 | リバーブ ウェットゲイン | 32 |
| 94 | リリースタイム上限 | 127 |
| 95 | リバーブ ステレオ幅 | 102（=0.8） |

### ドラムの個別設定（NRPN、GS互換）

ドラムのチャンネル（bank 128。既定は ch10）で、ノートごとに音量・パン・送り量を変えられる。
`CC#99`（NRPN MSB）にパラメータ、`CC#98`（NRPN LSB）にノート番号、`CC#6`（Data Entry）に値を送る。

| NRPN MSB | 機能 | 値 | 既定 |
|---|---|---|---|
| `1Ah` (26) | 音量 | 0-127（値/127 倍。127=SF2のまま） | 127 |
| `1Ch` (28) | パン | 0=ランダム、1-127=左〜右（64=中央） | SF2のまま |
| `1Dh` (29) | リバーブ送り | 0-127（CC#91 の送りに値/127 を掛ける） | 127 |
| `1Eh` (30) | コーラス送り | 0-127（CC#93 の送りに値/127 を掛ける） | 127 |

例: ch10 のスネア（ノート38）の音量を半分にする → `B9 63 1A` `B9 62 26` `B9 06 40`

- 反映されるのは次のノートオンから（鳴っている音は変わらない）
- Reset All Controllers（CC#121）では消えない。GM System On で初期値へ戻る
- CC#101/100（RPN）を送ると Data Entry の宛先が RPN に戻る。最後に選んだ方が有効

### システムエクスクルーシブ

| メッセージ | バイト列 |
|-----------|---------|
| GM System On | `F0 7E 7F 09 01 F7` |
| GM2 System On | `F0 7E 7F 09 03 F7` |
| Master Volume | `F0 7F 7F 04 01 ll mm F7` |

GM System On で**全チャンネルと出力段が初期値へ戻る**（モノ/ポリモード、バンク、
プログラム、上記の調整用CC、ドラムの個別設定すべて）。コンソールの `R` キーでも同じことができる。
リバーブのステレオ幅だけはリセット後に `config.h` の `REVERB_WIDTH` が再適用される。

この基板はステレオ出力なので `AUDIO_MONO_DOWNMIX=0`、リバーブも既定でステレオ動作
（`REVERB_WIDTH=0.8`）。Cardputer ADV のモノラル出力で発生していた
「ステレオリバーブで残響が3dB痩せる」問題はここでは起きない。
