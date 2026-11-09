#include "Voice.h"
#include "SF2Parser.h"
#include <cmath>
#include <cstring>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void buildFilterTable(float sampleRate);   // フィルタ係数用の表（下の「フィルタ」節）

// ============================================================
// Envelope
// ============================================================

void Envelope::init(float sampleRate) {
    sampleRate_ = sampleRate;
    stage_ = IDLE;
    level_ = 0.0f;
}

float Envelope::timecentsToSamples(int16_t tc) {
    if (tc <= -12000) return 0.0f;
    if (tc > 8000) tc = 8000;
    float seconds = powf(2.0f, tc / 1200.0f);
    return seconds * sampleRate_;
}

void Envelope::setParameters(int16_t delay, int16_t attack, int16_t hold,
                             int16_t decay, int16_t sustain, int16_t release,
                             int keynumToHold, int keynumToDecay, int key) {
    linear_ = false;
    int16_t adjustedHold = hold + (int16_t)((key - 60) * keynumToHold);
    int16_t adjustedDecay = decay + (int16_t)((key - 60) * keynumToDecay);

    delaySamples_   = (uint32_t)timecentsToSamples(delay);
    attackSamples_  = (uint32_t)timecentsToSamples(attack);
    holdSamples_    = (uint32_t)timecentsToSamples(adjustedHold);
    decaySamples_   = (uint32_t)timecentsToSamples(adjustedDecay);
    releaseSamples_ = (uint32_t)timecentsToSamples(release);

    if (attackSamples_ == 0)  attackSamples_ = 1;
    if (decaySamples_ == 0)   decaySamples_ = 1;
    if (releaseSamples_ == 0) releaseSamples_ = 1;

    uint32_t maxRelease = (uint32_t)(sampleRate_ * maxReleaseSec_);
    if (releaseSamples_ > maxRelease) releaseSamples_ = maxRelease;

    if (sustain <= 0) {
        sustainLevel_ = 1.0f;
    } else if (sustain >= 1000) {
        sustainLevel_ = 0.0f;
    } else {
        sustainLevel_ = powf(10.0f, -sustain / 200.0f);
    }

    attackRate_ = 1.0f / (float)attackSamples_;
    decayRate_  = (1.0f - sustainLevel_) / (float)decaySamples_;
    releaseRate_ = 1.0f / (float)releaseSamples_;
}

void Envelope::setModParameters(int16_t delay, int16_t attack, int16_t hold,
                                int16_t decay, int16_t sustain, int16_t release,
                                int keynumToHold, int keynumToDecay, int key) {
    setParameters(delay, attack, hold, decay, 0, release, keynumToHold, keynumToDecay, key);
    linear_ = true;
    if (sustain < 0) sustain = 0;
    if (sustain > 1000) sustain = 1000;
    sustainLevel_ = 1.0f - sustain / 1000.0f;
    decayRate_ = 1.0f / (float)decaySamples_;
}

void Envelope::noteOn() {
    stage_ = (delaySamples_ > 0) ? DELAY : ATTACK;
    stageCounter_ = 0;
    level_ = 0.0f;
}

void Envelope::noteOff() {
    if (stage_ != IDLE && stage_ != FINISHED) {
        stage_ = RELEASE;
        stageCounter_ = 0;
        releaseRate_ = (linear_ ? 1.0f : level_) / (float)releaseSamples_;
        if (releaseRate_ <= 0.0f) releaseRate_ = 0.001f;
    }
}

void Envelope::quickRelease(uint32_t samples) {
    if (stage_ != IDLE && stage_ != FINISHED) {
        stage_ = RELEASE;
        stageCounter_ = 0;
        if (samples == 0) samples = 1;
        releaseRate_ = level_ / (float)samples;
        if (releaseRate_ <= 0.0f) releaseRate_ = 0.001f;
    }
}

float Envelope::process() {
    switch (stage_) {
        case IDLE:
        case FINISHED:
            return 0.0f;

        case DELAY:
            if (++stageCounter_ >= delaySamples_) {
                stage_ = ATTACK;
                stageCounter_ = 0;
            }
            return 0.0f;

        case ATTACK:
            level_ += attackRate_;
            if (level_ >= 1.0f) {
                level_ = 1.0f;
                stage_ = HOLD;
                stageCounter_ = 0;
            }
            return level_;

        case HOLD:
            if (++stageCounter_ >= holdSamples_) {
                stage_ = DECAY;
                stageCounter_ = 0;
            }
            return 1.0f;

        case DECAY:
            level_ -= decayRate_;
            if (level_ <= sustainLevel_) {
                level_ = sustainLevel_;
                stage_ = SUSTAIN;
            }
            return level_;

        case SUSTAIN:
            return sustainLevel_;

        case RELEASE:
            level_ -= releaseRate_;
            if (level_ <= 0.001f) {
                level_ = 0.0f;
                stage_ = FINISHED;
            }
            return level_;
    }
    return 0.0f;
}

float Envelope::processBlock(uint32_t n) {
    while (n > 0) {
        switch (stage_) {
            case IDLE:
            case FINISHED:
                return 0.0f;

            case DELAY: {
                uint32_t remain = (delaySamples_ > stageCounter_) ? (delaySamples_ - stageCounter_) : 0;
                if (n < remain) {
                    stageCounter_ += n;
                    return 0.0f;
                }
                n -= remain;
                stage_ = ATTACK;
                stageCounter_ = 0;
                level_ = 0.0f;
                break;
            }

            case ATTACK: {
                // 1.0に到達するまでの残りサンプル数（uint変換前にfloatで比較しオーバーフロー回避）
                float need = (1.0f - level_) / attackRate_;
                if ((float)n <= need) {
                    level_ += attackRate_ * (float)n;
                    return level_;
                }
                uint32_t k = (uint32_t)need + 1;
                n = (n > k) ? (n - k) : 0;
                level_ = 1.0f;
                stage_ = HOLD;
                stageCounter_ = 0;
                if (n == 0) return level_;
                break;
            }

            case HOLD: {
                uint32_t remain = (holdSamples_ > stageCounter_) ? (holdSamples_ - stageCounter_) : 0;
                if (n < remain) {
                    stageCounter_ += n;
                    return 1.0f;
                }
                n -= remain;
                stage_ = DECAY;
                stageCounter_ = 0;
                break;
            }

            case DECAY: {
                if (decayRate_ <= 0.0f || level_ <= sustainLevel_) {
                    level_ = sustainLevel_;
                    stage_ = SUSTAIN;
                    break;
                }
                float need = (level_ - sustainLevel_) / decayRate_;
                if ((float)n <= need) {
                    level_ -= decayRate_ * (float)n;
                    if (level_ < sustainLevel_) level_ = sustainLevel_;
                    return level_;
                }
                uint32_t k = (uint32_t)need + 1;
                n = (n > k) ? (n - k) : 0;
                level_ = sustainLevel_;
                stage_ = SUSTAIN;
                if (n == 0) return level_;
                break;
            }

            case SUSTAIN:
                return sustainLevel_;

            case RELEASE: {
                float need = (level_ - 0.001f) / releaseRate_;
                if ((float)n < need) {
                    level_ -= releaseRate_ * (float)n;
                    return level_;
                }
                level_ = 0.0f;
                stage_ = FINISHED;
                return 0.0f;
            }
        }
    }
    return level_;
}

// ============================================================
// Voice
// ============================================================

void Voice::init(float sampleRate) {
    sampleRate_ = sampleRate;
    active_ = false;
    sustained_ = false;
    volEnv_.init(sampleRate);
    buildFilterTable(sampleRate);
}

void Voice::activate(const sf2::SoundFont& sf, const sf2::Zone& zone,
                     int key, int velocity, float sampleRate,
                     int8_t attackAdj, int8_t decayAdj, int8_t releaseAdj,
                     float portaFromCents, float portaTimeSec) {
    sampleRate_ = sampleRate;
    active_ = true;
    sustained_ = false;
    shedding_ = false;

    int effectiveKey = (zone.fixedKey >= 0) ? zone.fixedKey : key;
    int effectiveVel = (zone.fixedVelocity >= 0) ? zone.fixedVelocity : velocity;

    key_ = key;
    velocity_ = effectiveVel;
    exclusiveClass_ = zone.exclusiveClass;

    // Effects send from SF2 zone
    reverbSend_ = zone.reverbSend / 1000.0f;
    chorusSend_ = zone.chorusSend / 1000.0f;
    if (reverbSend_ < 0.0f) reverbSend_ = 0.0f;
    if (chorusSend_ < 0.0f) chorusSend_ = 0.0f;

    // Validate sample index
    if (zone.sampleIndex < 0 || zone.sampleIndex >= (int)sf.sampleHeaders.size()) {
        active_ = false;
        return;
    }

    const sf2::sfSample& shdr = sf.sampleHeaders[zone.sampleIndex];
    sampleData_ = sf.sampleData;

    sampleStart_ = shdr.start + zone.startOffset;
    sampleEnd_   = shdr.end   + zone.endOffset;
    loopStart_   = shdr.startloop + zone.startLoopOffset;
    loopEnd_     = shdr.endloop   + zone.endLoopOffset;
    sampleMode_  = zone.sampleModes;

    if (sampleEnd_ > sf.sampleDataSize) sampleEnd_ = sf.sampleDataSize;
    if (loopEnd_ > sf.sampleDataSize)   loopEnd_ = sf.sampleDataSize;
    if (sampleStart_ >= sampleEnd_) { active_ = false; return; }
    if (loopStart_ >= loopEnd_) sampleMode_ = 0;

    // Filter
    fcBase_ = (float)zone.initialFilterFc;
    qBase_ = (float)zone.initialFilterQ;
    filterRunning_ = false;
    lastFc_ = -1.0e9f;
    lastQ_ = -1.0f;
    fs1_ = fs2_ = 0.0f;

    // Pitch
    int rootKey = (zone.overridingRootKey >= 0) ? zone.overridingRootKey : shdr.originalPitch;
    if (rootKey == 255) rootKey = 60;

    float cents = (float)(effectiveKey - rootKey) * zone.scaleTuning
                + zone.coarseTune * 100.0f
                + zone.fineTune
                + shdr.pitchCorrection;

    float ratio = (float)shdr.sampleRate / sampleRate_ * powf(2.0f, cents / 1200.0f);
    basePhaseInc_ = ratio;

    phaseIncIndex_ = (uint32_t)ratio;
    phaseIncFrac_  = (uint16_t)((ratio - phaseIncIndex_) * 65536.0f);
    phaseIndex_ = sampleStart_;
    phaseFrac_  = 0;

    // Portamento: 前ノートとのピッチ差から開始し、portaTimeSec かけて 0 に戻す
    if (portaFromCents != 0.0f && portaTimeSec > 0.0f) {
        portaCents_ = portaFromCents;
        portaStep_ = fabsf(portaFromCents) / (portaTimeSec * sampleRate_);
    } else {
        portaCents_ = 0.0f;
        portaStep_ = 0.0f;
    }

    // Gain
    float velAtten = 0.0f;
    if (effectiveVel > 0 && effectiveVel < 128) {
        velAtten = -200.0f * log10f((float)effectiveVel / 127.0f);
    }
    // initialAttenuationはEMUハード実測に合わせ0.4倍で解釈する(FluidSynth/Timidity互換。
    // 仕様の字義通りだとTimGM6mb等の音色が-20dB以上減衰して聞こえなくなる)
    float totalAtten = zone.initialAttenuation * 0.4f + velAtten;
    if (totalAtten < 0.0f) totalAtten = 0.0f;
    if (totalAtten > 1440.0f) totalAtten = 1440.0f;
    gain_ = powf(10.0f, -totalAtten / 200.0f);

    // Pan
    float panNorm = zone.pan / 500.0f;
    if (panNorm < -1.0f) panNorm = -1.0f;
    if (panNorm >  1.0f) panNorm =  1.0f;
    panLeft_  = cosf((panNorm + 1.0f) * 0.25f * (float)M_PI);
    panRight_ = sinf((panNorm + 1.0f) * 0.25f * (float)M_PI);
    rvbSendScale_ = 1.0f;
    chrSendScale_ = 1.0f;

    // Volume envelope with CC adjustments
    int16_t adjAttack  = zone.volEnvAttack  + attackAdj  * 100;
    int16_t adjDecay   = zone.volEnvDecay   + decayAdj   * 100;
    int16_t adjRelease = zone.volEnvRelease + releaseAdj * 100;

    volEnv_.init(sampleRate_);
    volEnv_.setParameters(
        zone.volEnvDelay, adjAttack, zone.volEnvHold,
        adjDecay, zone.volEnvSustain, adjRelease,
        zone.keynumToVolEnvHold, zone.keynumToVolEnvDecay, effectiveKey
    );
    volEnv_.noteOn();

    // モジュレーションエンベロープ → ピッチ / カットオフ。GeneralUser GS の Ocarina などは
    // coarseTune で下げたサンプルをこれで戻して正しい音程にしている（サステイン中も効く）
    modEnvToPitch_ = (float)zone.modEnvToPitchVal;
    modEnvToFc_ = (float)zone.modEnvToFilterFcVal;
    modEnvActive_ = (modEnvToPitch_ != 0.0f) || (modEnvToFc_ != 0.0f);
    if (modEnvActive_) {
        modEnv_.init(sampleRate_);
        modEnv_.setModParameters(
            zone.modEnvDelay, zone.modEnvAttack, zone.modEnvHold,
            zone.modEnvDecay, zone.modEnvSustain, zone.modEnvRelease,
            zone.keynumToModEnvHold, zone.keynumToModEnvDecay, effectiveKey
        );
        modEnv_.noteOn();
    }
}

void Voice::noteOff() {
    volEnv_.noteOff();
    if (modEnvActive_) modEnv_.noteOff();
}

void Voice::fastRelease() {
    volEnv_.quickRelease((uint32_t)(sampleRate_ * 0.015f));
}

void Voice::shed() {
    // -50dB 未満は聞こえないのですぐ止める（CPUもすぐ空く）
    if (volEnv_.getLevel() < 0.003f) {
        active_ = false;
        return;
    }
    shedding_ = true;
    volEnv_.quickRelease((uint32_t)(sampleRate_ * 0.010f));
}

void Voice::applyDrumParams(float gainMul, bool setPan, float panNorm, float rvbMul, float chrMul) {
    gain_ *= gainMul;
    if (setPan) {
        if (panNorm < -1.0f) panNorm = -1.0f;
        if (panNorm >  1.0f) panNorm =  1.0f;
        panLeft_  = cosf((panNorm + 1.0f) * 0.25f * (float)M_PI);
        panRight_ = sinf((panNorm + 1.0f) * 0.25f * (float)M_PI);
    }
    rvbSendScale_ = rvbMul;
    chrSendScale_ = chrMul;
}

// interpolateSample is inline in Voice.h

// ============================================================
// フィルタ（SF2 2.04 §8.1.3: 2極のレゾナンス付きローパス）
// ============================================================

// カットオフ(絶対セント)ごとの cos(w0) / sin(w0) の表。係数の更新を三角関数なしで済ませる。
// 1500〜13500セント（約20Hz〜19.9kHz、SF2の有効範囲）を25セント刻み。
static constexpr int   kFcTabMin  = 1500;
static constexpr int   kFcTabMax  = 13500;
static constexpr int   kFcTabStep = 25;
static constexpr int   kFcTabSize = (kFcTabMax - kFcTabMin) / kFcTabStep + 1;
static float s_fcCos[kFcTabSize];
static float s_fcSin[kFcTabSize];
static float s_fcTabRate = 0.0f;

static void buildFilterTable(float sampleRate) {
    if (s_fcTabRate == sampleRate) return;
    for (int i = 0; i < kFcTabSize; i++) {
        float hz = 8.176f * powf(2.0f, (kFcTabMin + i * kFcTabStep) / 1200.0f);
        if (hz > 0.45f * sampleRate) hz = 0.45f * sampleRate;
        float w0 = 2.0f * (float)M_PI * hz / sampleRate;
        s_fcCos[i] = cosf(w0);
        s_fcSin[i] = sinf(w0);
    }
    s_fcTabRate = sampleRate;
}

bool Voice::filterNeeded(float cutoffOffsetCents, float qOffsetCb) const {
    // カットオフが上限のままでレゾナンスも無いなら、フィルタは素通しと同じなので計算しない。
    // modEnv でカットオフが下がる（負の量）ときだけは必要
    return (fcBase_ + cutoffOffsetCents < (float)kFcTabMax) ||
           (qBase_ + qOffsetCb > 0.0f) ||
           (modEnvToFc_ < 0.0f);
}

void Voice::updateFilter(float cents, float qCb) {
    if (qCb != lastQ_) {
        // FluidSynth と同じ換算: Q[dB] = 値/10 - 3.01（0cB で Butterworth の Q=0.707）
        float qLin = powf(10.0f, (qCb * 0.1f - 3.01f) / 20.0f);
        invTwoQ_ = 0.5f / qLin;
        // レゾナンスの山の高さを抑えるゲイン補正（FluidSynth は 1/√Q）。
        // Q<1 では掛けない（素通しとの切り替えで音量が変わらないように）
        qGain_ = (qLin > 1.0f) ? 1.0f / sqrtf(qLin) : 1.0f;
        lastQ_ = qCb;
    }
    if (cents < (float)kFcTabMin) cents = (float)kFcTabMin;
    if (cents > (float)kFcTabMax) cents = (float)kFcTabMax;
    float pos = (cents - (float)kFcTabMin) * (1.0f / kFcTabStep);
    int idx = (int)pos;
    if (idx > kFcTabSize - 2) idx = kFcTabSize - 2;
    float t = pos - (float)idx;
    float cw = s_fcCos[idx] + (s_fcCos[idx + 1] - s_fcCos[idx]) * t;
    float sw = s_fcSin[idx] + (s_fcSin[idx + 1] - s_fcSin[idx]) * t;
    // RBJ ローパス。b1 = 2*b0, b2 = b0 なので b0 だけ持つ。
    // 帰還の係数は符号を反転して持ち、内側ループを積和だけにする
    float alpha = sw * invTwoQ_;
    float a0inv = 1.0f / (1.0f + alpha);
    fb0_ = (1.0f - cw) * 0.5f * a0inv * qGain_;
    fna1_ = 2.0f * cw * a0inv;
    fna2_ = -(1.0f - alpha) * a0inv;
    lastFc_ = cents;
}

// ------------------------------------------------------------
// 内側ループ。render() の中に書くと同時に生きている変数が多く、サンプルデータの
// アドレスや係数がレジスタに載らずに毎サンプルメモリから読み直しになる（約5%遅い）。
// 引数の少ない関数に分け、インライン展開させない。呼び出しは区間ごとに1回だけ。
// ------------------------------------------------------------

// 補間して L/R に足す（フィルタなし）
__attribute((noinline, optimize("-O3")))
static void runPlain(const int16_t* sd, uint32_t& phaseRef, uint32_t& fracRef,
                     uint32_t incIdx, uint32_t incFrc, uint32_t run,
                     float* dstL, float* dstR, float gL, float gR) {
    uint32_t phase = phaseRef, frac = fracRef;
    for (uint32_t k = 0; k < run; k++) {
        float s0 = (float)sd[phase];
        float s1 = (float)sd[phase + 1];
        float sample = s0 + (s1 - s0) * (frac * Voice::kFracScale);
        dstL[k] += sample * gL;
        dstR[k] += sample * gR;
        frac += incFrc;
        phase += incIdx + (frac >> 16);
        frac &= 0xFFFF;
    }
    phaseRef = phase; fracRef = frac;
}

// 補間してローパス（転置直接形II）を掛け、out へ書く。
// ローパスなので b1 = 2*b0, b2 = b0。前の出力に依存するのは「y = bx + s1」と「s1 = ... + na1*y」だけ
__attribute((noinline, optimize("-O3")))
static void runFiltered(const int16_t* sd, uint32_t& phaseRef, uint32_t& fracRef,
                        uint32_t incIdx, uint32_t incFrc, uint32_t run, float* out,
                        float b0, float na1, float na2, float& s1Ref, float& s2Ref) {
    uint32_t phase = phaseRef, frac = fracRef;
    float s1 = s1Ref, s2 = s2Ref;
    for (uint32_t k = 0; k < run; k++) {
        float x0 = (float)sd[phase];
        float x1 = (float)sd[phase + 1];
        float x = x0 + (x1 - x0) * (frac * Voice::kFracScale);
        frac += incFrc;
        phase += incIdx + (frac >> 16);
        frac &= 0xFFFF;
        float bx = b0 * x;
        float y = bx + s1;
        s1 = bx + bx + s2 + na1 * y;
        s2 = bx + na2 * y;
        out[k] = y;
    }
    phaseRef = phase; fracRef = frac;
    s1Ref = s1; s2Ref = s2;
}

// src にゲインを掛けて L/R に足す
__attribute((noinline, optimize("-O3")))
static void mixOut(const float* src, uint32_t run, float* dstL, float* dstR, float gL, float gR) {
    for (uint32_t k = 0; k < run; k++) {
        dstL[k] += src[k] * gL;
        dstR[k] += src[k] * gR;
    }
}

__attribute((optimize("-O3")))
void Voice::render(float* left, float* right, uint32_t numFrames,
                   float channelGain, float pitchRatio,
                   float channelPanL, float channelPanR,
                   float* reverbL, float* reverbR, float reverbSendLevel,
                   float* chorusL, float* chorusR, float chorusSendLevel,
                   float cutoffOffsetCents, float qOffsetCb) {
    if (!active_) return;

    float baseInc = basePhaseInc_ * pitchRatio;
    float effectiveInc = baseInc;
    uint32_t incIdx = (uint32_t)effectiveInc;
    uint16_t incFrc = (uint16_t)((effectiveInc - incIdx) * 65536.0f);
    uint64_t inc64 = ((uint64_t)incIdx << 16) | incFrc;

    // Pre-compute gain factors (hoisted out of per-sample loop)
    float gainL = gain_ * channelGain * kSampleScale * panLeft_ * channelPanL;
    float gainR = gain_ * channelGain * kSampleScale * panRight_ * channelPanR;

    // Pre-compute effect send (invariant across block)
    bool hasReverb = reverbL && reverbSendLevel > 0.0f;
    bool hasChorus = chorusL && chorusSendLevel > 0.0f;

    // Pre-compute loop mode (hoist out of per-sample loop)
    bool alwaysLoop = (sampleMode_ == sf2::LOOP_CONTINUOUS) && (loopEnd_ > loopStart_);
    bool loopUntilRelease = (sampleMode_ == sf2::LOOP_UNTIL_RELEASE) && (loopEnd_ > loopStart_);
    uint32_t loopLen = (loopEnd_ > loopStart_) ? (loopEnd_ - loopStart_) : 0;
    uint32_t safeSampleEnd = (sampleEnd_ > 0) ? sampleEnd_ - 1 : 0;

    // 位相はローカル変数(レジスタ)で回し、関数終了時にのみメンバへ書き戻す
    uint32_t phase = phaseIndex_;
    uint32_t frac  = phaseFrac_;

    // フィルタ。要らないボイスは従来どおりの経路を通る。
    // 途中から掛け始めるとき（CC#74 を下げた等）は、状態を直前の出力値で埋めて段差を出さない
    float qCb = qBase_ + qOffsetCb;
    if (qCb < 0.0f) qCb = 0.0f;
    if (qCb > 960.0f) qCb = 960.0f;
    const bool filt = filterNeeded(cutoffOffsetCents, qOffsetCb);
    bool primeFilter = false;   // 最初の係数計算のあと、状態を今の入力の定常状態にする
    if (filt && !filterRunning_) {
        lastFc_ = -1.0e9f;
        filterRunning_ = true;
        primeFilter = true;
    } else if (!filt) {
        filterRunning_ = false;
    }
    float fb0 = fb0_, fna1 = fna1_, fna2 = fna2_;
    float fs1 = fs1_, fs2 = fs2_;
    float xbuf[kEnvBlockSize];   // フィルタを掛けるときの補間済みサンプル（1チャンク分）
    float gL = 0.0f, gR = 0.0f;   // チャンクごとのゲイン（エンベロープ込み）

    // 1サンプルぶんの出力（ゲイン・送り）
    auto emit = [&](uint32_t idx, float sample) {
        float outL = sample * gL;
        float outR = sample * gR;
        left[idx] += outL;
        right[idx] += outR;
        if (hasReverb) {
            reverbL[idx] += outL * reverbSendLevel;
            reverbR[idx] += outR * reverbSendLevel;
        }
        if (hasChorus) {
            chorusL[idx] += outL * chorusSendLevel;
            chorusR[idx] += outR * chorusSendLevel;
        }
    };

    // エンベロープはブロック単位で更新し (CapsuleSampler方式)、さらに
    // ループ端/サンプル終端までの処理可能サンプル数を事前計算することで、
    // 内側ループを境界チェックなしの純粋な補間+合成のみにする
    uint32_t i = 0;
    while (i < numFrames) {
        uint32_t chunk = numFrames - i;
        if (chunk > kEnvBlockSize) chunk = kEnvBlockSize;

        float envLevel = volEnv_.processBlock(chunk);
        if (volEnv_.isFinished()) {
            active_ = false;
            goto done;
        }

        // modEnv はピッチとカットオフで共用する（チャンクごとに1回進める）
        float modLevel = modEnvActive_ ? modEnv_.processBlock(chunk) : 0.0f;

        // Portamento / modEnv→ピッチ: チャンク単位(約1.3ms)でピッチオフセットを更新
        if (portaStep_ != 0.0f || modEnvToPitch_ != 0.0f) {
            float cents = portaCents_ + modEnvToPitch_ * modLevel;
            effectiveInc = (cents != 0.0f)
                ? baseInc * exp2f(cents * (1.0f / 1200.0f))
                : baseInc;
            incIdx = (uint32_t)effectiveInc;
            incFrc = (uint16_t)((effectiveInc - incIdx) * 65536.0f);
            inc64 = ((uint64_t)incIdx << 16) | incFrc;
        }
        if (portaStep_ != 0.0f) {
            if (portaCents_ > 0.0f) {
                portaCents_ -= portaStep_ * (float)chunk;
                if (portaCents_ < 0.0f) portaCents_ = 0.0f;
            } else if (portaCents_ < 0.0f) {
                portaCents_ += portaStep_ * (float)chunk;
                if (portaCents_ > 0.0f) portaCents_ = 0.0f;
            } else {
                portaStep_ = 0.0f;  // 0到達後、基準ピッチを1回反映してから停止
            }
        }

        // フィルタ係数: カットオフ/レゾナンスが変わったときだけ計算し直す（1セント未満は無視）
        if (filt) {
            float fc = fcBase_ + cutoffOffsetCents + modEnvToFc_ * modLevel;
            if (fc > (float)kFcTabMax) fc = (float)kFcTabMax;
            if (fc < (float)kFcTabMin) fc = (float)kFcTabMin;
            if (fabsf(fc - lastFc_) >= 1.0f || qCb != lastQ_) {
                updateFilter(fc, qCb);
                fb0 = fb0_; fna1 = fna1_; fna2 = fna2_;
            }
            if (primeFilter) {
                // 途中から掛け始めるとき（CC#74 を下げた等）は、今の入力 x がずっと続いていた
                // ときの定常状態にして段差を出さない。直流ゲインは qGain_（Q>1 の補正。それ以外は1）。
                // 発音直後は x≒0 なので状態も≒0
                float x = (phase < sampleEnd_) ? (float)sampleData_[phase] : 0.0f;
                float yss = qGain_ * x;
                fs1 = yss - fb0 * x;
                fs2 = fb0 * x + fna2 * yss;
                primeFilter = false;
            }
        }

        {
            // ブロック内で不変のゲインを事前計算
            gL = envLevel * gainL;
            gR = envLevel * gainR;
            bool looping = alwaysLoop ||
                           (loopUntilRelease && volEnv_.getStage() != Envelope::RELEASE);
            uint32_t boundary = looping ? loopEnd_ : sampleEnd_;
            // ループ中は最後の1点 (loopEnd-1) の補間相手がループ先頭になるため、
            // 高速経路はその手前までにする
            uint32_t fastBoundary = looping ? loopEnd_ - 1 : boundary;
            uint32_t end = i + chunk;

            while (i < end) {
                // 境界処理（チャンク単位でのみ行う）
                // ループの巻き戻しを終端チェックより先に行う。
                // SF2では loopEnd == sampleEnd のサンプルが普通にあり
                // (TimGM6mb の SoloTrumpet など)、逆順だとループ端で発音が切れる。
                if (looping) {
                    while (phase >= boundary) phase -= loopLen;
                }
                if (phase > safeSampleEnd) {
                    active_ = false;
                    goto done;
                }
                if (!looping && phase >= boundary) {
                    active_ = false;
                    goto done;
                }

                // ループの継ぎ目の1点: 次の点として loopEnd ではなく loopStart を使う。
                // loopEnd の位置はループ外(loopEnd == sampleEnd なら終端後の無音)なので、
                // そのまま補間すると一周ごとにプチッと鳴る。
                if (looping && phase >= fastBoundary) {
                    float s0 = (float)sampleData_[phase];
                    float s1 = (float)sampleData_[loopStart_];
                    float sample = s0 + (s1 - s0) * ((uint16_t)frac * kFracScale);
                    if (filt) {
                        float bx = fb0 * sample;
                        float y = bx + fs1;
                        fs1 = bx + bx + fs2 + fna1 * y;
                        fs2 = bx + fna2 * y;
                        sample = y;
                    }
                    emit(i, sample);
                    frac += incFrc;
                    phase += incIdx + (frac >> 16);
                    frac &= 0xFFFF;
                    i++;
                    continue;
                }

                // 境界に到達するまで境界チェックなしで回せるサンプル数を計算
                uint32_t run = end - i;
                if (inc64 > 0) {
                    uint64_t pos64 = ((uint64_t)phase << 16) | frac;
                    uint64_t bnd64 = (uint64_t)fastBoundary << 16;
                    uint64_t maxSteps = (bnd64 - pos64 - 1) / inc64 + 1;
                    if (maxSteps < run) run = (uint32_t)maxSteps;
                }

                // 純粋な補間+合成ループ（分岐・境界チェックなし）。フィルタの有無で分ける。
                // フィルタありは 補間+フィルタ → 出力 の2つに分ける（1つにまとめると
                // 浮動小数点レジスタが足りず、係数をメモリから読み直して遅くなる）
                if (filt) {
                    runFiltered(sampleData_, phase, frac, incIdx, incFrc, run, xbuf,
                                fb0, fna1, fna2, fs1, fs2);
                    if (hasReverb || hasChorus) {
                        for (uint32_t k = 0; k < run; k++) emit(i + k, xbuf[k]);
                    } else {
                        mixOut(xbuf, run, left + i, right + i, gL, gR);
                    }
                } else if (!hasReverb && !hasChorus) {
                    runPlain(sampleData_, phase, frac, incIdx, incFrc, run, left + i, right + i, gL, gR);
                } else {
                    for (uint32_t k = 0; k < run; k++) {
                        float sample = interpolateSample(phase, (uint16_t)frac);
                        emit(i + k, sample);
                        frac += incFrc;
                        phase += incIdx + (frac >> 16);
                        frac &= 0xFFFF;
                    }
                }
                i += run;
            }
        }
    }
done:
    phaseIndex_ = phase;
    phaseFrac_ = (uint16_t)frac;
    fs1_ = fs1; fs2_ = fs2;
}
