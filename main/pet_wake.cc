#include "esp_log.h"
#include "esp_mn_iface.h"
#include "esp_mn_models.h"
#include "esp_mn_speech_commands.h"
#include "model_path.h"

static const char *TAG = "PET_WAKE";

// ID perintah suara kustom
#define CMD_ID_OLIE     1
#define CMD_ID_OLIE_AI  2

extern "C" void on_robot_name_called(bool is_ai_command);

static const esp_mn_iface_t *multinet = NULL;
static model_iface_data_t *model_data = NULL;

extern "C" void pet_wake_init(void) {
    // Memuat model MultiNet bahasa Inggris dari partisi model ESP-SR
    char *mn_name = esp_srmodel_filter(NULL, ESP_MN_PREFIX, ESP_MN_ENGLISH);
    if (mn_name == NULL) {
        ESP_LOGW(TAG, "Model MultiNet tidak ditemukan di partisi.");
        return;
    }
    multinet = esp_mn_handle_from_name(mn_name);
    model_data = multinet->create(mn_name, 5760);

    // Daftarkan frasa fonetik untuk "Olie" dan "Olie AI"
    esp_mn_commands_clear();
    esp_mn_commands_add(CMD_ID_OLIE, "OH LEE");
    esp_mn_commands_add(CMD_ID_OLIE_AI, "OH LEE A I");
    esp_mn_commands_update();

    ESP_LOGI(TAG, "MultiNet siap: 'Olie' (Hadir) & 'Olie AI' (Mode AI)");
}

// Fungsi ini dipanggil dari audio loop Xiaozhi setiap ada frame suara mic INMP441
extern "C" bool pet_wake_process_audio(int16_t *pcm_data) {
    if (multinet == NULL || model_data == NULL || pcm_data == NULL) {
        return false;
    }

    esp_mn_state_t mn_state = multinet->detect(model_data, pcm_data);
    if (mn_state == ESP_MN_STATE_DETECTED) {
        esp_mn_results_t *res = multinet->get_results(model_data);
        if (res != NULL && res->num > 0) {
            int cmd_id = res->command_id[0];
            multinet->clean(model_data);

            if (cmd_id == CMD_ID_OLIE) {
                ESP_LOGI(TAG, "Terdeteksi: 'Olie'");
                on_robot_name_called(false);
                return false; // Tetap di Mode Default (jangan aktifkan AI)
            } else if (cmd_id == CMD_ID_OLIE_AI) {
                ESP_LOGI(TAG, "Terdeteksi: 'Olie AI'");
                on_robot_name_called(true);
                return true;  // Sinyal untuk mulai sesi percakapan Xiaozhi AI
            }
        }
    }
    return false;
}
