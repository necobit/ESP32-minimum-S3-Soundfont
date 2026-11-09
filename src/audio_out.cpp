#include "audio_out.h"
#include "config.h"

#include <string.h>
#include "driver/i2s_std.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"

// PCM5102A は SCK=GND の BCK PLL モードで動かしているため MCLK は出さない。
// スロット幅は test-firmware と同じ 32bit。PCM5102A は 16/24/32bit を受けるが、
// この基板で実測確認が取れているのが 32bit なのでそれに合わせる。
// エンジンの出力は int16 なので、送出直前に 16bit 左シフトして詰める。

static i2s_chan_handle_t s_tx = nullptr;
static int32_t* s_dma = nullptr;       // 変換用バッファ
static uint32_t s_frames = 0;
static bool s_stereo = true;
static volatile uint32_t s_underruns = 0;

// DMA の送信キューが空になった（送るデータが間に合わず無音を出した＝音切れ）ときに呼ばれる。
// i2s_channel_write が待たずに返った回数では音切れを数えられないので、こちらで数える
static IRAM_ATTR bool onSendQueueOverflow(i2s_chan_handle_t, i2s_event_data_t*, void*) {
    s_underruns = s_underruns + 1;
    return false;
}

bool audio_out_begin(uint32_t sampleRate, uint32_t bufFrames, bool stereo) {
    s_frames = bufFrames;
    s_stereo = stereo;

    s_dma = (int32_t*)heap_caps_malloc(bufFrames * 2 * sizeof(int32_t),
                                       MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (!s_dma) return false;

    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_NUM_0, I2S_ROLE_MASTER);
    chan_cfg.dma_desc_num = DMA_BUF_COUNT;
    chan_cfg.dma_frame_num = bufFrames;
    chan_cfg.auto_clear = true;   // アンダーラン時に前の中身を繰り返さず無音を出す
    if (i2s_new_channel(&chan_cfg, &s_tx, nullptr) != ESP_OK) return false;

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sampleRate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_32BIT,
                                                        I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_GPIO_UNUSED,
            .bclk = (gpio_num_t)I2S_BCK_PIN,
            .ws   = (gpio_num_t)I2S_LRCK_PIN,
            .dout = (gpio_num_t)I2S_DOUT_PIN,
            .din  = I2S_GPIO_UNUSED,
            .invert_flags = { .mclk_inv = false, .bclk_inv = false, .ws_inv = false },
        },
    };
    if (i2s_channel_init_std_mode(s_tx, &std_cfg) != ESP_OK) return false;
    i2s_event_callbacks_t cbs = {};
    cbs.on_send_q_ovf = onSendQueueOverflow;
    if (i2s_channel_register_event_callback(s_tx, &cbs, nullptr) != ESP_OK) return false;
    return i2s_channel_enable(s_tx) == ESP_OK;
}

uint32_t audio_out_write(const int16_t* stereo, uint32_t frames) {
    if (!s_tx || !s_dma) return 0;
    if (frames > s_frames) frames = s_frames;

    if (s_stereo) {
        for (uint32_t i = 0; i < frames; i++) {
            s_dma[i * 2]     = (int32_t)stereo[i * 2]     << 16;
            s_dma[i * 2 + 1] = (int32_t)stereo[i * 2 + 1] << 16;
        }
    } else {
        // モノラルDACのハード向け: L+Rを畳んで両スロットへ同じ値を書く
        for (uint32_t i = 0; i < frames; i++) {
            int32_t m = ((int32_t)stereo[i * 2] + stereo[i * 2 + 1]) >> 1;
            s_dma[i * 2] = s_dma[i * 2 + 1] = m << 16;
        }
    }

    size_t wrote = 0;
    const size_t bytes = frames * 2 * sizeof(int32_t);
    // DMAが空くまで待つ。ここで待たされるのが正常で、待ち時間ゼロが続く場合は
    // 生成が追いついていない(音切れ)を意味する。
    if (i2s_channel_write(s_tx, s_dma, bytes, &wrote, portMAX_DELAY) != ESP_OK) return 0;
    return (uint32_t)(wrote / (2 * sizeof(int32_t)));
}

uint32_t audio_out_fetch_underruns() {
    // ISR と競合しないよう、読んだ分だけ引く
    uint32_t v = s_underruns;
    s_underruns = s_underruns - v;
    return v;
}
