#include "Soundfont.h"
#include <cstring>
#include <cmath>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Fast 2^x approximation (3rd order polynomial, |x| < 0.5 → error < 0.1%)
static inline float fast_exp2(float x) {
    float x2 = x * x;
    return 1.0f + 0.6931472f * x + 0.2402265f * x2 + 0.05550411f * x2 * x;
}

Soundfont::Soundfont() {}

Soundfont::~Soundfont() {
    unloadSF2();
    delete[] voices_;
    voices_ = nullptr;
    delete[] voiceRvbSend_; delete[] voiceChrSend_; delete[] voicePending_;
    freeBus(bus_);
}

// ============================================================
// Initialisation
// ============================================================

bool Soundfont::begin(float sampleRate, int maxPolyphony) {
    sampleRate_   = sampleRate;
    maxPolyphony_ = maxPolyphony;
    voiceLimit_ = maxPolyphony;

    delete[] voices_;
    voices_ = new Voice[maxPolyphony];
    delete[] voiceRvbSend_; delete[] voiceChrSend_; delete[] voicePending_;
    voiceRvbSend_ = new float[maxPolyphony];
    voiceChrSend_ = new float[maxPolyphony];
    voicePending_ = new uint8_t[maxPolyphony]();
    for (int i = 0; i < maxPolyphony; i++) {
        voices_[i].init(sampleRate);
    }

    for (int i = 0; i < 16; i++) {
        channels_[i] = ChannelState();
        modLfoPhase_[i] = 0.0f;
    }
    channels_[9].bank = 128;

    // Modulation LFO: ~6Hz default (GM standard vibrato rate)
    modLfoInc_ = 2.0f * (float)M_PI * 6.0f / sampleRate;

    // Init effects
    reverb_.init(sampleRate);
    chorus_.init(sampleRate);
    applyDefaultEffectSettings();

    return true;
}

bool Soundfont::loadSF2(fs::File& file) {
    sf2::SF2Parser parser;
    sf2::SoundFont sf;
    if (!parser.parse(file, sf)) {
        return false;
    }
    return loadSF2Parsed(sf);
}

bool Soundfont::loadSF2Parsed(sf2::SoundFont& sf) {
    unloadSF2();
    soundFont_.sampleData = sf.sampleData;
    soundFont_.sampleDataSize = sf.sampleDataSize;
    soundFont_.mmapped = sf.mmapped;
    soundFont_.presets = std::move(sf.presets);
    soundFont_.presetZones = std::move(sf.presetZones);
    soundFont_.instruments = std::move(sf.instruments);
    soundFont_.instrumentZones = std::move(sf.instrumentZones);
    soundFont_.sampleHeaders = std::move(sf.sampleHeaders);
    // Transfer lazy zone raw pointers (mmap mode)
    soundFont_.rawPbags = sf.rawPbags;
    soundFont_.rawPbagCount = sf.rawPbagCount;
    soundFont_.rawPgens = sf.rawPgens;
    soundFont_.rawPgenCount = sf.rawPgenCount;
    soundFont_.rawIbags = sf.rawIbags;
    soundFont_.rawIbagCount = sf.rawIbagCount;
    soundFont_.rawIgens = sf.rawIgens;
    soundFont_.rawIgenCount = sf.rawIgenCount;
    sf.sampleData = nullptr;
    sf.sampleDataSize = 0;
    sf.mmapped = false;
    loaded_ = true;
    return true;
}

void Soundfont::unloadSF2() {
    if (loaded_) {
        for (int i = 0; i < maxPolyphony_; i++) {
            voices_[i].kill();
        }
        soundFont_.free();
        loaded_ = false;
    }
}

// ============================================================
// Preset lookup
// ============================================================

const sf2::Preset* Soundfont::findPreset(uint16_t bank, uint8_t program) const {
    for (const auto& p : soundFont_.presets) {
        if (p.bank == bank && p.program == program)
            return &p;
    }
    if (bank == 128) {
        // ドラムバンク: 該当キットが無ければ Standard キット(128:0)に落とす。
        // ここでSF2先頭プリセットに落ちると、ドラムのつもりがメロディ音色
        // (TimGM6mbでは bank0:73 "Flute TB")が鳴ってしまう。
        for (const auto& p : soundFont_.presets) {
            if (p.bank == 128 && p.program == 0)
                return &p;
        }
    } else if (bank != 0) {
        // バリエーションバンク: 同じプログラム番号のbank0音色に落とす(GS準拠)
        for (const auto& p : soundFont_.presets) {
            if (p.bank == 0 && p.program == program)
                return &p;
        }
    }
    if (!soundFont_.presets.empty())
        return &soundFont_.presets[0];
    return nullptr;
}

// ============================================================
// Zone collection
// ============================================================

int Soundfont::collectZones(const sf2::Preset& preset, int key, int velocity,
                             sf2::Zone* result, int maxCount) const {
    if (soundFont_.useLazyZones()) {
        return collectZonesLazy(preset, key, velocity, result, maxCount);
    }
    // Pre-built zones path (file-based parsing)
    int count = 0;
    for (uint16_t pz = preset.bagIndexStart; pz < preset.bagIndexEnd; pz++) {
        const sf2::Zone& pZone = soundFont_.presetZones[pz];
        if (pZone.instrumentIndex < 0) continue;
        if (key < pZone.keyLo || key > pZone.keyHi) continue;
        if (velocity < pZone.velLo || velocity > pZone.velHi) continue;

        int instIdx = pZone.instrumentIndex;
        if (instIdx < 0 || instIdx >= (int)soundFont_.instruments.size()) continue;

        const sf2::Instrument& inst = soundFont_.instruments[instIdx];
        for (uint16_t iz = inst.bagIndexStart; iz < inst.bagIndexEnd; iz++) {
            if (count >= maxCount) return count;
            const sf2::Zone& iZone = soundFont_.instrumentZones[iz];
            if (iZone.sampleIndex < 0) continue;
            if (key < iZone.keyLo || key > iZone.keyHi) continue;
            if (velocity < iZone.velLo || velocity > iZone.velHi) continue;
            result[count++] = iZone;
        }
    }
    return count;
}

// Build zones on-the-fly from mmap'd flash data (zero RAM for zone storage)
int Soundfont::collectZonesLazy(const sf2::Preset& preset, int key, int velocity,
                                 sf2::Zone* result, int maxCount) const {
    int count = 0;
    const auto* pbags = soundFont_.rawPbags;
    const auto* pgens = soundFont_.rawPgens;
    size_t pbagCount = soundFont_.rawPbagCount;
    size_t pgenCount = soundFont_.rawPgenCount;
    const auto* ibags = soundFont_.rawIbags;
    const auto* igens = soundFont_.rawIgens;
    size_t ibagCount = soundFont_.rawIbagCount;
    size_t igenCount = soundFont_.rawIgenCount;

    // Build preset-level global zone (first bag without instrument ref)
    // プリセット階層のジェネレータは楽器階層への相対値なので、Zoneに直接入れず
    // ジェネレータ番号ごとに記録しておき、最後に楽器ゾーンへ足す（SF2 2.04 §9.4）。
    // 個別ゾーンの値はグローバルゾーンの値を置き換える。
    sf2::Zone presetGlobal;
    bool hasPresetGlobal = false;
    int16_t globalGen[sf2::genEndOper] = {};
    bool globalSet[sf2::genEndOper] = {};
    uint16_t pBagStart = preset.bagIndexStart;
    uint16_t pBagEnd = preset.bagIndexEnd;

    if (pBagStart < pBagEnd && pBagStart < pbagCount) {
        uint16_t genStart = pbags[pBagStart].genNdx;
        uint16_t genEnd = (pBagStart + 1 < pbagCount) ? pbags[pBagStart + 1].genNdx : (uint16_t)pgenCount;
        bool hasInst = false;
        for (uint16_t g = genStart; g < genEnd && g < pgenCount; g++) {
            if (pgens[g].genOper == sf2::genInstrument) { hasInst = true; break; }
        }
        if (!hasInst) {
            for (uint16_t g = genStart; g < genEnd && g < pgenCount; g++) {
                if (pgens[g].genOper == sf2::genKeyRange) {
                    presetGlobal.keyLo = pgens[g].genAmount.range.lo;
                    presetGlobal.keyHi = pgens[g].genAmount.range.hi;
                } else if (pgens[g].genOper == sf2::genVelRange) {
                    presetGlobal.velLo = pgens[g].genAmount.range.lo;
                    presetGlobal.velHi = pgens[g].genAmount.range.hi;
                } else if (pgens[g].genOper < sf2::genEndOper) {
                    globalGen[pgens[g].genOper] = pgens[g].genAmount.shAmount;
                    globalSet[pgens[g].genOper] = true;
                }
            }
            hasPresetGlobal = true;
            pBagStart++;  // skip global bag
        }
    }

    // Iterate preset bags
    for (uint16_t b = pBagStart; b < pBagEnd && b < pbagCount; b++) {
        sf2::Zone pZone;
        int16_t presetGen[sf2::genEndOper];
        bool presetSet[sf2::genEndOper];
        memcpy(presetGen, globalGen, sizeof(presetGen));
        memcpy(presetSet, globalSet, sizeof(presetSet));

        uint16_t genStart = pbags[b].genNdx;
        uint16_t genEnd = (b + 1 < pbagCount) ? pbags[b + 1].genNdx : (uint16_t)pgenCount;

        for (uint16_t g = genStart; g < genEnd && g < pgenCount; g++) {
            uint16_t gen = pgens[g].genOper;
            if (gen == sf2::genKeyRange) {
                pZone.keyLo = pgens[g].genAmount.range.lo;
                pZone.keyHi = pgens[g].genAmount.range.hi;
            } else if (gen == sf2::genVelRange) {
                pZone.velLo = pgens[g].genAmount.range.lo;
                pZone.velHi = pgens[g].genAmount.range.hi;
            } else if (gen == sf2::genInstrument) {
                pZone.instrumentIndex = pgens[g].genAmount.shAmount;
            } else if (gen < sf2::genEndOper) {
                presetGen[gen] = pgens[g].genAmount.shAmount;
                presetSet[gen] = true;
            }
        }

        if (pZone.instrumentIndex < 0) continue;
        if (key < pZone.keyLo || key > pZone.keyHi) continue;
        if (velocity < pZone.velLo || velocity > pZone.velHi) continue;

        int instIdx = pZone.instrumentIndex;
        if (instIdx < 0 || instIdx >= (int)soundFont_.instruments.size()) continue;
        const sf2::Instrument& inst = soundFont_.instruments[instIdx];

        // Build instrument-level global zone
        sf2::Zone instGlobal;
        bool hasInstGlobal = false;
        uint16_t iBagStart = inst.bagIndexStart;
        uint16_t iBagEnd = inst.bagIndexEnd;

        if (iBagStart < iBagEnd && iBagStart < ibagCount) {
            uint16_t iGenStart = ibags[iBagStart].instGenNdx;
            uint16_t iGenEnd = (iBagStart + 1 < ibagCount) ? ibags[iBagStart + 1].instGenNdx : (uint16_t)igenCount;
            bool hasSample = false;
            for (uint16_t g = iGenStart; g < iGenEnd && g < igenCount; g++) {
                if (igens[g].genOper == sf2::genSampleID) { hasSample = true; break; }
            }
            if (!hasSample) {
                for (uint16_t g = iGenStart; g < iGenEnd && g < igenCount; g++) {
                    uint16_t gen = igens[g].genOper;
                    if (gen == sf2::genKeyRange) {
                        instGlobal.keyLo = igens[g].genAmount.range.lo;
                        instGlobal.keyHi = igens[g].genAmount.range.hi;
                    } else if (gen == sf2::genVelRange) {
                        instGlobal.velLo = igens[g].genAmount.range.lo;
                        instGlobal.velHi = igens[g].genAmount.range.hi;
                    } else {
                        sf2::SF2Parser::applyGenerator(instGlobal, gen, igens[g].genAmount.shAmount);
                    }
                }
                hasInstGlobal = true;
                iBagStart++;
            }
        }

        // Iterate instrument bags
        for (uint16_t ib = iBagStart; ib < iBagEnd && ib < ibagCount; ib++) {
            sf2::Zone iZone;
            if (hasInstGlobal) {
                iZone = instGlobal;
                iZone.keyLo = 0; iZone.keyHi = 127;
                iZone.velLo = 0; iZone.velHi = 127;
            }

            uint16_t iGenStart = ibags[ib].instGenNdx;
            uint16_t iGenEnd = (ib + 1 < ibagCount) ? ibags[ib + 1].instGenNdx : (uint16_t)igenCount;

            for (uint16_t g = iGenStart; g < iGenEnd && g < igenCount; g++) {
                uint16_t gen = igens[g].genOper;
                if (gen == sf2::genKeyRange) {
                    iZone.keyLo = igens[g].genAmount.range.lo;
                    iZone.keyHi = igens[g].genAmount.range.hi;
                } else if (gen == sf2::genVelRange) {
                    iZone.velLo = igens[g].genAmount.range.lo;
                    iZone.velHi = igens[g].genAmount.range.hi;
                } else if (gen == sf2::genSampleID) {
                    iZone.sampleIndex = igens[g].genAmount.shAmount;
                } else {
                    sf2::SF2Parser::applyGenerator(iZone, gen, igens[g].genAmount.shAmount);
                }
            }

            if (iZone.sampleIndex < 0) continue;
            if (key < iZone.keyLo || key > iZone.keyHi) continue;
            if (velocity < iZone.velLo || velocity > iZone.velHi) continue;
            if (count >= maxCount) return count;
            for (uint16_t gen = 0; gen < sf2::genEndOper; gen++) {
                if (presetSet[gen]) sf2::SF2Parser::addPresetGenerator(iZone, gen, presetGen[gen]);
            }
            result[count++] = iZone;
        }
    }
    return count;
}

// ============================================================
// Voice allocation
// ============================================================

int Soundfont::countSoundingVoices() const {
    int n = 0;
    for (int i = 0; i < maxPolyphony_; i++)
        if (voices_[i].isActive() && !voices_[i].isShedding()) n++;
    return n;
}

void Soundfont::adaptPolyphony(uint32_t renderUs, uint32_t budgetUs) {
    if (budgetUs == 0) return;
    if (shedHold_ > 0) {   // 止めたボイスのフェードアウトが終わるのを待つ
        shedHold_--;
        return;
    }
    if (renderUs > budgetUs * kLoadHigh) {
        lowLoadBlocks_ = 0;
        int sounding = countSoundingVoices();
        if (sounding <= kMinVoiceLimit) return;
        // 1ボイスあたりの時間（エフェクト等の固定分も含むので多めに出る＝控えめに減らす）から、
        // kLoadTarget に収めるために止める数を見積もる。足りなければ待ち時間のあとでまた減らす。
        // このブロックで計算したのはフェード中も含む全ボイスなので、それで割る
        int rendered = getActiveVoiceCount();
        float perVoice = (float)renderUs / (float)(rendered > 0 ? rendered : 1);
        int n = (int)ceilf(((float)renderUs - budgetUs * kLoadTarget) / perVoice);
        if (n < 1) n = 1;
        int limit = sounding - n;
        if (limit < kMinVoiceLimit) limit = kMinVoiceLimit;
        voiceLimit_ = limit;
        // 止める順: リリース中の小さいもの → 発音中の小さいもの
        for (int k = sounding - limit; k > 0; k--) {
            Voice* victim = nullptr;
            float quietest = 2.0f;
            for (int pass = 0; pass < 2 && !victim; pass++) {
                for (int i = 0; i < maxPolyphony_; i++) {
                    Voice& v = voices_[i];
                    if (!v.isActive() || v.isShedding()) continue;
                    if (pass == 0 && !v.isReleasing()) continue;
                    float lv = v.getEnvLevel();
                    if (lv < quietest) { quietest = lv; victim = &v; }
                }
            }
            if (!victim) break;
            victim->shed();
        }
        shedHold_ = kShedHoldBlocks;
    } else if (renderUs < budgetUs * kLoadLow) {
        if (voiceLimit_ < maxPolyphony_ && ++lowLoadBlocks_ >= kLimitRecoverBlocks) {
            voiceLimit_++;
            lowLoadBlocks_ = 0;
        }
    } else {
        lowLoadBlocks_ = 0;
    }
}

Voice* Soundfont::allocateVoice(uint8_t channel, uint8_t key) {
    // 1) 空きボイス。ただし CPU 負荷で上限を下げているときは、上限に達していれば
    //    空きがあっても使わず、下の規則で奪う
    if (voiceLimit_ >= maxPolyphony_ || countSoundingVoices() < voiceLimit_) {
        for (int i = 0; i < maxPolyphony_; i++) {
            if (!voices_[i].isActive())
                return &voices_[i];
        }
    }

    // 2) リリース中のうち「一番小さく鳴っているもの」を奪う。
    //    最初に見つかったものを奪うと、減衰しきったボイスを残したまま
    //    鳴り始めたばかりの余韻を切ってしまい、ブツッと聞こえる。
    Voice* victim = nullptr;
    float quietest = 2.0f;
    // 発音中のボイスだけから選ぶ（CPU負荷で上限を下げているときは空きボイスが残っている）
    for (int i = 0; i < maxPolyphony_; i++) {
        if (!voices_[i].isActive() || !voices_[i].isReleasing()) continue;
        float lv = voices_[i].getEnvLevel();
        if (lv < quietest) { quietest = lv; victim = &voices_[i]; }
    }

    // 3) 全ボイスが発音中なら、全体で一番小さいものを奪う（旧実装は0番固定だった）
    if (!victim) {
        quietest = 2.0f;
        for (int i = 0; i < maxPolyphony_; i++) {
            if (!voices_[i].isActive()) continue;
            float lv = voices_[i].getEnvLevel();
            if (lv < quietest) { quietest = lv; victim = &voices_[i]; }
        }
    }
    if (!victim) victim = &voices_[0];

    // 奪ったボイスは直後に activate() でエンベロープごと初期化されるため、
    // ここでフェードをかけても効果がない。最も振幅の小さいものを選ぶことが
    // そのまま不連続量の最小化になる。
    return victim;
}

// ============================================================
// MIDI: Note On / Off
// ============================================================

static inline bool anyKeyHeld(const ChannelState& cs) {
    for (int i = 0; i < 16; i++) {
        if (cs.heldKeys[i]) return true;
    }
    return false;
}

static inline void setKeyHeld(ChannelState& cs, uint8_t key, bool held) {
    if (held) cs.heldKeys[(key & 0x7F) >> 3] |=  (1 << (key & 7));
    else      cs.heldKeys[(key & 0x7F) >> 3] &= ~(1 << (key & 7));
}

void Soundfont::noteOn(uint8_t channel, uint8_t key, uint8_t velocity) {
    if (!loaded_ || channel >= 16) return;

    if (velocity == 0) {
        noteOff(channel, key);
        return;
    }

    const sf2::Preset* preset = findPreset(channels_[channel].bank,
                                            channels_[channel].program);
    if (!preset) return;

    sf2::Zone zones[MAX_ZONES_PER_NOTE];
    int zoneCount = collectZones(*preset, key, velocity, zones, MAX_ZONES_PER_NOTE);

    ChannelState& cs = channels_[channel];

    // レガート判定: このnoteOn時点で他のキーが押されたままか
    bool legato = anyKeyHeld(cs);
    setKeyHeld(cs, key, true);

    // Portamento: グライド元キーを決定
    // CC#84優先、なければCC#65オン時にレガート(前ノート保持中)なら直前ノート
    float portaFromCents = 0.0f;
    float portaTimeSec = 0.0f;
    bool glideSteal = false;  // CC#65レガートグライド時は旧ノートを消して単音化
    {
        int src = -1;
        if (cs.portaSource >= 0) {
            src = cs.portaSource;
            cs.portaSource = -1;  // CC#84は次の1ノートのみ有効
        } else if (cs.portamentoOn && legato) {
            src = cs.lastNoteKey;
            // ポリモードのポルタメントは前ノートからグライドするだけで、
            // 他のノートは消さない(GS/XG準拠)。単音化はモノモードの役目。
            // ここで無条件に消していたため、ポルタメントONのチャンネルは
            // CC#127(ポリ)を送っても単音のまま戻らなかった。
            glideSteal = cs.monoMode;
        }
        if (src >= 0 && src != key) {
            portaFromCents = (float)(src - key) * 100.0f;
            // CC#5 → グライド時間: GS系実測カーブ準拠 (40=約0.25s, 64=約0.9s, 100=約6s, 上限10s)
            portaTimeSec = 0.03f * powf(2.0f, cs.portamentoTime / 13.0f);
            if (portaTimeSec > 10.0f) portaTimeSec = 10.0f;
        }
        cs.lastNoteKey = key;
    }

    // Mono mode (CC#126) またはレガートグライド時: 同チャンネルの他ノートを高速消音して単音化
    // (SF2のリリースタイムだと長すぎて和音に聞こえるため約15msで消す)
    if (cs.monoMode || glideSteal) {
        for (int i = 0; i < maxPolyphony_; i++) {
            if (voices_[i].isActive() &&
                voices_[i].getChannel() == channel &&
                voices_[i].getKey() != key) {
                voices_[i].setSustained(false);
                voices_[i].fastRelease();
            }
        }
    }

    // 同じキーの既存ボイスを退ける。
    // kill()(即座にactive_=false)だと鳴っている途中の波形が不連続に切れて
    // プチッとノイズが出る(同音連打で顕著)。約15msでフェードしてから消す。
    for (int i = 0; i < maxPolyphony_; i++) {
        if (voices_[i].isActive() &&
            voices_[i].getChannel() == channel &&
            voices_[i].getKey() == key) {
            voices_[i].setSustained(false);
            voices_[i].fastRelease();
        }
    }

    // ドラムの個別設定 (GS NRPN)。ドラムのチャンネルで、何か設定されているときだけ掛ける。
    // ランダムパンは1ノートにつき1回だけ決め、レイヤー(複数ゾーン)で揃える。
    bool drumSet = false;
    bool drumSetPan = false;
    float drumGain = 1.0f, drumPan = 0.0f, drumRvb = 1.0f, drumChr = 1.0f;
    if (cs.bank == 128) {
        const DrumNoteParams& dp = drumParams_[channel][key & 0x7F];
        drumGain = dp.level  / 127.0f;
        drumRvb  = dp.reverb / 127.0f;
        drumChr  = dp.chorus / 127.0f;
        if (dp.pan == 0) {
            panRandState_ = panRandState_ * 1664525u + 1013904223u;
            drumPan = (float)(panRandState_ >> 8) / (float)(1u << 24) * 2.0f - 1.0f;
            drumSetPan = true;
        } else if (dp.pan != DrumNoteParams::kPanUnset) {
            drumPan = (dp.pan - 64) / 63.0f;
            drumSetPan = true;
        }
        drumSet = dp.level != 127 || dp.reverb != 127 || dp.chorus != 127 ||
                  dp.pan != DrumNoteParams::kPanUnset;
    }

    // このnoteOnで起動したボイス。後続ゾーンの排他クラス処理で
    // 自分のレイヤーを消さないようにするため覚えておく。
    // (以前は64bitマスクだったため、65番目以降のボイスが対象外になっていた)
    Voice* newVoices[MAX_ZONES_PER_NOTE];
    int newVoiceCount = 0;

    for (int z = 0; z < zoneCount; z++) {
        const sf2::Zone& zone = zones[z];
        if (zone.exclusiveClass > 0) {
            for (int i = 0; i < maxPolyphony_; i++) {
                bool mine = false;
                for (int n = 0; n < newVoiceCount; n++) mine |= (newVoices[n] == &voices_[i]);
                if (mine) continue;
                if (voices_[i].isActive() &&
                    voices_[i].getChannel() == channel &&
                    voices_[i].getExclusiveClass() == zone.exclusiveClass) {
                    // 排他クラス(オープンHH→クローズHH等)も同様にフェードで消す
                    voices_[i].setSustained(false);
                    voices_[i].fastRelease();
                }
            }
        }

        Voice* voice = allocateVoice(channel, key);
        if (voice) {
            if (newVoiceCount < MAX_ZONES_PER_NOTE) newVoices[newVoiceCount++] = voice;
            voice->setChannel(channel);
            voice->activate(soundFont_, zone, key, velocity, sampleRate_,
                           channels_[channel].attackTimeAdj,
                           channels_[channel].decayTimeAdj,
                           channels_[channel].releaseTimeAdj,
                           portaFromCents, portaTimeSec);
            if (drumSet) voice->applyDrumParams(drumGain, drumSetPan, drumPan, drumRvb, drumChr);
        }
    }
}

void Soundfont::noteOff(uint8_t channel, uint8_t key) {
    if (channel >= 16) return;

    setKeyHeld(channels_[channel], key, false);

    for (int i = 0; i < maxPolyphony_; i++) {
        if (voices_[i].isActive() &&
            voices_[i].getChannel() == channel &&
            voices_[i].getKey() == key &&
            !voices_[i].isReleasing()) {
            if (channels_[channel].sustain) {
                voices_[i].setSustained(true);
            } else {
                voices_[i].noteOff();
            }
        }
    }
}

// ============================================================
// MIDI: Program / Control / Pitch
// ============================================================

void Soundfont::programChange(uint8_t channel, uint8_t program) {
    if (channel >= 16) return;
    channels_[channel].program = program;
}

void Soundfont::controlChange(uint8_t channel, uint8_t cc, uint8_t value) {
    if (channel >= 16) return;

    switch (cc) {
        case 0:   channels_[channel].bank = (channels_[channel].bank & 0x007F) | ((uint16_t)value << 7); break;
        case 32:  channels_[channel].bank = (channels_[channel].bank & 0x3F80) | value; break;
        case 1:   channels_[channel].modulation = value; break;
        case 5:   channels_[channel].portamentoTime = value; break;
        case 65:  channels_[channel].portamentoOn = (value >= 64); break;
        case 84:  channels_[channel].portaSource = value; break;
        case 7:   channels_[channel].volume = value; break;
        case 10:  channels_[channel].pan = value; break;
        case 11:  channels_[channel].expression = value; break;
        case 64:  // Sustain Pedal
            channels_[channel].sustain = (value >= 64);
            if (!channels_[channel].sustain) {
                for (int i = 0; i < maxPolyphony_; i++) {
                    if (voices_[i].isActive() &&
                        voices_[i].getChannel() == channel &&
                        voices_[i].isSustained()) {
                        voices_[i].setSustained(false);
                        voices_[i].noteOff();
                    }
                }
            }
            break;
        case 71:  channels_[channel].resonance = value; break;
        case 72:  channels_[channel].releaseTimeAdj = (int8_t)(value - 64); break;
        case 74:  channels_[channel].brightness = value; break;
        case 73:  channels_[channel].attackTimeAdj  = (int8_t)(value - 64); break;
        case 75:  channels_[channel].decayTimeAdj   = (int8_t)(value - 64); break;
        case 91:  channels_[channel].reverbLevel = value; break;
        case 93:  channels_[channel].chorusLevel = value; break;
        case 6:   // Data Entry MSB
            if (channels_[channel].nrpnActive) {
                handleNrpnData(channel, value);
            } else if (channels_[channel].rpnMSB == 0 && channels_[channel].rpnLSB == 0) {
                channels_[channel].pitchBendRange = value;
            }
            break;
        case 98:  channels_[channel].nrpnLSB = value; channels_[channel].nrpnActive = true;  break;
        case 99:  channels_[channel].nrpnMSB = value; channels_[channel].nrpnActive = true;  break;
        case 100: channels_[channel].rpnLSB = value;  channels_[channel].nrpnActive = false; break;
        case 101: channels_[channel].rpnMSB = value;  channels_[channel].nrpnActive = false; break;
        case 126: channels_[channel].monoMode = true;  allNotesOff(channel); break;
        case 127: channels_[channel].monoMode = false; allNotesOff(channel); break;
        case 120: allSoundOff(channel); break;
        case 121: resetAllControllers(channel); break;
        case 123: allNotesOff(channel); break;
        default: break;
    }
}

void Soundfont::pitchBend(uint8_t channel, int16_t bend) {
    if (channel >= 16) return;
    channels_[channel].pitchBend = bend;
}

void Soundfont::allNotesOff(uint8_t channel) {
    if (channel >= 16) return;
    memset(channels_[channel].heldKeys, 0, sizeof(channels_[channel].heldKeys));
    for (int i = 0; i < maxPolyphony_; i++) {
        if (voices_[i].isActive() && voices_[i].getChannel() == channel)
            voices_[i].noteOff();
    }
}

void Soundfont::allSoundOff(uint8_t channel) {
    if (channel >= 16) return;
    memset(channels_[channel].heldKeys, 0, sizeof(channels_[channel].heldKeys));
    for (int i = 0; i < maxPolyphony_; i++) {
        if (voices_[i].isActive() && voices_[i].getChannel() == channel)
            voices_[i].kill();
    }
}

// エフェクトの既定設定。begin() と resetAll() の両方から呼ぶことで
// 初期値が二重管理にならないようにしている。
void Soundfont::applyDefaultEffectSettings() {
    reverb_.setRoomSize(kDefaultRoomSize);   // 1.0超はフィードバック増強で残響延長。CC#102 で変えられる
    reverb_.setDamping(0.6f);    // バンドパス約2.2kHz中心
    reverb_.setBandwidth(4.0f);  // 帯域幅4oct: -3dB点が約550Hz〜8.8kHz、低域まで響かせる
    // wet: リバーブのウェットゲイン。
    // setZoneSendMix の既定が0(SF2のゾーン別センド率を無視しCC#91だけで決める)
    // なので、CC#91=127 での実効センドは100%になる。既定値(dry 0.535 / wet 0.504 / room 1.25)
    // での GeneralUser GS の実測リバーブ/ドライ比 (持続音・単音・ウェット単独とドライ単独を比較):
    //   CC#91=90  -> オルガン-15.5dB / ストリングス-10.5dB / バイオリン-7.8dB
    //   CC#91=127 -> オルガン-12.5dB / ストリングス-7.5dB  / バイオリン-4.8dB
    // 音色間の差はバンドパス(中心2.2kHz)による音域差ぶん。
    reverb_.setWet(kDefaultReverbWet);
    reverb_.setWidth(0.8f);      // ステレオ幅(0.0=モノラル)。モノラル出力のハードでは0推奨

    chorus_.setRate(1.0f);
    chorus_.setDepth(0.5f);
    chorus_.setWet(1.0f);
}

void Soundfont::resetAll() {
    for (int i = 0; i < maxPolyphony_; i++) voices_[i].kill();
    voiceLimit_ = maxPolyphony_;
    lowLoadBlocks_ = 0;
    shedHold_ = 0;

    // resetAllControllers はモード・バンク・プログラムを保持するが、
    // こちらは文字通り初期状態へ戻す
    for (int ch = 0; ch < 16; ch++) {
        channels_[ch] = ChannelState();
        modLfoPhase_[ch] = 0.0f;
    }
    channels_[9].bank = 128;     // ch10 はドラム
    for (int ch = 0; ch < 16; ch++)
        for (int k = 0; k < 128; k++) drumParams_[ch][k] = DrumNoteParams();

    masterVolume_ = 1.0f;
    dryLevel_ = kDefaultDryLevel;
    zoneSendMix_ = 0.0f;
    setMaxReleaseTime(3.0f);

    applyDefaultEffectSettings();

    reverbTailFrames_ = 0;
    chorusTailFrames_ = 0;
}

// GS互換のドラム個別設定。NRPN LSB がノート番号。
// Reset All Controllers (CC#121) では消えず、resetAll() (GM System On) で初期値へ戻る。
void Soundfont::handleNrpnData(uint8_t channel, uint8_t value) {
    const ChannelState& cs = channels_[channel];
    if (cs.nrpnLSB > 127) return;
    DrumNoteParams& dp = drumParams_[channel][cs.nrpnLSB];
    switch (cs.nrpnMSB) {
        case 0x1A: dp.level  = value; break;   // Drum Instrument Level
        case 0x1C: dp.pan    = value; break;   // Drum Instrument Pan (0=ランダム)
        case 0x1D: dp.reverb = value; break;   // Drum Instrument Reverb Send
        case 0x1E: dp.chorus = value; break;   // Drum Instrument Chorus Send
        default: break;
    }
}

void Soundfont::resetAllControllers(uint8_t channel) {
    if (channel >= 16) return;
    uint16_t bank = channels_[channel].bank;
    uint8_t prog  = channels_[channel].program;
    bool mono     = channels_[channel].monoMode;  // モードはReset All Controllers対象外 (RP-015)
    channels_[channel] = ChannelState();
    channels_[channel].bank = bank;
    channels_[channel].program = prog;
    channels_[channel].monoMode = mono;
    if (channel == 9) channels_[channel].bank = 128;
    modLfoPhase_[channel] = 0.0f;
}

// ============================================================
// Raw MIDI byte-stream parser
// ============================================================

void Soundfont::processMidi(const uint8_t* data, size_t length) {
    size_t i = 0;
    static uint8_t runningStatus = 0;

    while (i < length) {
        uint8_t b = data[i];
        if (b >= 0xF8) { i++; continue; }
        if (b >= 0xF0 && b <= 0xF7) {
            runningStatus = 0; i++;
            if (b == 0xF0) { while (i < length && data[i] < 0x80) i++; if (i < length) i++; }
            continue;
        }

        uint8_t status;
        if (b >= 0x80) { status = b; runningStatus = b; i++; }
        else { status = runningStatus; if (status == 0) { i++; continue; } }

        uint8_t channel = status & 0x0F;
        switch (status & 0xF0) {
            case 0x80: if (i+1<length) { noteOff(channel, data[i]); i+=2; } else i=length; break;
            case 0x90: if (i+1<length) { noteOn(channel, data[i], data[i+1]); i+=2; } else i=length; break;
            case 0xA0: i+=2; break;
            case 0xB0: if (i+1<length) { controlChange(channel, data[i], data[i+1]); i+=2; } else i=length; break;
            case 0xC0: if (i<length) { programChange(channel, data[i]); i+=1; } else i=length; break;
            case 0xD0: i+=1; break;
            case 0xE0: if (i+1<length) { pitchBend(channel, ((int16_t)data[i+1]<<7|data[i])-8192); i+=2; } else i=length; break;
            default: i++; break;
        }
    }
}

// ============================================================
// Audio rendering
// ============================================================

// 出力段のソフトクリップ。
// 閾値以下は完全な恒等写像なので通常の音量では一切変化しない。
// 閾値を超えるとなめらかに 1.0 へ漸近し、決して超えない。
// 接続点で値も傾きも連続(C1)なので、角 のない自然な飽和になる。
//   x <= T          : y = x
//   x >  T, u=(x-T)/(1-T) : y = T + (1-T) * u/(1+u)
// ハードクリップは波形が角で切れて高次倍音が大量に出るが、こちらは
// 突っ込んでも破綻せず、マスターボリュームを上げて使える。
static constexpr float kSoftClipThreshold = 0.75f;

static inline float softClip(float x) {
    float a = fabsf(x);
    if (a <= kSoftClipThreshold) return x;
    const float range = 1.0f - kSoftClipThreshold;
    float u = (a - kSoftClipThreshold) / range;
    float y = kSoftClipThreshold + range * (u / (1.0f + u));
    return (x < 0.0f) ? -y : y;
}

bool Soundfont::allocBus(RenderBus& bus, uint32_t numFrames) {
    if (numFrames <= bus.size && bus.mixL) return true;
    freeBus(bus);
    size_t sz = numFrames * sizeof(float);
    bus.mixL = (float*)malloc(sz); bus.mixR = (float*)malloc(sz);
    bus.rvbL = (float*)malloc(sz); bus.rvbR = (float*)malloc(sz);
    bus.chrL = (float*)malloc(sz); bus.chrR = (float*)malloc(sz);
    bus.tmpL = (float*)malloc(sz); bus.tmpR = (float*)malloc(sz);
    if (!bus.mixL || !bus.mixR || !bus.rvbL || !bus.rvbR || !bus.chrL || !bus.chrR ||
        !bus.tmpL || !bus.tmpR) {
        freeBus(bus);
        return false;
    }
    bus.size = numFrames;
    return true;
}

void Soundfont::freeBus(RenderBus& bus) {
    free(bus.mixL); free(bus.mixR);
    free(bus.rvbL); free(bus.rvbR);
    free(bus.chrL); free(bus.chrR);
    free(bus.tmpL); free(bus.tmpR);
    bus = RenderBus();
}

void Soundfont::clearBus(RenderBus& bus, uint32_t numFrames) {
    memset(bus.mixL, 0, numFrames * sizeof(float));
    memset(bus.mixR, 0, numFrames * sizeof(float));
    memset(bus.rvbL, 0, numFrames * sizeof(float));
    memset(bus.rvbR, 0, numFrames * sizeof(float));
    memset(bus.chrL, 0, numFrames * sizeof(float));
    memset(bus.chrR, 0, numFrames * sizeof(float));
    bus.anyReverb = bus.anyChorus = false;
}

void Soundfont::render(int16_t* stereoBuffer, uint32_t numFrames) {
    prepareRender(numFrames);
    renderVoices(bus_, numFrames);
    finishRender(stereoBuffer, numFrames);
}

void Soundfont::prepareRender(uint32_t numFrames) {
    allocBus(bus_, numFrames);

    memset(bus_.mixL, 0, numFrames * sizeof(float));
    memset(bus_.mixR, 0, numFrames * sizeof(float));
    bus_.anyReverb = bus_.anyChorus = false;

    useEffects_ = effectsEnabled_;

    // Pre-compute per-channel values
    for (int ch = 0; ch < 16; ch++) {
        // Pitch bend (avoid powf when no bend)
        if (channels_[ch].pitchBend != 0) {
            float bendSemitones = (channels_[ch].pitchBend / 8192.0f) * channels_[ch].pitchBendRange;
            pitchRatios_[ch] = fast_exp2(bendSemitones / 12.0f);
        } else {
            pitchRatios_[ch] = 1.0f;
        }

        // CC#1 modulation (vibrato)
        if (channels_[ch].modulation > 0) {
            float modDepth = (channels_[ch].modulation / 127.0f) * 50.0f;
            float modLfo = sinf(modLfoPhase_[ch]);
            pitchRatios_[ch] *= fast_exp2(modDepth * modLfo / 1200.0f);
            modLfoPhase_[ch] += modLfoInc_ * numFrames;
            if (modLfoPhase_[ch] >= 2.0f * (float)M_PI)
                modLfoPhase_[ch] -= 2.0f * (float)M_PI;
        }

        // Channel pan (CC#10): linear attenuation, no trig
        if (channels_[ch].pan <= 64) {
            chPanL_[ch] = 1.0f;
            chPanR_[ch] = channels_[ch].pan / 64.0f;
        } else {
            chPanL_[ch] = (127 - channels_[ch].pan) / 63.0f;
            chPanR_[ch] = 1.0f;
        }

        chGain_[ch] = (channels_[ch].volume / 127.0f)
                    * (channels_[ch].expression / 127.0f);
        chReverbMix_[ch] = useEffects_ ? channels_[ch].reverbLevel / 127.0f : 0.0f;
        chChorusMix_[ch] = useEffects_ ? channels_[ch].chorusLevel / 127.0f : 0.0f;
    }

    // Conditionally clear effect buffers (skip if no channel uses them)
    // テール消化中(残響の残り)もクリアして無音入力でprocessを回す
    needReverb_ = false;
    needChorus_ = false;
    if (useEffects_) {
        for (int ch = 0; ch < 16; ch++) {
            if (chReverbMix_[ch] > 0.0f) needReverb_ = true;
            if (chChorusMix_[ch] > 0.0f) needChorus_ = true;
        }
        if (needReverb_ || reverbTailFrames_ > 0) {
            memset(bus_.rvbL, 0, numFrames * sizeof(float));
            memset(bus_.rvbR, 0, numFrames * sizeof(float));
        }
        if (needChorus_ || chorusTailFrames_ > 0) {
            memset(bus_.chrL, 0, numFrames * sizeof(float));
            memset(bus_.chrR, 0, numFrames * sizeof(float));
        }
    }
}

// リバーブ/コーラスへの送りは、送り量の同じボイスをまとめてから1回だけ掛ける。
// ボイスごとに毎サンプル送りバッファへ書くと、1ボイスの処理時間の約4割がそこに
// 費やされ、2コアで回すとメモリの取り合いで伸びなくなる(ESP32-S3実測)。
// チャンネル内で (リバーブ送り, コーラス送り) が同じボイスを作業バッファ(tmp)に
// 足し、その組ごとにドライ/リバーブ/コーラスへ振り分ける。
// TimGM6mb はゾーンごとにコーラス送り量が違うため、チャンネル単位ではなく
// 送り量の組単位でまとめる（1ボイスだけの組でも、ボイス単位で送るより速い）。
void Soundfont::renderVoices(RenderBus& bus, uint32_t numFrames, int part, int numParts) {
    uint16_t chMask = 0;
    for (int i = part; i < maxPolyphony_; i += numParts) {
        if (!voices_[i].isActive()) { voicePending_[i] = 0; continue; }
        int ch = voices_[i].getChannel();
        chMask |= (uint16_t)(1u << ch);
        voicePending_[i] = 1;

        float rvbSend = 0.0f, chrSend = 0.0f;
        if (useEffects_) {
            // SF2のゾーン別センド率(gen16)は音色ごとのばらつきが大きく
            // (TimGM6mb: ピアノ7% / ストリングス40-70%)、そのまま使うと
            // CC#91を最大にしても音色によって響きが10倍近く違う。
            // zoneSendMix_=0(既定)ではこれを無視しCC#91だけで決める。
            float zs = voices_[i].getReverbSend();
            if (zs <= 0.0f) zs = 1.0f;   // SF2に指定が無いゾーンは全量
            rvbSend = chReverbMix_[ch] * (1.0f - zoneSendMix_ + zoneSendMix_ * zs);
            chrSend = (voices_[i].getChorusSend() > 0.0f)
                ? voices_[i].getChorusSend() * chChorusMix_[ch]
                : chChorusMix_[ch];
            // ドラムの個別送り (NRPN 1Dh/1Eh)。既定は1.0なので値は変わらない
            rvbSend *= voices_[i].getReverbSendScale();
            chrSend *= voices_[i].getChorusSendScale();
        }
        voiceRvbSend_[i] = rvbSend;
        voiceChrSend_[i] = chrSend;
    }

    for (int ch = 0; ch < 16; ch++) {
        if (!(chMask & (1u << ch))) continue;

        // このチャンネルの未処理ボイスがなくなるまで、送り量の組ごとに処理する
        for (int first = part; first < maxPolyphony_; first += numParts) {
            if (!voicePending_[first] || voices_[first].getChannel() != ch) continue;
            const float rvbSend = voiceRvbSend_[first];
            const float chrSend = voiceChrSend_[first];
            // CC#74 / CC#71 は SF2 の値への相対量（GS の TVF Cutoff / Resonance と同じ番号）
            const float cutoffOfs = (channels_[ch].brightness - 64) * kCutoffCentsPerStep;
            const float qOfs = (channels_[ch].resonance - 64) * kResonanceCbPerStep;

            memset(bus.tmpL, 0, numFrames * sizeof(float));
            memset(bus.tmpR, 0, numFrames * sizeof(float));
            for (int i = first; i < maxPolyphony_; i += numParts) {
                if (!voicePending_[i] || voices_[i].getChannel() != ch ||
                    voiceRvbSend_[i] != rvbSend || voiceChrSend_[i] != chrSend) continue;
                voicePending_[i] = 0;
                voices_[i].render(bus.tmpL, bus.tmpR, numFrames,
                                  chGain_[ch], pitchRatios_[ch],
                                  chPanL_[ch], chPanR_[ch],
                                  nullptr, nullptr, 0.0f,
                                  nullptr, nullptr, 0.0f,
                                  cutoffOfs, qOfs);
            }

            // 作業バッファをドライ/リバーブ/コーラスへ振り分ける（1パスで）
            const float* tL = bus.tmpL;
            const float* tR = bus.tmpR;
            float* mL = bus.mixL; float* mR = bus.mixR;
            float* rL = bus.rvbL; float* rR = bus.rvbR;
            float* cL = bus.chrL; float* cR = bus.chrR;
            if (rvbSend > 0.0f && chrSend > 0.0f) {
                for (uint32_t k = 0; k < numFrames; k++) {
                    float l = tL[k], r = tR[k];
                    mL[k] += l;           mR[k] += r;
                    rL[k] += l * rvbSend; rR[k] += r * rvbSend;
                    cL[k] += l * chrSend; cR[k] += r * chrSend;
                }
            } else if (rvbSend > 0.0f) {
                for (uint32_t k = 0; k < numFrames; k++) {
                    float l = tL[k], r = tR[k];
                    mL[k] += l;           mR[k] += r;
                    rL[k] += l * rvbSend; rR[k] += r * rvbSend;
                }
            } else if (chrSend > 0.0f) {
                for (uint32_t k = 0; k < numFrames; k++) {
                    float l = tL[k], r = tR[k];
                    mL[k] += l;           mR[k] += r;
                    cL[k] += l * chrSend; cR[k] += r * chrSend;
                }
            } else {
                for (uint32_t k = 0; k < numFrames; k++) {
                    mL[k] += tL[k];
                    mR[k] += tR[k];
                }
            }
            if (rvbSend > 0.0f) bus.anyReverb = true;
            if (chrSend > 0.0f) bus.anyChorus = true;
        }
    }
}

void Soundfont::finishRender(int16_t* stereoBuffer, uint32_t numFrames,
                             RenderBus* extra, int numExtra) {
    // 追加バス(別コアで計算したボイス)を内蔵バスへ足し込む
    for (int b = 0; b < numExtra; b++) {
        const RenderBus& e = extra[b];
        for (uint32_t i = 0; i < numFrames; i++) {
            bus_.mixL[i] += e.mixL[i];
            bus_.mixR[i] += e.mixR[i];
        }
        if (e.anyReverb) {
            for (uint32_t i = 0; i < numFrames; i++) {
                bus_.rvbL[i] += e.rvbL[i];
                bus_.rvbR[i] += e.rvbR[i];
            }
            bus_.anyReverb = true;
        }
        if (e.anyChorus) {
            for (uint32_t i = 0; i < numFrames; i++) {
                bus_.chrL[i] += e.chrL[i];
                bus_.chrR[i] += e.chrR[i];
            }
            bus_.anyChorus = true;
        }
    }

    float* mixL = bus_.mixL;  float* mixR = bus_.mixR;
    float* rvbL = bus_.rvbL;  float* rvbR = bus_.rvbR;
    float* chrL = bus_.chrL;  float* chrR = bus_.chrR;
    bool anyReverbData = bus_.anyReverb, anyChorusData = bus_.anyChorus;
    bool useEffects = useEffects_;

    // Process effects
    // ボイス消滅後もテールが減衰しきるまでは無音入力でprocessを回し、残響を鳴らし切る
    // コーラス出力をリバーブへ送るため、コーラスを先に処理する。
    if (anyChorusData) chorusTailFrames_ = (uint32_t)(sampleRate_ * 0.2f);
    bool doChorus = useEffects && chorusTailFrames_ > 0;

    if (doChorus) {
        chorus_.process(chrL, chrR, numFrames);
        if (!anyChorusData) {
            chorusTailFrames_ = (chorusTailFrames_ > numFrames)
                              ? chorusTailFrames_ - numFrames : 0;
        }
    }

    // リバーブとコーラスは並列。リバーブにはボイスの原音（CC#91 の送り）だけが入る
    // 最後の送りから残響が消えるまで処理を続ける。RT60 はルームサイズ1.0あたり約2.3秒
    // (ルーム2.48で約5.7秒)なので、余裕を見て 2.6秒/ルーム、最低5秒
    if (anyReverbData) {
        float tailSec = 2.6f * reverb_.getRoomSize();
        if (tailSec < 5.0f) tailSec = 5.0f;
        reverbTailFrames_ = (uint32_t)(sampleRate_ * tailSec);
    }
    bool doReverb = useEffects && reverbTailFrames_ > 0;

    if (doReverb) {
        reverb_.process(rvbL, rvbR, numFrames);
        if (!anyReverbData) {
            reverbTailFrames_ = (reverbTailFrames_ > numFrames)
                              ? reverbTailFrames_ - numFrames : 0;
        }
        for (uint32_t i = 0; i < numFrames; i += 4) {
            float a = fabsf(rvbL[i]);
            if (a > reverbPeak_) reverbPeak_ = a;
        }
    }

    // Mix dry + effects -> int16
    for (uint32_t i = 0; i < numFrames; i++) {
        float l = mixL[i] * dryLevel_;
        float r = mixR[i] * dryLevel_;
        if (doReverb) { l += rvbL[i]; r += rvbR[i]; }
        if (doChorus) { l += chrL[i]; r += chrR[i]; }
        l = softClip(l * masterVolume_);
        r = softClip(r * masterVolume_);

        stereoBuffer[i * 2]     = (int16_t)(l * 32767.0f);
        stereoBuffer[i * 2 + 1] = (int16_t)(r * 32767.0f);
    }
}

void Soundfont::renderFloat(float* leftBuffer, float* rightBuffer, uint32_t numFrames) {
    // Simplified: render to int16 buffer then convert
    // (for efficiency, could be optimized to skip int16 conversion)
    int16_t* tmpBuf = (int16_t*)malloc(numFrames * 2 * sizeof(int16_t));
    if (!tmpBuf) return;
    render(tmpBuf, numFrames);
    for (uint32_t i = 0; i < numFrames; i++) {
        leftBuffer[i]  = tmpBuf[i * 2]     / 32767.0f;
        rightBuffer[i] = tmpBuf[i * 2 + 1] / 32767.0f;
    }
    free(tmpBuf);
}

const char* Soundfont::getResolvedPresetName(uint8_t ch) const {
    const auto& cs = channels_[ch & 0x0F];
    const sf2::Preset* p = findPreset(cs.bank, cs.program);
    return p ? p->name : "(none)";
}

int Soundfont::getActiveVoiceCount() const {
    int count = 0;
    for (int i = 0; i < maxPolyphony_; i++) {
        if (voices_[i].isActive()) count++;
    }
    return count;
}

void Soundfont::setMaxReleaseTime(float sec) {
    if (sec < 0.01f) sec = 0.01f;
    maxReleaseSec_ = sec;
    for (int i = 0; i < maxPolyphony_; i++) voices_[i].setMaxReleaseSec(sec);
}

int Soundfont::getReleasingVoiceCount() const {
    int count = 0;
    for (int i = 0; i < maxPolyphony_; i++) {
        if (voices_[i].isActive() && voices_[i].isReleasing()) count++;
    }
    return count;
}
