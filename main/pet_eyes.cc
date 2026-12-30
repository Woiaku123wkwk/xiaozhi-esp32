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

extern "C" int get_robot_eye_state(void);

enum EyeExpression {
    EYE_NORMAL,
    EYE_BLINK,
    EYE_HAPPY,
    EYE_ANGRY,
    EYE_SLEEPY,
    EYE_SURPRISED,
    EYE_LOOK_LEFT,
    EYE_LOOK_RIGHT,
    EYE_LISTENING,
    EYE_SPEAKING
};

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
    ESP_LOGI(TAG, "SSD1306 OLED initialized on SDA=41, SCL=42");
}

static void draw_eyes(EyeExpression state, int tick) {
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
        case EYE_BLINK:
        case EYE_SLEEPY:
            fill_rect(28, 30, 24, 4);
            fill_rect(76, 30, 24, 4);
            break;
        case EYE_HAPPY:
            fill_rect(28, 24, 24, 8);
            fill_rect(76, 24, 24, 8);
            break;
        case EYE_ANGRY:
            fill_rect(28, 22, 24, 14);
            fill_rect(76, 22, 24, 14);
            break;
        case EYE_SURPRISED:
            fill_rect(26, 16, 28, 32);
            fill_rect(74, 16, 28, 32);
            break;
        case EYE_LOOK_LEFT:
            fill_rect(18, 20, 24, 24);
            fill_rect(66, 20, 24, 24);
            break;
        case EYE_LOOK_RIGHT:
            fill_rect(38, 20, 24, 24);
            fill_rect(86, 20, 24, 24);
            break;
        case EYE_LISTENING:
            fill_rect(28, 18, 24, 28);
            fill_rect(76, 18, 24, 28);
            break;
        case EYE_SPEAKING: {
            int h = (tick % 2 == 0) ? 26 : 14;
            fill_rect(28, 32 - h / 2, 24, h);
            fill_rect(76, 32 - h / 2, 24, h);
            break;
        }
    }

    oled_cmd(0x21); oled_cmd(0); oled_cmd(127);
    oled_cmd(0x22); oled_cmd(0); oled_cmd(7);
    oled_data(buffer, sizeof(buffer));
}

static void pet_eyes_task(void *arg) {
    ssd1306_init();
    int tick = 0;
    while (1) {
        EyeExpression state = (EyeExpression)get_robot_eye_state();
        draw_eyes(state, tick);
        tick++;
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}

extern "C" void start_pet_eyes(void) {
    xTaskCreate(pet_eyes_task, "pet_eyes_task", 4096, NULL, 4, NULL);
}
