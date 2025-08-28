#ifndef _OTA_H
#define _OTA_H

#include <functional>
#include <string>

#include <esp_err.h>
#include "board.h"

class Ota {
public:
    Ota();
    ~Ota();

    bool CheckVersion();

    bool HasEsp32NewVersion() { return esp_has_new_version_; }
    bool HasCw32NewVersion() { return cw32_has_new_version_; }
    bool HasEsp32ForceUpdate() { return esp_force_update_; }
    bool HasCw32ForceUpdate() { return cw32_force_update_; }
    bool HasMqttConfig() { return has_mqtt_config_; }
    bool HasWebsocketConfig() { return has_websocket_config_; }
    bool IsSimWaring() { return SimWaring_; }

    bool IsActivated() { return activated_; }
    bool HasServerTime() { return has_server_time_; }
    bool StartUpgrade(std::function<void(int progress, size_t speed)> callback);
    void MarkCurrentVersionValid();

    const std::string& GetEsp32FirmwareVersion() const { return esp32_firmware_version_; }
    const std::string& GetEsp32CurrentVersion() const { return esp32_current_version_; }
    const std::string& GetCw32CurrentVersion() const { return cw32_firmware_version_; }
    const std::string& GetMessage() const { return message_; }
    const uint16_t Get_Code() const { return code_; }
    std::string GetCheckVersionUrl();

private:
    bool esp_has_new_version_ = false;
    bool cw32_has_new_version_ = false;
    bool esp_force_update_ = true;
    bool cw32_force_update_ = true;
    uint16_t code_ = 0;
    std::string message_;
    bool activated_ = false;
    bool has_mqtt_config_ = false;
    bool has_websocket_config_ = false;
    bool has_server_time_ = false;
    bool SimWaring_ = false;

    bool has_serial_number_ = false;

    std::string esp32_current_version_;
    std::string esp32_firmware_version_;
    std::string cw32_firmware_version_;
    std::string esp32_firmware_url_;
    std::string cw32_firmware_url_;
    std::string activation_challenge_;
    std::string serial_number_;
    int activation_timeout_ms_ = 30000;

    bool Upgrade(const std::string& esp32_firmware_url,const std::string& cw32_firmware_url);
    std::function<void(int progress, size_t speed)> upgrade_callback_;
    std::vector<int> ParseVersion(const std::string& version);
    bool IsNewVersionAvailable(const std::string& currentVersion, const std::string& newVersion);
    Http* SetupHttp();
};
extern std::string cw32_current_version_;
#endif // _OTA_H
