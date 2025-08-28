#include "board.h"
#include "system_info.h"
#include "settings.h"
#include "display/display.h"
#include "assets/lang_config.h"
#include "ota.h"
#include <esp_log.h>
#include <esp_ota_ops.h>
#include <esp_chip_info.h>
#include <esp_random.h>

#define TAG "Board"

Board::Board() {
    Settings settings("board", true);
    uuid_ = settings.GetString("uuid");
    if (uuid_.empty()) {
        uuid_ = GenerateUuid();
        settings.SetString("uuid", uuid_);
    }
    ESP_LOGI(TAG, "UUID=%s SKU=%s", uuid_.c_str(), BOARD_NAME);
}

std::string Board::GenerateUuid() {
    // UUID v4 需要 16 字节的随机数据
    uint8_t uuid[16];
    
    // 使用 ESP32 的硬件随机数生成器
    esp_fill_random(uuid, sizeof(uuid));
    
    // 设置版本 (版本 4) 和变体位
    uuid[6] = (uuid[6] & 0x0F) | 0x40;    // 版本 4
    uuid[8] = (uuid[8] & 0x3F) | 0x80;    // 变体 1
    
    // 将字节转换为标准的 UUID 字符串格式
    char uuid_str[37];
    snprintf(uuid_str, sizeof(uuid_str),
        "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        uuid[0], uuid[1], uuid[2], uuid[3],
        uuid[4], uuid[5], uuid[6], uuid[7],
        uuid[8], uuid[9], uuid[10], uuid[11],
        uuid[12], uuid[13], uuid[14], uuid[15]);
    
    return std::string(uuid_str);
}

bool Board::GetBatteryLevel(int &level, bool& charging, bool& discharging) {
    return false;
}

bool Board::GetTemperature(float& esp32temp){
    return false;
}

Display* Board::GetDisplay() {
    static NoDisplay display;
    return &display;
}

Camera* Board::GetCamera() {
    return nullptr;
}


std::string Board::GetJson() {
    /*
    {
            "chips":[
                    {
                            "chipModel":"esp32s3",
                            "version":"1.0.1"
                    },
                    {
                            "chipModel":"cw32f030",
                            "version":"1.0.1"
                    }
            ],
            "board":"",
            "macAddress":"11:22:33:44:55:66",
            "language":"zh-CN",
            "network":{
            //蜂窝网络 或者wifi 取一  首次激活需要蜂窝网络
                    "cellular":{
                            "csq":"22",
                            "carrier":"CHINA MOBILE",
                            "iccid":"****",
                            "imei":"****",  // 4g模组imei
                            "revision":"ML307R-DL-MBRH0S00"
                    },
                    "wifi":{
                            "rssi":-55,
                            "ip":"192.168.1.11",
                            "channel":1,
                            "ssid":"卧室",
                            "mac":"11:22:33:44:55:66"
                    }
            }
    }
    */
    std::string json = "{";
    json += "\"chips\": [";
    json += "{";
    auto app_desc = esp_app_get_description();
    json += " \"chipModel\":\"esp32c3_v2\", ";
    json += " \"version\":\"" + std::string(app_desc->version)+"\"";
    json += "},";
    json += "{";
    json += " \"chipModel\":\"cw32l010f8p6_v2\", ";
    json += " \"version\":\"" + std::string(cw32_current_version_)+"\"";
    json += "}";
    json += "],";
    json += "\"mac_address\":\"" + SystemInfo::GetMacAddress() + "\",";
    json += "\"language\":\"" + std::string(Lang::CODE) + "\",";
    json += "\"network\":" + GetBoardJson();
    // Close the JSON object
    json += "}";
    // printf("%s\r\n",json.c_str());
    return json;
}

