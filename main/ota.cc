#include "ota.h"
#include "system_info.h"
#include "settings.h"
#include "assets/lang_config.h"
#include"application.h"
#include <cJSON.h>
#include <esp_log.h>
#include <esp_partition.h>
#include <esp_ota_ops.h>
#include <esp_app_format.h>
#include <esp_efuse.h>
#include <esp_efuse_table.h>
#ifdef SOC_HMAC_SUPPORTED
#include <esp_hmac.h>
#endif
#include "cw32.h"
#include <cstring>
#include <vector>
#include <sstream>
#include <algorithm>
#include "myicrobot.h"
#include "board.h"
#include "display.h"
#define TAG "Ota"

std::string cw32_current_version_;
Ota::Ota() {
}

Ota::~Ota() {
}

std::string Ota::GetCheckVersionUrl() {
    Settings settings("wifi", false);
    std::string url = settings.GetString("ota_url");
    if (url.empty()) {
        url = CONFIG_OTA_URL;
    }
    return url;
}

Http* Ota::SetupHttp() {
    auto& board = Board::GetInstance();
    auto app_desc = esp_app_get_description();
    Settings data("user_data",false);
    auto http = board.CreateHttp();
    http->SetHeader("Device-Id", SystemInfo::GetMacAddress().c_str());
    http->SetHeader("Client-Id", board.GetUuid());
    http->SetHeader("Device-Imei", data.GetString("imei"));
    http->SetHeader("iccid", board.GetIccid());
    http->SetHeader("sn", data.GetString("sn"));
    http->SetHeader("User-Agent", std::string(BOARD_NAME "/") + app_desc->version);
    http->SetHeader("Accept-Language", Lang::CODE);
    http->SetHeader("Content-Type", "application/json");

    return http;
}

/* 
 * Specification: https://ccnphfhqs21z.feishu.cn/wiki/FjW6wZmisimNBBkov6OcmfvknVd
 */
bool Ota::CheckVersion() {
    auto& board = Board::GetInstance();
    auto app_desc = esp_app_get_description();
    // Check if there is a new firmware version available
    esp32_current_version_ = app_desc->version;
    ESP_LOGI(TAG, "Current version: %s", esp32_current_version_.c_str());
    std::string url = GetCheckVersionUrl();
    if (url.length() < 10) {
        ESP_LOGE(TAG, "Check version URL is not properly set");
        return false;
    }

    auto http = std::unique_ptr<Http>(SetupHttp());

    std::string data = board.GetJson();
    std::string method = data.length() > 0 ? "POST" : "GET";
    http->SetContent(std::move(data));

    if (!http->Open(method, url)) {
        ESP_LOGE(TAG, "Failed to open HTTP connection");
        return false;
    }

    auto status_code = http->GetStatusCode();
    if (status_code != 200) {
        ESP_LOGE(TAG, "Failed to check version, status code: %d", status_code);
        return false;
    }

    char buffer[512];
    int len = 0;
    while ((len = http->Read(buffer, sizeof(buffer))) > 0) {
        data.append(buffer, len);
    }
    http->Close();
    // printf("%s",data.c_str());


    cJSON *root = cJSON_Parse(data.c_str());
    if (root == NULL) {
        ESP_LOGE(TAG, "Failed to parse JSON response");
        return false;
    }
    
    // ------------------- msg -------------------
    cJSON *msg = cJSON_GetObjectItem(root, "msg");
    if (cJSON_IsString(msg)) {
        message_ = msg->valuestring;
    }
    // ------------------- code -------------------
    code_ = 0;
    cJSON *code = cJSON_GetObjectItem(root, "code");
    if (cJSON_IsNumber(code)) {
        code_=code->valueint;
    }
    if (code_ == 0){
        // ------------------- data -------------------
        cJSON *dataObj = cJSON_GetObjectItem(root, "data");
        if (!cJSON_IsObject(dataObj)) {
            ESP_LOGE(TAG, "No 'data' object found");
            cJSON_Delete(root);
            return false;
        }

        // ========== webSocket ==========
        has_websocket_config_ = false;
        cJSON *webSocket = cJSON_GetObjectItem(dataObj, "webSocket");
        if (cJSON_IsObject(webSocket)) {
            Settings settings("websocket", true);
            cJSON *url = cJSON_GetObjectItem(webSocket, "url");
            if (cJSON_IsString(url)) {
                settings.SetString("url", url->valuestring);
            }
            has_websocket_config_ = true;
        } else {
            ESP_LOGI(TAG, "No webSocket section found!");
        }

        // ========== serverTime ==========
        has_server_time_ = false;
        cJSON *serverTime = cJSON_GetObjectItem(dataObj, "serverTime");
        if (cJSON_IsObject(serverTime)) {
            cJSON *timestamp       = cJSON_GetObjectItem(serverTime, "timestamp");
            cJSON *timezone_offset = cJSON_GetObjectItem(serverTime, "timezone_offset");

            if (cJSON_IsNumber(timestamp)) {
                struct timeval tv;
                double ts = timestamp->valuedouble;

                // 如果有时区偏移，计算本地时间
                if (cJSON_IsNumber(timezone_offset)) {
                    ts += (timezone_offset->valueint * 60 * 1000); // 转换分钟为毫秒
                }
                tv.tv_sec = (time_t)(ts / 1000);  // 转换毫秒为秒
                tv.tv_usec = (suseconds_t)((long long)ts % 1000) * 1000;  // 剩余的毫秒转换为微秒
                settimeofday(&tv, NULL);
                has_server_time_ = true;
            }
        } else {
            ESP_LOGW(TAG, "No serverTime section found!");
        }

        // ========== firmware ==========
        esp_has_new_version_ = false;
        cw32_has_new_version_ = false;
        cJSON *firmwareArr = cJSON_GetObjectItem(dataObj, "firmware");
        if (cJSON_IsArray(firmwareArr)) {
            int fwCount = cJSON_GetArraySize(firmwareArr);
            ESP_LOGI(TAG, "Firmware count: %d", fwCount);
            cJSON *fw = NULL;
            cJSON_ArrayForEach(fw, firmwareArr) {
                if (cJSON_IsObject(fw)) {
                    cJSON *chipModel = cJSON_GetObjectItem(fw, "chipModel");
                    cJSON *force     = cJSON_GetObjectItem(fw, "force");
                    cJSON *version   = cJSON_GetObjectItem(fw, "version");
                    cJSON *url       = cJSON_GetObjectItem(fw, "url");
                    if (cJSON_IsString(chipModel) && strcmp(chipModel->valuestring, "esp32c3_v2") == 0) {
                        if (cJSON_IsString(version)) esp32_firmware_version_ = version->valuestring;
                        if (cJSON_IsString(url)) esp32_firmware_url_ = url->valuestring;
                        if (cJSON_IsString(version) && cJSON_IsString(url)) {
                            // Check if the version is newer, for example, 0.1.0 is newer than 0.0.1
                            esp_has_new_version_ = IsNewVersionAvailable(esp32_current_version_, esp32_firmware_version_);
                        }
                        if (esp_has_new_version_){
                            if (cJSON_IsNumber(force)) esp_force_update_ = force->valueint;
                        }else{
                            esp_force_update_ = true;
                        }
                    }else if (cJSON_IsString(chipModel) && strcmp(chipModel->valuestring, "cw32l010f8p6_v2") == 0) {
                        if (cJSON_IsString(version)) cw32_firmware_version_ = version->valuestring;
                        if (cJSON_IsString(url)) cw32_firmware_url_ = url->valuestring;
                        if (cJSON_IsNumber(force)) cw32_force_update_ = force->valueint;
                        if (cJSON_IsString(version) && cJSON_IsString(url)) {
                            // Check if the version is newer, for example, 0.1.0 is newer than 0.0.1
                            cw32_has_new_version_ = IsNewVersionAvailable(cw32_current_version_, cw32_firmware_version_);
                        }
                        if (cw32_has_new_version_){
                            if (cJSON_IsNumber(force)) cw32_force_update_ = force->valueint;
                        }else{
                            cw32_force_update_ = true;
                        }

                    }
                }
            }
        } else {
            ESP_LOGI(TAG, "No firmware array found!");
        }

        // ========== activationCheckResult ==========
        cJSON *activationCheck = cJSON_GetObjectItem(dataObj, "activationCheckResult");
        if (cJSON_IsObject(activationCheck)) {
            cJSON *activated = cJSON_GetObjectItem(activationCheck, "activated");
            cJSON *token     = cJSON_GetObjectItem(activationCheck, "token");
            Settings settings("websocket", true);
            if (cJSON_IsNumber(activated))
                activated_ = (activated->valueint == 1);
            if (cJSON_IsString(token))
                settings.SetString("token", token->valuestring);
        } else {
            ESP_LOGI(TAG, "No activationCheckResult found!");
        }
        // ========== simWarning ==========
        cJSON *sim = cJSON_GetObjectItem(dataObj, "simWarning");
        if (sim != NULL && cJSON_IsBool(sim)) {
            SimWaring_ = sim->valueint;  // 1 表示 true，0 表示 false
        }
    }
    cJSON_Delete(root);
    return true;
}

void Ota::MarkCurrentVersionValid() {
    auto partition = esp_ota_get_running_partition();
    if (strcmp(partition->label, "factory") == 0) {
        ESP_LOGI(TAG, "Running from factory partition, skipping");
        return;
    }

    ESP_LOGI(TAG, "Running partition: %s", partition->label);
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(partition, &state) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get state of partition");
        return;
    }

    if (state == ESP_OTA_IMG_PENDING_VERIFY) {
        ESP_LOGI(TAG, "Marking firmware as valid");
        esp_ota_mark_app_valid_cancel_rollback();
    }
}

bool Ota::Upgrade(const std::string& esp32_firmware_url,const std::string& cw32_firmware_url) {
    //esp32
    if (esp_has_new_version_){
        ESP_LOGI(TAG, "Upgrading firmware from %s", esp32_firmware_url.c_str());
        esp_ota_handle_t update_handle = 0;
        auto update_partition = esp_ota_get_next_update_partition(NULL);
        if (update_partition == NULL) {
            ESP_LOGE(TAG, "Failed to get update partition");
            return false;
        }

        ESP_LOGI(TAG, "Writing to partition %s at offset 0x%lx", update_partition->label, update_partition->address);
        bool image_header_checked = false;
        std::string image_header;
        auto http = std::unique_ptr<Http>(Board::GetInstance().CreateHttp());
        {
            const int MAX_RETRIES = 3;
            int delay = 2000;
            bool open_success = false;
            for (int i = 0; i < MAX_RETRIES; ++i) {
                if (http->Open("GET", esp32_firmware_url)) {
                    open_success = true;
                    break;
                }
                ESP_LOGW(TAG, "HTTP Open failed, retrying (%d/%d) after %d ms", i + 1, MAX_RETRIES, delay);
                vTaskDelay(pdMS_TO_TICKS(delay));
                delay *= 2;
            }
            if (!open_success) {
                ESP_LOGE(TAG, "Failed to open HTTP connection after retries");
                return false;
            }
        }
        int status_code = 0;
        {
            const int MAX_RETRIES = 3;
            int delay = 2000;
            for (int i = 0; i < MAX_RETRIES; ++i) {
                status_code = http->GetStatusCode();
                if (status_code == 200) break;

                ESP_LOGW(TAG, "HTTP status not OK (%d), retrying (%d/%d) after %d ms", status_code, i + 1, MAX_RETRIES, delay);
                vTaskDelay(pdMS_TO_TICKS(delay));
                delay *= 2;
            }
            if (status_code != 200) {
                ESP_LOGE(TAG, "Failed to get firmware, final status code: %d", status_code);
                return false;
            }
        }

        size_t content_length = 0;
        const int MAX_RETRIES = 3;
        int delay = 1000;

        for (int i = 0; i < MAX_RETRIES; ++i) {
            content_length = http->GetBodyLength();
            if (content_length > 0) {
                break;
            }
            ESP_LOGW(TAG, "Content-Length is 0, retrying (%d/%d) after %d ms", i + 1, MAX_RETRIES, delay);
            vTaskDelay(pdMS_TO_TICKS(delay));
            delay *= 2;
        }

        if (content_length == 0) {
            ESP_LOGE(TAG, "Failed to get content length after retries");
            return false;
        }
        char buffer[512];
        size_t total_read = 0, recent_read = 0;
        auto last_calc_time = esp_timer_get_time();
        while (true) {
            int ret = http->Read(buffer, sizeof(buffer));
            if (ret < 0) {
                ESP_LOGE(TAG, "Failed to read HTTP data: %s", esp_err_to_name(ret));
                return false;
            }

            // Calculate speed and progress every second
            recent_read += ret;
            total_read += ret;
            if (esp_timer_get_time() - last_calc_time >= 1000000 || ret == 0) {
                size_t progress = total_read * 100 / content_length;
                ESP_LOGI(TAG, "Progress: %u%% (%u/%u), Speed: %uB/s", progress, total_read, content_length, recent_read);
                if (upgrade_callback_) {
                    upgrade_callback_(progress, recent_read);
                }
                last_calc_time = esp_timer_get_time();
                recent_read = 0;
            }

            if (ret == 0) {
                break;
            }

            if (!image_header_checked) {
                image_header.append(buffer, ret);
                if (image_header.size() >= sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t) + sizeof(esp_app_desc_t)) {
                    esp_app_desc_t new_app_info;
                    memcpy(&new_app_info, image_header.data() + sizeof(esp_image_header_t) + sizeof(esp_image_segment_header_t), sizeof(esp_app_desc_t));
                    ESP_LOGI(TAG, "New firmware version: %s", new_app_info.version);

                    auto current_version = esp_app_get_description()->version;
                    if (memcmp(new_app_info.version, current_version, sizeof(new_app_info.version)) == 0) {
                        ESP_LOGE(TAG, "Firmware version is the same, skipping upgrade");
                        return false;
                    }

                    if (esp_ota_begin(update_partition, OTA_WITH_SEQUENTIAL_WRITES, &update_handle)) {
                        esp_ota_abort(update_handle);
                        ESP_LOGE(TAG, "Failed to begin OTA");
                        return false;
                    }

                    image_header_checked = true;
                    std::string().swap(image_header);
                }
            }
            auto err = esp_ota_write(update_handle, buffer, ret);
            if (err != ESP_OK) {
                ESP_LOGE(TAG, "Failed to write OTA data: %s", esp_err_to_name(err));
                esp_ota_abort(update_handle);
                return false;
            }
        }
        http->Close();

        esp_err_t err = esp_ota_end(update_handle);
        if (err != ESP_OK) {
            if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
                ESP_LOGE(TAG, "Image validation failed, image is corrupted");
            } else {
                ESP_LOGE(TAG, "Failed to end OTA: %s", esp_err_to_name(err));
            }
            return false;
        }

        err = esp_ota_set_boot_partition(update_partition);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to set boot partition: %s", esp_err_to_name(err));
            return false;
        }
    }
    if(cw32_has_new_version_){
        auto cw_http = std::unique_ptr<Http>(Board::GetInstance().CreateHttp());
        {
            const int MAX_RETRIES = 3;
            int delay = 2000;
            bool open_success = false;
            for (int i = 0; i < MAX_RETRIES; ++i) {
                if (cw_http->Open("GET", cw32_firmware_url)) {
                    open_success = true;
                    break;
                }
                ESP_LOGW(TAG, "HTTP Open failed, retrying (%d/%d) after %d ms", i + 1, MAX_RETRIES, delay);
                vTaskDelay(pdMS_TO_TICKS(delay));
                delay *= 2;
            }
            if (!open_success) {
                ESP_LOGE(TAG, "Failed to open HTTP connection after retries");
                return false;
            }
        }
        int status_code = 0;
        {
            const int MAX_RETRIES = 3;
            int delay = 2000;
            for (int i = 0; i < MAX_RETRIES; ++i) {
                status_code = cw_http->GetStatusCode();
                if (status_code == 200) break;

                ESP_LOGW(TAG, "HTTP status not OK (%d), retrying (%d/%d) after %d ms", status_code, i + 1, MAX_RETRIES, delay);
                vTaskDelay(pdMS_TO_TICKS(delay));
                delay *= 2;
            }
            if (status_code != 200) {
                ESP_LOGE(TAG, "Failed to get firmware, final status code: %d", status_code);
                return false;
            }
        }

        size_t cw_content_length = 0;
        const int cw_MAX_RETRIES = 3;
        int cw_delay = 1000;

        for (int i = 0; i < cw_MAX_RETRIES; ++i) {
            cw_content_length = cw_http->GetBodyLength();
            if (cw_content_length > 0) {
                break;
            }
            ESP_LOGW(TAG, "Content-Length is 0, retrying (%d/%d) after %d ms", i + 1, cw_MAX_RETRIES, cw_delay);
            vTaskDelay(pdMS_TO_TICKS(cw_delay));
            cw_delay *= 2;
        }
        if (cw_content_length == 0) {
            ESP_LOGE(TAG, "Failed to get content length after retries");
            return false;
        }
        uint8_t *xmodem_data = NULL;
        xmodem_data = (uint8_t*)malloc(cw_content_length+128);
        if (!xmodem_data) {
            ESP_LOGE(TAG, "Memory allocation failed for firmware buffer");
            return false;
        }
        size_t total_read = 0;
        while (total_read < cw_content_length) {
            int ret = cw_http->Read((char*)xmodem_data + total_read,
                                    cw_content_length - total_read);
            if (ret <= 0) {
                ESP_LOGE(TAG, "HTTP read failed at offset %d", total_read);
                free(xmodem_data);
                return false;
            }
            total_read += ret;
            ESP_LOGI(TAG, "Read chunk: %d bytes, total so far: %d/%d",
                    ret, total_read, cw_content_length);
        }

        ESP_LOGI(TAG, "Finished reading %d bytes", total_read);
        auto display = Board::GetInstance().GetDisplay();
        auto& app = Application::GetInstance();
        app.screen_lock = true;
        display->Deinit();
        vTaskDelay(pdMS_TO_TICKS(1000));
        ROBOT_.ota();
        vTaskDelay(pdMS_TO_TICKS(2000));  
        XModemSender sender(UART_NUM_0, 3, 4); 
        int result = sender.send(xmodem_data, cw_content_length,pdMS_TO_TICKS(5000));
        free(xmodem_data);
    }
    return true;
}

bool Ota::StartUpgrade(std::function<void(int progress, size_t speed)> callback) {
    upgrade_callback_ = callback;
    return Upgrade(esp32_firmware_url_,cw32_firmware_url_);
}

std::vector<int> Ota::ParseVersion(const std::string& version) {
    std::vector<int> versionNumbers;
    std::stringstream ss(version);
    std::string segment;
    
    while (std::getline(ss, segment, '.')) {
        versionNumbers.push_back(std::stoi(segment));
    }
    
    return versionNumbers;
}

bool Ota::IsNewVersionAvailable(const std::string& currentVersion, const std::string& newVersion) {
    std::vector<int> current = ParseVersion(currentVersion);
    std::vector<int> newer = ParseVersion(newVersion);
    
    for (size_t i = 0; i < std::min(current.size(), newer.size()); ++i) {
        if (newer[i] > current[i]) {
            return true;
        } else if (newer[i] < current[i]) {
            return false;
        }
    }
    
    return newer.size() > current.size();
}
