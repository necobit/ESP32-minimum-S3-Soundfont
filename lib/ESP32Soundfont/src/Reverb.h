#pragma once
#include <cstdint>

// シュレーダー・リバーブ (wararyo/CapsuleSampler の EffectReverb を移植)
// Original: Copyright (c) 2024 CapsuleSampler contributors, MIT License（全文は THIRD_PARTY_NOTICES.md）
// 構成: 4並列コムフィルター → バンドパス → 3直列オールパス×2系統(L/R) → 幅調整
// ESP32-S3 では EE.LDF.128 系の SIMD 命令で4サンプル同時処理する。
//
// ステレオ化の方針（コム共有・オールパス複製）:
//   反射の密度を作るコム部はメモリの95%(57KB)を占めるため1系統を共有し、
//   拡散を担うオールパス部(2.8KB)だけを左右で遅延長を変えて2系統持つ。
//   完全複製(+60KB)に対し +3KB 程度でステレオの広がりが得られる。
//   バンドパスはLTIなのでオールパスより前に置いても音色は変わらず、1個で済む。
//   setWidth(0.0)で左右を平均して従来どおりの完全モノラル出力に戻せる。
//
// process() の入出力契約は旧Freeverb実装と同じ:
//   入力 = センド済み信号、出力 = ウェット成分のみ（バッファを上書き）

// コム/オールパスフィルターの状態
// バッファ終端の後ろに4サンプル以上の余白が必要（SIMDが最大3サンプル書き越すため）
struct ReverbFeedbackFilter {
    float* bufferStart;
    float* cursor;
    float  g;           // フィードバック係数
    float* bufferEnd;   // bufferEnd - bufferStart = 遅延長（サンプル数、4の倍数）
};

// 双二次フィルターの状態
// アセンブリ言語からオフセット直指定でアクセスするため、メンバの順序を変えないこと
struct ReverbBiquadFilter {
    float in2;   // 2つ前の入力
    float in1;   // 1つ前の入力
    float out2;  // 2つ前の出力
    float out1;  // 1つ前の出力
    float f_in;
    float f_in1;
    float f_in2;
    float f_out1;
    float f_out2;
};

class Reverb {
public:
    Reverb();
    ~Reverb();

    void init(float sampleRate);
    void process(float* left, float* right, uint32_t numFrames);

    void setRoomSize(float size);  // 0.0-1.0: 遅延バッファ長 / 1.0-3.0: フィードバック増強で残響をさらに延長
    float getRoomSize() const { return roomSize_; }
    void setDamping(float damp);   // 0.0-1.0 → バンドパス中心周波数（高いほど暗い響き）
    void setBandwidth(float oct);  // バンドパス帯域幅(オクターブ, 0.5-6.0)。広いほど低域・高域まで響く
    void setWet(float wet);        // 0.0-8.0 → リバーブ出力レベル（クリップ注意）
    void setWidth(float width);    // 0.0=モノラル 〜 1.0=左右フル分離（既定1.0）

private:
    static constexpr int NUM_COMBS = 4;
    static constexpr int NUM_ALLPASS = 3;

    void configure();  // time_/damping からフィルター群を再構築（バッファもクリア）
    bool ensureScratch(uint32_t numFrames);

    ReverbFeedbackFilter combs_[NUM_COMBS] = {};
    ReverbFeedbackFilter allpassL_[NUM_ALLPASS] = {};
    ReverbFeedbackFilter allpassR_[NUM_ALLPASS] = {};
    ReverbBiquadFilter bandpass_ = {};

    float* memory_ = nullptr;      // 全フィルターの遅延バッファ（16バイトアライン）
    float* scratchIn_ = nullptr;   // ダウンミックス入力（16バイトアライン）
    float* scratchWet_ = nullptr;  // ウェット成分 L（16バイトアライン）
    float* scratchWetR_ = nullptr; // ウェット成分 R（16バイトアライン）
    uint32_t scratchSize_ = 0;

    float sampleRate_ = 48000.0f;
    float roomSize_ = 0.6f;        // setRoomSize に渡した値（クランプ後）
    float time_ = 0.64f;           // 0.11-1.0
    float gStretch_ = 1.0f;        // 1.0-3.0 残響時間の倍率(コムのフィードバック係数を g^(1/x) に引き上げる)
    float level_ = 1.0f;
    float bandpassFreq_ = 2500.0f;
    float bandWidthOct_ = 1.0f;
    float width_ = 1.0f;           // 0.0-1.0 ステレオ幅
    bool initialized_ = false;
};
