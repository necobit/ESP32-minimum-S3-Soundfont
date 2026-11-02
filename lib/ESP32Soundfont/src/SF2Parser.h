#pragma once
#include <cstdlib>
#include <FS.h>
#include <vector>
#include "SF2Types.h"

namespace sf2 {

// Parsed zone: holds all generator parameters for one preset zone or instrument zone
struct Zone {
    // Key/Velocity ranges
    uint8_t keyLo = 0;
    uint8_t keyHi = 127;
    uint8_t velLo = 0;
    uint8_t velHi = 127;

    // References (-1 = global zone / not set)
    int16_t sampleIndex = -1;
    int16_t instrumentIndex = -1;

    // Sample address offsets
    int32_t startOffset = 0;
    int32_t endOffset = 0;
    int32_t startLoopOffset = 0;
    int32_t endLoopOffset = 0;

    // Tuning
    int16_t coarseTune = 0;
    int16_t fineTune = 0;
    int16_t scaleTuning = 100;
    int16_t overridingRootKey = -1;

    // Volume envelope (timecents, sustain in centibels)
    int16_t volEnvDelay = -12000;
    int16_t volEnvAttack = -12000;
    int16_t volEnvHold = -12000;
    int16_t volEnvDecay = -12000;
    int16_t volEnvSustain = 0;
    int16_t volEnvRelease = -12000;
    int16_t keynumToVolEnvHold = 0;
    int16_t keynumToVolEnvDecay = 0;

    // Modulation envelope
    int16_t modEnvDelay = -12000;
    int16_t modEnvAttack = -12000;
    int16_t modEnvHold = -12000;
    int16_t modEnvDecay = -12000;
    int16_t modEnvSustain = 0;
    int16_t modEnvRelease = -12000;
    int16_t keynumToModEnvHold = 0;
    int16_t keynumToModEnvDecay = 0;
    int16_t modEnvToPitchVal = 0;
    int16_t modEnvToFilterFcVal = 0;

    // Filter
    int16_t initialFilterFc = 13500;   // cents (13500 = ~20kHz)
    int16_t initialFilterQ = 0;

    // Attenuation (centibels)
    int16_t initialAttenuation = 0;

    // Pan (-500 = full left, 0 = center, 500 = full right)
    int16_t pan = 0;

    // Mod LFO
    int16_t delayModLFO = -12000;
    int16_t freqModLFO = 0;
    int16_t modLfoToPitchVal = 0;
    int16_t modLfoToFilterFcVal = 0;
    int16_t modLfoToVolumeVal = 0;

    // Vib LFO
    int16_t delayVibLFO = -12000;
    int16_t freqVibLFO = 0;
    int16_t vibLfoToPitchVal = 0;

    // Sample mode
    uint16_t sampleModes = 0;

    // Exclusive class
    uint16_t exclusiveClass = 0;

    // Fixed key/velocity (-1 = use MIDI value)
    int16_t fixedKey = -1;
    int16_t fixedVelocity = -1;

    // Effects send (permille)
    int16_t chorusSend = 0;
    int16_t reverbSend = 0;
};

struct Preset {
    char name[21];
    uint16_t bank;
    uint16_t program;
    uint16_t bagIndexStart;  // raw pbag index (or presetZones index if not lazy)
    uint16_t bagIndexEnd;
};

struct Instrument {
    char name[21];
    uint16_t bagIndexStart;  // raw ibag index (or instrumentZones index if not lazy)
    uint16_t bagIndexEnd;
};

// Holds all parsed SoundFont data
struct SoundFont {
    int16_t* sampleData = nullptr;
    uint32_t sampleDataSize = 0;  // in samples
    bool mmapped = false;         // true = sampleData points to mmap'd flash (do not free)

    std::vector<Preset> presets;
    std::vector<Instrument> instruments;
    std::vector<sfSample> sampleHeaders;

    // Pre-built zones (file-based parsing only)
    std::vector<Zone> presetZones;
    std::vector<Zone> instrumentZones;

    // Raw pointers for lazy zone building (mmap mode, zero RAM for zones)
    const sfPresetBag* rawPbags = nullptr;
    size_t rawPbagCount = 0;
    const sfGenList* rawPgens = nullptr;
    size_t rawPgenCount = 0;
    const sfInstBag* rawIbags = nullptr;
    size_t rawIbagCount = 0;
    const sfGenList* rawIgens = nullptr;
    size_t rawIgenCount = 0;

    bool useLazyZones() const { return rawPbags != nullptr; }

    void free() {
        if (sampleData && !mmapped) {
            ::free(sampleData);
        }
        sampleData = nullptr;
        sampleDataSize = 0;
        mmapped = false;
        presets.clear();
        presetZones.clear();
        instruments.clear();
        instrumentZones.clear();
        sampleHeaders.clear();
        rawPbags = nullptr; rawPbagCount = 0;
        rawPgens = nullptr; rawPgenCount = 0;
        rawIbags = nullptr; rawIbagCount = 0;
        rawIgens = nullptr; rawIgenCount = 0;
    }
};

class SF2Parser {
public:
    /// Parse from file (allocates RAM for sample data + zones)
    bool parse(fs::File& file, SoundFont& sf);

    /// Parse from memory-mapped buffer (zero-copy samples, lazy zones)
    bool parseFromMemory(const uint8_t* data, size_t size, SoundFont& sf);

    /// Build a Zone on-the-fly from raw generator data
    static void applyGenerator(Zone& zone, uint16_t gen, int16_t amount);
    /// プリセット階層のジェネレータを楽器階層の値に足し込む（SF2 2.04 §9.4: プリセット側は相対値）。
    /// プリセット階層で使えないジェネレータ（アドレス・keynum・sampleModes 等）は無視する。
    static void addPresetGenerator(Zone& zone, uint16_t gen, int16_t amount);

private:
    // File-based parsing
    bool parseRIFF(fs::File& file, SoundFont& sf);
    bool parseSdta(fs::File& file, uint32_t size, SoundFont& sf);
    bool parsePdta(fs::File& file, uint32_t endPos, SoundFont& sf);

    // Memory-based parsing
    bool parseRIFFMem(const uint8_t* data, size_t size, SoundFont& sf);
    bool parseSdtaMem(const uint8_t* data, uint32_t size, SoundFont& sf);
    bool parsePdtaMem(const uint8_t* data, uint32_t size, SoundFont& sf);

    void buildPresetZones(
        const sfPresetHeader* phdrs, size_t phdrCount,
        const sfPresetBag* pbags, size_t pbagCount,
        const sfGenList* pgens, size_t pgenCount,
        SoundFont& sf
    );

    void buildInstrumentZones(
        const sfInst* insts, size_t instCount,
        const sfInstBag* ibags, size_t ibagCount,
        const sfGenList* igens, size_t igenCount,
        SoundFont& sf
    );
};

} // namespace sf2
