#include "SF2Parser.h"
#include <cstring>

#if defined(BOARD_HAS_PSRAM) || defined(CONFIG_SPIRAM) || defined(CONFIG_ESP32_SPIRAM_SUPPORT)
#include <esp_heap_caps.h>
#endif

static void* allocSampleMemory(size_t size) {
#if defined(BOARD_HAS_PSRAM) || defined(CONFIG_SPIRAM) || defined(CONFIG_ESP32_SPIRAM_SUPPORT)
    void* ptr = heap_caps_malloc(size, MALLOC_CAP_SPIRAM);
    if (ptr) return ptr;
#endif
    return malloc(size);
}

namespace sf2 {

// ============================================================
// File-based parsing
// ============================================================

bool SF2Parser::parse(fs::File& file, SoundFont& sf) {
    sf.free();
    return parseRIFF(file, sf);
}

bool SF2Parser::parseRIFF(fs::File& file, SoundFont& sf) {
    RIFFHeader riff;
    if (file.read((uint8_t*)&riff, sizeof(riff)) != sizeof(riff))
        return false;

    if (memcmp(riff.riff, "RIFF", 4) != 0 || memcmp(riff.type, "sfbk", 4) != 0)
        return false;

    uint32_t fileEnd = 8 + riff.size;

    while ((uint32_t)file.position() < fileEnd) {
        ChunkHeader chunk;
        if (file.read((uint8_t*)&chunk, sizeof(chunk)) != sizeof(chunk))
            break;

        if (memcmp(chunk.id, "LIST", 4) == 0) {
            char listType[4];
            if (file.read((uint8_t*)listType, 4) != 4)
                return false;

            uint32_t listEnd = file.position() + chunk.size - 4;

            if (memcmp(listType, "sdta", 4) == 0) {
                if (!parseSdta(file, chunk.size - 4, sf))
                    return false;
            } else if (memcmp(listType, "pdta", 4) == 0) {
                if (!parsePdta(file, listEnd, sf))
                    return false;
            } else {
                file.seek(listEnd);
            }
        } else {
            file.seek(file.position() + chunk.size);
        }
    }

    return sf.sampleData != nullptr && !sf.presets.empty();
}

bool SF2Parser::parseSdta(fs::File& file, uint32_t size, SoundFont& sf) {
    uint32_t endPos = file.position() + size;

    while ((uint32_t)file.position() < endPos) {
        ChunkHeader chunk;
        if (file.read((uint8_t*)&chunk, sizeof(chunk)) != sizeof(chunk))
            return false;

        if (memcmp(chunk.id, "smpl", 4) == 0) {
            sf.sampleDataSize = chunk.size / 2;
            sf.sampleData = (int16_t*)allocSampleMemory(chunk.size);
            if (!sf.sampleData)
                return false;

            uint32_t remaining = chunk.size;
            uint8_t* ptr = (uint8_t*)sf.sampleData;
            while (remaining > 0) {
                uint32_t toRead = (remaining > 4096) ? 4096 : remaining;
                size_t bytesRead = file.read(ptr, toRead);
                if (bytesRead == 0) return false;
                ptr += bytesRead;
                remaining -= bytesRead;
            }
        } else {
            file.seek(file.position() + chunk.size);
        }

        if (chunk.size & 1)
            file.seek(file.position() + 1);
    }

    return true;
}

bool SF2Parser::parsePdta(fs::File& file, uint32_t endPos, SoundFont& sf) {
    std::vector<sfPresetHeader> phdrs;
    std::vector<sfPresetBag> pbags;
    std::vector<sfGenList> pgens;
    std::vector<sfInst> insts;
    std::vector<sfInstBag> ibags;
    std::vector<sfGenList> igens;

    while ((uint32_t)file.position() < endPos) {
        ChunkHeader chunk;
        if (file.read((uint8_t*)&chunk, sizeof(chunk)) != sizeof(chunk))
            break;

        uint32_t chunkEnd = file.position() + chunk.size;

        if (memcmp(chunk.id, "phdr", 4) == 0) {
            size_t count = chunk.size / sizeof(sfPresetHeader);
            phdrs.resize(count);
            file.read((uint8_t*)phdrs.data(), chunk.size);
        } else if (memcmp(chunk.id, "pbag", 4) == 0) {
            size_t count = chunk.size / sizeof(sfPresetBag);
            pbags.resize(count);
            file.read((uint8_t*)pbags.data(), chunk.size);
        } else if (memcmp(chunk.id, "pmod", 4) == 0) {
            file.seek(chunkEnd);
        } else if (memcmp(chunk.id, "pgen", 4) == 0) {
            size_t count = chunk.size / sizeof(sfGenList);
            pgens.resize(count);
            file.read((uint8_t*)pgens.data(), chunk.size);
        } else if (memcmp(chunk.id, "inst", 4) == 0) {
            size_t count = chunk.size / sizeof(sfInst);
            insts.resize(count);
            file.read((uint8_t*)insts.data(), chunk.size);
        } else if (memcmp(chunk.id, "ibag", 4) == 0) {
            size_t count = chunk.size / sizeof(sfInstBag);
            ibags.resize(count);
            file.read((uint8_t*)ibags.data(), chunk.size);
        } else if (memcmp(chunk.id, "imod", 4) == 0) {
            file.seek(chunkEnd);
        } else if (memcmp(chunk.id, "igen", 4) == 0) {
            size_t count = chunk.size / sizeof(sfGenList);
            igens.resize(count);
            file.read((uint8_t*)igens.data(), chunk.size);
        } else if (memcmp(chunk.id, "shdr", 4) == 0) {
            size_t count = chunk.size / sizeof(sfSample);
            sf.sampleHeaders.resize(count);
            file.read((uint8_t*)sf.sampleHeaders.data(), chunk.size);
        } else {
            file.seek(chunkEnd);
        }

        if ((uint32_t)file.position() != chunkEnd)
            file.seek(chunkEnd);

        if (chunk.size & 1)
            file.seek(file.position() + 1);
    }

    buildPresetZones(phdrs.data(), phdrs.size(), pbags.data(), pbags.size(),
                     pgens.data(), pgens.size(), sf);
    buildInstrumentZones(insts.data(), insts.size(), ibags.data(), ibags.size(),
                         igens.data(), igens.size(), sf);

    return true;
}

// ============================================================
// Memory-mapped parsing (zero-copy for sample data)
// ============================================================

bool SF2Parser::parseFromMemory(const uint8_t* data, size_t size, SoundFont& sf) {
    sf.free();
    return parseRIFFMem(data, size, sf);
}

bool SF2Parser::parseRIFFMem(const uint8_t* data, size_t size, SoundFont& sf) {
    if (size < sizeof(RIFFHeader))
        return false;

    const RIFFHeader* riff = (const RIFFHeader*)data;
    if (memcmp(riff->riff, "RIFF", 4) != 0 || memcmp(riff->type, "sfbk", 4) != 0)
        return false;

    uint32_t fileEnd = 8 + riff->size;
    if (fileEnd > size) fileEnd = size;

    uint32_t pos = sizeof(RIFFHeader);

    while (pos + sizeof(ChunkHeader) <= fileEnd) {
        const ChunkHeader* chunk = (const ChunkHeader*)(data + pos);
        pos += sizeof(ChunkHeader);

        if (memcmp(chunk->id, "LIST", 4) == 0) {
            if (pos + 4 > fileEnd) return false;
            const char* listType = (const char*)(data + pos);
            pos += 4;

            uint32_t listDataSize = chunk->size - 4;

            if (memcmp(listType, "sdta", 4) == 0) {
                if (!parseSdtaMem(data + pos, listDataSize, sf))
                    return false;
            } else if (memcmp(listType, "pdta", 4) == 0) {
                if (!parsePdtaMem(data + pos, listDataSize, sf))
                    return false;
            }
            pos += listDataSize;
        } else {
            pos += chunk->size;
        }

        // Align to even boundary
        if (pos & 1) pos++;
    }

    return sf.sampleData != nullptr && !sf.presets.empty();
}

bool SF2Parser::parseSdtaMem(const uint8_t* data, uint32_t size, SoundFont& sf) {
    uint32_t pos = 0;

    while (pos + sizeof(ChunkHeader) <= size) {
        const ChunkHeader* chunk = (const ChunkHeader*)(data + pos);
        pos += sizeof(ChunkHeader);

        if (memcmp(chunk->id, "smpl", 4) == 0) {
            sf.sampleDataSize = chunk->size / 2;  // bytes -> samples
            // Zero-copy: point directly into the mmap'd buffer
            sf.sampleData = (int16_t*)(data + pos);
            sf.mmapped = true;
        }

        pos += chunk->size;
        if (pos & 1) pos++;  // align
    }

    return true;
}

bool SF2Parser::parsePdtaMem(const uint8_t* data, uint32_t size, SoundFont& sf) {
    const sfPresetHeader* phdrs = nullptr; size_t phdrCount = 0;
    const sfInst* insts = nullptr;         size_t instCount = 0;

    uint32_t pos = 0;

    while (pos + sizeof(ChunkHeader) <= size) {
        const ChunkHeader* chunk = (const ChunkHeader*)(data + pos);
        pos += sizeof(ChunkHeader);
        const uint8_t* chunkData = data + pos;

        if (memcmp(chunk->id, "phdr", 4) == 0) {
            phdrCount = chunk->size / sizeof(sfPresetHeader);
            phdrs = (const sfPresetHeader*)chunkData;
        } else if (memcmp(chunk->id, "pbag", 4) == 0) {
            sf.rawPbagCount = chunk->size / sizeof(sfPresetBag);
            sf.rawPbags = (const sfPresetBag*)chunkData;
        } else if (memcmp(chunk->id, "pgen", 4) == 0) {
            sf.rawPgenCount = chunk->size / sizeof(sfGenList);
            sf.rawPgens = (const sfGenList*)chunkData;
        } else if (memcmp(chunk->id, "inst", 4) == 0) {
            instCount = chunk->size / sizeof(sfInst);
            insts = (const sfInst*)chunkData;
        } else if (memcmp(chunk->id, "ibag", 4) == 0) {
            sf.rawIbagCount = chunk->size / sizeof(sfInstBag);
            sf.rawIbags = (const sfInstBag*)chunkData;
        } else if (memcmp(chunk->id, "igen", 4) == 0) {
            sf.rawIgenCount = chunk->size / sizeof(sfGenList);
            sf.rawIgens = (const sfGenList*)chunkData;
        } else if (memcmp(chunk->id, "shdr", 4) == 0) {
            size_t count = chunk->size / sizeof(sfSample);
            sf.sampleHeaders.resize(count);
            memcpy(sf.sampleHeaders.data(), chunkData, chunk->size);
        }

        pos += chunk->size;
        if (pos & 1) pos++;  // align
    }

    if (!phdrs || !insts) return false;

    // Lazy mode: build only Preset/Instrument structs with raw bag indices (no zone vectors)
    for (size_t i = 0; i + 1 < phdrCount; i++) {
        Preset preset;
        memcpy(preset.name, phdrs[i].presetName, 20);
        preset.name[20] = '\0';
        preset.bank = phdrs[i].bank;
        preset.program = phdrs[i].preset;
        preset.bagIndexStart = phdrs[i].presetBagNdx;
        preset.bagIndexEnd = phdrs[i + 1].presetBagNdx;
        sf.presets.push_back(preset);
    }

    for (size_t i = 0; i + 1 < instCount; i++) {
        Instrument inst;
        memcpy(inst.name, insts[i].instName, 20);
        inst.name[20] = '\0';
        inst.bagIndexStart = insts[i].instBagNdx;
        inst.bagIndexEnd = insts[i + 1].instBagNdx;
        sf.instruments.push_back(inst);
    }

    return true;
}

// ============================================================
// Zone building
// ============================================================

void SF2Parser::buildPresetZones(
    const sfPresetHeader* phdrs, size_t phdrCount,
    const sfPresetBag* pbags, size_t pbagCount,
    const sfGenList* pgens, size_t pgenCount,
    SoundFont& sf)
{
    for (size_t i = 0; i + 1 < phdrCount; i++) {
        Preset preset;
        memcpy(preset.name, phdrs[i].presetName, 20);
        preset.name[20] = '\0';
        preset.bank = phdrs[i].bank;
        preset.program = phdrs[i].preset;
        preset.bagIndexStart = sf.presetZones.size();

        uint16_t bagStart = phdrs[i].presetBagNdx;
        uint16_t bagEnd = phdrs[i + 1].presetBagNdx;

        Zone globalZone;
        bool hasGlobal = false;

        for (uint16_t b = bagStart; b < bagEnd && b < (uint16_t)pbagCount; b++) {
            Zone zone;

            uint16_t genStart = pbags[b].genNdx;
            uint16_t genEnd = (b + 1 < (uint16_t)pbagCount) ? pbags[b + 1].genNdx : (uint16_t)pgenCount;

            bool hasInstrument = false;
            for (uint16_t g = genStart; g < genEnd && g < (uint16_t)pgenCount; g++) {
                if (pgens[g].genOper == genInstrument) {
                    hasInstrument = true;
                    break;
                }
            }

            if (!hasInstrument && b == bagStart) {
                for (uint16_t g = genStart; g < genEnd && g < (uint16_t)pgenCount; g++) {
                    uint16_t gen = pgens[g].genOper;
                    if (gen == genKeyRange) {
                        globalZone.keyLo = pgens[g].genAmount.range.lo;
                        globalZone.keyHi = pgens[g].genAmount.range.hi;
                    } else if (gen == genVelRange) {
                        globalZone.velLo = pgens[g].genAmount.range.lo;
                        globalZone.velHi = pgens[g].genAmount.range.hi;
                    } else {
                        applyGenerator(globalZone, gen, pgens[g].genAmount.shAmount);
                    }
                }
                hasGlobal = true;
                continue;
            }

            if (hasGlobal) {
                zone = globalZone;
                zone.keyLo = 0;
                zone.keyHi = 127;
                zone.velLo = 0;
                zone.velHi = 127;
            }

            for (uint16_t g = genStart; g < genEnd && g < (uint16_t)pgenCount; g++) {
                uint16_t gen = pgens[g].genOper;
                if (gen == genKeyRange) {
                    zone.keyLo = pgens[g].genAmount.range.lo;
                    zone.keyHi = pgens[g].genAmount.range.hi;
                } else if (gen == genVelRange) {
                    zone.velLo = pgens[g].genAmount.range.lo;
                    zone.velHi = pgens[g].genAmount.range.hi;
                } else if (gen == genInstrument) {
                    zone.instrumentIndex = pgens[g].genAmount.shAmount;
                } else {
                    applyGenerator(zone, gen, pgens[g].genAmount.shAmount);
                }
            }

            sf.presetZones.push_back(zone);
        }

        preset.bagIndexEnd = sf.presetZones.size();
        sf.presets.push_back(preset);
    }
}

void SF2Parser::buildInstrumentZones(
    const sfInst* insts, size_t instCount,
    const sfInstBag* ibags, size_t ibagCount,
    const sfGenList* igens, size_t igenCount,
    SoundFont& sf)
{
    for (size_t i = 0; i + 1 < instCount; i++) {
        Instrument inst;
        memcpy(inst.name, insts[i].instName, 20);
        inst.name[20] = '\0';
        inst.bagIndexStart = sf.instrumentZones.size();

        uint16_t bagStart = insts[i].instBagNdx;
        uint16_t bagEnd = insts[i + 1].instBagNdx;

        Zone globalZone;
        bool hasGlobal = false;

        for (uint16_t b = bagStart; b < bagEnd && b < (uint16_t)ibagCount; b++) {
            Zone zone;

            uint16_t genStart = ibags[b].instGenNdx;
            uint16_t genEnd = (b + 1 < (uint16_t)ibagCount) ? ibags[b + 1].instGenNdx : (uint16_t)igenCount;

            bool hasSample = false;
            for (uint16_t g = genStart; g < genEnd && g < (uint16_t)igenCount; g++) {
                if (igens[g].genOper == genSampleID) {
                    hasSample = true;
                    break;
                }
            }

            if (!hasSample && b == bagStart) {
                for (uint16_t g = genStart; g < genEnd && g < (uint16_t)igenCount; g++) {
                    uint16_t gen = igens[g].genOper;
                    if (gen == genKeyRange) {
                        globalZone.keyLo = igens[g].genAmount.range.lo;
                        globalZone.keyHi = igens[g].genAmount.range.hi;
                    } else if (gen == genVelRange) {
                        globalZone.velLo = igens[g].genAmount.range.lo;
                        globalZone.velHi = igens[g].genAmount.range.hi;
                    } else {
                        applyGenerator(globalZone, gen, igens[g].genAmount.shAmount);
                    }
                }
                hasGlobal = true;
                continue;
            }

            if (hasGlobal) {
                zone = globalZone;
                zone.keyLo = 0;
                zone.keyHi = 127;
                zone.velLo = 0;
                zone.velHi = 127;
            }

            for (uint16_t g = genStart; g < genEnd && g < (uint16_t)igenCount; g++) {
                uint16_t gen = igens[g].genOper;
                if (gen == genKeyRange) {
                    zone.keyLo = igens[g].genAmount.range.lo;
                    zone.keyHi = igens[g].genAmount.range.hi;
                } else if (gen == genVelRange) {
                    zone.velLo = igens[g].genAmount.range.lo;
                    zone.velHi = igens[g].genAmount.range.hi;
                } else if (gen == genSampleID) {
                    zone.sampleIndex = igens[g].genAmount.shAmount;
                } else {
                    applyGenerator(zone, gen, igens[g].genAmount.shAmount);
                }
            }

            sf.instrumentZones.push_back(zone);
        }

        inst.bagIndexEnd = sf.instrumentZones.size();
        sf.instruments.push_back(inst);
    }
}

void SF2Parser::applyGenerator(Zone& zone, uint16_t gen, int16_t amount) {
    switch (gen) {
        case genStartAddrsOffset:            zone.startOffset += amount; break;
        case genEndAddrsOffset:              zone.endOffset += amount; break;
        case genStartloopAddrsOffset:        zone.startLoopOffset += amount; break;
        case genEndloopAddrsOffset:          zone.endLoopOffset += amount; break;
        case genStartAddrsCoarseOffset:      zone.startOffset += amount * 32768; break;
        case genEndAddrsCoarseOffset:        zone.endOffset += amount * 32768; break;
        case genStartloopAddrsCoarseOffset:  zone.startLoopOffset += amount * 32768; break;
        case genEndloopAddrsCoarseOffset:    zone.endLoopOffset += amount * 32768; break;

        case genCoarseTune:              zone.coarseTune = amount; break;
        case genFineTune:                zone.fineTune = amount; break;
        case genScaleTuning:             zone.scaleTuning = amount; break;
        case genOverridingRootKey:       zone.overridingRootKey = amount; break;

        case genDelayVolEnv:             zone.volEnvDelay = amount; break;
        case genAttackVolEnv:            zone.volEnvAttack = amount; break;
        case genHoldVolEnv:              zone.volEnvHold = amount; break;
        case genDecayVolEnv:             zone.volEnvDecay = amount; break;
        case genSustainVolEnv:           zone.volEnvSustain = amount; break;
        case genReleaseVolEnv:           zone.volEnvRelease = amount; break;
        case genKeynumToVolEnvHold:      zone.keynumToVolEnvHold = amount; break;
        case genKeynumToVolEnvDecay:     zone.keynumToVolEnvDecay = amount; break;

        case genDelayModEnv:             zone.modEnvDelay = amount; break;
        case genAttackModEnv:            zone.modEnvAttack = amount; break;
        case genHoldModEnv:              zone.modEnvHold = amount; break;
        case genDecayModEnv:             zone.modEnvDecay = amount; break;
        case genSustainModEnv:           zone.modEnvSustain = amount; break;
        case genReleaseModEnv:           zone.modEnvRelease = amount; break;
        case genKeynumToModEnvHold:      zone.keynumToModEnvHold = amount; break;
        case genKeynumToModEnvDecay:     zone.keynumToModEnvDecay = amount; break;
        case genModEnvToPitch:           zone.modEnvToPitchVal = amount; break;
        case genModEnvToFilterFc:        zone.modEnvToFilterFcVal = amount; break;

        case genInitialFilterFc:         zone.initialFilterFc = amount; break;
        case genInitialFilterQ:          zone.initialFilterQ = amount; break;
        case genInitialAttenuation:      zone.initialAttenuation = amount; break;
        case genPan:                     zone.pan = amount; break;

        case genDelayModLFO:             zone.delayModLFO = amount; break;
        case genFreqModLFO:              zone.freqModLFO = amount; break;
        case genModLfoToPitch:           zone.modLfoToPitchVal = amount; break;
        case genModLfoToFilterFc:        zone.modLfoToFilterFcVal = amount; break;
        case genModLfoToVolume:          zone.modLfoToVolumeVal = amount; break;
        case genDelayVibLFO:             zone.delayVibLFO = amount; break;
        case genFreqVibLFO:              zone.freqVibLFO = amount; break;
        case genVibLfoToPitch:           zone.vibLfoToPitchVal = amount; break;

        case genSampleModes:             zone.sampleModes = (uint16_t)amount; break;
        case genExclusiveClass:          zone.exclusiveClass = (uint16_t)amount; break;
        case genKeynum:                  zone.fixedKey = amount; break;
        case genVelocity:                zone.fixedVelocity = amount; break;
        case genChorusEffectsSend:       zone.chorusSend = amount; break;
        case genReverbEffectsSend:       zone.reverbSend = amount; break;

        default: break;
    }
}

static inline int16_t addClamp16(int16_t v, int16_t d) {
    int32_t r = (int32_t)v + d;
    if (r > 32767) r = 32767;
    if (r < -32768) r = -32768;
    return (int16_t)r;
}

void SF2Parser::addPresetGenerator(Zone& zone, uint16_t gen, int16_t amount) {
    switch (gen) {
        case genCoarseTune:              zone.coarseTune = addClamp16(zone.coarseTune, amount); break;
        case genFineTune:                zone.fineTune = addClamp16(zone.fineTune, amount); break;
        case genScaleTuning:             zone.scaleTuning = addClamp16(zone.scaleTuning, amount); break;

        case genDelayVolEnv:             zone.volEnvDelay = addClamp16(zone.volEnvDelay, amount); break;
        case genAttackVolEnv:            zone.volEnvAttack = addClamp16(zone.volEnvAttack, amount); break;
        case genHoldVolEnv:              zone.volEnvHold = addClamp16(zone.volEnvHold, amount); break;
        case genDecayVolEnv:             zone.volEnvDecay = addClamp16(zone.volEnvDecay, amount); break;
        case genSustainVolEnv:           zone.volEnvSustain = addClamp16(zone.volEnvSustain, amount); break;
        case genReleaseVolEnv:           zone.volEnvRelease = addClamp16(zone.volEnvRelease, amount); break;
        case genKeynumToVolEnvHold:      zone.keynumToVolEnvHold = addClamp16(zone.keynumToVolEnvHold, amount); break;
        case genKeynumToVolEnvDecay:     zone.keynumToVolEnvDecay = addClamp16(zone.keynumToVolEnvDecay, amount); break;

        case genDelayModEnv:             zone.modEnvDelay = addClamp16(zone.modEnvDelay, amount); break;
        case genAttackModEnv:            zone.modEnvAttack = addClamp16(zone.modEnvAttack, amount); break;
        case genHoldModEnv:              zone.modEnvHold = addClamp16(zone.modEnvHold, amount); break;
        case genDecayModEnv:             zone.modEnvDecay = addClamp16(zone.modEnvDecay, amount); break;
        case genSustainModEnv:           zone.modEnvSustain = addClamp16(zone.modEnvSustain, amount); break;
        case genReleaseModEnv:           zone.modEnvRelease = addClamp16(zone.modEnvRelease, amount); break;
        case genKeynumToModEnvHold:      zone.keynumToModEnvHold = addClamp16(zone.keynumToModEnvHold, amount); break;
        case genKeynumToModEnvDecay:     zone.keynumToModEnvDecay = addClamp16(zone.keynumToModEnvDecay, amount); break;
        case genModEnvToPitch:           zone.modEnvToPitchVal = addClamp16(zone.modEnvToPitchVal, amount); break;
        case genModEnvToFilterFc:        zone.modEnvToFilterFcVal = addClamp16(zone.modEnvToFilterFcVal, amount); break;

        case genInitialFilterFc:         zone.initialFilterFc = addClamp16(zone.initialFilterFc, amount); break;
        case genInitialFilterQ:          zone.initialFilterQ = addClamp16(zone.initialFilterQ, amount); break;
        case genInitialAttenuation:      zone.initialAttenuation = addClamp16(zone.initialAttenuation, amount); break;
        case genPan:                     zone.pan = addClamp16(zone.pan, amount); break;

        case genDelayModLFO:             zone.delayModLFO = addClamp16(zone.delayModLFO, amount); break;
        case genFreqModLFO:              zone.freqModLFO = addClamp16(zone.freqModLFO, amount); break;
        case genModLfoToPitch:           zone.modLfoToPitchVal = addClamp16(zone.modLfoToPitchVal, amount); break;
        case genModLfoToFilterFc:        zone.modLfoToFilterFcVal = addClamp16(zone.modLfoToFilterFcVal, amount); break;
        case genModLfoToVolume:          zone.modLfoToVolumeVal = addClamp16(zone.modLfoToVolumeVal, amount); break;
        case genDelayVibLFO:             zone.delayVibLFO = addClamp16(zone.delayVibLFO, amount); break;
        case genFreqVibLFO:              zone.freqVibLFO = addClamp16(zone.freqVibLFO, amount); break;
        case genVibLfoToPitch:           zone.vibLfoToPitchVal = addClamp16(zone.vibLfoToPitchVal, amount); break;

        case genChorusEffectsSend:       zone.chorusSend = addClamp16(zone.chorusSend, amount); break;
        case genReverbEffectsSend:       zone.reverbSend = addClamp16(zone.reverbSend, amount); break;

        default: break;   // アドレス, keynum/velocity, sampleModes, exclusiveClass, overridingRootKey 等はプリセット階層では無効
    }
}

} // namespace sf2
