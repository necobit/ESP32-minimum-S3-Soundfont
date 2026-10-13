#pragma once
#include <cstdint>

namespace sf2 {

#pragma pack(push, 1)

struct ChunkHeader {
    char id[4];
    uint32_t size;
};

struct RIFFHeader {
    char riff[4];   // "RIFF"
    uint32_t size;
    char type[4];   // "sfbk"
};

// Preset Header (phdr)
struct sfPresetHeader {
    char presetName[20];
    uint16_t preset;        // program number
    uint16_t bank;
    uint16_t presetBagNdx;
    uint32_t library;
    uint32_t genre;
    uint32_t morphology;
};

// Preset Bag (pbag)
struct sfPresetBag {
    uint16_t genNdx;
    uint16_t modNdx;
};

// Modulator (pmod, imod)
struct sfModulator {
    uint16_t srcOper;
    uint16_t destOper;
    int16_t amount;
    uint16_t amtSrcOper;
    uint16_t transOper;
};

// Generator (pgen, igen)
struct sfGenList {
    uint16_t genOper;
    union {
        struct {
            uint8_t lo;
            uint8_t hi;
        } range;
        int16_t shAmount;
        uint16_t wAmount;
    } genAmount;
};

// Instrument Header (inst)
struct sfInst {
    char instName[20];
    uint16_t instBagNdx;
};

// Instrument Bag (ibag)
struct sfInstBag {
    uint16_t instGenNdx;
    uint16_t instModNdx;
};

// Sample Header (shdr)
struct sfSample {
    char sampleName[20];
    uint32_t start;
    uint32_t end;
    uint32_t startloop;
    uint32_t endloop;
    uint32_t sampleRate;
    uint8_t originalPitch;
    int8_t pitchCorrection;
    uint16_t sampleLink;
    uint16_t sampleType;
};

#pragma pack(pop)

// Generator enumerations
enum SFGenerator : uint16_t {
    genStartAddrsOffset = 0,
    genEndAddrsOffset = 1,
    genStartloopAddrsOffset = 2,
    genEndloopAddrsOffset = 3,
    genStartAddrsCoarseOffset = 4,
    genModLfoToPitch = 5,
    genVibLfoToPitch = 6,
    genModEnvToPitch = 7,
    genInitialFilterFc = 8,
    genInitialFilterQ = 9,
    genModLfoToFilterFc = 10,
    genModEnvToFilterFc = 11,
    genEndAddrsCoarseOffset = 12,
    genModLfoToVolume = 13,
    genChorusEffectsSend = 15,
    genReverbEffectsSend = 16,
    genPan = 17,
    genDelayModLFO = 21,
    genFreqModLFO = 22,
    genDelayVibLFO = 23,
    genFreqVibLFO = 24,
    genDelayModEnv = 25,
    genAttackModEnv = 26,
    genHoldModEnv = 27,
    genDecayModEnv = 28,
    genSustainModEnv = 29,
    genReleaseModEnv = 30,
    genKeynumToModEnvHold = 31,
    genKeynumToModEnvDecay = 32,
    genDelayVolEnv = 33,
    genAttackVolEnv = 34,
    genHoldVolEnv = 35,
    genDecayVolEnv = 36,
    genSustainVolEnv = 37,
    genReleaseVolEnv = 38,
    genKeynumToVolEnvHold = 39,
    genKeynumToVolEnvDecay = 40,
    genInstrument = 41,
    genKeyRange = 43,
    genVelRange = 44,
    genStartloopAddrsCoarseOffset = 45,
    genKeynum = 46,
    genVelocity = 47,
    genInitialAttenuation = 48,
    genEndloopAddrsCoarseOffset = 50,
    genCoarseTune = 51,
    genFineTune = 52,
    genSampleID = 53,
    genSampleModes = 54,
    genScaleTuning = 56,
    genExclusiveClass = 57,
    genOverridingRootKey = 58,
    genEndOper = 60
};

// Sample modes
enum SampleMode : uint16_t {
    NO_LOOP = 0,
    LOOP_CONTINUOUS = 1,
    LOOP_UNTIL_RELEASE = 3
};

} // namespace sf2
