#pragma once

#include <FS.h>
#include "SF2Parser.h"
#include "Voice.h"
#include "Reverb.h"
#include "Chorus.h"

// Per-channel MIDI state
struct ChannelState {
    uint16_t bank = 0;
    uint8_t program = 0;
    uint8_t volume = 100;
    uint8_t expression = 127;
    uint8_t pan = 64;           // 0=left, 64=center, 127=right
    int16_t pitchBend = 0;      // -8192 ... +8191
    uint8_t pitchBendRange = 2; // semitones
    bool sustain = false;
    uint8_t rpnMSB = 127;
    uint8_t rpnLSB = 127;
    uint8_t nrpnMSB = 127;      // CC#99
    uint8_t nrpnLSB = 127;      // CC#98
    bool nrpnActive = false;    // Data Entry の宛先が NRPN か (最後に選ばれた方)

    // Additional CC state
    uint8_t modulation = 0;     // CC#1
    int8_t attackTimeAdj = 0;   // CC#73 (-64..+63)
    int8_t decayTimeAdj = 0;    // CC#75
    int8_t releaseTimeAdj = 0;  // CC#72
    uint8_t reverbLevel = 40;   // CC#91 (GM default)
    uint8_t chorusLevel = 0;    // CC#93

    // Portamento
    uint8_t portamentoTime = 0; // CC#5
    bool portamentoOn = false;  // CC#65
    int16_t portaSource = -1;   // CC#84 次ノートのグライド元キー (-1=未指定)
    int16_t lastNoteKey = -1;   // 直前のnoteOnキー (CC#65用グライド元)

    // Mono/Poly mode (CC#126/127)
    bool monoMode = false;
    uint8_t heldKeys[16] = {};  // 押鍵中キーのビットマスク (レガート判定用)
};

// ドラムの個別設定 (GS互換 NRPN、ノートごと)。
// 既定値はすべて「SF2のまま」。ドラムのチャンネル(bank 128)で発音したときだけ効く。
struct DrumNoteParams {
    static constexpr uint8_t kPanUnset = 0xFF;
    uint8_t level = 127;          // NRPN 1Ah: 音量 0-127 (127=SF2のまま、値/127 倍)
    uint8_t pan = kPanUnset;      // NRPN 1Ch: 0=ランダム, 1-127=L63〜R63 (64=中央)
    uint8_t reverb = 127;         // NRPN 1Dh: リバーブ送り 0-127 (127=チャンネルの送りのまま)
    uint8_t chorus = 127;         // NRPN 1Eh: コーラス送り 0-127 (127=チャンネルの送りのまま)
};

class Soundfont {
public:
    Soundfont();
    ~Soundfont();

    bool begin(float sampleRate = 44100.0f, int maxPolyphony = 24);

    /// Load a SoundFont (.sf2) file.
    bool loadSF2(fs::File& file);

    /// Load from a pre-parsed SoundFont (e.g. from mmap'd flash).
    bool loadSF2Parsed(sf2::SoundFont& sf);

    void unloadSF2();

    // ---- MIDI interface ----
    void noteOn(uint8_t channel, uint8_t key, uint8_t velocity);
    void noteOff(uint8_t channel, uint8_t key);
    void programChange(uint8_t channel, uint8_t program);
    void controlChange(uint8_t channel, uint8_t cc, uint8_t value);
    void pitchBend(uint8_t channel, int16_t bend);
    void allNotesOff(uint8_t channel);
    void allSoundOff(uint8_t channel);
    void resetAllControllers(uint8_t channel);

    /// 全チャンネルと出力段の調整値を初期状態へ戻す。
    /// GM System On (F0 7E 7F 09 01 F7) 相当。
    /// resetAllControllers と違い、モノ/ポリモードとバンク/プログラムもリセットする。
    /// リバーブのステレオ幅はハード構成に依存するため、必要なら呼び出し側で
    /// setWidth() を再適用すること。
    void resetAll();
    void processMidi(const uint8_t* data, size_t length);

    // ---- Audio rendering ----
    void render(int16_t* stereoBuffer, uint32_t numFrames);

    // ---- 分割レンダ (マルチコア用) ----
    // render() は次の3段を順に呼ぶのと同じ。ボイス計算だけを複数コアへ分けられる。
    //   prepareRender(n)                      チャンネル値の計算と内蔵バスのクリア
    //   renderVoices(bus, part, numParts)     ボイス i % numParts == part を bus へ加算
    //   finishRender(out, n, extra, nExtra)   追加バスを足し込み、エフェクト→int16出力
    // prepareRender から finishRender までの間は MIDI 操作(noteOn等)をしてはいけない。
    // 別コアから renderVoices を呼ぶ場合、part ごとにボイスは重ならないのでロック不要。
    struct RenderBus {
        float* mixL = nullptr;   float* mixR = nullptr;
        float* rvbL = nullptr;   float* rvbR = nullptr;
        float* chrL = nullptr;   float* chrR = nullptr;
        float* tmpL = nullptr;   float* tmpR = nullptr;  // チャンネル単位の作業用
        uint32_t size = 0;
        bool anyReverb = false;  // このバスにリバーブ送りが入ったか
        bool anyChorus = false;
    };
    /// 追加バスを確保する (numFrames 分)。失敗したら false。
    static bool allocBus(RenderBus& bus, uint32_t numFrames);
    static void freeBus(RenderBus& bus);
    /// 追加バスを無音にする (別コア側で renderVoices の前に呼ぶ)
    static void clearBus(RenderBus& bus, uint32_t numFrames);
    RenderBus& mainBus() { return bus_; }

    void prepareRender(uint32_t numFrames);
    void renderVoices(RenderBus& bus, uint32_t numFrames, int part = 0, int numParts = 1);
    void finishRender(int16_t* stereoBuffer, uint32_t numFrames,
                      RenderBus* extra = nullptr, int numExtra = 0);
    void renderFloat(float* leftBuffer, float* rightBuffer, uint32_t numFrames);

    // ---- Status ----
    int  getActiveVoiceCount() const;
    /// リリース中(ノートオフ済みで余韻を鳴らしている)ボイス数。
    /// これが多いとリリースタイムが長すぎてポリフォニーを浪費している。
    int  getReleasingVoiceCount() const;

    /// リリースタイムの上限(秒、既定3.0)。SF2のリリースが長い音色は
    /// ノートオフ後もボイスを占有し続けるため、ここを詰めると実効ポリフォニーが増える。
    /// 反映されるのは以降のノートオンから。
    void setMaxReleaseTime(float sec);
    float getMaxReleaseTime() const { return maxReleaseSec_; }
    bool isLoaded() const { return loaded_; }
    /// リバーブ・ウェット成分のピーク(0.0-1.0)。読み出すとリセットされる（デバッグ用）
    float fetchReverbPeak() { float v = reverbPeak_; reverbPeak_ = 0.0f; return v; }
    const ChannelState& getChannelState(uint8_t ch) const { return channels_[ch & 0x0F]; }
    /// ドラムの個別設定 (NRPN 1Ah/1Ch/1Dh/1Eh で受けたもの)
    const DrumNoteParams& getDrumParams(uint8_t ch, uint8_t key) const { return drumParams_[ch & 0x0F][key & 0x7F]; }
    DrumNoteParams& drumParams(uint8_t ch, uint8_t key) { return drumParams_[ch & 0x0F][key & 0x7F]; }
    /// そのチャンネルの現在のbank/programが実際にどのプリセットに解決されるか。
    /// フォールバックが効いているかの確認用。
    const char* getResolvedPresetName(uint8_t ch) const;


    /// SF2のゾーン別リバーブセンド率(gen16)をどれだけ適用するか。
    /// 0.0 = 無視してCC#91だけで決める（既定。音色間のばらつきが消える）
    /// 1.0 = SF2の指定どおり（TimGM6mbではピアノ7%/ストリングス40-70%と10倍近い差がある）
    void setZoneSendMix(float m) { zoneSendMix_ = (m < 0.0f) ? 0.0f : (m > 1.0f ? 1.0f : m); }
    float getZoneSendMix() const { return zoneSendMix_; }

    // 出力段の既定値（resetAll / GM System On でここへ戻る）。
    // ドライとウェットは 2026-11-02 に実機で聴いて決めた値（旧CC換算で CC#89=34 / CC#90=8、
    // CC#91=90 で確認）。ウェット/ドライ比 0.94（-0.5dB）。
    static constexpr float kDefaultDryLevel  = 0.535f;
    static constexpr float kDefaultReverbWet = 0.504f;
    static constexpr float kDefaultRoomSize  = 1.25f;   // RT60 約2.9秒

    /// ドライ（原音）のレベル。既定 kDefaultDryLevel。
    /// リバーブを深くしたいときは wet を上げるだけだと最終ミックスでクリップするため、
    /// ここを下げてドライ/ウェットのバランスを取る。
    void setDryLevel(float lv) { dryLevel_ = (lv < 0.0f) ? 0.0f : (lv > 8.0f ? 8.0f : lv); }
    float getDryLevel() const { return dryLevel_; }

    // ---- Master volume ----
    /// マスターボリューム (0.0-16.0 = -inf〜+24dB、既定1.0)。
    /// 最終ミックスの ±1.0 クランプの手前で掛かるため、1.0超は編成が小さいときの
    /// 底上げには効くが、元から大きい素材では歪む（ヘッドルームは増えない）。
    void setMasterVolume(float vol) { masterVolume_ = (vol < 0.0f) ? 0.0f : (vol > 16.0f ? 16.0f : vol); }
    float getMasterVolume() const { return masterVolume_; }

    // ---- Effects enable/disable ----
    void setEffectsEnabled(bool en) { effectsEnabled_ = en; }
    bool getEffectsEnabled() const { return effectsEnabled_; }

    // ---- Effects access ----
    Reverb& getReverb() { return reverb_; }
    Chorus& getChorus() { return chorus_; }

private:
    void applyDefaultEffectSettings();
    Voice* allocateVoice(uint8_t channel, uint8_t key);
    const sf2::Preset* findPreset(uint16_t bank, uint8_t program) const;
    static constexpr int MAX_ZONES_PER_NOTE = 8;
    int collectZones(const sf2::Preset& preset, int key, int velocity,
                     sf2::Zone* result, int maxCount) const;
    int collectZonesLazy(const sf2::Preset& preset, int key, int velocity,
                         sf2::Zone* result, int maxCount) const;

    sf2::SoundFont soundFont_;
    Voice* voices_ = nullptr;
    // renderVoices の作業用 (ボイスごとの送り量と処理済みフラグ)。
    // part ごとに触るボイスが重ならないので、別コアから同時に使ってよい。
    float* voiceRvbSend_ = nullptr;
    float* voiceChrSend_ = nullptr;
    uint8_t* voicePending_ = nullptr;
    ChannelState channels_[16];
    DrumNoteParams drumParams_[16][128];
    uint32_t panRandState_ = 12345;   // NRPN 1Ch=0 (ランダムパン) 用
    void handleNrpnData(uint8_t channel, uint8_t value);
    float sampleRate_ = 44100.0f;
    int maxPolyphony_ = 24;
    bool loaded_ = false;
    float masterVolume_ = 1.0f;  // 0.0-16.0 (-inf〜+24dB)
    float maxReleaseSec_ = 3.0f; // リリースタイム上限
    float dryLevel_ = kDefaultDryLevel;  // ドライ(原音)のレベル
    float zoneSendMix_ = 0.0f;   // SF2のゾーン別センド率の適用量
    bool effectsEnabled_ = false; // reverb/chorus (disabled by default, CPU-heavy)

    // Mix buffers (内蔵バス。追加バスは呼び出し側が持つ)
    RenderBus bus_;

    // prepareRender で計算し、renderVoices / finishRender が参照するブロック単位の値
    float pitchRatios_[16] = {};
    float chPanL_[16] = {}, chPanR_[16] = {};
    float chReverbMix_[16] = {}, chChorusMix_[16] = {};
    float chGain_[16] = {};
    bool useEffects_ = false;
    bool needReverb_ = false, needChorus_ = false;

    // Effects
    Reverb reverb_;
    Chorus chorus_;
    // ボイス消滅後にエフェクトテールを鳴らし切るための残りフレーム数
    uint32_t reverbTailFrames_ = 0;
    uint32_t chorusTailFrames_ = 0;
    float reverbPeak_ = 0.0f;  // ウェット成分ピーク（デバッグ計測用、間引きサンプリング）

    // Modulation LFO (per-channel phase tracking)
    float modLfoPhase_[16] = {};
    float modLfoInc_ = 0.0f;
};
