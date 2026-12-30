#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"

#define TOUCH_PIN              GPIO_NUM_14
#define SERVO_HAND_PIN         GPIO_NUM_17
#define SERVO_BASE_PIN         GPIO_NUM_18
#define VIBRATE_PIN            GPIO_NUM_21
#define XIAOZHI_TIMEOUT_MS     (10 * 60 * 1000)

// Interval perubahan status pet (dalam milidetik) - bebas diatur sesuai selera
#define HUNGER_DECAY_MS        (90 * 1000)
#define HAPPY_DECAY_MS         (120 * 1000)
#define CLEAN_DECAY_MS         (180 * 1000)
#define ENERGY_DECAY_MS        (150 * 1000)
#define ENERGY_REGEN_MS        (30 * 1000)
#define NVS_SAVE_INTERVAL_MS   (5 * 60 * 1000)

static const char *TAG = "PET_XIAOZHI";

extern "C" void sfx_tap(int count);
extern "C" void sfx_enter_ai(void);
extern "C" void sfx_exit_ai(void);
extern "C" void sfx_purr(void);
extern "C" void sfx_angry(void);
extern "C" void sfx_startle(void);
extern "C" void sfx_curious(void);
extern "C" void sfx_eat(void);
extern "C" void sfx_hungry(void);
extern "C" void sfx_clean(void);
extern "C" void sfx_play(void);
extern "C" void sfx_refuse(void);

enum RobotMode {
    MODE_IDLE_PET,
    MODE_XIAOZHI_AI
};

// Urutan HARUS sama persis dengan pet_eyes.cc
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

static volatile RobotMode current_mode = MODE_IDLE_PET;
static volatile EyeExpression current_eye = EYE_NORMAL;
static volatile bool is_ai_speaking = false;
static volatile int64_t last_xiaozhi_activity_time = 0;

// Statistik hidup Olie (0 - 100)
static volatile int pet_hunger = 80;
static volatile int pet_happiness = 80;
static volatile int pet_energy = 90;
static volatile int pet_clean = 90;
static volatile int current_alert = 0; // 0=ok, 1=lapar, 2=kotor, 3=capek, 4=sedih
static volatile int64_t show_status_hud_until = 0;

static int clamp_stat(int val) {
    if (val < 0) return 0;
    if (val > 100) return 100;
    return val;
}

static void save_pet_stats_nvs(void) {
    nvs_handle_t h;
    if (nvs_open("olie_pet", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "hunger", (int32_t)pet_hunger);
        nvs_set_i32(h, "happy", (int32_t)pet_happiness);
        nvs_set_i32(h, "energy", (int32_t)pet_energy);
        nvs_set_i32(h, "clean", (int32_t)pet_clean);
        nvs_commit(h);
        nvs_close(h);
    }
}

static void load_pet_stats_nvs(void) {
    nvs_handle_t h;
    if (nvs_open("olie_pet", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (nvs_get_i32(h, "hunger", &v) == ESP_OK) pet_hunger = clamp_stat((int)v);
        if (nvs_get_i32(h, "happy", &v) == ESP_OK)  pet_happiness = clamp_stat((int)v);
        if (nvs_get_i32(h, "energy", &v) == ESP_OK) pet_energy = clamp_stat((int)v);
        if (nvs_get_i32(h, "clean", &v) == ESP_OK)  pet_clean = clamp_stat((int)v);
        nvs_close(h);
        ESP_LOGI(TAG, "Stats dimuat: H=%d S=%d E=%d B=%d",
                 (int)pet_hunger, (int)pet_happiness, (int)pet_energy, (int)pet_clean);
    }
}

static void update_alert_state(void) {
    if (pet_hunger < 30)         current_alert = 1; // Lapar
    else if (pet_clean < 30)     current_alert = 2; // Kotor
    else if (pet_energy < 20)    current_alert = 3; // Capek/Ngantuk
    else if (pet_happiness < 30) current_alert = 4; // Sedih
    else                         current_alert = 0; // Sehat & senang
}

static EyeExpression get_resting_eye(void) {
    if (current_alert == 1) return EYE_HUNGRY;
    if (current_alert == 4) return EYE_SAD;
    return EYE_NORMAL;
}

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

extern "C" void get_pet_stats(int *hunger, int *happiness, int *energy, int *clean,
                              bool *show_hud, int *alert_type) {
    int64_t now = esp_timer_get_time() / 1000;
    if (hunger)     *hunger = (int)pet_hunger;
    if (happiness)  *happiness = (int)pet_happiness;
    if (energy)     *energy = (int)pet_energy;
    if (clean)      *clean = (int)pet_clean;
    if (alert_type) *alert_type = (int)current_alert;
    if (show_hud)   *show_hud = (current_mode == MODE_IDLE_PET && now < show_status_hud_until);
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
    current_eye = get_resting_eye();
}

extern "C" void on_robot_name_called(bool is_ai_command) {
    int64_t now = esp_timer_get_time() / 1000;
    if (!is_ai_command) {
        if (current_mode == MODE_IDLE_PET) {
            ESP_LOGI(TAG, "Dipanggil 'Olie' -> Angkat tangan HADIR!");
            pet_happiness = clamp_stat(pet_happiness + 5);
            update_alert_state();
            action_raise_hand_hadir();
        } else {
            last_xiaozhi_activity_time = now;
        }
    } else {
        if (current_mode == MODE_IDLE_PET) {
            current_mode = MODE_XIAOZHI_AI;
            current_eye = EYE_LISTENING;
            show_status_hud_until = 0;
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
    update_alert_state();
    current_eye = get_resting_eye();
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
    move_servo_smooth(LEDC_CHANNEL_1, 90, 76, 15);
    move_servo_smooth(LEDC_CHANNEL_1, 76, 104, 15);
    move_servo_smooth(LEDC_CHANNEL_1, 104, 90, 15);
    move_servo_smooth(LEDC_CHANNEL_0, 50, 90, 15);
    current_eye = get_resting_eye();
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
    current_eye = get_resting_eye();
}

static void action_startle(void) {
    current_eye = EYE_SURPRISED;
    sfx_startle();
    set_servo_angle(LEDC_CHANNEL_0, 55);
    pulse_vibrate(80, 0, 1);
    vTaskDelay(pdMS_TO_TICKS(350));
    move_servo_smooth(LEDC_CHANNEL_0, 55, 90, 15);
    current_eye = get_resting_eye();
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
    current_eye = get_resting_eye();
}

static void action_hungry_beg(void) {
    current_eye = EYE_HUNGRY;
    sfx_hungry();
    move_servo_smooth(LEDC_CHANNEL_0, 90, 52, 16);
    pulse_vibrate(70, 0, 1);
    vTaskDelay(pdMS_TO_TICKS(400));
    move_servo_smooth(LEDC_CHANNEL_0, 52, 90, 16);
}

static void action_feed(void) {
    if (pet_hunger >= 95) {
        ESP_LOGI(TAG, "Olie sudah kenyang! Menolak makan.");
        current_eye = EYE_SURPRISED;
        sfx_refuse();
        move_servo_smooth(LEDC_CHANNEL_1, 90, 70, 12);
        move_servo_smooth(LEDC_CHANNEL_1, 70, 110, 12);
        move_servo_smooth(LEDC_CHANNEL_1, 110, 90, 12);
        current_eye = get_resting_eye();
        show_status_hud_until = (esp_timer_get_time() / 1000) + 3000;
        return;
    }

    ESP_LOGI(TAG, "Kasih makan Olie -> Nyam nyam!");
    current_eye = EYE_EATING;
    sfx_eat();
    for (int i = 0; i < 3; i++) {
        move_servo_smooth(LEDC_CHANNEL_0, 90, 46, 10);
        set_servo_angle(LEDC_CHANNEL_1, (i % 2 == 0) ? 84 : 96);
        pulse_vibrate(55, 45, 1);
        move_servo_smooth(LEDC_CHANNEL_0, 46, 82, 12);
    }
    set_servo_angle(LEDC_CHANNEL_0, 90);
    set_servo_angle(LEDC_CHANNEL_1, 90);

    pet_hunger = clamp_stat(pet_hunger + 30);
    pet_happiness = clamp_stat(pet_happiness + 8);
    pet_clean = clamp_stat(pet_clean - 5);
    update_alert_state();
    save_pet_stats_nvs();

    current_eye = EYE_HAPPY;
    sfx_purr();
    vTaskDelay(pdMS_TO_TICKS(500));
    current_eye = get_resting_eye();
    show_status_hud_until = (esp_timer_get_time() / 1000) + 3500;
}

static void action_clean(void) {
    ESP_LOGI(TAG, "Membersihkan / memandikan Olie!");
    current_eye = EYE_CLEANING;
    sfx_clean();
    for (int i = 0; i < 4; i++) {
        set_servo_angle(LEDC_CHANNEL_0, 62);
        set_servo_angle(LEDC_CHANNEL_1, 68);
        pulse_vibrate(60, 60, 1);
        vTaskDelay(pdMS_TO_TICKS(80));
        set_servo_angle(LEDC_CHANNEL_0, 104);
        set_servo_angle(LEDC_CHANNEL_1, 112);
        pulse_vibrate(60, 60, 1);
        vTaskDelay(pdMS_TO_TICKS(80));
    }
    set_servo_angle(LEDC_CHANNEL_0, 90);
    set_servo_angle(LEDC_CHANNEL_1, 90);

    pet_clean = 100;
    pet_happiness = clamp_stat(pet_happiness + 10);
    update_alert_state();
    save_pet_stats_nvs();

    current_eye = EYE_HAPPY;
    vTaskDelay(pdMS_TO_TICKS(450));
    current_eye = get_resting_eye();
    show_status_hud_until = (esp_timer_get_time() / 1000) + 3500;
}

static void action_play(void) {
    if (pet_energy < 15) {
        ESP_LOGI(TAG, "Olie terlalu capek untuk main.");
        current_eye = EYE_SLEEPY;
        sfx_hungry();
        move_servo_smooth(LEDC_CHANNEL_0, 90, 110, 18);
        vTaskDelay(pdMS_TO_TICKS(350));
        move_servo_smooth(LEDC_CHANNEL_0, 110, 90, 18);
        show_status_hud_until = (esp_timer_get_time() / 1000) + 3000;
        return;
    }

    ESP_LOGI(TAG, "Ajak main / joget bareng Olie!");
    current_eye = EYE_PLAY;
    sfx_play();
    for (int i = 0; i < 3; i++) {
        set_servo_angle(LEDC_CHANNEL_0, 44);
        set_servo_angle(LEDC_CHANNEL_1, 66);
        pulse_vibrate(60, 0, 1);
        vTaskDelay(pdMS_TO_TICKS(180));
        set_servo_angle(LEDC_CHANNEL_0, 128);
        set_servo_angle(LEDC_CHANNEL_1, 114);
        vTaskDelay(pdMS_TO_TICKS(180));
    }
    set_servo_angle(LEDC_CHANNEL_0, 90);
    set_servo_angle(LEDC_CHANNEL_1, 90);

    pet_happiness = clamp_stat(pet_happiness + 25);
    pet_energy = clamp_stat(pet_energy - 12);
    pet_hunger = clamp_stat(pet_hunger - 6);
    pet_clean = clamp_stat(pet_clean - 5);
    update_alert_state();
    save_pet_stats_nvs();

    current_eye = EYE_HAPPY;
    vTaskDelay(pdMS_TO_TICKS(450));
    current_eye = get_resting_eye();
    show_status_hud_until = (esp_timer_get_time() / 1000) + 3500;
}

static void pet_behavior_task(void *pvParameters) {
    init_hardware_pwm();
    load_pet_stats_nvs();
    update_alert_state();

    bool was_touched = false;
    bool is_sleeping = false;
    int64_t touch_start_time = 0;
    int64_t last_tap_time = 0;
    int64_t last_interaction_time = esp_timer_get_time() / 1000;
    int64_t last_idle_action_time = last_interaction_time;
    int64_t last_blink_time = last_interaction_time;
    int64_t last_hungry_remind_time = last_interaction_time;
    int64_t last_dirty_remind_time = last_interaction_time;
    int64_t last_hunger_decay = last_interaction_time;
    int64_t last_happy_decay = last_interaction_time;
    int64_t last_clean_decay = last_interaction_time;
    int64_t last_energy_tick = last_interaction_time;
    int64_t last_nvs_save = last_interaction_time;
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

            if (hold_duration < 380) {
                // Bangunkan pelan tanpa jeda panjang agar ketuk 2x/3x/4x tetap responsif
                if (is_sleeping && current_mode == MODE_IDLE_PET) {
                    is_sleeping = false;
                    current_eye = get_resting_eye();
                }

                if (now - last_tap_time > 1300) tap_count = 1;
                else tap_count++;
                last_tap_time = now;
                sfx_tap(tap_count);

                if (tap_count >= 4) {
                    tap_count = 0;
                    if (current_mode == MODE_IDLE_PET) {
                        current_mode = MODE_XIAOZHI_AI;
                        current_eye = EYE_LISTENING;
                        show_status_hud_until = 0;
                        is_sleeping = false;
                        last_xiaozhi_activity_time = now;
                        sfx_enter_ai();
                        pulse_vibrate(100, 80, 2);
                    } else {
                        return_to_default_mode("Ketuk 4x di kepala");
                    }
                }
            } else if (hold_duration >= 1800) {
                // Tahan lama (>= 1,8 dtk): ajak main / joget
                tap_count = 0;
                if (current_mode == MODE_IDLE_PET) {
                    is_sleeping = false;
                    action_play();
                    last_interaction_time = esp_timer_get_time() / 1000;
                }
            } else {
                // Elus (0,38 - 1,8 dtk)
                tap_count = 0;
                if (current_mode == MODE_IDLE_PET) {
                    if (is_sleeping) {
                        is_sleeping = false;
                        action_wake_stretch();
                    }
                    pet_angry_count++;
                    if (pet_angry_count < 4) {
                        pet_happiness = clamp_stat(pet_happiness + 12);
                        update_alert_state();
                        action_happy_wiggle();
                        pulse_vibrate(120, 80, 2);
                        save_pet_stats_nvs();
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
                        pet_happiness = clamp_stat(pet_happiness - 10);
                        update_alert_state();
                        save_pet_stats_nvs();
                        current_eye = get_resting_eye();
                    }
                    last_interaction_time = esp_timer_get_time() / 1000;
                }
            }
        }
        was_touched = is_touched;

        // Eksekusi ketuk 1x / 2x / 3x setelah jendela 1,3 dtk selesai
        if (!is_touched && tap_count > 0 && (now - last_tap_time > 1300)) {
            int pending_taps = tap_count;
            tap_count = 0;

            if (current_mode == MODE_IDLE_PET) {
                if (pending_taps == 1) {
                    ESP_LOGI(TAG, "Cek status: H=%d S=%d E=%d B=%d",
                             (int)pet_hunger, (int)pet_happiness, (int)pet_energy, (int)pet_clean);
                    show_status_hud_until = now + 4000;
                    if (current_alert == 1) sfx_hungry();
                } else if (pending_taps == 2) {
                    action_feed();
                } else if (pending_taps == 3) {
                    action_clean();
                }
                last_interaction_time = esp_timer_get_time() / 1000;
            }
        }

        if (now - last_interaction_time > 8000 && pet_angry_count > 0) pet_angry_count = 0;

        if (current_mode == MODE_IDLE_PET) {
            // Sistem penurunan / pemulihan statistik pet
            if (now - last_hunger_decay >= HUNGER_DECAY_MS) {
                last_hunger_decay = now;
                pet_hunger = clamp_stat(pet_hunger - 1);
            }
            if (now - last_happy_decay >= HAPPY_DECAY_MS) {
                last_happy_decay = now;
                pet_happiness = clamp_stat(pet_happiness - 1);
            }
            if (now - last_clean_decay >= CLEAN_DECAY_MS) {
                last_clean_decay = now;
                pet_clean = clamp_stat(pet_clean - 1);
            }
            if (is_sleeping) {
                if (now - last_energy_tick >= ENERGY_REGEN_MS) {
                    last_energy_tick = now;
                    pet_energy = clamp_stat(pet_energy + 2);
                }
            } else {
                if (now - last_energy_tick >= ENERGY_DECAY_MS) {
                    last_energy_tick = now;
                    pet_energy = clamp_stat(pet_energy - 1);
                }
            }
            update_alert_state();

            if (now - last_nvs_save >= NVS_SAVE_INTERVAL_MS) {
                last_nvs_save = now;
                save_pet_stats_nvs();
            }

            // Jika sedang menampilkan HUD status, tahan aksi acak
            if (now < show_status_hud_until) {
                vTaskDelay(pdMS_TO_TICKS(40));
                continue;
            }

            int64_t sleep_timeout = (pet_energy < 20) ? 8000 : 20000;
            if (now - last_interaction_time > sleep_timeout) {
                is_sleeping = true;
                current_eye = EYE_SLEEPY;
            } else {
                is_sleeping = false;
                EyeExpression rest_eye = get_resting_eye();

                if (now - last_blink_time > 3500 &&
                    (current_eye == EYE_NORMAL || current_eye == EYE_HUNGRY || current_eye == EYE_SAD)) {
                    current_eye = EYE_BLINK;
                    vTaskDelay(pdMS_TO_TICKS(140));
                    current_eye = rest_eye;
                    last_blink_time = now;
                }

                // Pengingat otomatis jika lapar atau kotor
                if (current_alert == 1 && (now - last_hungry_remind_time > 14000)) {
                    last_hungry_remind_time = now;
                    action_hungry_beg();
                } else if (current_alert == 2 && (now - last_dirty_remind_time > 15000)) {
                    last_dirty_remind_time = now;
                    move_servo_smooth(LEDC_CHANNEL_1, 90, 74, 12);
                    move_servo_smooth(LEDC_CHANNEL_1, 74, 106, 12);
                    move_servo_smooth(LEDC_CHANNEL_1, 106, 90, 12);
                    pulse_vibrate(60, 0, 1);
                } else if (now - last_idle_action_time > 7000 && current_alert == 0) {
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
                if (talk_step == 0)      { set_servo_angle(LEDC_CHANNEL_0, 65);  set_servo_angle(LEDC_CHANNEL_1, 78); }
                else if (talk_step == 1) { set_servo_angle(LEDC_CHANNEL_0, 110); set_servo_angle(LEDC_CHANNEL_1, 102); }
                else if (talk_step == 2) { set_servo_angle(LEDC_CHANNEL_0, 75);  set_servo_angle(LEDC_CHANNEL_1, 85); }
                else                     { set_servo_angle(LEDC_CHANNEL_0, 100); set_servo_angle(LEDC_CHANNEL_1, 95); }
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
    xTaskCreate(pet_behavior_task, "pet_task", 6144, NULL, 5, NULL);
}
