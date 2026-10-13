#pragma once
#include <cstdint>

class Chorus {
public:
    Chorus();
    ~Chorus();

    void init(float sampleRate);
    void process(float* left, float* right, uint32_t numFrames);

    void setRate(float hz);    // LFO rate (0.1-5.0 Hz)
    void setDepth(float d);    // 0.0-1.0
    void setWet(float wet);    // 0.0-1.0

private:
    static constexpr int NUM_VOICES = 3;
    static constexpr float MAX_DELAY_MS = 15.0f;
    static constexpr float BASE_DELAY_MS = 7.0f;

    int16_t* bufferL_ = nullptr;
    int16_t* bufferR_ = nullptr;
    int bufSize_ = 0;
    int writeIndex_ = 0;

    float lfoPhase_[NUM_VOICES] = {};
    float lfoInc_ = 0.0f;
    float sampleRate_ = 48000.0f;
    float depth_ = 0.5f;
    float wet_ = 0.3f;
};
