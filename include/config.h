#pragma once

// ============================================================
// ESP32-minimum-S3 SoM (無印ESP32-S3 + 外付けQSPIフラッシュ32MB + PCM5102A)
// ピン配置は KiCad_Private/ESP32-minimum-S3/README.md に合わせてある
// (割当は前版 ESP32-minimum と同じ)。
// ============================================================

// --- I2S (PCM5102A) ---
// PCM5102A設定: SCK=GND(BCK PLLモード) のため MCLK は出力しない
#define I2S_BCK_PIN   5    // → PCM5102 BCK  (U3 pin13)
#define I2S_LRCK_PIN  6    // → PCM5102 LRCK (U3 pin15)
#define I2S_DOUT_PIN  7    // → PCM5102 DIN  (U3 pin14)

// --- MIDI (UART1, J2コネクタ) ---
#define MIDI_RX_PIN   18   // J2 pin6
#define MIDI_TX_PIN   17   // J2 pin5
#define MIDI_BAUD     31250

// --- コンソール (UART0, J1コネクタ) ---
// TXD0=GPIO43 / RXD0=GPIO44。Arduinoの Serial が既定でこのピンを使う。
#define CONSOLE_BAUD  115200

// --- オーディオ ---
#define SAMPLE_RATE      48000
#define AUDIO_BUF_FRAMES 256    // 1ブロック約5.33ms
#define DMA_BUF_COUNT    8

// PCM5102Aはステレオライン出力なのでダウンミックスしない。
// (Cardputer ADV版はES8311がモノラルDACのため1だった)
#ifndef AUDIO_MONO_DOWNMIX
#define AUDIO_MONO_DOWNMIX 0
#endif

// リバーブのステレオ幅。ステレオ出力なので既定で有効にする。
#ifndef REVERB_WIDTH
#  if AUDIO_MONO_DOWNMIX
#    define REVERB_WIDTH 0.0f
#  else
#    define REVERB_WIDTH 0.8f
#  endif
#endif

// 2コアレンダ時の実測(README参照): 最悪条件(高音域・15ch分散・リバーブ+コーラス)でも
// 128ボイスで予算の約85%。1コア('m'で切替)に戻す場合は 64 程度が上限。
#ifndef MAX_POLYPHONY
#define MAX_POLYPHONY 128
#endif

// ボイス計算を Core0 と Core1 で半分ずつ分担する（0 で従来どおり Core0 のみ）。
// 起動後もコンソールの 'm' で切り替えられる（比較測定用）。
#ifndef DUAL_CORE_RENDER
#define DUAL_CORE_RENDER 1
#endif
