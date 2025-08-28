#pragma once

#include "esp_adc/adc_oneshot.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <functional>

class ADCSoundDetector {
public:
    struct Config {
        adc_channel_t channel;           // 只需指定通道
        uint32_t sample_count = 100;
        uint32_t sample_interval_ms = 50;
    };
    ADCSoundDetector(adc_oneshot_unit_handle_t adc_handle, const Config &config);
    ~ADCSoundDetector();

    esp_err_t start();
    void stop();

private:
    void sampling_loop();
    static void task_runner(void *param);
    Config config_;
    TaskHandle_t task_handle_ = nullptr;
    adc_oneshot_unit_handle_t adc_handle_;
    bool running_ = false;
};
