// シュレーダー・リバーブ (wararyo/CapsuleSampler の EffectReverb を移植)
// https://github.com/wararyo/CapsuleSampler
// Original: Copyright (c) 2024 CapsuleSampler contributors, MIT License（全文は THIRD_PARTY_NOTICES.md）
//
// 上流はモノラル。本実装はコム部を共有したままオールパス部のみ左右2系統に複製して
// ステレオ化している（詳細は Reverb.h のコメント）。
//
// 高速化の要点:
// - ESP32-S3 の SIMD 命令 (EE.LDF.128.IP / EE.STF.128.IP) で4サンプル同時処理
// - 遅延バッファの終端に4サンプルの余白を設け、リングバッファの折り返し判定を
//   ループ外に追い出す（ループ内は分岐なしの直線コード）
// - フィルター段はすべて float 直処理（int16との相互変換・クランプなし）

#include "Reverb.h"
#include <cstring>
#include <cstdlib>
#include <cmath>

#if __has_include(<sdkconfig.h>)
#include <sdkconfig.h>
#endif

#if defined(ESP_PLATFORM)
#include <esp_heap_caps.h>
#endif

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// 遅延時間の基準値（サンプル数、time=1.0のときの長さ）
static const uint32_t COMB_BASIS[4]    = {3460, 2988, 3882, 4312};
static const float    COMB_G[4]        = {0.805f, 0.827f, 0.783f, 0.764f};
// オールパス遅延長。左右で互いに素に近い別の長さを使い、残響の拡散パターンを
// 非相関にしてステレオの広がりを作る（比例スケールだと共振がただ移動するだけで
// 相関が残るため、素に近い別値を選んでいる）
static const uint32_t ALLPASS_BASIS[3]   = {480, 161, 46};   // L
static const uint32_t ALLPASS_BASIS_R[3] = {566, 191, 53};   // R
static constexpr float ALLPASS_G = 0.7f;

// 各フィルターに割り当てるバッファ長（float数）
// 遅延長 + SIMDの書き越し余白4サンプル を16の倍数に切り上げ（16バイトアライン維持）
static inline uint32_t filterStride(uint32_t basis) {
    return (basis + 4 + 15) & ~15u;
}

// 全フィルターの遅延バッファに必要なfloat数（コム + オールパスL + オールパスR）
static inline size_t reverbTotalFloats() {
    size_t n = 0;
    for (int i = 0; i < 4; i++) n += filterStride(COMB_BASIS[i]);
    for (int i = 0; i < 3; i++) n += filterStride(ALLPASS_BASIS[i]);
    for (int i = 0; i < 3; i++) n += filterStride(ALLPASS_BASIS_R[i]);
    return n;
}

// 16バイトアラインされた内部RAM確保（SIMDのロード/ストアに必須）
static float* rvbAlloc(size_t nFloats) {
#if defined(ESP_PLATFORM)
    return (float*)heap_caps_aligned_calloc(16, nFloats, sizeof(float),
                                            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
#else
    void* p = nullptr;
    if (posix_memalign(&p, 16, nFloats * sizeof(float)) != 0) return nullptr;
    memset(p, 0, nFloats * sizeof(float));
    return (float*)p;
#endif
}

static void rvbFree(void* p) {
#if defined(ESP_PLATFORM)
    if (p) heap_caps_free(p);
#else
    free(p);
#endif
}

static ReverbBiquadFilter setupBandpass(float sampleRate, float cutoffFreq, float bandWidthOctave) {
    float omega = 2.0f * (float)M_PI * cutoffFreq / sampleRate;
    float alpha = sinf(omega) * sinhf(logf(2.0f) / 2.0f * bandWidthOctave * omega / sinf(omega));

    float a0 =  1.0f + alpha;
    float a1 = -2.0f * cosf(omega);
    float a2 =  1.0f - alpha;
    float b0 =  alpha;
    float b1 =  0.0f;   // バンドパスは f_in1 = 0（SIMD版はこれを前提に命令を削っている）
    float b2 = -alpha;

    return ReverbBiquadFilter{0.0f, 0.0f, 0.0f, 0.0f, b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

// ============================================================
// コムフィルター（並列用: output に加算する）
// ============================================================
__attribute((noclone, noinline, optimize("-O2")))
static void reverb_comb_process(const float* input, float* output,
                                ReverbFeedbackFilter* comb, size_t len) {
    float* bufferStart = comb->bufferStart;
    float* cursor = comb->cursor;
    float g = comb->g;
    float* bufferEnd = comb->bufferEnd;

    do {
        // バッファ終端までの容量で処理できるループ数を計算（4の倍数に切り上げ、最大3サンプル書き越す）
        size_t remain = (bufferEnd - cursor + 3) & ~(size_t)0b11;
        // バッファ先頭からスタートする場合は終端まで使い切らない
        // （終端と先頭を繋ぐ処理をチャンク後のみにまとめるため）
        if (remain > 4 && (cursor - bufferStart) < 4) {
            remain -= 4;
        }
        if (len < remain) {
            remain = len;
        }
        len -= remain;

        remain >>= 2;  // 一度に4サンプル処理する
#if CONFIG_IDF_TARGET_ESP32S3
        __asm__ volatile (
        // f0 |   f1 - f4   |   f5 - f8   |  f9 - f12  |
        //  g | readback3-0 | outValue3-0 | inValue3-0 |
        "   wfr             f0, %4                      \n" // f0 = g
        "   beqz.n          %3, SF_RVB_COMB_LOOP_END    \n"
        "   loop            %3, SF_RVB_COMB_LOOP_END    \n" // remain回ループ
        "   ee.ldf.128.ip   f1, f2, f3, f4, %2, 0       \n" // readback3-0 = cursor[3-0]
        "   ee.ldf.128.ip   f5, f6, f7, f8, %1, 0       \n" // outValue3-0 = output[3-0]
        "   ee.ldf.128.ip   f9, f10, f11, f12, %0, 16   \n" // inValue3-0 = input[3-0]; input += 4
        "   add.s           f8, f4, f8                  \n" // outValue0 += readback0
        "   add.s           f7, f3, f7                  \n" // outValue1 += readback1
        "   add.s           f6, f2, f6                  \n" // outValue2 += readback2
        "   add.s           f5, f1, f5                  \n" // outValue3 += readback3
        "   madd.s          f12, f0, f4                 \n" // inValue0 += g * readback0
        "   madd.s          f11, f0, f3                 \n" // inValue1 += g * readback1
        "   madd.s          f10, f0, f2                 \n" // inValue2 += g * readback2
        "   madd.s          f9, f0, f1                  \n" // inValue3 += g * readback3
        "   ee.stf.128.ip   f5, f6, f7, f8, %1, 16      \n" // output[3-0] = outValue3-0; output += 4
        "   ee.stf.128.ip   f9, f10, f11, f12, %2, 16   \n" // cursor[3-0] = inValue3-0; cursor += 4
        "SF_RVB_COMB_LOOP_END:                          \n"
        : "+r" (input),  // %0 (アセンブリ内で加算されるため入出力扱い)
          "+r" (output), // %1
          "+r" (cursor)  // %2
        : "r" (remain),  // %3
          "r" (g)        // %4
        : "f0", "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12",
          "memory"
        );
#else
        for (size_t i = 0; i < remain; i++) {
            const float readback0 = cursor[0];
            const float readback1 = cursor[1];
            const float readback2 = cursor[2];
            const float readback3 = cursor[3];
            float outValue0 = output[0];
            float outValue1 = output[1];
            float outValue2 = output[2];
            float outValue3 = output[3];
            // このリバーブではコムフィルターは並列でのみ用いるので加算が都合よい
            outValue0 += readback0;
            outValue1 += readback1;
            outValue2 += readback2;
            outValue3 += readback3;
            const float inValue0 = input[0];
            const float inValue1 = input[1];
            const float inValue2 = input[2];
            const float inValue3 = input[3];
            output[0] = outValue0;
            output[1] = outValue1;
            output[2] = outValue2;
            output[3] = outValue3;
            cursor[0] = readback0 * g + inValue0;
            cursor[1] = readback1 * g + inValue1;
            cursor[2] = readback2 * g + inValue2;
            cursor[3] = readback3 * g + inValue3;
            input += 4;
            cursor += 4;
            output += 4;
        }
#endif

        // バッファ終端と先頭をノイズなく繋げるための処理
        if (cursor >= bufferEnd) {
            cursor -= bufferEnd - bufferStart;
            bufferStart[0] = bufferEnd[0];
            bufferStart[1] = bufferEnd[1];
            bufferStart[2] = bufferEnd[2];
        } else {
            // バッファ先頭を使った直後に通る（余白領域に先頭の値を複製しておく）
            bufferEnd[0] = bufferStart[0];
            bufferEnd[1] = bufferStart[1];
            bufferEnd[2] = bufferStart[2];
        }
    } while (len);
    comb->cursor = cursor;
}

// ============================================================
// オールパスフィルター（直列用: in-place可）
// ============================================================
__attribute((noclone, noinline, optimize("-O2")))
static void reverb_allpass_process(const float* input, float* output,
                                   ReverbFeedbackFilter* allpass, size_t len) {
    float* bufferStart = allpass->bufferStart;
    float* cursor = allpass->cursor;
    float g = allpass->g;
    float* bufferEnd = allpass->bufferEnd;

    do {
        size_t remain = (bufferEnd - cursor + 3) & ~(size_t)0b11;
        if (remain > 4 && (cursor - bufferStart) < 4) {
            remain -= 4;
        }
        if (len < remain) {
            remain = len;
        }
        len -= remain;

        remain >>= 2;  // 一度に4サンプル処理する
#if CONFIG_IDF_TARGET_ESP32S3
        __asm__ volatile (
        // f0 |   f1 - f4   |   f5 - f8   |
        //  g | readback3-0 | newValue3-0 |
        "   wfr             f0, %4                        \n" // f0 = g
        "   beqz.n          %3, SF_RVB_ALLPASS_LOOP_END   \n"
        "   loop            %3, SF_RVB_ALLPASS_LOOP_END   \n" // remain回ループ
        "   ee.ldf.128.ip   f5, f6, f7, f8, %0, 16        \n" // newValue3-0 = input[3-0]; input += 4
        "   ee.ldf.128.ip   f1, f2, f3, f4, %2, 0         \n" // readback3-0 = cursor[3-0]
        "   msub.s          f4, f0, f8                    \n" // readback0 -= g * newValue0
        "   msub.s          f3, f0, f7                    \n" // readback1 -= g * newValue1
        "   msub.s          f2, f0, f6                    \n" // readback2 -= g * newValue2
        "   msub.s          f1, f0, f5                    \n" // readback3 -= g * newValue3
        "   madd.s          f8, f0, f4                    \n" // newValue0 += g * readback0
        "   madd.s          f7, f0, f3                    \n" // newValue1 += g * readback1
        "   madd.s          f6, f0, f2                    \n" // newValue2 += g * readback2
        "   madd.s          f5, f0, f1                    \n" // newValue3 += g * readback3
        "   ee.stf.128.ip   f5, f6, f7, f8, %2, 16        \n" // cursor[3-0] = newValue3-0; cursor += 4
        "   ee.stf.128.ip   f1, f2, f3, f4, %1, 16        \n" // output[3-0] = readback3-0; output += 4
        "SF_RVB_ALLPASS_LOOP_END:                         \n"
        : "+r" (input),  // %0
          "+r" (output), // %1
          "+r" (cursor)  // %2
        : "r" (remain),  // %3
          "r" (g)        // %4
        : "f0", "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8",
          "memory"
        );
#else
        for (size_t i = 0; i < remain; i++) {
            float readback0 = cursor[0];
            float readback1 = cursor[1];
            float readback2 = cursor[2];
            float readback3 = cursor[3];
            float newValue0 = input[0];
            float newValue1 = input[1];
            float newValue2 = input[2];
            float newValue3 = input[3];
            readback0 += (-g) * newValue0;
            readback1 += (-g) * newValue1;
            readback2 += (-g) * newValue2;
            readback3 += (-g) * newValue3;
            newValue0 += readback0 * g;
            newValue1 += readback1 * g;
            newValue2 += readback2 * g;
            newValue3 += readback3 * g;
            cursor[0] = newValue0;
            cursor[1] = newValue1;
            cursor[2] = newValue2;
            cursor[3] = newValue3;
            output[0] = readback0;
            output[1] = readback1;
            output[2] = readback2;
            output[3] = readback3;
            input += 4;
            cursor += 4;
            output += 4;
        }
#endif

        if (cursor >= bufferEnd) {
            cursor -= bufferEnd - bufferStart;
            bufferStart[0] = bufferEnd[0];
            bufferStart[1] = bufferEnd[1];
            bufferStart[2] = bufferEnd[2];
        } else {
            bufferEnd[0] = bufferStart[0];
            bufferEnd[1] = bufferStart[1];
            bufferEnd[2] = bufferStart[2];
        }
    } while (len);
    allpass->cursor = cursor;
}

// ============================================================
// バンドパスフィルター（双二次、in-place可）
// ============================================================
__attribute((noclone, noinline, optimize("-O3")))
static void reverb_bandpass_process(const float* input, float* output,
                                    ReverbBiquadFilter* bandpass, size_t len) {
    const float* in = input;
    float* out = output;
    len >>= 2;  // 1ループで4サンプル処理する
#if CONFIG_IDF_TARGET_ESP32S3
    __asm__ volatile (
    //  f0 -- f1 | f2 -- f3 |  f4 - f5  | f6 - f7 |   f8   |   f9   |  f10  |  f11  | f12  |
    //   in_1-0  | in_m1-m2 | out_m1-m2 | out_1-0 | f_out2 | f_out1 | f_in2 | f_in1 | f_in |
    "   lsi             f12, %3, 16                    \n" // f12 = f_in
    "   lsi             f11, %3, 20                    \n" // f11 = f_in1
    "   lsi             f10, %3, 24                    \n" // f10 = f_in2
    "   lsi             f9, %3, 28                     \n" // f9 = f_out1
    "   lsi             f8, %3, 32                     \n" // f8 = f_out2
    "   lsi             f5, %3, 8                      \n" // f5 = out_m2
    "   lsi             f4, %3, 12                     \n" // f4 = out_m1
    "   lsi             f3, %3, 0                      \n" // f3 = in_m2
    "   lsi             f2, %3, 4                      \n" // f2 = in_m1
    "   beqz.n          %2, SF_RVB_BANDPASS_LOOP_END   \n"
    "   loop            %2, SF_RVB_BANDPASS_LOOP_END   \n" // len回ループ
    "   mul.s           f7, f10, f3                    \n" // f7 = f_in2 * in_m2
    "   lsi             f1, %0, 0                      \n" // f1 = in_0
    "   mul.s           f6, f10, f2                    \n" // f6 = f_in2 * in_m1
    "   lsi             f0, %0, 4                      \n" // f0 = in_1
    "   madd.s          f7, f12, f1                    \n" // f7 += f_in * in_0
    "   madd.s          f6, f12, f0                    \n" // f6 += f_in * in_1
    // バンドパスは f_in1 = 0 のため f_in1 項の madd は省略している
    "   msub.s          f7, f9, f4                     \n" // f7 -= f_out1 * out_m1
    "   lsi             f3, %0, 8                      \n" // f3 = in_2
    "   msub.s          f7, f8, f5                     \n" // f7 -= f_out2 * out_m2
    "   lsi             f2, %0, 12                     \n" // f2 = in_3
    //  f0 -- f1 | f2 -- f3 | f4 - f5 | f6 - f7 |
    //   in_1-0  |  in_3-2  | out_3-2 | out_1-0 |
    "   mul.s           f5, f10, f1                    \n" // f5 = f_in2 * in_0
    "   msub.s          f6, f8, f4                     \n" // f6 -= f_out2 * out_m1
    "   mul.s           f4, f10, f0                    \n" // f4 = f_in2 * in_1
    "   madd.s          f5, f12, f3                    \n" // f5 += f_in * in_2
    "   madd.s          f4, f12, f2                    \n" // f4 += f_in * in_3
    "   msub.s          f6, f9, f7                     \n" // f6 -= f_out1 * out_0
    "   msub.s          f5, f9, f6                     \n" // f5 -= f_out1 * out_1
    "   addi            %0, %0, 16                     \n" // in += 4
    "   msub.s          f4, f8, f6                     \n" // f4 -= f_out2 * out_1
    "   msub.s          f5, f8, f7                     \n" // f5 -= f_out2 * out_0
    "   msub.s          f4, f9, f5                     \n" // f4 -= f_out1 * out_2
    // f2-f5は次のループでそのまま1つ前/2つ前の入出力として使うため更新処理不要
    "   ee.stf.128.ip   f4, f5, f6, f7, %1, 16         \n" // out[3-0] = out3-0; out += 4
    "SF_RVB_BANDPASS_LOOP_END:                         \n"
    // 次回処理に向けて直前の入出力を保存しておく
    "   ssi             f5, %3, 8                      \n" // out_m2 = f5
    "   ssi             f4, %3, 12                     \n" // out_m1 = f4
    "   ssi             f3, %3, 0                      \n" // in_m2 = f3
    "   ssi             f2, %3, 4                      \n" // in_m1 = f2
    : "+r" (in),       // %0
      "+r" (out)       // %1
    : "r" (len),       // %2
      "r" (bandpass)   // %3
    : "f0", "f1", "f2", "f3", "f4", "f5", "f6", "f7", "f8", "f9", "f10", "f11", "f12",
      "memory"
    );
#else
    float in_m1 = bandpass->in1;
    float in_m2 = bandpass->in2;
    float out_m1 = bandpass->out1;
    float out_m2 = bandpass->out2;
    float f_in = bandpass->f_in;
    float f_in1 = bandpass->f_in1;
    float f_in2 = bandpass->f_in2;
    float f_out1 = bandpass->f_out1;
    float f_out2 = bandpass->f_out2;
    do {
        float in_0 = in[0];
        float in_1 = in[1];
        float in_2 = in[2];
        float in_3 = in[3];
        float out_0 = f_in * in_0 + f_in1 * in_m1 + f_in2 * in_m2 - f_out1 * out_m1 - f_out2 * out_m2;
        float out_1 = f_in * in_1 + f_in1 * in_0 + f_in2 * in_m1 - f_out1 * out_0 - f_out2 * out_m1;
        float out_2 = f_in * in_2 + f_in1 * in_1 + f_in2 * in_0 - f_out1 * out_1 - f_out2 * out_0;
        float out_3 = f_in * in_3 + f_in1 * in_2 + f_in2 * in_1 - f_out1 * out_2 - f_out2 * out_1;
        in_m2 = in_2;
        in_m1 = in_3;
        out_m2 = out_2;
        out_m1 = out_3;
        out[0] = out_0;
        out[1] = out_1;
        out[2] = out_2;
        out[3] = out_3;
        in += 4;
        out += 4;
    } while (--len);
    bandpass->in1 = in_m1;
    bandpass->in2 = in_m2;
    bandpass->out1 = out_m1;
    bandpass->out2 = out_m2;
#endif
}

// ============================================================
// Reverb クラス本体
// ============================================================

Reverb::Reverb() {}

Reverb::~Reverb() {
    rvbFree(memory_);
    rvbFree(scratchIn_);
    rvbFree(scratchWet_);
    rvbFree(scratchWetR_);
}

void Reverb::init(float sampleRate) {
    sampleRate_ = sampleRate;

    size_t totalFloats = reverbTotalFloats();

    rvbFree(memory_);
    memory_ = rvbAlloc(totalFloats);
    if (!memory_) {
        initialized_ = false;
        return;
    }

    initialized_ = true;
    configure();
}

void Reverb::configure() {
    if (!initialized_ || !memory_) return;

    if (time_ > 1.0f) time_ = 1.0f;
    else if (time_ < 0.11f) time_ = 0.11f;

    memset(memory_, 0, reverbTotalFloats() * sizeof(float));

    // 各フィルターへバッファを切り出す（各先頭は16バイトアライン）
    float* cursor = memory_;
    for (int i = 0; i < NUM_COMBS; i++) {
        uint32_t delay = ((uint32_t)(time_ * COMB_BASIS[i])) & ~3u;
        if (delay < 8) delay = 8;
        // gStretch_ > 1 のときはフィードバックを g^(1/x) に引き上げて残響時間を約x倍にする
        // (遅延バッファを増やさずにテールを延ばす。1.0未満にクランプして発振を防ぐ)
        float g = (gStretch_ > 1.0f) ? powf(COMB_G[i], 1.0f / gStretch_) : COMB_G[i];
        if (g > 0.98f) g = 0.98f;
        combs_[i] = ReverbFeedbackFilter{cursor, cursor, g, cursor + delay};
        cursor += filterStride(COMB_BASIS[i]);
    }
    for (int i = 0; i < NUM_ALLPASS; i++) {
        uint32_t delay = ((uint32_t)(time_ * ALLPASS_BASIS[i])) & ~3u;
        if (delay < 8) delay = 8;
        allpassL_[i] = ReverbFeedbackFilter{cursor, cursor, ALLPASS_G, cursor + delay};
        cursor += filterStride(ALLPASS_BASIS[i]);
    }
    for (int i = 0; i < NUM_ALLPASS; i++) {
        uint32_t delay = ((uint32_t)(time_ * ALLPASS_BASIS_R[i])) & ~3u;
        if (delay < 8) delay = 8;
        allpassR_[i] = ReverbFeedbackFilter{cursor, cursor, ALLPASS_G, cursor + delay};
        cursor += filterStride(ALLPASS_BASIS_R[i]);
    }

    bandpass_ = setupBandpass(sampleRate_, bandpassFreq_, bandWidthOct_);
}

bool Reverb::ensureScratch(uint32_t numFrames) {
    if (numFrames <= scratchSize_ && scratchIn_ && scratchWet_ && scratchWetR_)
        return true;
    rvbFree(scratchIn_);
    rvbFree(scratchWet_);
    rvbFree(scratchWetR_);
    scratchIn_ = rvbAlloc(numFrames);
    scratchWet_ = rvbAlloc(numFrames);
    scratchWetR_ = rvbAlloc(numFrames);
    if (!scratchIn_ || !scratchWet_ || !scratchWetR_) {
        rvbFree(scratchIn_);
        rvbFree(scratchWet_);
        rvbFree(scratchWetR_);
        scratchIn_ = scratchWet_ = scratchWetR_ = nullptr;
        scratchSize_ = 0;
        return false;
    }
    scratchSize_ = numFrames;
    return true;
}

void Reverb::process(float* left, float* right, uint32_t numFrames) {
    uint32_t frames = numFrames & ~3u;  // SIMDのため4の倍数のみ処理
    if (!initialized_ || !memory_ || frames == 0 || !ensureScratch(frames)) {
        for (uint32_t i = 0; i < numFrames; i++) {
            left[i] = 0.0f;
            right[i] = 0.0f;
        }
        return;
    }

    // 最初に振幅を下げてダウンミックスしておく
    // （リバーブの効果は絶対的な振幅に影響されないためOK）
    // 0.25f: 4本のコムフィルター出力の平均化ぶん / 0.5f: L+Rダウンミックスぶん
    const float multiplier = level_ * 0.25f * 0.5f;
    for (uint32_t i = 0; i < frames; i += 4) {
        scratchIn_[i]     = (left[i]     + right[i])     * multiplier;
        scratchIn_[i + 1] = (left[i + 1] + right[i + 1]) * multiplier;
        scratchIn_[i + 2] = (left[i + 2] + right[i + 2]) * multiplier;
        scratchIn_[i + 3] = (left[i + 3] + right[i + 3]) * multiplier;
    }
    memset(scratchWet_, 0, frames * sizeof(float));

    // 4つのコムフィルター（並列、scratchWet_ に加算される）
    for (int f = 0; f < NUM_COMBS; f++)
        reverb_comb_process(scratchIn_, scratchWet_, &combs_[f], frames);

    // バンドパスで響きの帯域を整える
    // オールパスはLTIなので、分岐前にまとめて掛けても音色は変わらない（1個で済む）
    reverb_bandpass_process(scratchWet_, scratchWet_, &bandpass_, frames);

    if (width_ <= 0.0f) {
        // 完全モノラル: R系統を回さずL系統だけで済ませる。
        // モノラル出力のハード(Cardputer ADV等)ではステレオ化の追加コストがゼロになり、
        // 出力もステレオ化前と同一になる。
        for (int f = 0; f < NUM_ALLPASS; f++)
            reverb_allpass_process(scratchWet_, scratchWet_, &allpassL_[f], frames);
        for (uint32_t i = 0; i < frames; i++) {
            left[i] = scratchWet_[i];
            right[i] = scratchWet_[i];
        }
    } else {
        // 同じコム出力を、遅延長の異なるオールパス列に通して拡散パターンを非相関にする
        memcpy(scratchWetR_, scratchWet_, frames * sizeof(float));
        for (int f = 0; f < NUM_ALLPASS; f++)
            reverb_allpass_process(scratchWet_, scratchWet_, &allpassL_[f], frames);
        for (int f = 0; f < NUM_ALLPASS; f++)
            reverb_allpass_process(scratchWetR_, scratchWetR_, &allpassR_[f], frames);

        // width_=1.0 で左右フル分離、小さくするほどモノラルへ寄る
        const float side = 0.5f * width_;
        for (uint32_t i = 0; i < frames; i++) {
            float mid = (scratchWet_[i] + scratchWetR_[i]) * 0.5f;
            float dif = (scratchWet_[i] - scratchWetR_[i]) * side;
            left[i] = mid + dif;
            right[i] = mid - dif;
        }
    }
    for (uint32_t i = frames; i < numFrames; i++) {
        left[i] = 0.0f;
        right[i] = 0.0f;
    }
}

void Reverb::setRoomSize(float size) {
    if (size < 0.0f) size = 0.0f;
    if (size > 3.0f) size = 3.0f;
    roomSize_ = size;
    // 1.0まで: 遅延バッファ長で調整 / 1.0超: フィードバック増強で残響を延長
    float t = (size < 1.0f) ? size : 1.0f;
    time_ = 0.11f + t * 0.89f;
    gStretch_ = (size > 1.0f) ? size : 1.0f;
    configure();  // 遅延バッファ長が変わるため再構築（テールはクリアされる）
}

void Reverb::setDamping(float damp) {
    if (damp < 0.0f) damp = 0.0f;
    if (damp > 1.0f) damp = 1.0f;
    bandpassFreq_ = 4000.0f - damp * 3000.0f;  // 0.0=4kHz(明るい) 〜 1.0=1kHz(暗い)
    if (initialized_) bandpass_ = setupBandpass(sampleRate_, bandpassFreq_, bandWidthOct_);
}

void Reverb::setBandwidth(float oct) {
    if (oct < 0.5f) oct = 0.5f;
    if (oct > 6.0f) oct = 6.0f;
    bandWidthOct_ = oct;
    if (initialized_) bandpass_ = setupBandpass(sampleRate_, bandpassFreq_, bandWidthOct_);
}

void Reverb::setWet(float wet) {
    if (wet < 0.0f) wet = 0.0f;
    if (wet > 8.0f) wet = 8.0f;  // 上げすぎると最終ミックスでクリップするので
                                 // ドライ側(Soundfont::setDryLevel)と併せて調整する
    level_ = wet;
}

void Reverb::setWidth(float width) {
    if (width < 0.0f) width = 0.0f;
    if (width > 1.0f) width = 1.0f;
    width_ = width;  // 遅延バッファは変わらないので configure() 不要（テールも切れない）
}
