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
extern "C" void get_pet_stats(int *hunger, int *happiness, int *energy, int *clean,
                              bool *show_hud, int *alert_type);

// Urutan HARUS sama persis dengan pet_behavior.cc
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
    EYE_SPEAKING,
    EYE_HUNGRY,
    EYE_EATING,
    EYE_CLEANING,
    EYE_SAD,
    EYE_PLAY
};

static const uint8_t ICON_FOOD[8] = {
    0b00011000,
    0b00111100,
    0b01111110,
    0b11111111,
    0b11111111,
    0b01111110,
    0b00111100,
    0b00000000
};

static const uint8_t ICON_HEART[8] = {
    0b00000000,
    0b01100110,
    0b11111111,
    0b11111111,
    0b01111110,
    0b00111100,
    0b00011000,
    0b00000000
};

static const uint8_t ICON_BOLT[8] = {
    0b00001100,
    0b00011000,
    0b00110000,
    0b01111110,
    0b00001100,
    0b00011000,
    0b00110000,
    0b00000000
};

static const uint8_t ICON_DROP[8] = {
    0b00010000,
    0b00010000,
    0b00111000,
    0b01111100,
    0b01111100,
    0b01111100,
    0b00111000,
    0b00000000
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

static void buf_set_pixel(uint8_t *buffer, int x, int y, bool on) {
    if (x >= 0 && x < 128 && y >= 0 && y < 64) {
        if (on) buffer[(y / 8) * 128 + x] |= (1 << (y % 8));
        else    buffer[(y / 8) * 128 + x] &= ~(1 << (y % 8));
    }
}

static void buf_fill_rect(uint8_t *buffer, int x, int y, int w, int h, bool on = true) {
    for (int i = x; i < x + w; i++) {
        for (int j = y; j < y + h; j++) {
            buf_set_pixel(buffer, i, j, on);
        }
    }
}

static void buf_draw_rect_outline(uint8_t *buffer, int x, int y, int w, int h) {
    buf_fill_rect(buffer, x, y, w, 1, true);
    buf_fill_rect(buffer, x, y + h - 1, w, 1, true);
    buf_fill_rect(buffer, x, y, 1, h, true);
    buf_fill_rect(buffer, x + w - 1, y, 1, h, true);
}

static void buf_draw_icon8(uint8_t *buffer, int x, int y, const uint8_t icon[8]) {
    for (int r = 0; r < 8; r++) {
        for (int c = 0; c < 8; c++) {
            if (icon[r] & (0x80 >> c)) {
                buf_set_pixel(buffer, x + c, y + r, true);
            }
        }
    }
}

static void flush_buffer(const uint8_t *buffer) {
    oled_cmd(0x21); oled_cmd(0); oled_cmd(127);
    oled_cmd(0x22); oled_cmd(0); oled_cmd(7);
    oled_data(buffer, 1024);
}

static void draw_status_hud(int hunger, int happiness, int energy, int clean) {
    uint8_t buffer[1024];
    memset(buffer, 0, sizeof(buffer));

    auto draw_row = [&](int y, const uint8_t icon[8], int val) {
        buf_draw_icon8(buffer, 6, y + 1, icon);
        buf_draw_rect_outline(buffer, 20, y, 100, 10);
        int fill_w = (val * 96) / 100;
        if (fill_w > 0) buf_fill_rect(buffer, 22, y + 2, fill_w, 6, true);
    };

    draw_row(3,  ICON_FOOD,  hunger);
    draw_row(19, ICON_HEART, happiness);
    draw_row(35, ICON_BOLT,  energy);
    draw_row(51, ICON_DROP,  clean);

    flush_buffer(buffer);
}

static void draw_eyes(EyeExpression state, int tick, int alert_type) {
    uint8_t buffer[1024];
    memset(buffer, 0, sizeof(buffer));

    switch (state) {
        case EYE_NORMAL:
            buf_fill_rect(buffer, 28, 20, 24, 24);
            buf_fill_rect(buffer, 76, 20, 24, 24);
            break;
        case EYE_BLINK:
        case EYE_SLEEPY:
            buf_fill_rect(buffer, 28, 30, 24, 4);
            buf_fill_rect(buffer, 76, 30, 24, 4);
            break;
        case EYE_HAPPY:
            buf_fill_rect(buffer, 28, 24, 24, 8);
            buf_fill_rect(buffer, 76, 24, 24, 8);
            break;
        case EYE_ANGRY:
            buf_fill_rect(buffer, 28, 22, 24, 14);
            buf_fill_rect(buffer, 76, 22, 24, 14);
            break;
        case EYE_SURPRISED:
            buf_fill_rect(buffer, 26, 16, 28, 32);
            buf_fill_rect(buffer, 74, 16, 28, 32);
            break;
        case EYE_LOOK_LEFT:
            buf_fill_rect(buffer, 18, 20, 24, 24);
            buf_fill_rect(buffer, 66, 20, 24, 24);
            break;
        case EYE_LOOK_RIGHT:
            buf_fill_rect(buffer, 38, 20, 24, 24);
            buf_fill_rect(buffer, 86, 20, 24, 24);
            break;
        case EYE_LISTENING:
            buf_fill_rect(buffer, 28, 18, 24, 28);
            buf_fill_rect(buffer, 76, 18, 24, 28);
            break;
        case EYE_SPEAKING: {
            int h = (tick % 2 == 0) ? 26 : 14;
            buf_fill_rect(buffer, 28, 32 - h / 2, 24, h);
            buf_fill_rect(buffer, 76, 32 - h / 2, 24, h);
            break;
        }
        case EYE_HUNGRY:
            buf_fill_rect(buffer, 28, 24, 24, 16);
            buf_fill_rect(buffer, 28, 24, 8, 5, false);
            buf_fill_rect(buffer, 76, 24, 24, 16);
            buf_fill_rect(buffer, 92, 24, 8, 5, false);
            buf_fill_rect(buffer, 56, 48, 16, 3);
            break;
        case EYE_EATING:
            buf_fill_rect(buffer, 28, 20, 24, 8);
            buf_fill_rect(buffer, 32, 24, 16, 4, false);
            buf_fill_rect(buffer, 76, 20, 24, 8);
            buf_fill_rect(buffer, 80, 24, 16, 4, false);
            if (tick % 2 == 0) {
                buf_fill_rect(buffer, 52, 42, 24, 10);
                buf_fill_rect(buffer, 56, 45, 16, 4, false);
                buf_fill_rect(buffer, 62, 36, 4, 4);
            } else {
                buf_fill_rect(buffer, 54, 45, 20, 4);
            }
            break;
        case EYE_CLEANING:
            buf_fill_rect(buffer, 28, 28, 24, 5);
            buf_fill_rect(buffer, 76, 28, 24, 5);
            if (tick % 2 == 0) {
                buf_draw_rect_outline(buffer, 10, 14, 6, 6);
                buf_draw_rect_outline(buffer, 110, 28, 6, 6);
                buf_fill_rect(buffer, 60, 10, 4, 4);
            } else {
                buf_draw_rect_outline(buffer, 12, 30, 5, 5);
                buf_draw_rect_outline(buffer, 108, 12, 6, 6);
                buf_fill_rect(buffer, 64, 16, 4, 4);
            }
            break;
        case EYE_SAD:
            buf_fill_rect(buffer, 28, 24, 24, 18);
            buf_fill_rect(buffer, 28, 24, 10, 6, false);
            buf_fill_rect(buffer, 76, 24, 24, 18);
            buf_fill_rect(buffer, 90, 24, 10, 6, false);
            buf_fill_rect(buffer, 30, 44 + (tick % 3) * 4, 4, 6);
            break;
        case EYE_PLAY: {
            int dy = (tick % 2 == 0) ? -4 : 4;
            buf_fill_rect(buffer, 26, 18 + dy, 26, 22);
            buf_fill_rect(buffer, 34, 34 + dy, 10, 6, false);
            buf_fill_rect(buffer, 76, 18 + dy, 26, 22);
            buf_fill_rect(buffer, 84, 34 + dy, 10, 6, false);
            if (tick % 2 == 0) {
                buf_fill_rect(buffer, 10, 10, 4, 4);
                buf_fill_rect(buffer, 114, 10, 4, 4);
            }
            break;
        }
    }

    // Ikon peringatan berkedip di pojok kanan atas jika Olie butuh dirawat
    if (alert_type != 0 && (tick % 4 < 2) && state != EYE_LISTENING && state != EYE_SPEAKING) {
        if (alert_type == 1)      buf_draw_icon8(buffer, 116, 2, ICON_FOOD);
        else if (alert_type == 2) buf_draw_icon8(buffer, 116, 2, ICON_DROP);
        else if (alert_type == 3) buf_draw_icon8(buffer, 116, 2, ICON_BOLT);
        else if (alert_type == 4) buf_draw_icon8(buffer, 116, 2, ICON_HEART);
    }

    flush_buffer(buffer);
}

static void pet_eyes_task(void *arg) {
    ssd1306_init();
    int tick = 0;
    while (1) {
        int h = 80, s = 80, e = 90, b = 90, alert = 0;
        bool show_hud = false;
        get_pet_stats(&h, &s, &e, &b, &show_hud, &alert);

        if (show_hud) {
            draw_status_hud(h, s, e, b);
        } else {
            EyeExpression state = (EyeExpression)get_robot_eye_state();
            draw_eyes(state, tick, alert);
        }
        tick++;
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}

extern "C" void start_pet_eyes(void) {
    xTaskCreate(pet_eyes_task, "pet_eyes_task", 4096, NULL, 4, NULL);
}
