#pragma once
#include <cstdint>

namespace sf2 {
    struct SoundFont;
    struct Zone;
}

// ADSR Envelope Generator (SF2 spec compliant)
class Envelope {
public:
    enum Stage {
        IDLE,
        DELAY,
        ATTACK,
        HOLD,
        DECAY,
        SUSTAIN,
        RELEASE,
        FINISHED
    };

    void init(float sampleRate);
    void setParameters(int16_t delay, int16_t attack, int16_t hold,
                       int16_t decay, int16_t sustain, int16_t release,
                       int keynumToHold = 0, int keynumToDecay = 0, int key = 60);
    /// モジュレーションエンベロープ用。sustain は 0.1% 単位の減少量（0=1.0, 1000=0.0）。
    /// ディケイ/リリースの時間は 0〜1.0 を全部動く時間として扱う（SF2 2.04 §8.1.3）
    void setModParameters(int16_t delay, int16_t attack, int16_t hold,
                          int16_t decay, int16_t sustain, int16_t release,
                          int keynumToHold, int keynumToDecay, int key);
    void noteOn();
    void noteOff();
    // 音色のリリースタイムを無視して指定サンプル数でフェードアウトする
    void quickRelease(uint32_t samples);
    float getLevel() const { return level_; }
    /// リリースタイムの上限(秒)。SF2の値がこれを超えたら切り詰める。
    /// 短くするとリリース中のボイスが早く解放されポリフォニーの浪費が減る。
    void setMaxReleaseSec(float s) { maxReleaseSec_ = (s < 0.01f) ? 0.01f : s; }
    float process();  // returns 0.0 - 1.0
    // nサンプルぶんまとめて状態を進め、ブロック終端のレベルを返す
    // (CapsuleSampler方式: エンベロープ更新をブロック単位に間引いて高速化)
    float processBlock(uint32_t n);

    bool isFinished() const { return stage_ == FINISHED; }
    Stage getStage() const { return stage_; }

private:
    float timecentsToSamples(int16_t tc);

    Stage stage_ = IDLE;
    float sampleRate_ = 44100.0f;
    float level_ = 0.0f;

    uint32_t stageCounter_ = 0;
    uint32_t delaySamples_ = 0;
    uint32_t attackSamples_ = 0;
    uint32_t holdSamples_ = 0;
    uint32_t decaySamples_ = 0;
    uint32_t releaseSamples_ = 0;
    float sustainLevel_ = 1.0f;

    float attackRate_ = 0.0f;
    float decayRate_ = 0.0f;
    float releaseRate_ = 0.0f;
    float maxReleaseSec_ = 3.0f;
    bool linear_ = false;   // setModParameters で設定したとき true
};

// Single voice - renders one sounding note
class Voice {
public:
    static constexpr float kFracScale = 1.0f / 65536.0f;
    static constexpr float kSampleScale = 1.0f / 32768.0f;
    // エンベロープの更新周期（サンプル数）。CapsuleSampler の ADSR_UPDATE_SAMPLE_COUNT に相当。
    // 大きいほど速いが、音量変化の時間分解能が粗くなる（64 = 48kHzで約1.3ms）
    static constexpr uint32_t kEnvBlockSize = 64;

    void init(float sampleRate);
    void activate(const sf2::SoundFont& sf, const sf2::Zone& zone,
                  int key, int velocity, float sampleRate,
                  int8_t attackAdj = 0, int8_t decayAdj = 0, int8_t releaseAdj = 0,
                  float portaFromCents = 0.0f, float portaTimeSec = 0.0f);
    void noteOff();
    /// モノモード/レガートグライドの旧ノート消音用: 約15msでクリックレスに消す
    void fastRelease();
    /// CPU負荷で止める: 小さい音ならすぐ止め、それ以外は約10msでフェードアウトする
    void shed();
    /// shed() でフェードアウト中（負荷制御で数えない・二度選ばない）
    bool isShedding() const { return shedding_; }
    void setMaxReleaseSec(float s) { volEnv_.setMaxReleaseSec(s); }
    void render(float* left, float* right, uint32_t numFrames,
                float channelGain = 1.0f, float pitchRatio = 1.0f,
                float channelPanL = 1.0f, float channelPanR = 1.0f,
                float* reverbL = nullptr, float* reverbR = nullptr,
                float reverbSendLevel = 0.0f,
                float* chorusL = nullptr, float* chorusR = nullptr,
                float chorusSendLevel = 0.0f,
                float cutoffOffsetCents = 0.0f, float qOffsetCb = 0.0f);

    bool isActive() const { return active_; }
    /// 現在のエンベロープ振幅(0.0-1.0)。奪い取り時に「一番小さい音」を選ぶために使う
    float getEnvLevel() const { return volEnv_.getLevel(); }
    bool isReleasing() const { return volEnv_.getStage() == Envelope::RELEASE; }
    int getKey() const { return key_; }
    int getChannel() const { return channel_; }
    uint16_t getExclusiveClass() const { return exclusiveClass_; }

    void setChannel(int ch) { channel_ = ch; }
    void kill() { active_ = false; }

    bool isSustained() const { return sustained_; }
    void setSustained(bool s) { sustained_ = s; }

    float getReverbSend() const { return reverbSend_; }
    float getChorusSend() const { return chorusSend_; }

    /// ドラムの個別設定 (GS NRPN) を activate() の直後に反映する。
    /// gainMul: 音量倍率 / setPan=false なら SF2 のパンのまま、true なら
    /// panNorm (-1.0=左〜+1.0=右) で上書き / rvbMul, chrMul: リバーブ/コーラス送り量の倍率
    void applyDrumParams(float gainMul, bool setPan, float panNorm, float rvbMul, float chrMul);
    float getReverbSendScale() const { return rvbSendScale_; }
    float getChorusSendScale() const { return chrSendScale_; }

private:
    bool filterNeeded(float cutoffOffsetCents, float qOffsetCb) const;
    void updateFilter(float cents, float qCb);

    inline float interpolateSample(uint32_t index, uint16_t frac) {
        float s0 = (float)sampleData_[index];
        float s1 = (float)sampleData_[index + 1];
        return s0 + (s1 - s0) * (frac * kFracScale);
    }

    bool active_ = false;
    bool sustained_ = false;
    bool shedding_ = false;
    int key_ = 0;
    int velocity_ = 0;
    int channel_ = 0;

    // Sample data pointer and bounds
    const int16_t* sampleData_ = nullptr;
    uint32_t sampleStart_ = 0;
    uint32_t sampleEnd_ = 0;
    uint32_t loopStart_ = 0;
    uint32_t loopEnd_ = 0;
    uint16_t sampleMode_ = 0;

    // Phase accumulator (fixed-point)
    uint32_t phaseIndex_ = 0;
    uint16_t phaseFrac_ = 0;
    uint32_t phaseIncIndex_ = 0;
    uint16_t phaseIncFrac_ = 0;
    float basePhaseInc_ = 0.0f;

    // Portamento: 現在のピッチオフセット(セント)を0に向かって漸近させる
    float portaCents_ = 0.0f;
    float portaStep_ = 0.0f;   // 1サンプルあたりの減少量(セント)

    // Gain and panning
    float gain_ = 1.0f;
    float panLeft_ = 1.0f;
    float panRight_ = 1.0f;

    // Effects send
    float reverbSend_ = 0.0f;
    float chorusSend_ = 0.0f;
    float rvbSendScale_ = 1.0f;   // ドラム個別のリバーブ送り倍率
    float chrSendScale_ = 1.0f;   // ドラム個別のコーラス送り倍率

    // Envelope
    Envelope volEnv_;
    Envelope modEnv_;           // modEnvActive_ のときだけ進める
    bool modEnvActive_ = false; // modEnvToPitch_ か modEnvToFc_ が0でない
    float modEnvToPitch_ = 0.0f; // セント（modEnv の値 1.0 のときのピッチ変化）

    // フィルタ（2極ローパス）。fcBase_ は絶対セント、qBase_ は cB（SF2 の値そのまま）
    float fcBase_ = 13500.0f;
    float qBase_ = 0.0f;
    float modEnvToFc_ = 0.0f;   // セント（modEnv の値 1.0 のときのカットオフ変化）
    bool filterRunning_ = false;
    float lastFc_ = -1.0e9f;    // 係数を計算したときのカットオフ（変化の検出用）
    float lastQ_ = -1.0f;
    float invTwoQ_ = 0.0f, qGain_ = 1.0f;
    float fb0_ = 0.0f, fna1_ = 0.0f, fna2_ = 0.0f;   // na1 = -a1, na2 = -a2
    float fs1_ = 0.0f, fs2_ = 0.0f;   // 転置直接形II の状態

    uint16_t exclusiveClass_ = 0;
    float sampleRate_ = 44100.0f;
};
