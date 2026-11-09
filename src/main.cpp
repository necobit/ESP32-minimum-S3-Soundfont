/**
 * ESP32-minimum-S3 SoM (無印ESP32-S3 + 外付けQSPIフラッシュ32MB + PCM5102A) - GM Sound Module
 *
 * ESP32-minimum-Soundfont (ESP32-S3-PICO-1版) をこの基板へ移したもの。
 * 違いはフラッシュ容量とSoundFont (既定は TimGM6mb。32MBフラッシュなので GeneralUser GS v2.0.3 約30.8MB も入る) のみで、エンジンは同じ。
 * 16MBを超える領域をmmapするため、platformio.ini の custom_sdkconfig で
 * CONFIG_BOOTLOADER_CACHE_32BIT_ADDR_QUAD_FLASH (ESP-IDF実験的機能) を有効にしている。
 * 画面もボタンも無いので、状態表示と操作はUART0コンソールで行う。
 *
 * ハード依存の違い:
 *   - オーディオ出力: M5.Speaker ではなく ESP-IDF の i2s_std を直接使う (audio_out.cpp)
 *   - 出力はステレオ (PCM5102A)。ダウンミックス不要なのでリバーブもステレオ動作
 *   - USB非搭載。コンソールは UART0 (TXD0=GPIO43 / RXD0=GPIO44) の 115200bps
 *   - MIDI入力は UART1 (RX=GPIO18 / TX=GPIO17) の 31250bps
 *
 * SF2書き込み:
 *   esptool --chip esp32s3 --port <port> --baud 3000000 \
 *     write-flash --flash-size 32MB 0x120000 data/TimGM6mb.sf2   (esptool v5。手順は README)
 *
 * スレッド安全性:
 *   MIDI受信(loop/Core1) → リングバッファ → audioTask(Core0)でsynth操作
 *   synthオブジェクトへのMIDI操作は全てCore0のaudioTaskから行う。
 *
 * 2コアレンダ (DUAL_CORE_RENDER):
 *   audioTask が prepareRender したあと、ボイスの奇数番を Core1 の voiceWorker に、
 *   偶数番を自分で計算し、両方終わってから finishRender でエフェクトと出力を行う。
 *   worker が動いている間 audioTask は MIDI を処理しないので、ボイスの取り合いは起きない。
 */

#include <Arduino.h>
#include <esp_partition.h>
#include <esp_task_wdt.h>
#include <esp_chip_info.h>
#include <ESP32Soundfont.h>

#include "config.h"
#include "audio_out.h"

ESP32Soundfont synth;

// 負荷表示・診断用: audioTask(Core0)が書き、loop(Core1)が読む。
// 単一writer/単一readerで表示専用のため、ズレても実害なし（ロック不要）。
static volatile uint32_t g_renderPeakUs = 0;
static volatile uint32_t g_renderLastUs = 0;
static volatile float    g_reverbWidth = REVERB_WIDTH;
static volatile float    g_reverbWet = Soundfont::kDefaultReverbWet;
// CPU負荷に応じた同時発音数の制限。コンソールの 'l' で切り替え（比較測定用。既定ON）
static volatile bool     g_loadLimit = true;
static volatile float    g_maxReleaseSec = 3.0f;

// MIDIイベントの逐次ログ。コンソールと同じUARTを共有していて
// 115200bpsしかないため、既定はOFF（'d'で切り替え）。
// ONのまま弾くとシリアル出力がオーディオタスクを止めて音切れの原因になる。
static volatile bool g_midiLog = false;

// --- 2コアレンダ ---
static volatile bool g_dualCore = DUAL_CORE_RENDER;
static Soundfont::RenderBus g_workerBus;          // Core1 が計算したボイスの出力先
static TaskHandle_t g_audioTaskHandle = nullptr;
static TaskHandle_t g_workerHandle = nullptr;
static volatile uint32_t g_workerUs = 0;         // Core1 側の計算時間（表示用）
static volatile uint32_t g_finishUs = 0;         // エフェクト+出力段の時間（表示用）

// Core1: audioTask から起こされ、奇数番のボイスを計算して返す
void voiceWorkerTask(void*) {
    while (true) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        unsigned long t0 = micros();
        Soundfont::clearBus(g_workerBus, AUDIO_BUF_FRAMES);
        synth.renderVoices(g_workerBus, AUDIO_BUF_FRAMES, 1, 2);
        g_workerUs = micros() - t0;
        xTaskNotifyGive(g_audioTaskHandle);
    }
}

static void renderBlock(int16_t* out) {
    if (!g_dualCore || !g_workerHandle) {
        synth.render(out, AUDIO_BUF_FRAMES);
        return;
    }
    synth.prepareRender(AUDIO_BUF_FRAMES);
    xTaskNotifyGive(g_workerHandle);
    synth.renderVoices(synth.mainBus(), AUDIO_BUF_FRAMES, 0, 2);
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    unsigned long t0 = micros();
    synth.finishRender(out, AUDIO_BUF_FRAMES, &g_workerBus, 1);
    g_finishUs = micros() - t0;
}

// --- MIDIリングバッファ (lock-free, single producer / single consumer) ---
#define MIDI_RINGBUF_SIZE 512
static volatile uint8_t midiRingBuf[MIDI_RINGBUF_SIZE];
static volatile uint32_t midiWriteIdx = 0;
static volatile uint32_t midiReadIdx = 0;

static inline bool midiRingWrite(uint8_t b) {
    uint32_t nextW = (midiWriteIdx + 1) % MIDI_RINGBUF_SIZE;
    if (nextW == midiReadIdx) return false; // full
    midiRingBuf[midiWriteIdx] = b;
    midiWriteIdx = nextW;
    return true;
}

static inline int midiRingRead() {
    if (midiReadIdx == midiWriteIdx) return -1; // empty
    uint8_t b = midiRingBuf[midiReadIdx];
    midiReadIdx = (midiReadIdx + 1) % MIDI_RINGBUF_SIZE;
    return b;
}

// --- MIDIパーサ (audioTask内で呼ばれる) ---
static uint8_t midiStatus = 0;
static uint8_t midiData[2];
static uint8_t midiDataCount = 0;

static uint8_t midiExpectedBytes(uint8_t status) {
    switch (status & 0xF0) {
        case 0x80: case 0x90: case 0xA0: case 0xB0: case 0xE0: return 2;
        case 0xC0: case 0xD0: return 1;
        default: return 0;
    }
}

// --- システムエクスクルーシブ ---
// 対応しているのは次の3つ。いずれも機器共通(Universal)のメッセージ。
//   GM System On  : F0 7E 7F 09 01 F7   全チャンネルと出力段を初期値へ
//   GM2 System On : F0 7E 7F 09 03 F7   同上
//   Master Volume : F0 7F 7F 04 01 ll mm F7   mm(上位7bit)でマスターボリューム
static uint8_t sysexBuf[16];
static uint8_t sysexLen = 0;
static bool inSysex = false;

// 音源全体の初期化。エンジン側をリセットしたあと、ハード構成に依存する
// リバーブのステレオ幅だけ再適用する。
static void resetAllToDefaults(const char* why) {
    synth.resetAll();
    synth.getReverb().setWidth(REVERB_WIDTH);
    g_reverbWidth = REVERB_WIDTH;
    g_reverbWet = Soundfont::kDefaultReverbWet;
    g_maxReleaseSec = 3.0f;
    g_renderPeakUs = 0;
    Serial.printf("[reset] %s -> 全チャンネル/出力段を初期値へ (reverb width=%.2f)\n",
                  why, (double)REVERB_WIDTH);
}

static void handleSysex() {
    if (sysexLen >= 4 && sysexBuf[0] == 0x7E && sysexBuf[1] == 0x7F &&
        sysexBuf[2] == 0x09 && (sysexBuf[3] == 0x01 || sysexBuf[3] == 0x03)) {
        resetAllToDefaults(sysexBuf[3] == 0x01 ? "GM System On" : "GM2 System On");
        return;
    }
    if (sysexLen >= 6 && sysexBuf[0] == 0x7F && sysexBuf[1] == 0x7F &&
        sysexBuf[2] == 0x04 && sysexBuf[3] == 0x01) {
        // 14bitだが実用上は上位7bitで十分。0-127 を 0.0-1.0 に割り当てる。
        float v = sysexBuf[5] / 127.0f;
        synth.setMasterVolume(v);
        Serial.printf("[sysex] master volume = %.2f\n", (double)v);
        return;
    }
    Serial.printf("[sysex] 未対応 (%d bytes)\n", sysexLen);
}

static void processMidiByte(uint8_t b) {
    if (b >= 0xF8) return;   // リアルタイムメッセージはSysEx中でも割り込める

    if (inSysex) {
        if (b == 0xF7) { inSysex = false; handleSysex(); return; }
        if (b & 0x80)  { inSysex = false; }   // 不正終了
        else {
            if (sysexLen < sizeof(sysexBuf)) sysexBuf[sysexLen++] = b;
            return;
        }
    }
    if (b == 0xF0) { inSysex = true; sysexLen = 0; midiStatus = 0; midiDataCount = 0; return; }
    if (b >= 0xF0) { midiStatus = 0; midiDataCount = 0; return; }
    if (b & 0x80) { midiStatus = b; midiDataCount = 0; return; }
    if (midiStatus == 0) return;

    midiData[midiDataCount++] = b;
    uint8_t expected = midiExpectedBytes(midiStatus);
    if (midiDataCount < expected) return;

    uint8_t ch = midiStatus & 0x0F;
    if (g_midiLog) {
        if (expected == 2) Serial.printf("[midi] %02X %02X %02X\n", midiStatus, midiData[0], midiData[1]);
        else               Serial.printf("[midi] %02X %02X\n", midiStatus, midiData[0]);
    }

    switch (midiStatus & 0xF0) {
        case 0x90:
            if (midiData[1] == 0) synth.noteOff(ch, midiData[0]);
            else                  synth.noteOn(ch, midiData[0], midiData[1]);
            break;
        case 0x80:
            synth.noteOff(ch, midiData[0]);
            break;
        case 0xB0:
            // --- 実機チューニング用CC (GM標準外) ---
            if (midiData[0] == 85) {            // SF2ゾーン別センド率の適用量
                float m = midiData[1] / 127.0f;
                synth.setZoneSendMix(m);
                Serial.printf("[mix] zoneSendMix=%.2f\n", (double)m);
            }
            if (midiData[0] == 87) {            // マスターボリューム 64=0dB, ±24dB
                float v = powf(2.0f, (midiData[1] - 64) / 16.0f);
                synth.setMasterVolume(v);
                Serial.printf("[mix] master=%.2f (%+.1f dB)\n",
                              (double)v, (double)(20.0f * log10f(v)));
            }
            if (midiData[0] == 89) {            // ドライレベル 64=既定, 16刻みで±6dB, 0=無音
                synth.setDryLevel(midiData[1] == 0 ? 0.0f :
                    Soundfont::kDefaultDryLevel * powf(2.0f, (midiData[1] - 64) / 16.0f));
                Serial.printf("[mix] dry=%.3f (%+.1f dB) wet=%.3f\n",
                              (double)synth.getDryLevel(),
                              (double)(midiData[1] ? (midiData[1] - 64) * 6.0206f / 16.0f : -INFINITY),
                              (double)g_reverbWet);
            }
            if (midiData[0] == 90) {            // リバーブ ウェットゲイン 64=既定, 16刻みで±6dB, 0=無音
                float w = (midiData[1] == 0) ? 0.0f :
                    Soundfont::kDefaultReverbWet * powf(2.0f, (midiData[1] - 64) / 16.0f);
                synth.getReverb().setWet(w);
                g_reverbWet = w;
                Serial.printf("[mix] dry=%.3f wet=%.3f (%+.1f dB)\n",
                              (double)synth.getDryLevel(), (double)w,
                              (double)(midiData[1] ? (midiData[1] - 64) * 6.0206f / 16.0f : -INFINITY));
            }
            if (midiData[0] == 94) {            // リリースタイム上限 0.05-3.0s
                float sec = 0.05f * powf(60.0f, midiData[1] / 127.0f);
                synth.setMaxReleaseTime(sec);
                g_maxReleaseSec = sec;
                g_renderPeakUs = 0;
                Serial.printf("[rel] max release = %.2fs (peak hold cleared)\n", (double)sec);
            }
            if (midiData[0] == 95) {            // リバーブ ステレオ幅
                float w = midiData[1] / 127.0f;
                synth.getReverb().setWidth(w);
                g_reverbWidth = w;
                g_renderPeakUs = 0;
                Serial.printf("[rvb] width=%.2f (peak hold cleared)\n", (double)w);
            }
            if (midiData[0] == 102) {           // リバーブの長さ(ルームサイズ) 64=既定, 値に比例
                // 変えるとリバーブのバッファを作り直し、鳴っている残響は途切れる。
                // 同じ値を送り直したときは何もしない
                float rs = Soundfont::kDefaultRoomSize * midiData[1] / 64.0f;
                if (rs != synth.getReverb().getRoomSize()) synth.getReverb().setRoomSize(rs);
                Serial.printf("[rvb] room=%.2f\n", (double)synth.getReverb().getRoomSize());
            }
            if (midiData[0] == 120 || midiData[0] == 123) g_renderPeakUs = 0;
            synth.controlChange(ch, midiData[0], midiData[1]);
            break;
        case 0xC0:
            synth.programChange(ch, midiData[0]);
            Serial.printf("[prog] ch%d bank=%d program=%d -> %s\n",
                          ch + 1, synth.getChannelState(ch).bank, midiData[0],
                          synth.getResolvedPresetName(ch));
            break;
        case 0xE0:
            synth.pitchBend(ch, ((int16_t)(midiData[1] << 7 | midiData[0])) - 8192);
            break;
    }
    midiDataCount = 0;
}

static void drainMidiBuffer() {
    int b;
    while ((b = midiRingRead()) >= 0) processMidiByte((uint8_t)b);
}

// --- Audio Task (Core 0: synth操作は全てここから) ---
static int16_t audioBuf[AUDIO_BUF_FRAMES * 2];

void audioTask(void*) {
    // audioTaskがCore0を占有するのでIDLE0のウォッチドッグを止める
    esp_task_wdt_config_t twdt = { .timeout_ms = 30000, .idle_core_mask = 0, .trigger_panic = false };
    esp_task_wdt_reconfigure(&twdt);

    unsigned long maxRenderUs = 0, sumRenderUs = 0;
    int renderCount = 0;
    const uint32_t PEAK_ARM_BLOCKS = (uint32_t)(1.5f * SAMPLE_RATE / AUDIO_BUF_FRAMES);
    uint32_t idleBlocks = 0;

    while (true) {
        drainMidiBuffer();

        // 無音が続いたあとの最初の発音でピークホールドをクリア
        if (synth.getActiveVoiceCount() == 0) {
            if (idleBlocks < PEAK_ARM_BLOCKS) idleBlocks++;
        } else {
            if (idleBlocks >= PEAK_ARM_BLOCKS) g_renderPeakUs = 0;
            idleBlocks = 0;
        }

        unsigned long t0 = micros();
        renderBlock(audioBuf);
        unsigned long renderUs = micros() - t0;
        // 処理が予算に近づいたら同時発音数を絞る（描画の外なので Core1 のワーカーとは競合しない）
        if (g_loadLimit) synth.adaptPolyphony(renderUs, (AUDIO_BUF_FRAMES * 1000000UL) / SAMPLE_RATE);
        else             synth.clearVoiceLimit();

        if (renderUs > maxRenderUs) maxRenderUs = renderUs;
        sumRenderUs += renderUs;
        g_renderLastUs = renderUs;
        if (renderUs > g_renderPeakUs) g_renderPeakUs = renderUs;

        if (++renderCount >= 100) {
            int32_t peak = 0;
            for (int i = 0; i < AUDIO_BUF_FRAMES * 2; i += 8) {
                int32_t v = audioBuf[i]; if (v < 0) v = -v;
                if (v > peak) peak = v;
            }
            Serial.printf("[perf] %s render avg=%luus max=%luus (budget=%dus) core1=%luus fin=%luus "
                          "voices=%d lim=%d rel=%d under=%lu peak=%ld rvb=%d relmax=%.2f\n",
                          g_dualCore ? "2core" : "1core",
                          sumRenderUs / 100, maxRenderUs,
                          (AUDIO_BUF_FRAMES * 1000000) / SAMPLE_RATE,
                          g_dualCore ? (unsigned long)g_workerUs : 0UL,
                          g_dualCore ? (unsigned long)g_finishUs : 0UL,
                          synth.getActiveVoiceCount(), synth.getVoiceLimit(),
                          synth.getReleasingVoiceCount(),
                          (unsigned long)audio_out_fetch_underruns(), (long)peak,
                          (int)(synth.fetchReverbPeak() * 32767.0f),
                          (double)g_maxReleaseSec);
            maxRenderUs = 0; sumRenderUs = 0; renderCount = 0;
        }

        audio_out_write(audioBuf, AUDIO_BUF_FRAMES);
        taskYIELD();
    }
}

// --- コンソール ---
static void printInfo() {
    esp_chip_info_t ci; esp_chip_info(&ci);
    Serial.println();
    Serial.println("=== ESP32-minimum-S3 GM Sound Module ===");
    Serial.printf("chip: cores=%d rev=%d | free heap=%u\n",
                  ci.cores, ci.revision, ESP.getFreeHeap());
    // PSRAMはこのファームでは使っていない（SF2はフラッシュmmap、リバーブは内部SRAM指定）。
    // 使用量が0のままなら、PSRAM無しの構成でもそのまま動く。
    Serial.printf("psram: size=%u free=%u (used=%u)\n",
                  ESP.getPsramSize(), ESP.getFreePsram(),
                  ESP.getPsramSize() - ESP.getFreePsram());
    Serial.printf("audio: %dHz stereo / %d frames (budget %dus) / polyphony %d / render %s\n",
                  SAMPLE_RATE, AUDIO_BUF_FRAMES,
                  (AUDIO_BUF_FRAMES * 1000000) / SAMPLE_RATE, MAX_POLYPHONY,
                  g_dualCore ? "2core" : "1core");
    Serial.printf("i2s: BCK=%d LRCK=%d DOUT=%d (PCM5102A, MCLK未使用)\n",
                  I2S_BCK_PIN, I2S_LRCK_PIN, I2S_DOUT_PIN);
    Serial.printf("midi: UART1 RX=%d TX=%d @%d\n", MIDI_RX_PIN, MIDI_TX_PIN, MIDI_BAUD);
    Serial.printf("reverb: room=%.2f width=%.2f wet=%.2f | master=%.2f\n",
                  (double)synth.getReverb().getRoomSize(), (double)g_reverbWidth,
                  (double)g_reverbWet, (double)synth.getMasterVolume());
    Serial.printf("keys: ? =情報  d =MIDIログ(%s)  t =テストノート  x =全音停止  "
                  "m =1コア/2コア切替  l =負荷による発音数制限(%s)  R =初期化  r =再起動\n",
                  g_midiLog ? "ON" : "OFF", g_loadLimit ? "ON" : "OFF");
    Serial.println("SysEx: GM System On (F0 7E 7F 09 01 F7) でも初期化できる");
    Serial.println("このポートへ生MIDIバイト(0x80以上で始まる)を書けば演奏もできる");
}

// コンソールは1文字コマンドと生MIDIの両方を受ける。
// MIDIのステータスバイトは必ず 0x80 以上、ASCIIコマンドは 0x7F 以下なので区別できる。
static uint8_t consoleMidiPending = 0;
static bool consoleInSysex = false;

static void handleConsoleByte(uint8_t b) {
    // SysEx中はデータバイトが 0x80 未満なので、素通ししないと
    // コンソールコマンドとして食べてしまう
    if (consoleInSysex) {
        midiRingWrite(b);
        if (b >= 0x80) consoleInSysex = false;   // F7(正常終了) か不正なstatus
        return;
    }
    if (b == 0xF0) { consoleInSysex = true; midiRingWrite(b); return; }

    if (consoleMidiPending > 0) { midiRingWrite(b); consoleMidiPending--; return; }
    if (b >= 0x80) {
        consoleMidiPending = midiExpectedBytes(b);
        midiRingWrite(b);
        return;
    }
    switch (b) {
        case '?': printInfo(); break;
        case 'd': g_midiLog = !g_midiLog;
                  Serial.printf("MIDIログ %s\n", g_midiLog ? "ON" : "OFF"); break;
        case 't': midiRingWrite(0x90); midiRingWrite(60); midiRingWrite(100);
                  Serial.println("テストノート C4"); break;
        case 'x': for (int c = 0; c < 16; c++) {
                      midiRingWrite(0xB0 | c); midiRingWrite(120); midiRingWrite(0);
                  }
                  Serial.println("全音停止"); break;
        case 'm': g_dualCore = !g_dualCore; g_renderPeakUs = 0;
                  Serial.printf("render %s\n", g_dualCore ? "2core" : "1core"); break;
        case 'l': g_loadLimit = !g_loadLimit;
                  Serial.printf("負荷による発音数制限 %s\n", g_loadLimit ? "ON" : "OFF（音切れの可能性あり）"); break;
        case 'R': resetAllToDefaults("console 'R'"); break;
        case 'r': Serial.println("restart"); delay(100); ESP.restart(); break;
        default: break;
    }
}

void setup() {
    Serial.begin(CONSOLE_BAUD);
    Serial1.begin(MIDI_BAUD, SERIAL_8N1, MIDI_RX_PIN, MIDI_TX_PIN);
    delay(300);
    Serial.println("\n[1] boot");

    if (!audio_out_begin(SAMPLE_RATE, AUDIO_BUF_FRAMES, AUDIO_MONO_DOWNMIX ? false : true)) {
        Serial.println("ERROR: I2S init failed");
        while (true) delay(1000);
    }
    Serial.println("[2] I2S ready");

    const esp_partition_t* part = esp_partition_find_first(
        ESP_PARTITION_TYPE_DATA, (esp_partition_subtype_t)0x40, "sf2data");
    if (!part) {
        Serial.println("ERROR: sf2data partition not found");
        while (true) delay(1000);
    }
    uint8_t hdr[12];
    esp_partition_read(part, 0, hdr, sizeof(hdr));
    if (memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "sfbk", 4) != 0) {
        Serial.println("ERROR: No SF2 in flash. esptool write-flash --flash-size 32MB 0x120000 data/TimGM6mb.sf2");
        while (true) delay(1000);
    }
    // パーティション全体ではなくSF2の実サイズだけmapする。
    // GeneralUser GS は約30.8MBあり、MMUの64KBページ512枚(=32MB)のうち約494枚を使う。
    // アプリのコード/定数も同じページを使うので、余分にmapしない。
    uint32_t sf2Size = (uint32_t)hdr[4] | ((uint32_t)hdr[5] << 8) |
                       ((uint32_t)hdr[6] << 16) | ((uint32_t)hdr[7] << 24);
    sf2Size += 8;   // RIFFヘッダ自身
    if (sf2Size > part->size) {
        Serial.printf("ERROR: SF2 (%u bytes) is larger than sf2data partition (%u bytes)\n",
                      (unsigned)sf2Size, (unsigned)part->size);
        while (true) delay(1000);
    }
    const void* mmapPtr = nullptr;
    esp_partition_mmap_handle_t h;
    esp_err_t err = esp_partition_mmap(part, 0, sf2Size, ESP_PARTITION_MMAP_DATA, &mmapPtr, &h);
    if (err != ESP_OK) {
        Serial.printf("ERROR: mmap failed (%s)\n", esp_err_to_name(err));
        while (true) delay(1000);
    }
    // 16MBを超える位置が正しく読めるか確認する。
    // 32bitアドレスのキャッシュ設定が効いていないと、末尾が正しく読めない可能性がある。
    {
        uint8_t direct[16];
        esp_partition_read(part, sf2Size - sizeof(direct), direct, sizeof(direct));
        if (memcmp(direct, (const uint8_t*)mmapPtr + sf2Size - sizeof(direct), sizeof(direct)) != 0) {
            Serial.println("ERROR: mmap末尾の内容がflash直読みと一致しない "
                           "(16MB超のキャッシュアクセスが無効の可能性)");
            while (true) delay(1000);
        }
    }
    Serial.printf("[3] sf2data mmap OK (%u bytes, partition %u bytes @0x%x)\n",
                  (unsigned)sf2Size, (unsigned)part->size, (unsigned)part->address);


    if (!synth.begin(SAMPLE_RATE, MAX_POLYPHONY)) {
        Serial.println("ERROR: synth.begin failed");
        while (true) delay(1000);
    }

    sf2::SF2Parser parser;
    sf2::SoundFont sf;
    if (!parser.parseFromMemory((const uint8_t*)mmapPtr, sf2Size, sf)) {
        Serial.println("ERROR: SF2 parse failed");
        while (true) delay(1000);
    }
    synth.loadSF2Parsed(sf);
    Serial.printf("[4] SF2 loaded, free heap=%u\n", ESP.getFreeHeap());

    synth.setEffectsEnabled(true);
    synth.getReverb().setWidth(REVERB_WIDTH);
    g_reverbWidth = REVERB_WIDTH;
    Serial.printf("[5] effects on (reverb width=%.2f, stereo out)\n", (double)REVERB_WIDTH);

    xTaskCreatePinnedToCore(audioTask, "audio", 8192, nullptr, 5, &g_audioTaskHandle, 0);
    Serial.println("[6] audio task started on Core 0");

    // audioTask より後に作る（worker は g_audioTaskHandle へ完了を通知する）
    if (Soundfont::allocBus(g_workerBus, AUDIO_BUF_FRAMES)) {
        xTaskCreatePinnedToCore(voiceWorkerTask, "voices1", 4096, nullptr, 5, &g_workerHandle, 1);
        Serial.println("[7] voice worker started on Core 1");
    } else {
        Serial.println("WARN: worker bus alloc failed -> 1core only");
    }
    printInfo();
    Serial.println("Ready");
}

void loop() {
    while (Serial1.available()) midiRingWrite((uint8_t)Serial1.read());
    while (Serial.available())  handleConsoleByte((uint8_t)Serial.read());
    delay(1);
}
