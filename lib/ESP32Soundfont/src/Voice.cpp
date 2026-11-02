#include "Voice.h"
#include "SF2Parser.h"
#include <cmath>
#include <cstring>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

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
}

void Voice::activate(const sf2::SoundFont& sf, const sf2::Zone& zone,
                     int key, int velocity, float sampleRate,
                     int8_t attackAdj, int8_t decayAdj, int8_t releaseAdj,
                     float portaFromCents, float portaTimeSec) {
    sampleRate_ = sampleRate;
    active_ = true;
    sustained_ = false;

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

    // モジュレーションエンベロープ → ピッチ。GeneralUser GS の Ocarina などは
    // coarseTune で下げたサンプルをこれで戻して正しい音程にしている（サステイン中も効く）
    modEnvToPitch_ = (float)zone.modEnvToPitchVal;
    if (modEnvToPitch_ != 0.0f) {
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
    if (modEnvToPitch_ != 0.0f) modEnv_.noteOff();
}

void Voice::fastRelease() {
    volEnv_.quickRelease((uint32_t)(sampleRate_ * 0.015f));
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

__attribute((optimize("-O3")))
void Voice::render(float* left, float* right, uint32_t numFrames,
                   float channelGain, float pitchRatio,
                   float channelPanL, float channelPanR,
                   float* reverbL, float* reverbR, float reverbSendLevel,
                   float* chorusL, float* chorusR, float chorusSendLevel) {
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

        // Portamento / modEnv→ピッチ: チャンク単位(約1.3ms)でピッチオフセットを更新
        if (portaStep_ != 0.0f || modEnvToPitch_ != 0.0f) {
            float cents = portaCents_;
            if (modEnvToPitch_ != 0.0f) cents += modEnvToPitch_ * modEnv_.processBlock(chunk);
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

        {
            // ブロック内で不変のゲインを事前計算
            float gL = envLevel * gainL;
            float gR = envLevel * gainR;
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
                    float outL = sample * gL;
                    float outR = sample * gR;
                    left[i] += outL;
                    right[i] += outR;
                    if (hasReverb) {
                        reverbL[i] += outL * reverbSendLevel;
                        reverbR[i] += outR * reverbSendLevel;
                    }
                    if (hasChorus) {
                        chorusL[i] += outL * chorusSendLevel;
                        chorusR[i] += outR * chorusSendLevel;
                    }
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

                // 純粋な補間+合成ループ（分岐・境界チェックなし）
                float* dstL = left + i;
                float* dstR = right + i;
                for (uint32_t k = 0; k < run; k++) {
                    float sample = interpolateSample(phase, (uint16_t)frac);
                    float outL = sample * gL;
                    float outR = sample * gR;
                    dstL[k] += outL;
                    dstR[k] += outR;

                    // Effects send (branch predictor learns constant outcome)
                    if (hasReverb) {
                        reverbL[i + k] += outL * reverbSendLevel;
                        reverbR[i + k] += outR * reverbSendLevel;
                    }
                    if (hasChorus) {
                        chorusL[i + k] += outL * chorusSendLevel;
                        chorusR[i + k] += outR * chorusSendLevel;
                    }

                    frac += incFrc;
                    phase += incIdx + (frac >> 16);
                    frac &= 0xFFFF;
                }
                i += run;
            }
        }
    }
done:
    phaseIndex_ = phase;
    phaseFrac_ = (uint16_t)frac;
}
