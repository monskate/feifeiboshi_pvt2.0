#ifndef ADC_BATTERY_H
#define ADC_BATTERY_H

#include <functional>
#include <driver/gpio.h>
#include <adc_battery_estimation.h>
#include <esp_timer.h>

class AdcBatteryMonitor {
public:
    AdcBatteryMonitor(adc_oneshot_unit_handle_t shared_adc_handle, adc_cali_handle_t cali_handle,float upper_resistor, float lower_resistor,gpio_num_t charging_pin = GPIO_NUM_NC);
    ~AdcBatteryMonitor();

    bool IsCharging();
    bool IsDischarging();
    uint8_t GetBatteryLevel();

    void OnChargingStatusChanged(std::function<void(bool)> callback);
    void OnShutBatteryStatusChanged(std::function<void(bool)> callback);
    void OnLowBatteryStatusChanged(std::function<void(bool)> callback);
private:
    gpio_num_t charging_pin_;
    adc_battery_estimation_handle_t adc_battery_estimation_handle_ = nullptr;
    esp_timer_handle_t timer_handle_ = nullptr;
    bool is_charging_ = false;
    uint32_t battery_level_ = 100;
    bool is_low_battery_ = false;
    std::function<void(bool)> on_charging_status_changed_;
    std::function<void(bool)> on_shut_battery_status_changed_;
    std::function<void(bool)> on_low_battery_status_changed_;
    void CheckBatteryStatus();
};

#endif // ADC_BATTERY_MONITOR_H