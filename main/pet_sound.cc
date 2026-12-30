#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2s_std.h"
#include "esp_log.h"
#include <math.h>
#include <stdint.h>

static const char *TAG = "PET_SOUND";
i2s_chan_handle_t tx_handle = NULL;
static const int SAMPLE_RATE = 16000;

extern "C" void pet_sound_set_handle(i2s_chan_handle_t handle) {
    tx_handle = handle;
}

static void play_tone(float freq_hz, int duration_ms, float volume = 0.25f) {
    if (tx_handle == NULL) return;
    int total_samples = (SAMPLE_RATE * duration_ms) / 1000;
    int16_t buf[128];
    size_t bytes_written = 0;

    for (int i = 0; i < total_samples; i += 128) {
        int chunk = (total_samples - i < 128) ? (total_samples - i) : 128;
        for (int j = 0; j < chunk; j++) {
            float t = (float)(i + j) / SAMPLE_RATE;
            float sample = sinf(2.0f * M_PI * freq_hz * t) * 32767.0f * volume;
            buf[j] = (int16_t)sample;
        }
        i2s_channel_write(tx_handle, buf, chunk * sizeof(int16_t), &bytes_written, portMAX_DELAY);
    }
}

extern "C" void sfx_tap(int count) {
    play_tone(500.0f + (count * 120.0f), 60, 0.22f);
}

extern "C" void sfx_enter_ai(void) {
    play_tone(523.0f, 90, 0.25f);
    play_tone(659.0f, 90, 0.25f);
    play_tone(784.0f, 140, 0.25f);
}

extern "C" void sfx_exit_ai(void) {
    play_tone(659.0f, 100, 0.22f);
    play_tone(440.0f, 180, 0.20f);
}

extern "C" void sfx_purr(void) {
    for (int i = 0; i < 6; i++) {
        play_tone(75.0f, 65, 0.30f);
        vTaskDelay(pdMS_TO_TICKS(35));
    }
}

extern "C" void sfx_angry(void) {
    for (int f = 320; f >= 140; f -= 30) {
        play_tone((float)f, 70, 0.32f);
    }
    vTaskDelay(pdMS_TO_TICKS(40));
    play_tone(120.0f, 220, 0.35f);
}

extern "C" void sfx_startle(void) {
    play_tone(600.0f, 60, 0.25f);
    play_tone(980.0f, 100, 0.25f);
}

extern "C" void sfx_curious(void) {
    play_tone(480.0f, 70, 0.18f);
    vTaskDelay(pdMS_TO_TICKS(40));
    play_tone(620.0f, 90, 0.18f);
}

extern "C" void sfx_eat(void) {
    for (int i = 0; i < 3; i++) {
        play_tone(320.0f, 55, 0.22f);
        play_tone(480.0f, 65, 0.24f);
        vTaskDelay(pdMS_TO_TICKS(45));
    }
}

extern "C" void sfx_hungry(void) {
    play_tone(520.0f, 90, 0.22f);
    vTaskDelay(pdMS_TO_TICKS(30));
    play_tone(360.0f, 150, 0.20f);
}

extern "C" void sfx_clean(void) {
    play_tone(520.0f, 60, 0.20f);
    play_tone(680.0f, 60, 0.20f);
    play_tone(880.0f, 80, 0.22f);
    play_tone(1040.0f, 100, 0.22f);
}

extern "C" void sfx_play(void) {
    play_tone(587.0f, 70, 0.24f);
    play_tone(740.0f, 70, 0.24f);
    play_tone(880.0f, 90, 0.26f);
    play_tone(740.0f, 60, 0.22f);
    play_tone(988.0f, 120, 0.26f);
}

extern "C" void sfx_refuse(void) {
    play_tone(300.0f, 80, 0.22f);
    vTaskDelay(pdMS_TO_TICKS(30));
    play_tone(240.0f, 110, 0.22f);
}
