# ESP32-minimum-S3 GM音源（ESP32 MIDI ONGEN-KUN）

20 × 20 mm の SoM（System on Module）**ESP32-minimum-S3** で動く、SoundFont（SF2）を鳴らす GM 音源のファームウェアです。
MIDI を入れると、ステレオのライン出力から音が出ます。SoundFont はフラッシュに書き込んだファイルをそのまま読むので、
**SF2 ファイルを書き換えるだけで音色セットを差し替えられます**（ファームウェアのビルドは不要）。

基板の仕様・ピン配置・購入先は、製品ページ「[ESP32 MIDI ONGEN-KUN](https://necobit.com/denshi/?p=2946)」（necobit電子）にあります。

- MCU: ESP32-S3（無印、240MHz デュアルコア、PSRAM なし）
- フラッシュ: 外付け 32MB（GD25Q256E）。そのうち約 30.9MB を SoundFont に使える
- DAC: PCM5102A（48kHz / 16bit ステレオ、ライン出力）
- 最大 128 ボイス、リバーブ・コーラス、GM / GS の主なコントロールチェンジに対応
- 既定の SoundFont は **TimGM6mb**（約 5.7MB、GPL-2）

```mermaid
flowchart LR
    MIDI["MIDI 機器<br/>（31250bps）"] -->|"J2-6 MIDI_RX"| CPU
    PC["PC<br/>（USB シリアル 115200bps）"] <-->|"J1-5/6 コンソール<br/>生の MIDI も受け付ける"| CPU
    subgraph SoM["ESP32-minimum-S3"]
        FL["32MB フラッシュ<br/>ファーム + SF2"] --> CPU["ESP32-S3<br/>音源エンジン"]
        CPU --> DAC["PCM5102A"]
    end
    DAC -->|"J2-2/3 AOUT_R/L"| OUT["アンプ / イヤホン"]
```

---

## クイックスタート

ファームウェアと SoundFont が書き込み済みの SoM を鳴らすところまでと、SoundFont を差し替える手順です。
ここに書いたバージョンと手順のとおりにすれば動きます。
何も書き込まれていない SoM なら、先に「[新しい基板にまとめて書き込む](#新しい基板にまとめて書き込む)」をします。

このページのコマンドは、リポジトリのフォルダの中で実行する前提です（`data/TimGM6mb.sf2` などをそこからの相対パスで指定しています）。
GitHub の **Code → Download ZIP** で落として展開するか、`git clone https://github.com/necobit/ESP32-minimum-S3-Soundfont.git` してから、
ターミナルでそのフォルダに移動しておきます（`cd ESP32-minimum-S3-Soundfont`）。

### 1. 用意するもの

| もの | 備考 |
|---|---|
| ESP32-minimum-S3 SoM（書き込み済み） | |
| 書き込み / テスト用アダプタ `prog-adapter`（なくてもよい） | SoM・FLINT・オーディオジャック・MIDI 用 GROVE をまとめてつなぐ作者の基板（基板データは未公開）。なければ下の「アダプタを使わずにつなぐ」のとおり配線する |
| [FLINT ESP Programmer R3](https://www.switch-science.com/products/8121)（スイッチサイエンス） | USB シリアル変換。SoM への 3.3V 給電と自動書き込み（EN / IO0 の操作）を兼ねる |
| M5Stack MIDI Unit Mini（または GROVE-MIDI-MODULE） | DIN の MIDI を GROVE（3.3V の UART）に変換する。**ユニットの JP1 をショート（3.3V 給電）にしておく** |
| イヤホン / アンプ | 3.5mm ステレオミニ。出力はライン出力（PCM5102A）だが、イヤホンを直接挿しても聞けることを確認済み |
| MIDI キーボードやシーケンサ | なくても、PC から USB シリアルで鳴らせる（3-2） |

アダプタを使わずに自分の基板へ載せる場合は、下のピン配置のとおりにつなぎます。
MIDI_RX は ESP32-S3 の GPIO そのもの（3.3V）なので、**DIN の MIDI 信号を直接つながないでください**。
フォトカプラ（6N138 など）を使った MIDI IN 回路か、上の MIDI Unit Mini を通します。

#### ピン配置（J1 / J2、1.27mm ピッチ 7 ピン × 2）

| J1 | 信号 | | J2 | 信号 |
|---|---|---|---|---|
| 1 | GND | | 1 | GND |
| 2 | 3V3（電源入力） | | 2 | AOUT_R（ライン出力 右） |
| 3 | EN（リセット） | | 3 | AOUT_L（ライン出力 左） |
| 4 | IO0（書き込みモード） | | 4 | GND |
| 5 | TXD0（GPIO43、コンソール出力） | | 5 | MIDI_TX（GPIO17、未使用） |
| 6 | RXD0（GPIO44、コンソール入力） | | 6 | MIDI_RX（GPIO18、31250bps） |
| 7 | GND | | 7 | 3V3 |

電源は 3.3V を J1-2 に入れます。基板の右下の角が円弧に切り欠いてあり、向きの目印です。

#### アダプタを使わずにつなぐ

書き込みとコンソール（FLINT ESP Programmer R3 と J1）:

| FLINT の表記 | SoM | 備考 |
|---|---|---|
| RST | J1-3 EN | 書き込みのとき FLINT が自動でリセットする |
| RX | J1-5 TXD0 | FLINT の RX は FLINT の受信。SoM の送信（TXD0）とつなぐ（たすき掛け） |
| TX | J1-6 RXD0 | FLINT の送信を SoM の受信（RXD0）へ |
| 3.3V | J1-2 3V3 | FLINT から SoM へ給電する |
| IO0 | J1-4 IO0 | 書き込みモードへの切り替えに使う |
| GND | J1-1 または J1-7 GND | |

ほかの USB シリアル変換を使う場合も、TX と RX はたすき掛けにします。EN と IO0 を自動で操作できないものは、
IO0 を GND に落としたまま EN を GND に一瞬落とすと書き込みモードに入ります（書き終わったら IO0 を離して EN をもう一度落とす）。

> **FLINT ESP Programmer R3 がなくても書き込みはできますが、その場合の書き込み回路はご自身で用意してください。**
> また、その場合の書き込み方法についてのサポートは行っていません。

音声（J2 と 3.5mm ステレオジャック）:

| ジャック | SoM |
|---|---|
| Tip（先端、L） | J2-3 AOUT_L |
| Ring（中間、R） | J2-2 AOUT_R |
| Sleeve（根元、GND） | J2-4 GND |

PCM5102A の出力は GND 基準なので、コンデンサを挟まずに直接つなげます。

MIDI（M5Stack MIDI Unit Mini の GROVE と J2）:

| GROVE の線 | SoM | 備考 |
|---|---|---|
| 黄（MIDI IN の受信データ） | J2-6 MIDI_RX | |
| 白（MIDI OUT へ送るデータ） | J2-5 MIDI_TX | ファームウェアは使っていないので、つながなくてよい |
| 赤（VCC） | J2-7 3V3 | ユニットの JP1 をショートして 3.3V で動かす |
| 黒（GND） | J2-1 GND | |

### 2. つなぐ

1. アダプタの J3（2.54mm 6 ピン）を FLINT のソケットに挿す。シルクの RST / RX / TX / 3V3 / IO0 / GND を FLINT 側の表記に合わせる（逆挿し注意）
2. SoM をアダプタに載せる。SoM の円弧の切り欠きを、アダプタのシルク枠の円弧（右下）に合わせる
3. アダプタの AUDIO ジャックにイヤホンを、GROVE に MIDI Unit Mini をつなぐ。MIDI Unit Mini の MIDI IN に、MIDI 機器の MIDI OUT をつなぐ
4. FLINT を PC に USB でつなぐ。これで SoM に電源が入り、起動する

### 3. 鳴らす

#### 3-1. MIDI 機器から

MIDI 機器で鍵盤を弾けば鳴ります。

- チャンネル 10 はドラム、それ以外のチャンネルは GM の音色（既定は 1 番 Acoustic Grand Piano）
- 音色はプログラムチェンジで選ぶ。**この README の音色番号は 1 始まり**（GM の表記どおり）。
  プログラムチェンジで送る値は「番号 − 1」になる（例: 41 番 Violin → `C0 28`）
- 全体の初期化は GM System On（`F0 7E 7F 09 01 F7`）。全チャンネルと音量・エフェクトが既定値に戻る
- 使えるコントロールチェンジは下の「MIDI 仕様」を参照

#### 3-2. PC から（MIDI 機器なし）

FLINT のシリアルポート（コンソール、**115200bps**）は、文字のコマンドと生の MIDI バイトの両方を受け付けます。
0x80 以上のバイトで始まるものは MIDI として扱われます。

シリアルポート名の例:

| OS | ポート名 |
|---|---|
| macOS | `/dev/cu.usbserial-XXXXXXXX`（`/dev/tty.*` ではなく `/dev/cu.*` を使う） |
| Windows | `COM3` など（デバイスマネージャーの「ポート (COM と LPT)」で確認） |
| Linux | `/dev/ttyUSB0` など |

Linux で `Permission denied` になるときは、自分を `dialout` グループに入れて、ログインし直します
（`sudo usermod -aG dialout $USER`。Arch 系などでは `uucp` グループ）。

ターミナルソフト（Tera Term、`screen`、Arduino IDE のシリアルモニタなど）を 115200bps で開いてから、
SoM をリセットすると起動ログが出ます。リセットは、アダプタを使っていれば USB をつなぎ直す、直接つないでいれば EN（J1-3）を GND に一瞬落とします。

```
=== ESP32-minimum-S3 GM Sound Module ===
...
[3] sf2data mmap OK (5969788 bytes, partition 32374784 bytes @0x120000)
[4] SF2 loaded, free heap=...
...
Ready
```

`Ready` のあとに `t` を送るとテストノート（C4）が鳴ります。ほかのキーは下の「コンソール操作」を参照してください。

Python から MIDI を送る例（[pyserial](https://pypi.org/project/pyserial/) を使う。4-1 で作った仮想環境に `pip install pyserial` で入れ、その仮想環境の Python で実行する）:

```python
import serial, time
port = serial.Serial("/dev/cu.usbserial-XXXXXXXX", 115200)   # Windows なら "COM3" など
port.write(bytes([0xC0, 40]))          # ch1 の音色を 41 番 Violin に（値は番号 - 1）
port.write(bytes([0x90, 60, 100]))     # ch1 ノートオン C4、ベロシティ 100
time.sleep(1)
port.write(bytes([0x80, 60, 0]))       # ノートオフ
port.close()
```

ターミナルソフトでポートを開いたまま実行すると、どちらかが読めなくなるので、先に閉じておきます。ポートを開いても SoM はリセットされません。

### 4. SoundFont を差し替える

SoundFont はフラッシュの **0x120000** 番地からそのまま置きます。ファームウェアは起動時にファイルの先頭からサイズを読み、
その分だけ使います。そのため、**SF2 ファイルを 0x120000 に書き込むだけで差し替わります**。ファームウェアの書き直しやビルドは要りません。

#### 4-1. 必要なソフト（この組み合わせで確認済み）

| ソフト | バージョン | 入れ方 |
|---|---|---|
| Python | 3.10 以降 | [python.org](https://www.python.org/) など |
| **esptool** | **5.x**（書き込みまで確認したのは 5.0.2 と 5.6.0。2026-11-17 時点で pip で入るのは 5.6.0） | 下のとおり、Python の仮想環境（venv）に入れる |
| USB シリアルのドライバ | FLINT は FT231X（FTDI） | macOS / Linux は不要。Windows は通常自動で入る |

esptool の入れ方。macOS（Homebrew の Python）や最近の Linux では、`pip install` をそのまま実行すると
`externally-managed-environment` のエラーで止まるので、仮想環境を作って入れます。

macOS / Linux:

```bash
python3 -m venv ~/esptool-venv
~/esptool-venv/bin/pip install "esptool>=5,<6"
source ~/esptool-venv/bin/activate     # ターミナルを開くたびに実行する。これで esptool コマンドが使える
esptool version                        # v5.x と出れば OK
```

Windows（コマンドプロンプト）:

```bat
py -m venv %USERPROFILE%\esptool-venv
%USERPROFILE%\esptool-venv\Scripts\pip install "esptool>=5,<6"
%USERPROFILE%\esptool-venv\Scripts\activate
esptool version
```

> **esptool 4.x は使わないでください。** 4.5.1 では、16MB を超える位置への書き込みが下位 16MB に重ね書きされ、
> SoundFont だけでなくファームウェアまで壊れることを確認しています（2026-10-16）。最後の照合で
> `MD5 of file does not match data in flash!` になります。5.x では起きません。
> コマンドの名前も、5.x は `write-flash`（ハイフン）、4.x は `write_flash`（アンダースコア）と違います。

#### 4-2. 書き込む

**シリアルターミナルを閉じてから**実行します（ほかのソフトがポートを開いていると書き込めません）。

```bash
esptool --chip esp32s3 --port /dev/cu.usbserial-XXXXXXXX --baud 3000000 \
  write-flash --flash-size 32MB 0x120000 data/TimGM6mb.sf2
```

- Windows では `--port COM3` などにする。コマンドプロンプトでは行末の `\` が使えないので、`\` を消して 1 行につなげる
- `--flash-size 32MB` を必ず付ける。付けないと 16MB を超える位置に書けない
- FLINT が書き込みモードへの切り替えとリセットを自動でするので、ボタン操作は要らない
- 最後に `Hash of data verified.` と出れば成功。終わると自動でリセットされ、新しい SoundFont で起動する

所要時間（3Mbps、FLINT ESP Programmer R3）:

| ファイル | サイズ | 時間（実測） |
|---|---:|---:|
| `data/TimGM6mb.sf2` | 5,969,788 B | 約 40〜50 秒（esptool 5.6.0 で 42 秒、5.0.2 で 49〜54 秒） |
| `data/GeneralUser-GS.sf2`（4-6 で入手したもの） | 32,319,396 B | 約 6 分半（392 秒） |

途中で `chip stopped responding` などで止まったら、同じコマンドをもう一度実行するか、`--baud 921600` に下げます。
3Mbps に対応しない USB シリアル（CP2102 など）では 921600 か 460800 にします（460800 だと GeneralUser GS で約 11 分半）。

#### 4-3. 確認する

シリアルターミナルを 115200bps で開いて、起動ログを見ます。

| ログ | 意味 |
|---|---|
| `[3] sf2data mmap OK (<サイズ> bytes, ...)` | 書いたファイルのサイズと一致すれば OK |
| `[4] SF2 loaded` → `Ready` | 読み込み成功 |
| `ERROR: No SF2 in flash.` | 0x120000 に SF2 がない（番地の書き間違いなど） |
| `ERROR: SF2 (...) is larger than sf2data partition` | ファイルが大きすぎる（下の条件を参照） |
| `ERROR: SF2 parse failed` | SF2 として読めない（壊れている、SF2 ではない） |

#### 4-4. 使える SoundFont の条件

- **SF2 形式**（SoundFont 2.0x）であること。**SF3**（サンプルを Ogg Vorbis で圧縮した形式）は鳴らない
- サイズが **32,374,784 B（約 30.9MB）以下**であること
- サンプルは 16bit として鳴らす（24bit の下位 8bit `sm24` は使わない）。サンプルレートは何でもよい
- サンプルの数（`shdr`）だけ RAM を使う（1 つ 46 B）。TimGM6mb は 520 個、GeneralUser GS は 920 個。
  起動ログの `free heap` が数十 KB 以上残ることを目安にする
- エンジンが対応していない機能（LFO、モジュレータなど）は無視される。詳しくは下の「音源エンジン」を参照

小さいファイルから大きいファイルへ、その逆へも、どちらでも書き換えられます。後ろに残った古いデータは読まれません。

#### 4-5. 用意してある SoundFont

| ファイル | サイズ | ライセンス | 備考 |
|---|---:|---|---|
| `data/TimGM6mb.sf2` | 5,969,788 B | GPL-2（`data/TimGM6mb_LICENSE.txt`） | **既定**。入手元は MuseScore |
| [GeneralUser-GS.sf2](https://github.com/mrbumpy409/GeneralUser-GS/blob/97049183643d5fc5a9322a69c5b09efb667c6c3a/GeneralUser-GS.sf2) | 32,319,396 B | [GeneralUser GS License v2.0](https://github.com/mrbumpy409/GeneralUser-GS/blob/97049183643d5fc5a9322a69c5b09efb667c6c3a/documentation/LICENSE.txt) | リポジトリには含めていない。リンク先から入手する（4-6） |

元の TimGM6mb に戻すときは、4-2 のコマンドをそのまま実行します。

#### 4-6. GeneralUser GS を使う

音は GeneralUser GS v2.0.3（32,319,396 B）のほうが上です。既定では書き込まないので、このリポジトリには含めていません。
次の手順で入手して書き込みます。

1. [GeneralUser-GS.sf2 のページ](https://github.com/mrbumpy409/GeneralUser-GS/blob/97049183643d5fc5a9322a69c5b09efb667c6c3a/GeneralUser-GS.sf2)を開き、右上のダウンロードボタン（Download raw file）で保存する
2. 保存したファイルを `data/GeneralUser-GS.sf2` に置く
3. 4-2 と同じ手順で書き込む

```bash
esptool --chip esp32s3 --port /dev/cu.usbserial-XXXXXXXX --baud 3000000 \
  write-flash --flash-size 32MB 0x120000 data/GeneralUser-GS.sf2
```

- リンクは、動作を確かめた版（上流の commit `9704918`、git blob `298b552d`）に固定してある。最新版は[作者のサイト](https://www.schristiancollins.com/generaluser.php)か[上流のリポジトリ](https://github.com/mrbumpy409/GeneralUser-GS)にある
- ライセンスは[上流の `documentation/LICENSE.txt`](https://github.com/mrbumpy409/GeneralUser-GS/blob/97049183643d5fc5a9322a69c5b09efb667c6c3a/documentation/LICENSE.txt)。音楽制作（商用も含む）やソフトへの組み込みに使える。ハードウェア製品への組み込みは、禁止ではなく、明記がない（下の「SoundFont について」）
- `data/GeneralUser-GS.sf2` は `.gitignore` 済みなので、置いてもコミットされない

---

## ファームウェアをビルドして書き込む

SoM のファームウェア自体を書き換えるときの手順です。SoundFont だけ差し替えるなら要りません。

### 確認済みの環境

| ソフト | バージョン | 備考 |
|---|---|---|
| PlatformIO Core | 6.1.18 | VS Code の PlatformIO IDE 拡張でも、CLI（`pip install platformio`）でもよい |
| プラットフォーム | **pioarduino platform-espressif32 54.03.21-2** | `platformio.ini` で URL を固定してある。初回ビルドで自動的に入る |
| Arduino core（ESP32） | 3.2.1（ESP-IDF 5.4） | プラットフォームが自動的に入れる |
| esptool | 5.0.2 | プラットフォームが自動的に入れる（`pio run -t upload` が使う）。4.x だと 16MB 超の書き込みが壊れる（4-1） |
| OS | macOS（Apple Silicon） | |

> PlatformIO 公式のプラットフォーム（`platform = espressif32`、6.x）ではビルドできません。
> 16MB を超えるフラッシュを読むための設定（`custom_sdkconfig`）が pioarduino 版でしか使えないためです。
> `platformio.ini` の `platform =` の行は変えないでください。

2026-11-04 に、空の `PLATFORMIO_CORE_DIR` からこの手順でビルドが通ることを確認しました（`git clone` 直後と同じ状態）。

### 手順

1. `platformio.ini` の `upload_port` と `monitor_port` を、自分のシリアルポート名に書き換える
   （macOS は `/dev/cu.usbserial-XXXXXXXX`、Windows は `COM3` など、Linux は `/dev/ttyUSB0` など。3-2 の表を参照）
2. ビルドして書き込む。VS Code の拡張を使う場合は、左の PlatformIO のアイコン →
   PROJECT TASKS → esp32-minimum-s3 → General の **Build** と **Upload** が、下の 2 つのコマンドにあたる。
   コマンドで打つときは、VS Code のコマンドパレットの「PlatformIO: New Terminal」で開いたターミナルなら `pio` が使える

   ```bash
   pio run              # ビルド
   pio run -t upload    # ブートローダ（自前） + パーティション表 + ファームウェアを書き込む
   ```

   - **初回のビルドは時間がかかる**。パッケージのダウンロードに加えて、Arduino の ESP-IDF ライブラリをこのプロジェクトの設定で作り直すため
     （ダウンロード後のビルドが約 2 分。`~/.platformio` が約 6GB 増える）。2 回目からは数秒〜数十秒
   - `esp_idf_size: error: unrecognized arguments: --ng` と出るが、サイズ表示の警告だけで、ビルドは `[SUCCESS]` になる
   - 書き込み速度は 3Mbps（`upload_speed`）。USB シリアルが対応していなければ 921600 などに下げる
3. SoundFont がまだ書き込まれていなければ、4-2 の手順で書き込む。`pio run -t upload` は SoundFont の領域には触らない

ファームウェアは約 360KB で、`pio run -t upload` は書き込みと照合を含めて約 10 秒で終わります（2026-11-09 の実測で 8〜10 秒）。

### 新しい基板にまとめて書き込む

自分でビルドしたファームウェアを何も書き込まれていない SoM に書くときは、`tools/flash_all.sh` で必要なものを 1 回で書き込めます。
ブートローダ・パーティション表・boot_app0・ファームウェア・SoundFont の 5 つを、1 回の接続で書き込みます。
**macOS / Linux 用**（bash）です。Windows では、`pio run` のあとに esptool（4-1）で同じことを 1 行で書きます（`COM3` は自分のポートにする）。

```bat
esptool --chip esp32s3 --port COM3 --baud 3000000 write-flash --flash-mode dio --flash-freq 80m --flash-size 32MB 0x0 .pio\build\esp32-minimum-s3\bootloader.bin 0x8000 .pio\build\esp32-minimum-s3\partitions.bin 0xe000 %USERPROFILE%\.platformio\packages\framework-arduinoespressif32\tools\partitions\boot_app0.bin 0x10000 .pio\build\esp32-minimum-s3\firmware.bin 0x120000 data\TimGM6mb.sf2
```

`boot_app0.bin` が見つからないときは、`framework-arduinoespressif32@src-…` のような名前のフォルダを探します。
`--flash-mode dio` は書き間違いではありません。起動の最初は DIO で読み、ブートローダが QIO に切り替えます（`pio run -t upload` と同じ指定）。

```bash
pio run                  # 先にビルドしておく（.pio/build/ のファームウェアを使う）
tools/flash_all.sh       # SoundFont は data/TimGM6mb.sf2
tools/flash_all.sh data/GeneralUser-GS.sf2   # 別の SoundFont を書くとき（4-6 で入手したもの）
```

- ポートは `platformio.ini` の `upload_port` を使う。変えるときは `PORT=/dev/cu.usbserial-XXXXXXXX tools/flash_all.sh`
- 1 枚あたり約 1 分 15 秒（TimGM6mb、3Mbps、2026-11-09 に 5 枚で 1 分 14 秒〜1 分 16 秒）。ほとんどが SoundFont の書き込み
- 最初に、書き込むファームウェアと SoundFont の MD5 を表示する。何枚も書くときに、全部同じものが入ったかを確かめられる
- シリアルターミナルなど、ポートを開いているソフトは先に閉じる
- esptool は PlatformIO に入っている 5.x を探して使う（pioarduino の更新でディレクトリ名が変わることがあるため、毎回探す）
- 5 つとも `Hash of data verified.` と出れば成功。終わると自動でリセットされて起動する

起動したかは、書き込みのあとにシリアルターミナルを開いて、約 0.5 秒ごとの `[perf]` 行が出ているかで確かめます。
SoundFont が読めないとエラーで止まるので、`[perf]` が出ていれば起動まで成功しています。
起動ログを最初から見たいときは、ターミナルを開いてから EN（リセット）を押します。

### 注意: 共有ライブラリの書き換え

`custom_sdkconfig` を使うと、pioarduino は `~/.platformio/packages/framework-arduinoespressif32-libs` を
この設定で作り直したもので**置き換えます**。`custom_sdkconfig` のない別のプロジェクトをビルドすると元に戻され、
交互にビルドすると毎回ダウンロードと作り直しが走ります。

ビルドすると、プロジェクト直下に `CMakeLists.txt` `sdkconfig.defaults` `sdkconfig.esp32-minimum-s3`
`managed_components/` `dependencies.lock` が作られます（`.gitignore` 済み）。

---

## 詳細

### ハードウェア

| 機能 | GPIO | 備考 |
|------|------|------|
| I2S BCK | 5 | → PCM5102A BCK |
| I2S LRCK | 6 | → PCM5102A LRCK |
| I2S DOUT | 7 | → PCM5102A DIN |
| MIDI IN | 18 | UART1 RX, 31250bps（J2-6） |
| MIDI OUT | 17 | UART1 TX（J2-5、未使用） |
| コンソール | 43 / 44 | UART0 TXD0 / RXD0, 115200bps（J1-5/6） |

PCM5102A は SCK=GND の BCK PLL モードなので、MCLK は出力しません。

前版 ESP32-minimum-Soundfont（ESP32-S3-PICO-1、内蔵 8MB フラッシュ。未公開）からの派生で、
音源エンジン・ピン割当・MIDI 仕様は同じです。違うのはフラッシュまわりです。

| | 前版 ESP32-minimum-Soundfont | この版 |
|---|---|---|
| MCU | ESP32-S3-PICO-1（フラッシュ 8MB 内蔵） | 無印 ESP32-S3（フラッシュ / PSRAM なし） |
| フラッシュ | 内蔵 8MB | 外付け GD25Q256E 32MB（QSPI） |
| PSRAM | 8MB Octal（音源では未使用） | なし |
| SoundFont の位置 | 0x190000 | **0x120000** |
| ブートローダ | Arduino の既製品 | **自前ビルド**（16MB 超のキャッシュ対応） |

### 32MB フラッシュの扱い

エンジンは SF2 をフラッシュの mmap でコピーせずに参照します。そのため、16MB を超える位置にあるデータもキャッシュ経由で読める必要があります
（GeneralUser GS は 16MB を超える）。ESP32-S3 + Quad Flash でこれをするには、ESP-IDF の**実験的機能**
`CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH` が要ります（`CONFIG_IDF_EXPERIMENTAL_FEATURES` 必須）。
ESP-IDF の 32bit アドレス対応リストに GD25Q256 / W25Q256 があります。

```mermaid
flowchart LR
    A["platformio.ini<br/>custom_sdkconfig"] -->|Arduinoライブラリを再ビルド| B["アプリ<br/>firmware.bin"]
    C["tools/bootloader-32mb<br/>ESP-IDFプロジェクト"] -->|make_bootloader.sh| D["variants/esp32-minimum-s3/<br/>bootloader.bin"]
    D -->|書き込み時に使われる| E["0x0"]
    B --> F["0x10000"]
```

- **アプリ側**: `platformio.ini` の `custom_sdkconfig` で設定する。pioarduino が Arduino の IDF ライブラリをこの設定で作り直す
- **ブートローダ側**: 16MB 超のキャッシュ設定（`bootloader_flash_32bits_address_map_enable`）は、**ブートローダの中でしか行われない**。
  Arduino の既製ブートローダではこの設定が無効なので、`tools/bootloader-32mb/`（ESP-IDF だけの空プロジェクト）でビルドしたものを
  `variants/esp32-minimum-s3/bootloader.bin` に置いてある。Arduino のビルドは、バリアントに `bootloader.bin` があるとそれを書き込む。
  作り直すときは `tools/bootloader-32mb/make_bootloader.sh`
- **起動時の確認**: `main.cpp` は、mmap した SF2 の末尾 16 バイトを `esp_partition_read`（キャッシュを通らない直読み）と比べ、
  違えば止まる。32bit アドレスのキャッシュ設定が効いていないと、16MB 超が正しく読めない可能性があるため
- **MMU**: SF2 はパーティション全体ではなく、RIFF ヘッダのサイズ分だけ mmap する。64KB ページ 512 枚（32MB）のうち、
  GeneralUser GS で約 494 枚、アプリのコード / 定数で約 6 枚を使う

2026-10-16 の実機確認: 起動ログで `SPI Mode: QIO / 80MHz / Flash Size: 32MB` と `[3] sf2data mmap OK`（末尾照合も通過）。
GeneralUser GS で、サンプルがすべて 16MB 超にある音色（Violin、Fast Strings、Trumpet など 65 音色）も鳴ることを確認した。

#### パーティション（`custom_partitions.csv`）

| 名前 | オフセット | サイズ | 内容 |
|---|---|---|---|
| nvs | 0x9000 | 0x5000 | |
| app0 | 0x10000 | 0x110000（1,088KB） | ファームウェア（約 360KB） |
| sf2data | 0x120000 | 0x1EE0000（末尾まで、32,374,784 B） | SoundFont |

#### 書き込みについての記録

- esptool 4.5.1（PlatformIO 公式プラットフォームに同梱）では、16MB を超える位置への書き込みが下位 16MB へ重ね書きされた
  （0x1800000 用のデータが 0x800000 に消去なしで書かれ、両方の AND になっていた。2026-10-16）。
  重ね書きはブートローダとアプリの領域（0x0〜）にも及ぶので、起きたらファームウェアも書き直す
- 書き込みは 3Mbps まで通る（2026-10-17、FLINT ESP Programmer R3）。照合は esptool 自身のハッシュ確認で足りる。
  3Mbps で 1 回だけ `chip stopped responding` が出たが、その後の 7 回では再現しなかった
- シリアルターミナルでポートを開いたまま、別に起動した esptool で RTS リセット（`--before no-reset --after hard-reset`）をすると、
  ターミナル側の読み取りが終わり、SoM も EN を押すまで起動しなかった（2026-11-09。書き込みモードに入ったままと思われる）。
  起動ログを取るときは、ターミナルを開いてから EN を押す
- `read-flash` は 460800 / 921600bps でデータ欠け（`Corrupt data`）になった（原因は未調査）。読み出して確認するときは 115200bps にする

### SoundFont について

#### TimGM6mb（既定）

- 入手元は MuseScore（musescore-old の `mscore/share/sound/TimGM6mb.sf2`）。`data/TimGM6mb.sf2` は、その commit 90c33ef のファイルと同一（git blob `e5f72e60`）
- 著作権表記とライセンスは、Debian パッケージ `timgm6mb-soundfont` の記載による（GPL-2、`data/TimGM6mb_LICENSE.txt`）
- 前版 ESP32-minimum-Soundfont の標準

#### GeneralUser GS v2.0.3

- **このリポジトリには含めていない**。入手元: https://github.com/mrbumpy409/GeneralUser-GS （動作を確かめたのは commit `9704918` のファイル、git blob `298b552d`。入手の手順は 4-6）
- ライセンス: 上流の `documentation/LICENSE.txt`。自分の音楽制作には商用も含めて制限なし、ソフトへの組み込みと改変も可。
  ハードウェア製品への組み込みは、**禁止されているわけではなく、明記がないだけ**。
  念のため作者に問い合わせ中（2026-10-20、2026-11-02 に再送）で、返事が来るまでは既定を TimGM6mb にしている
- この基板で 16MB 超の扱いを整えたのは、これを 32MB フラッシュに入れるため（上記）。性能の実測値は GeneralUser GS で取っている

### 音源エンジン

- 48kHz / ステレオ / 1 ブロック 256 フレーム（約 5.33ms）、最大 128 ボイス
- ボイスの計算を Core0 と Core1 で半分ずつ分担する（2 コアレンダ）。MIDI はオーディオタスク（Core0）でまとめて処理する
- 対応する MIDI メッセージ: ノートオン / オフ、プログラムチェンジ、ピッチベンド、コントロールチェンジ、システムエクスクルーシブ（下記）。
  アフタータッチ（ポリ / チャンネル）は受けるが何もしない
- SF2 の対応範囲
  - サンプル再生（ループ、ルートキー、チューニング、ベロシティ / キーレンジ、排他クラス）、音量エンベロープ、パン、リバーブ / コーラス送り
  - プリセット階層のジェネレータは楽器ゾーンの値に足し込む（SF2 2.04 §9.4）。`test/test_preset_gens.cpp` で全プリセットを照合
  - モジュレーションエンベロープは、ピッチ（modEnvToPitch）とカットオフ（modEnvToFilterFc）に使う。
    GeneralUser GS には、coarseTune で下げたサンプルを modEnvToPitch で戻して音程を合わせている音色がある
    （Ocarina、Bagpipes、効果音など）。`test/test_modenv_pitch.cpp`
  - フィルタ: SF2 2.04 の 2 極レゾナンス付きローパス（RBJ 型、転置直接形 II）。
    カットオフは initialFilterFc + modEnv→カットオフ + CC#74、レゾナンスは initialFilterQ + CC#71。
    Q の換算は FluidSynth と同じ（Q[dB] = 値/10 - 3.01）。Q>1 のときだけ、通過域を 1/√Q 倍にして山の高さを抑える。
    係数は 64 サンプルごとに、カットオフが 1 セント以上変わったときだけ表引きで計算し直す。
    カットオフ最大・レゾナンス 0 のボイスは計算しない（`Voice::filterNeeded`）。`test/test_filter.cpp` で理論値と照合
  - **使わないもの**: LFO のジェネレータ（ビブラート、LFO→カットオフなど）は読むだけで使わない。モジュレータ（pmod / imod）も使わない
  - バンクは `(CC0<<7)|CC32`。GS のバリエーション音色（CC0=8 など）がなければ bank 0 にフォールバックする
- RAM: サンプルヘッダ（shdr）だけを RAM へコピーし、それ以外はフラッシュから直接読む。TimGM6mb で 23.9KB、GeneralUser GS で 42.3KB

### 性能

ESP32-S3 @240MHz / 48kHz / 256 フレームで、**予算は 5,333µs / ブロック**です。

#### 音切れを避けるための同時発音数の制限

**音切れはハードとして致命的なので、発音数を減らしてでも避けます**（`Soundfont::adaptPolyphony`）。

- 1 ブロックの処理が予算の 85% を超えたら、75% に収まる数まで同時発音数の上限を下げ、超えた分のボイスを止める
  （リリース中の小さい音から。-50dB 未満はすぐ、それ以外は 10ms でフェード）。止めたあと 3 ブロックは次の判断を待つ
- 65% 未満が続いたら、約 85ms ごとに 1 ずつ 128 まで戻す
- 上限に達しているときの新しいノートは、ほかのボイスを奪う
- 出力の DMA は 8 ブロック分（約 43ms）あるので、1 ブロックだけ予算を超えても音は切れない

最悪条件（高音域、ドラム以外の 15ch に分散、CC91=80 / CC93=80）、GeneralUser GS での実測（2026-11-02）:

| 条件（負荷制御あり） | 上限 | 最大 | 音切れ |
|---|---:|---:|---:|
| Synth Brass 2（全ボイスにフィルタ）を 128 ボイスまで足していく | 58 | 4,288µs (80%) | 0 |
| Fast Strings（フィルタなし）を 128 ボイスまで | 99 | 4,312µs (81%) | 0 |
| 無音から Synth Brass 2 を 45 ノート（約 135 ボイス）同時に | 60 | 1 ブロックだけ 137%、以後 90% 以下 | 0 |

負荷制御を切った（コンソールの `l`）場合:

| 条件 | 64 ボイス | 96 ボイス | 128 ボイス |
|---|---:|---:|---:|
| Fast Strings（このゾーンはフィルタなし） | 3,494µs (66%) | 4,205µs (79%) | 4,970µs (93%) |
| Fast Strings + CC#74=40（全ボイスにフィルタ） | 4,151µs (78%) | 5,162µs (97%) | **6,288µs (118%)** |
| Synth Brass 2（SF2 で全ボイスにフィルタ） | 4,604µs (86%) | **5,707µs (107%)** | **6,899µs (129%)** |

負荷制御を切ると、96 ボイスで 32 回、128 ボイスで 136 回、45 ノート同時で毎回 110 回以上の音切れが出ます。
フィルタ 1 段で、128 ボイスあたり約 +1,300µs 増えます。帰還（前の出力を待つ計算）が律速です。

音切れは、I2S の送信キューが空になったイベント（`on_send_q_ovf`）で数え、`[perf]` 行の `under=` に出します。`lim=` は今の上限です。

#### 速くするためにしたこと

1 コア・64 ボイスの旧実装（1ch・リバーブで 4,147µs）から、次の 3 つで約 2.8 倍にしました。

1. **送り（リバーブ / コーラス）をまとめて掛ける**: チャンネル内で送り量の同じボイスを作業バッファに足してから、組ごとに 1 回だけ振り分ける（`Soundfont::renderVoices`）
2. **2 コアレンダ**: `prepareRender` → Core0 / Core1 が偶数 / 奇数番のボイスを計算 → `finishRender` でエフェクトと出力
3. **コーラスの読み出し位置の計算を L/R で共用**: 1 ブロック約 680µs → 約 370µs

コンソールの `m` で 1 コアレンダに切り替えられます（比較測定用）。1 コアでは 128 ボイスが予算に収まらないので、常用は 2 コアです。

### コンソール操作（115200bps）

| キー | 動作 |
|------|------|
| `?` | チップ情報・設定の表示 |
| `d` | MIDI イベントログの ON/OFF（既定 OFF） |
| `t` | テストノート C4 |
| `x` | 全チャンネル音停止 |
| `m` | 1 コア / 2 コアレンダの切り替え（比較測定用、既定は 2 コア） |
| `l` | CPU 負荷による同時発音数の制限の ON/OFF（比較測定用、既定 ON。OFF だと音切れしうる） |
| `R` | 全チャンネルと出力段を初期値へ（GM System On と同じ） |
| `r` | 再起動 |

約 0.5 秒ごとに `[perf]` 行（処理時間、ボイス数、上限、音切れの回数）が出ます。

> **注意**: `d` で MIDI ログを ON にしたまま演奏すると、115200bps のシリアル出力がオーディオタスクを止めて、音切れの原因になります。切り分けのときだけ ON にしてください。

### MIDI 仕様

GM の標準的なコントロールチェンジに加えて、実機を調整するための非標準の CC があります。

| CC# | 機能 | 既定 |
|-----|------|------|
| 71 | レゾナンス（SF2 の値に (値-64)×5cB を足す。1 刻み 0.5dB） | 64 |
| 74 | カットオフ（SF2 の値に (値-64)×100 セントを足す。1 刻み半音） | 64 |
| 85 | SF2 ゾーン別センド率の適用量 | 0 |
| 87 | マスターボリューム（64=0dB、±24dB） | 64 |
| 89 | ドライレベル（64=既定、16 刻みで ±6dB、0=無音） | 64（=0.535） |
| 90 | リバーブ ウェットゲイン（64=既定、16 刻みで ±6dB、0=無音） | 64（=0.504） |
| 94 | リリースタイム上限 | 127 |
| 95 | リバーブ ステレオ幅 | 102（=0.8） |
| 102 | リバーブの長さ（ルームサイズ = 1.25 × 値/64） | 64（=1.25、RT60 約 2.9 秒） |

CC#89 / 90 / 102 は **64 が既定値**（GM System On で戻る値）です。既定のドライ / ウェットは、2026-11-02 に GeneralUser GS を実機で聴いて決めました（CC#91=90 で確認）。

CC#102 の値と残響時間（ホストで実測した RT60）:

| CC#102 | 16 | 32 | 48 | **64** | 80 | 96 | 112 | 127 |
|---|---|---|---|---|---|---|---|---|
| RT60 | 0.9 秒 | 1.5 秒 | 2.2 秒 | **2.9 秒** | 3.6 秒 | 4.3 秒 | 5.0 秒 | 5.7 秒 |

値を変えるとリバーブのバッファを作り直すので、**鳴っている残響はその場で途切れます**。曲の頭で設定する使い方を想定しています
（同じ値を送り直したときは何もしない）。

リバーブとコーラスは**並列**で、リバーブにはボイスの原音（CC#91 の送り）だけが入ります。コーラスの出力はリバーブを通りません。

#### ドラムの個別設定（NRPN、GS 互換）

ドラムのチャンネル（bank 128。既定は ch10）で、ノートごとに音量・パン・送り量を変えられます。
`CC#99`（NRPN MSB）にパラメータ、`CC#98`（NRPN LSB）にノート番号、`CC#6`（Data Entry）に値を送ります。

| NRPN MSB | 機能 | 値 | 既定 |
|---|---|---|---|
| `1Ah` (26) | 音量 | 0-127（値/127 倍。127=SF2 のまま） | 127 |
| `1Ch` (28) | パン | 0=ランダム、1-127=左〜右（64=中央） | SF2 のまま |
| `1Dh` (29) | リバーブ送り | 0-127（CC#91 の送りに値/127 を掛ける） | 127 |
| `1Eh` (30) | コーラス送り | 0-127（CC#93 の送りに値/127 を掛ける） | 127 |

例: ch10 のスネア（ノート 38）の音量を半分にする → `B9 63 1A` `B9 62 26` `B9 06 40`

- 反映されるのは次のノートオンから（鳴っている音は変わらない）
- Reset All Controllers（CC#121）では消えない。GM System On で初期値へ戻る
- CC#101/100（RPN）を送ると、Data Entry の宛先が RPN に戻る。最後に選んだほうが有効

#### システムエクスクルーシブ

| メッセージ | バイト列 |
|-----------|---------|
| GM System On | `F0 7E 7F 09 01 F7` |
| GM2 System On | `F0 7E 7F 09 03 F7` |
| Master Volume | `F0 7F 7F 04 01 ll mm F7` |

GM System On で、**全チャンネルと出力段が初期値へ戻ります**（モノ / ポリモード、バンク、プログラム、上記の調整用 CC、ドラムの個別設定すべて）。
コンソールの `R` キーでも同じことができます。リバーブのステレオ幅だけは、リセット後に `config.h` の `REVERB_WIDTH` が再び適用されます。

### ファイル構成

| パス | 内容 |
|------|------|
| `src/main.cpp` | MIDI 受信・オーディオタスク・コンソール・起動時の SF2 の確認 |
| `src/audio_out.{h,cpp}` | オーディオ出力の HAL。ESP-IDF の `i2s_std` を直接使う |
| `include/config.h` | ピン配置とオーディオ設定 |
| `lib/ESP32Soundfont/` | 音源エンジン（Cardputer 版がベース。2 コアレンダ対応。M5 依存なし） |
| `data/` | SoundFont（TimGM6mb）とそのライセンス。GeneralUser GS は含めない（4-6） |
| `custom_partitions.csv` | パーティション表 |
| `variants/esp32-minimum-s3/` | 自前ビルドのブートローダとピン定義 |
| `tools/bootloader-32mb/` | ブートローダを作り直すための ESP-IDF プロジェクト |
| `tools/flash_all.sh` | 新しい基板へ、ブートローダ〜SoundFont をまとめて書き込む（macOS / Linux） |
| `tools/` | SF2 エンベロープ編集（CLI / GUI）、GM 音源マップ生成 |
| `LICENSE` / `THIRD_PARTY_NOTICES.md` | このリポジトリのライセンス（MIT）と、ほかのライセンスのもの |
| `test/` | PC で動く検証（フィルタ、同時発音数の制限、モジュレーションエンベロープ、プリセット階層、ドラムの個別設定、リバーブ） |

`audio_out.h` の 2 つの関数の裏にハード依存を閉じ込めてあるので、別の I2S DAC やボードへ載せ替えるときは、このファイルを実装し直します。

#### PC で動くテスト

各テストファイルの先頭にビルドコマンドがあります。例:

```bash
c++ -std=c++17 -O2 -ffast-math -I test/host -I lib/ESP32Soundfont/src -I include \
  test/test_filter.cpp lib/ESP32Soundfont/src/{Soundfont,Voice,SF2Parser,Reverb,Chorus}.cpp \
  -o /tmp/t && /tmp/t
```

---

## ライセンス

ソースコードとドキュメントは **MIT**（`LICENSE`）です。次のものは、それぞれのライセンスに従います（一覧は `THIRD_PARTY_NOTICES.md`）。

| もの | ライセンス |
|---|---|
| `data/TimGM6mb.sf2` | GPL-2（`data/TimGM6mb_LICENSE.txt`） |
| `lib/ESP32Soundfont/src/Reverb.{h,cpp}`（wararyo/CapsuleSampler から移植） | MIT（著作権表記は `THIRD_PARTY_NOTICES.md`） |
| GeneralUser GS（リポジトリには含めない） | 上流の `documentation/LICENSE.txt` |

### SoundFont とファームウェアの関係

TimGM6mb は GPL-2 ですが、ファームウェアは GPL になりません。SoundFont はファームウェアとは別のファイルで、
フラッシュの別のパーティション（`sf2data`、0x120000）に書き、ファームウェアが起動時にデータとして読むだけだからです。
ファームウェアのバイナリに SoundFont は入っておらず、どの SF2 を書いても動きます。
GPL-2 の第 2 条でいう、同じ記憶媒体に置いてあるだけ（mere aggregation）の関係です。

**この関係を崩さないこと。** SoundFont をファームウェアに埋め込む（`const` 配列にする、同じバイナリにリンクする）と、
一つの作品とみなされ、ファームウェアも GPL-2 になるおそれがあります。

### TimGM6mb を書き込んだ基板を配る・売るとき

SoundFont は GPL-2 のまま配ることになるので、次の 2 つを満たします。

1. **著作権表記とライセンス全文を渡す**。`data/TimGM6mb_LICENSE.txt` の内容を、説明書・同梱の紙・Web ページのどれかで示す
2. **同じ SoundFont を入手できるようにする**。SF2 はそれ自体が改変に使う形（GPL のいう「ソース」）なので、
   このリポジトリを公開してそこから取れるようにし、取得先の URL を説明書などに書く
   （条文どおりにするなら、3 年以上有効な書面での提供の申し出）

ファームウェアや基板の設計を GPL にする必要はありません。

> ここに書いたのは GPL-2 の条文と一般的な解釈にもとづく整理で、法的な助言ではありません。
