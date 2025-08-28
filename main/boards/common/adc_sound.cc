#include "adc_sound.h"
#include "esp_log.h"
#include "button_adc.h"
#include <math.h>  
static const char *TAG = "ADCSoundDetector";
uint16_t adc_volume = 0;
uint16_t claps_num = 0;
bool claps_flag = false;
ADCSoundDetector::ADCSoundDetector(adc_oneshot_unit_handle_t adc_handle, const Config &config)
    : config_(config), adc_handle_(adc_handle)
{}

ADCSoundDetector::~ADCSoundDetector() {
    stop();
}

esp_err_t ADCSoundDetector::start() {
    if (running_) return ESP_OK;

    running_ = true;
    xTaskCreate(task_runner, "adc_sound_task", 4096, this, 5, &task_handle_);
    return ESP_OK;
}

void ADCSoundDetector::stop() {
    if (task_handle_) {
        running_ = false;
        vTaskDelete(task_handle_);
        task_handle_ = nullptr;
    }
}

void ADCSoundDetector::task_runner(void *param) {
    auto *self = static_cast<ADCSoundDetector *>(param);
    self->sampling_loop();
    vTaskDelete(nullptr);
}

void ADCSoundDetector::sampling_loop() {
    int raw = 0;
    const float max_rms = 800.0f;   
    static float smoothed_volume = 0.0f;  // 滤波后的音量值
    const float alpha = 0.8f; 
    static int last_volume = 0;
    static uint32_t last_clap_time = 0;
    static uint32_t clap_count = 0;
    static uint32_t clap_reset_timeout_ms = 1000;  // 超过这个时间自动重置拍手计数
    static uint32_t clap_min_interval_ms = 200;    // 两次拍手之间最小时间间隔
    const int clap_threshold = 30;
    while (running_) {
        uint64_t sum_squares = 0;
        uint32_t valid_samples = 0;


        for (uint32_t i = 0; i < config_.sample_count; ++i) {
            if (safe_adc_read(adc_handle_, config_.channel, &raw) == ESP_OK) {
                int centered = raw - 2280; 
                sum_squares += (int64_t)centered * centered;
                ++valid_samples;
            }
        }
        
        if (valid_samples > 0) {
            float rms = sqrt((float)sum_squares / valid_samples);
            int volume = (int)roundf((rms / max_rms) * 100);
            if (volume > 100) volume = 100;
            if (volume < 0) volume = 0;
            smoothed_volume = alpha * volume + (1.0f - alpha) * smoothed_volume;
            adc_volume = (int)(smoothed_volume + 0.5f); // 四舍五入
            if(claps_flag){
                uint32_t now = xTaskGetTickCount() * portTICK_PERIOD_MS;

                if (volume > clap_threshold && last_volume <= clap_threshold) {
                    if (now - last_clap_time > clap_min_interval_ms) {
                        last_clap_time = now;
                        clap_count++;
                        claps_num = 0;
                    }
                }

                // 如果超过一段时间没有拍手，重置计数
                if (now - last_clap_time > clap_reset_timeout_ms && clap_count > 0) {
                    claps_num = clap_count;
                    clap_count = 0;
                }

                last_volume = volume;
            }
        }

        vTaskDelay(pdMS_TO_TICKS(config_.sample_interval_ms));
    }
}

