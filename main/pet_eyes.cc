#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/i2c.h"
#include "esp_log.h"
#include <string.h>
#include <stdlib.h>

#define I2C_MASTER_NUM       I2C_NUM_0
#define I2C_MASTER_SDA_IO    41
#define I2C_MASTER_SCL_IO    42
#define I2C_MASTER_FREQ_HZ   400000
#define SSD1306_ADDR         0x3C

#define OLED_WIDTH           128
#define OLED_HEIGHT          64
#define OLED_PAGES           (OLED_HEIGHT / 8)

static const char *TAG = "PET_EYES";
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

static uint8_t oled_buf[OLED_WIDTH * OLED_PAGES];

static void ssd1306_cmd(uint8_t cmd) {
    uint8_t data[2] = {0x00, cmd};
    i2c_master_write_to_device(I2C_MASTER_NUM, SSD1306_ADDR, data, 2, pdMS_TO_TICKS(50));
}

static void ssd1306_init(void) {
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
    for (size_t i = 0; i < sizeof(init_cmds); i++) ssd1306_cmd(init_cmds[i]);
}

static void oled_clear(void) { memset(oled_buf, 0, sizeof(oled_buf)); }

static void oled_set_pixel(int x, int y, bool on) {
    if (x < 0 || x >= OLED_WIDTH || y < 0 || y >= OLED_HEIGHT) return;
    int idx = x + (y / 8) * OLED_WIDTH;
    if (on) oled_buf[idx] |= (1 << (y % 8));
    else oled_buf[idx] &= ~(1 << (y % 8));
}

static void oled_fill_rect(int x, int y, int w, int h, bool on) {
    for (int i = x; i < x + w; i++)
        for (int j = y; j < y + h; j++)
            oled_set_pixel(i, j, on);
}

static void oled_fill_round_rect(int x, int y, int w, int h, int r, bool on) {
    oled_fill_rect(x + r, y, w - 2 * r, h, on);
    oled_fill_rect(x, y + r, w, h - 2 * r, on);
    for (int dx = -r; dx <= r; dx++)
        for (int dy = -r; dy <= r; dy++)
            if (dx * dx + dy * dy <= r * r) {
                oled_set_pixel(x + r + dx, y + r + dy, on);
                oled_set_pixel(x + w - r - 1 + dx, y + r + dy, on);
                oled_set_pixel(x + r + dx, y + h - r - 1 + dy, on);
                oled_set_pixel(x + w - r - 1 + dx, y + h - r - 1 + dy, on);
            }
}

static void oled_update(void) {
    ssd1306_cmd(0x21); ssd1306_cmd(0); ssd1306_cmd(127);
    ssd1306_cmd(0x22); ssd1306_cmd(0); ssd1306_cmd(7);
    uint8_t chunk[17];
    chunk[0] = 0x40;
    for (int i = 0; i < (int)sizeof(oled_buf); i += 16) {
        memcpy(&chunk[1], &oled_buf[i], 16);
        i2c_master_write_to_device(I2C_MASTER_NUM, SSD1306_ADDR, chunk, 17, pdMS_TO_TICKS(50));
    }
}

static void draw_eyes(int expr, int anim_frame) {
    oled_clear();
    int lx = 24, rx = 74, y = 16, w = 30, h = 32, r = 8;

    switch (expr) {
        case EYE_BLINK:
            oled_fill_round_rect(lx, y + 14, w, 4, 2, true);
            oled_fill_round_rect(rx, y + 14, w, 4, 2, true);
            break;
        case EYE_HAPPY:
            oled_fill_round_rect(lx, y + 2, w, 24, 10, true);
            oled_fill_round_rect(rx, y + 2, w, 24, 10, true);
            oled_fill_round_rect(lx, y + 12, w, 20, 8, false);
            oled_fill_round_rect(rx, y + 12, w, 20, 8, false);
            break;
        case EYE_ANGRY:
            oled_fill_round_rect(lx, y + 4, w, 26, 6, true);
            oled_fill_round_rect(rx, y + 4, w, 26, 6, true);
            for (int i = 0; i < w; i++) {
                oled_fill_rect(lx + i, y, 1, (i / 3) + 6, false);
                oled_fill_rect(rx + i, y, 1, ((w - i) / 3) + 6, false);
            }
            break;
        case EYE_SLEEPY:
            oled_fill_round_rect(lx, y + 18, w, 10, 4, true);
            oled_fill_round_rect(rx, y + 18, w, 10, 4, true);
            break;
        case EYE_SURPRISED:
            oled_fill_round_rect(lx - 2, y - 4, w + 4, h + 8, 12, true);
            oled_fill_round_rect(rx - 2, y - 4, w + 4, h + 8, 12, true);
            oled_fill_round_rect(lx + 10, y + 10, 10, 10, 4, false);
            oled_fill_round_rect(rx + 10, y + 10, 10, 10, 4, false);
            break;
        case EYE_LOOK_LEFT:
            oled_fill_round_rect(lx - 10, y + 2, w - 2, h - 4, r, true);
            oled_fill_round_rect(rx - 10, y + 2, w - 2, h - 4, r, true);
            break;
        case EYE_LOOK_RIGHT:
            oled_fill_round_rect(lx + 10, y + 2, w - 2, h - 4, r, true);
            oled_fill_round_rect(rx + 10, y + 2, w - 2, h - 4, r, true);
            break;
        case EYE_LISTENING:
            oled_fill_round_rect(lx, y - 2, w, h + 4, 10, true);
            oled_fill_round_rect(rx, y - 2, w, h + 4, 10, true);
            oled_fill_round_rect(60, 56, 8, 4, 2, true);
            break;
        case EYE_SPEAKING: {
            int bounce = (anim_frame % 2 == 0) ? 0 : 4;
            oled_fill_round_rect(lx, y + bounce, w, h - bounce * 2, r, true);
            oled_fill_round_rect(rx, y + bounce, w, h - bounce * 2, r, true);
            break;
        }
        default:
            oled_fill_round_rect(lx, y, w, h, r, true);
            oled_fill_round_rect(rx, y, w, h, r, true);
            break;
    }
    oled_update();
}

static void pet_eyes_task(void *pvParameters) {
    ssd1306_init();
    ESP_LOGI(TAG, "OLED SSD1306 Eyes siap!");
    int frame = 0;
    while (1) {
        draw_eyes(get_robot_eye_state(), frame++);
        vTaskDelay(pdMS_TO_TICKS(120));
    }
}

extern "C" void start_pet_eyes(void) {
    xTaskCreate(pet_eyes_task, "pet_eyes", 4096, NULL, 4, NULL);
}
