#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c.h"
#include "driver/gpio.h"
#include "esp_log.h"

#define I2C_MASTER_SDA_IO    GPIO_NUM_41
#define I2C_MASTER_SCL_IO    GPIO_NUM_42
#define I2C_MASTER_NUM       I2C_NUM_0
#define I2C_MASTER_FREQ_HZ   400000
#define OLED_ADDR            0x3C

static const char *TAG = "pet_eyes";

enum EyeState {
    EYE_NORMAL,
    EYE_HAPPY,
    EYE_ANGRY,
    EYE_CURIOUS,
    EYE_BLINK
};

static EyeState current_eye_state = EYE_NORMAL;

extern "C" void set_eye_state(int state) {
    if (state >= EYE_NORMAL && state <= EYE_BLINK) {
        current_eye_state = (EyeState)state;
    }
}

static esp_err_t oled_cmd(uint8_t cmd) {
    uint8_t buf[2] = {0x00, cmd};
    return i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, buf, sizeof(buf), pdMS_TO_TICKS(100));
}

static void oled_data(const uint8_t *data, size_t len) {
    uint8_t buf[129];
    buf[0] = 0x40;
    size_t offset = 0;
    while (offset < len) {
        size_t chunk = (len - offset > 128) ? 128 : (len - offset);
        memcpy(&buf[1], &data[offset], chunk);
        i2c_master_write_to_device(I2C_MASTER_NUM, OLED_ADDR, buf, chunk + 1, pdMS_TO_TICKS(100));
        offset += chunk;
    }
}

static void ssd1306_init() {
    i2c_config_t conf = {};
    conf.mode = I2C_MODE_MASTER;
    conf.sda_io_num = I2C_MASTER_SDA_IO;
    conf.scl_io_num = I2C_MASTER_SCL_IO;
    conf.sda_pullup_en = GPIO_PULLUP_ENABLE;
    conf.scl_pullup_en = GPIO_PULLUP_ENABLE;
    conf.master.clk_speed = I2C_MASTER_FREQ_HZ;
    i2c_param_config(I2C_MASTER_NUM, &conf);
    i2c_driver_install(I2C_MASTER_NUM, conf.mode, 0, 0, 0);

    const uint8_t init_cmds[] = {
        0xAE, 0xD5, 0x80, 0xA8, 0x3F, 0xD3, 0x00, 0x40,
        0x8D, 0x14, 0x20, 0x00, 0xA1, 0xC8, 0xDA, 0x12,
        0x81, 0xCF, 0xD9, 0xF1, 0xDB, 0x40, 0xA4, 0xA6, 0xAF
    };
    for (size_t i = 0; i < sizeof(init_cmds); i++) {
        oled_cmd(init_cmds[i]);
    }
    ESP_LOGI(TAG, "SSD1306 OLED initialized");
}

static void draw_eyes(EyeState state) {
    uint8_t buffer[1024];
    memset(buffer, 0, sizeof(buffer));

    auto fill_rect = [&](int x, int y, int w, int h) {
        for (int i = x; i < x + w && i < 128; i++) {
            for (int j = y; j < y + h && j < 64; j++) {
                if (i >= 0 && j >= 0) {
                    buffer[(j / 8) * 128 + i] |= (1 << (j % 8));
                }
            }
        }
    };

    switch (state) {
        case EYE_NORMAL:
            fill_rect(28, 20, 24, 24);
            fill_rect(76, 20, 24, 24);
            break;
        case EYE_HAPPY:
            fill_rect(28, 24, 24, 8);
            fill_rect(76, 24, 24, 8);
            break;
        case EYE_ANGRY:
            fill_rect(28, 22, 24, 16);
            fill_rect(76, 22, 24, 16);
            break;
        case EYE_CURIOUS:
            fill_rect(28, 16, 20, 28);
            fill_rect(76, 24, 28, 20);
            break;
        case EYE_BLINK:
            fill_rect(28, 30, 24, 4);
            fill_rect(76, 30, 24, 4);
            break;
    }

    oled_cmd(0x21); oled_cmd(0); oled_cmd(127);
    oled_cmd(0x22); oled_cmd(0); oled_cmd(7);
    oled_data(buffer, sizeof(buffer));
}

static void pet_eyes_task(void *arg) {
    ssd1306_init();
    int tick = 0;
    while (1) {
        if (current_eye_state == EYE_NORMAL && (tick % 15 == 0)) {
            draw_eyes(EYE_BLINK);
            vTaskDelay(pdMS_TO_TICKS(150));
        }
        draw_eyes(current_eye_state);
        tick++;
        vTaskDelay(pdMS_TO_TICKS(200));
    }
}

extern "C" void start_pet_eyes(void) {
    xTaskCreate(pet_eyes_task, "pet_eyes_task", 4096, NULL, 4, NULL);
}
