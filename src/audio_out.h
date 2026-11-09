#pragma once
#include <stdint.h>

// ============================================================
// オーディオ出力の抽象化レイヤ
//
// 音源エンジン(Soundfont::render)はバッファを埋めるだけで、I2Sには触れない。
// ハード依存はこの2関数の裏だけに閉じ込めてある。
//
// 現在の実装は ESP-IDF の i2s_std ドライバを直接叩く (audio_out.cpp)。
// ESP32-minimum の test-firmware で動作実証済みの設定を踏襲している。
//
// M5Stack製ボードへ載せ替える場合は、この2関数を M5.Speaker で実装し直せばよい。
// M5Unified の speaker_config_t は pin_bck / pin_ws / pin_data_out / i2s_port を
// 公開しているので、生のESP32-S3でも汎用I2S出力層として使える。
// ============================================================

/// I2Sを初期化する。stereo=false なら L+R をダウンミックスして両スロットへ書く。
bool audio_out_begin(uint32_t sampleRate, uint32_t bufFrames, bool stereo);

/// インターリーブされた int16 ステレオバッファを送出する。
/// DMAに空きができるまでブロックする（＝オーディオタスクのペースメーカーになる）。
/// 戻り値: 実際に送出したフレーム数。0 ならエラー。
uint32_t audio_out_write(const int16_t* stereo, uint32_t frames);

/// 前回読み出してからの音切れの回数（DMA の送信キューが空になり無音を出した回数）。
/// 読み出すとリセットされる。起動直後は書き込み開始前に数回数えることがある。
uint32_t audio_out_fetch_underruns();
