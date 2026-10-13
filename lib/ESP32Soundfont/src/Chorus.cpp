#include "Chorus.h"
#include <cstring>
#include <cstdlib>
#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

Chorus::Chorus() {}

Chorus::~Chorus() {
    free(bufferL_);
    free(bufferR_);
}

void Chorus::init(float sampleRate) {
    sampleRate_ = sampleRate;
    bufSize_ = (int)(MAX_DELAY_MS * 0.001f * sampleRate) + 2;

    free(bufferL_);
    free(bufferR_);
    bufferL_ = (int16_t*)calloc(bufSize_, sizeof(int16_t));
    bufferR_ = (int16_t*)calloc(bufSize_, sizeof(int16_t));
    writeIndex_ = 0;

    // Phase offsets for each voice (evenly distributed)
    for (int i = 0; i < NUM_VOICES; i++) {
        lfoPhase_[i] = (float)i / NUM_VOICES * 2.0f * (float)M_PI;
    }

    setRate(1.0f);
}

void Chorus::process(float* left, float* right, uint32_t numFrames) {
    if (!bufferL_ || !bufferR_) return;

    float baseDelay = BASE_DELAY_MS * 0.001f * sampleRate_;
    float modRange = depth_ * (MAX_DELAY_MS - BASE_DELAY_MS) * 0.5f * 0.001f * sampleRate_;
    float gain = 1.0f / NUM_VOICES;
    float invNumFrames = 1.0f / (float)numFrames;
    const float fBufSize = (float)bufSize_;

    // Pre-compute LFO: sinf at block start/end, linear interpolation in between
    float lfoStart[NUM_VOICES], lfoDelta[NUM_VOICES];
    for (int v = 0; v < NUM_VOICES; v++) {
        lfoStart[v] = sinf(lfoPhase_[v]);
        float endPhase = lfoPhase_[v] + lfoInc_ * numFrames;
        lfoDelta[v] = (sinf(endPhase) - lfoStart[v]) * invNumFrames;
    }

    for (uint32_t i = 0; i < numFrames; i++) {
        // Write input to delay buffers
        float inL = left[i];
        float inR = right[i];
        float clL = inL > 1.0f ? 1.0f : (inL < -1.0f ? -1.0f : inL);
        float clR = inR > 1.0f ? 1.0f : (inR < -1.0f ? -1.0f : inR);
        bufferL_[writeIndex_] = (int16_t)(clL * 32767.0f);
        bufferR_[writeIndex_] = (int16_t)(clR * 32767.0f);

        float outL = 0.0f, outR = 0.0f;

        // 1ボイスにつき読み出し位置を1回だけ計算し、L/Rで共用する。
        // (以前は読み出し関数を L/R 別に呼んでいて、関数呼び出しと位置計算が
        //  毎サンプル6回ずつ走り、ESP32-S3で1ブロック約650µsかかっていた)
        const float wpos = (float)writeIndex_;
        for (int v = 0; v < NUM_VOICES; v++) {
            float lfo = lfoStart[v] + lfoDelta[v] * i;
            float delay = baseDelay + lfo * modRange;
            if (delay < 1.0f) delay = 1.0f;

            float readPos = wpos - delay;
            if (readPos < 0.0f) readPos += fBufSize;
            int idx0 = (int)readPos;
            int idx1 = idx0 + 1;
            if (idx1 >= bufSize_) idx1 -= bufSize_;
            float frac = readPos - idx0;
            float sL = (bufferL_[idx0] * (1.0f - frac) + bufferL_[idx1] * frac) * (1.0f / 32767.0f);
            float sR = (bufferR_[idx0] * (1.0f - frac) + bufferR_[idx1] * frac) * (1.0f / 32767.0f);

            // Alternate voices between L/R for stereo spread
            if (v & 1) {
                outR += sR;
                outL += sL * 0.5f;
            } else {
                outL += sL;
                outR += sR * 0.5f;
            }
        }

        left[i]  = outL * gain * wet_;
        right[i] = outR * gain * wet_;

        if (++writeIndex_ >= bufSize_) writeIndex_ = 0;
    }

    // Advance LFO phases
    for (int v = 0; v < NUM_VOICES; v++) {
        lfoPhase_[v] += lfoInc_ * numFrames;
        if (lfoPhase_[v] >= 2.0f * (float)M_PI)
            lfoPhase_[v] -= 2.0f * (float)M_PI;
    }
}

void Chorus::setRate(float hz) {
    if (hz < 0.1f) hz = 0.1f;
    if (hz > 5.0f) hz = 5.0f;
    lfoInc_ = 2.0f * (float)M_PI * hz / sampleRate_;
}

void Chorus::setDepth(float d) {
    depth_ = (d < 0.0f) ? 0.0f : (d > 1.0f ? 1.0f : d);
}

void Chorus::setWet(float wet) {
    wet_ = (wet < 0.0f) ? 0.0f : (wet > 1.0f ? 1.0f : wet);
}
