#include <esp_log.h>
#include <esp_err.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <driver/gpio.h>
#include <esp_event.h>
#include "esp_efuse.h"
#include "esp_efuse_table.h"
#include "application.h"
#include "system_info.h"
#include "ssid_manager.h"
#include "settings.h"
#define TAG "main"

extern "C" void app_main(void)
{
    // Initialize the default event loop
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    // Initialize NVS flash for WiFi configuration
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "Erasing NVS flash to fix corruption");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    SsidManager::GetInstance().AddSsid("xf12345678", "12345678");

    Settings settings("network", true);
    Settings mode("test",true);
    if(settings.GetInt("flag")==0)
    {
        settings.SetInt("type", 1);
    }
    else{
        settings.SetInt("flag", 0);
    }
    if(mode.GetInt("mode")==0){
        settings.SetInt("type", 0);
        Application::GetInstance().Start_TEST0();

    }else if (mode.GetInt("mode")==1){
        settings.SetInt("type", 0);
        Application::GetInstance().Start_TEST1();
    }
    else if (mode.GetInt("mode")==2)
    {
        settings.SetInt("type", 0);
        Application::GetInstance().Start_TEST2();
    }
    else if (mode.GetInt("mode")==3)
    {
        settings.SetInt("type", 0);
        Application::GetInstance().Start_TEST3();
    }
    else if (mode.GetInt("mode")==4)
    {
        Application::GetInstance().Start();
    } 
}