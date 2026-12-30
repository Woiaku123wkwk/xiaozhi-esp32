#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_random.h"

#define TOUCH_PIN              GPIO_NUM_14
#define SERVO_HAND_PIN         GPIO_NUM_17
#define SERVO_BASE_PIN         GPIO_NUM_18
#define VIBRATE_PIN            GPIO_NUM_21
#define XIAOZHI_TIMEOUT_MS     (10 * 60 * 1000)

static const char *TAG = "PET_XIAOZHI";

extern "C" void sfx_tap(int count);
extern "C" void sfx_enter_ai(void);
extern "C" void sfx_exit_ai(void);
extern "C" void sfx_purr(void);
extern "C" void sfx_angry(void);
extern "C" void sfx_startle(void);
extern "C" void sfx_curious(void);

enum RobotMode {
    MODE_IDLE_PET,
    MODE_XIAOZHI_AI
};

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

static volatile RobotMode current_mode = MODE_IDLE_PET;
static volatile EyeExpression current_eye = EYE_NORMAL;
static volatile bool is_ai_speaking = false;
static volatile int64_t last_xiaozhi_activity_time = 0;

static uint32_t angle_to_duty(int angle) {
    if (angle < 0) angle = 0;
    if (angle > 180) angle = 180;
    return 205 + (angle * (1024 - 205) / 180);
}

static void set_servo_angle(ledc_channel_t channel, int angle) {
    ledc_set_duty(LEDC_LOW_SPEED_MODE, channel, angle_to_duty(angle));
    ledc_update_duty(LEDC_LOW_SPEED_MODE, channel);
}

static void move_servo_smooth(ledc_channel_t channel, int from_angle, int to_angle, int step_delay_ms) {
    int step = (to_angle > from_angle) ? 2 : -2;
    for (int a = from_angle; (step > 0) ? (a <= to_angle) : (a >= to_angle); a += step) {
        set_servo_angle(channel, a);
        vTaskDelay(pdMS_TO_TICKS(step_delay_ms));
    }
}

static void pulse_vibrate(int ms_on, int ms_off, int repeat) {
    for (int i = 0; i < repeat; i++) {
        gpio_set_level(VIBRATE_PIN, 1);
        vTaskDelay(pdMS_TO_TICKS(ms_on));
        gpio_set_level(VIBRATE_PIN, 0);
        if (ms_off > 0) vTaskDelay(pdMS_TO_TICKS(ms_off));
    }
}

extern "C" int get_robot_eye_state(void) {
    return (int)current_eye;
}

extern "C" void set_robot_ai_speaking(bool speaking) {
    is_ai_speaking = speaking;
    last_xiaozhi_activity_time = esp_timer_get_time() / 1000;
    if (current_mode == MODE_XIAOZHI_AI) {
        current_eye = speaking ? EYE_SPEAKING : EYE_LISTENING;
    }
}

extern "C" bool is_xiaozhi_mode_active(void) {
    return (current_mode == MODE_XIAOZHI_AI);
}

static void action_raise_hand_hadir(void) {
    current_eye = EYE_HAPPY;
    sfx_curious();
    move_servo_smooth(LEDC_CHANNEL_0, 90, 30, 12);
    pulse_vibrate(90, 0, 1);
    vTaskDelay(pdMS_TO_TICKS(700));
    move_servo_smooth(LEDC_CHANNEL_0, 30, 90, 15);
    current_eye = EYE_NORMAL;
}

extern "C" void on_robot_name_called(bool is_ai_command) {
    int64_t now = esp_timer_get_time() / 1000;
    if (!is_ai_command) {
        if (current_mode == MODE_IDLE_PET) {
            ESP_LOGI(TAG, "Dipanggil 'Olie' -> Angkat tangan HADIR!");
            action_raise_hand_hadir();
        } else {
            last_xiaozhi_activity_time = now;
        }
    } else {
        if (current_mode == MODE_IDLE_PET) {
            current_mode = MODE_XIAOZHI_AI;
            current_eye = EYE_LISTENING;
            last_xiaozhi_activity_time = now;
            ESP_LOGI(TAG, "Dipanggil 'Olie AI' -> Masuk Mode Xiaozhi!");
            sfx_enter_ai();
            pulse_vibrate(100, 80, 2);
        } else {
            current_eye = EYE_LISTENING;
            last_xiaozhi_activity_time = now;
        }
    }
}

static void init_hardware_pwm(void) {
    gpio_set_direction(TOUCH_PIN, GPIO_MODE_INPUT);
    gpio_set_direction(VIBRATE_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(VIBRATE_PIN, 0);

    ledc_timer_config_t ledc_timer = {
        .speed_mode       = LEDC_LOW_SPEED_MODE,
        .duty_resolution  = LEDC_TIMER_13_BIT,
        .timer_num        = LEDC_TIMER_0,
        .freq_hz          = 50,
        .clk_cfg          = LEDC_AUTO_CLK
    };
    ledc_timer_config(&ledc_timer);

    ledc_channel_config_t servo_hand_cfg = {
        .gpio_num       = SERVO_HAND_PIN,
        .speed_mode     = LEDC_LOW_SPEED_MODE,
        .channel        = LEDC_CHANNEL_0,
        .timer_sel      = LEDC_TIMER_0,
        .duty           = angle_to_duty(90),
        .hpoint         = 0
    };
    ledc_channel_config(&servo_hand_cfg);

    ledc_channel_config_t servo_base_cfg = {
        .gpio_num       = SERVO_BASE_PIN,
        .speed_mode     = LEDC_LOW_SPEED_MODE,
        .channel        = LEDC_CHANNEL_1,
        .timer_sel      = LEDC_TIMER_0,
        .duty           = angle_to_duty(90),
        .hpoint         = 0
    };
    ledc_channel_config(&servo_base_cfg);
}

static void return_to_default_mode(const char *reason) {
    current_mode = MODE_IDLE_PET;
    current_eye = EYE_NORMAL;
    is_ai_speaking = false;
    set_servo_angle(LEDC_CHANNEL_0, 90);
    set_servo_angle(LEDC_CHANNEL_1, 90);
    ESP_LOGI(TAG, ">>> KEMBALI KE MODE DEFAULT (%s) <<<", reason);
    sfx_exit_ai();
    pulse_vibrate(250, 0, 1);
}

static void action_wake_stretch(void) {
    current_eye = EYE_HAPPY;
    move_servo_smooth(LEDC_CHANNEL_0, 90, 50, 15);
    move_servo_smooth(LEDC_CHANNEL_1, 90, 75, 15);
    move_servo_smooth(LEDC_CHANNEL_1, 75, 105, 15);
    move_servo_smooth(LEDC_CHANNEL_1, 105, 90, 15);
    move_servo_smooth(LEDC_CHANNEL_0, 50, 90, 15);
    current_eye = EYE_NORMAL;
}

static void action_look_around(void) {
    current_eye = EYE_LOOK_LEFT;
    sfx_curious();
    move_servo_smooth(LEDC_CHANNEL_1, 90, 68, 20);
    vTaskDelay(pdMS_TO_TICKS(450));
    current_eye = EYE_LOOK_RIGHT;
    move_servo_smooth(LEDC_CHANNEL_1, 68, 112, 20);
    vTaskDelay(pdMS_TO_TICKS(450));
    move_servo_smooth(LEDC_CHANNEL_1, 112, 90, 20);
    current_eye = EYE_NORMAL;
}

static void action_startle(void) {
    current_eye = EYE_SURPRISED;
    sfx_startle();
    set_servo_angle(LEDC_CHANNEL_0, 55);
    pulse_vibrate(80, 0, 1);
    vTaskDelay(pdMS_TO_TICKS(350));
    move_servo_smooth(LEDC_CHANNEL_0, 55, 90, 15);
    current_eye = EYE_NORMAL;
}

static void action_happy_wiggle(void) {
    current_eye = EYE_HAPPY;
    sfx_purr();
    for (int i = 0; i < 2; i++) {
        set_servo_angle(LEDC_CHANNEL_0, 70);
        set_servo_angle(LEDC_CHANNEL_1, 75);
        vTaskDelay(pdMS_TO_TICKS(200));
        set_servo_angle(LEDC_CHANNEL_0, 110);
        set_servo_angle(LEDC_CHANNEL_1, 105);
        vTaskDelay(pdMS_TO_TICKS(200));
    }
    set_servo_angle(LEDC_CHANNEL_0, 90);
    set_servo_angle(LEDC_CHANNEL_1, 90);
    current_eye = EYE_NORMAL;
}

static void pet_behavior_task(void *pvParameters) {
    init_hardware_pwm();

    bool was_touched = false;
    bool is_sleeping = false;
    int64_t touch_start_time = 0;
    int64_t last_tap_time = 0;
    int64_t last_interaction_time = esp_timer_get_time() / 1000;
    int64_t last_idle_action_time = last_interaction_time;
    int64_t last_blink_time = last_interaction_time;
    last_xiaozhi_activity_time = last_interaction_time;

    int tap_count = 0;
    int pet_angry_count = 0;
    int talk_step = 0;

    action_wake_stretch();

    while (1) {
        int64_t now = esp_timer_get_time() / 1000;
        bool is_touched = (gpio_get_level(TOUCH_PIN) == 1);

        if (is_touched && !was_touched) {
            touch_start_time = now;
        } else if (!is_touched && was_touched) {
            int64_t hold_duration = now - touch_start_time;
            last_interaction_time = now;
            if (current_mode == MODE_XIAOZHI_AI) {
                last_xiaozhi_activity_time = now;
            }

            if (is_sleeping && current_mode == MODE_IDLE_PET) {
                is_sleeping = false;
                action_wake_stretch();
            }

            if (hold_duration < 380) {
                if (now - last_tap_time > 1300) tap_count = 1;
                else tap_count++;
                last_tap_time = now;
                sfx_tap(tap_count);

                if (tap_count >= 4) {
                    tap_count = 0;
                    if (current_mode == MODE_IDLE_PET) {
                        current_mode = MODE_XIAOZHI_AI;
                        current_eye = EYE_LISTENING;
                        is_sleeping = false;
                        last_xiaozhi_activity_time = now;
                        sfx_enter_ai();
                        pulse_vibrate(100, 80, 2);
                    } else {
                        return_to_default_mode("Ketuk 4x di kepala");
                    }
                }
            } else {
                if (current_mode == MODE_IDLE_PET) {
                    pet_angry_count++;
                    if (pet_angry_count < 4) {
                        action_happy_wiggle();
                        pulse_vibrate(120, 80, 2);
                    } else {
                        current_eye = EYE_ANGRY;
                        sfx_angry();
                        gpio_set_level(VIBRATE_PIN, 1);
                        for (int i = 0; i < 4; i++) {
                            set_servo_angle(LEDC_CHANNEL_0, 40);
                            set_servo_angle(LEDC_CHANNEL_1, 60);
                            vTaskDelay(pdMS_TO_TICKS(220));
                            set_servo_angle(LEDC_CHANNEL_0, 140);
                            set_servo_angle(LEDC_CHANNEL_1, 120);
                            vTaskDelay(pdMS_TO_TICKS(220));
                        }
                        set_servo_angle(LEDC_CHANNEL_0, 90);
                        set_servo_angle(LEDC_CHANNEL_1, 90);
                        gpio_set_level(VIBRATE_PIN, 0);
                        pet_angry_count = 0;
                        current_eye = EYE_NORMAL;
                    }
                }
            }
        }
        was_touched = is_touched;

        if (now - last_interaction_time > 8000 && pet_angry_count > 0) pet_angry_count = 0;
        if (tap_count > 0 && (now - last_tap_time > 1300)) tap_count = 0;

        if (current_mode == MODE_IDLE_PET) {
            if (now - last_interaction_time > 20000) {
                is_sleeping = true;
                current_eye = EYE_SLEEPY;
            } else {
                is_sleeping = false;
                if (now - last_blink_time > 3500 && current_eye == EYE_NORMAL) {
                    current_eye = EYE_BLINK;
                    vTaskDelay(pdMS_TO_TICKS(140));
                    current_eye = EYE_NORMAL;
                    last_blink_time = now;
                }
                if (now - last_idle_action_time > 7000) {
                    last_idle_action_time = now;
                    uint32_t roll = esp_random() % 3;
                    if (roll == 0) action_look_around();
                    else if (roll == 1) action_startle();
                    else action_happy_wiggle();
                }
            }
        } else if (current_mode == MODE_XIAOZHI_AI) {
            if (!is_ai_speaking && (now - last_xiaozhi_activity_time >= XIAOZHI_TIMEOUT_MS)) {
                return_to_default_mode("Timeout 10 menit");
                last_interaction_time = now;
                continue;
            }
            if (is_ai_speaking) {
                last_xiaozhi_activity_time = now;
                talk_step = (talk_step + 1) % 4;
                if (talk_step == 0) { set_servo_angle(LEDC_CHANNEL_0, 65);  set_servo_angle(LEDC_CHANNEL_1, 78); }
                else if (talk_step == 1) { set_servo_angle(LEDC_CHANNEL_0, 110); set_servo_angle(LEDC_CHANNEL_1, 102); }
                else if (talk_step == 2) { set_servo_angle(LEDC_CHANNEL_0, 75);  set_servo_angle(LEDC_CHANNEL_1, 85); }
                else { set_servo_angle(LEDC_CHANNEL_0, 100); set_servo_angle(LEDC_CHANNEL_1, 95); }
                vTaskDelay(pdMS_TO_TICKS(280));
                continue;
            } else {
                set_servo_angle(LEDC_CHANNEL_0, 90);
                set_servo_angle(LEDC_CHANNEL_1, 90);
            }
        }
        vTaskDelay(pdMS_TO_TICKS(40));
    }
}

extern "C" void start_pet_behavior(void) {
    xTaskCreate(pet_behavior_task, "pet_task", 4096, NULL, 5, NULL);
}
