#include "application.h"
#include "board.h"
#include "display.h"
#include "system_info.h"
#include "ml307_ssl_transport.h"
#include "audio_codec.h"
#include "mqtt_protocol.h"
#include "websocket_protocol.h"
#include "font_awesome_symbols.h"
#include "iot/thing_manager.h"
#include "assets/lang_config.h"
#include "mcp_server.h"
#include "audio_debugger.h"
#include "no_audio_processor.h"
#include "no_wake_word.h"
#include <cstring>
#include <esp_log.h>
#include <cJSON.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <driver/gpio.h>
#include <arpa/inet.h>
#include "myuart.h"
#include "myicrobot.h"
#include "settings.h"
#include "button_adc.h"
#include "wifi_station.h"
#include <esp_mac.h>
#include "driver/usb_serial_jtag.h"
#include "esp_efuse.h"
#include "esp_efuse_table.h"
#include "esp_app_desc.h"
#define TAG "Application"


static const char* const STATE_STRINGS[] = {
    "unknown",
    "starting",
    "configuring",
    "idle",
    "connecting",
    "listening",
    "speaking",
    "upgrading",
    "activating",
    "audio_testing",
    "fatal_error",
    "invalid_state"
};
bool talk_mode = false;
extern uint16_t adc_volume;
Application::Application() {
    event_group_ = xEventGroupCreate();
    background_task_ = new BackgroundTask(4096 * 7);

    aec_mode_ = kAecOff;
    audio_processor_ = std::make_unique<NoAudioProcessor>();

    wake_word_ = std::make_unique<NoWakeWord>();

    esp_timer_create_args_t clock_timer_args = {
        .callback = [](void* arg) {
            Application* app = (Application*)arg;
            app->OnClockTimer();
        },
        .arg = this,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "clock_timer",
        .skip_unhandled_events = true
    };
    esp_timer_create(&clock_timer_args, &clock_timer_handle_);
}

Application::~Application() {
    if (clock_timer_handle_ != nullptr) {
        esp_timer_stop(clock_timer_handle_);
        esp_timer_delete(clock_timer_handle_);
    }
    if (background_task_ != nullptr) {
        delete background_task_;
    }
    vEventGroupDelete(event_group_);
}

void Application::CheckNewVersion(Ota& ota) {
    const int MAX_RETRY = 10;
    int retry_count = 0;
    int retry_delay = 10; // 初始重试延迟为10秒
    bool first = true; 
    while (true) {
        SetDeviceState(kDeviceStateActivating);
        auto display = Board::GetInstance().GetDisplay();
        display->SetStatus(Lang::Strings::CHECKING_NEW_VERSION);

        if (!ota.CheckVersion()) {
            retry_count++;
            if (retry_count >= MAX_RETRY) {
                ESP_LOGE(TAG, "Too many retries, exit version check");
                return;
            }

            char buffer[128];
            snprintf(buffer, sizeof(buffer), Lang::Strings::CHECK_NEW_SERVE_FAILED, retry_delay);
            Alert(Lang::Strings::ERROR, buffer, "sad", Lang::Sounds::P3_EXCLAMATION);

            ESP_LOGW(TAG, "Check new version failed, retry in %d seconds (%d/%d)", retry_delay, retry_count, MAX_RETRY);
            for (int i = 0; i < retry_delay; i++) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                if (device_state_ == kDeviceStateIdle) {
                    break;
                }
            }
            retry_delay *= 2; // 每次重试后延迟时间翻倍
            continue;
        }
        retry_count = 0;
        retry_delay = 10; // 重置重试延迟时间
        if (ota.Get_Code()!=0){
            if (ota.Get_Code()==888)
            {
                display->SetChatMessage("system",Lang::Strings::CODE_888);
                PlaySound(Lang::Sounds::P3_CODE_888);
                vTaskDelay(pdMS_TO_TICKS(5000));
                Settings settings("network", true);
                settings.SetInt("type", 1);
                Reboot();
            }else if(ota.Get_Code()==999)
            {
                display->SetChatMessage("system",Lang::Strings::CODE_999);
                PlaySound(Lang::Sounds::P3_CODE_999);
                vTaskDelay(pdMS_TO_TICKS(2000));
                continue;
            }
        }
        if (first){
            if (!ota.IsActivated()){
                display->SetChatMessage("system",Lang::Strings::ACTIVATION_F);
                PlaySound(Lang::Sounds::P3_ACTIVATION_F);
                vTaskDelay(pdMS_TO_TICKS(2000));
                first = false;
                continue;
            }
        }else{
            if (!ota.IsActivated()){
                display->SetChatMessage("system",Lang::Strings::ACTIVATION_F);
                PlaySound(Lang::Sounds::P3_ACTIVATION_F);
                vTaskDelay(pdMS_TO_TICKS(2000));
                first = false;
                continue;
            }else{
                display->SetChatMessage("system",Lang::Strings::ACTIVATION_S);
                PlaySound(Lang::Sounds::P3_ACTIVATION_S);
                vTaskDelay(pdMS_TO_TICKS(2000));
            }
        }
 
        if (ota.IsSimWaring()){
            display->SetChatMessage("system",Lang::Strings::SIMWARNING);
            PlaySound(Lang::Sounds::P3_SIMWARNING);
            vTaskDelay(pdMS_TO_TICKS(6000));
        }
        if (ota.HasEsp32NewVersion()||ota.HasCw32NewVersion()) {
            int battery_level;
            bool charging, discharging;
            if (Board::GetInstance().GetBatteryLevel(battery_level, charging, discharging)){
                if(battery_level <=20){
                    ResetDecoder();
                    PlaySound(Lang::Sounds::P3_UPGRADE_LOW);
                }else{
                    if (ota.HasCw32ForceUpdate() && ota.HasEsp32ForceUpdate()){
                        Alert(Lang::Strings::OTA_UPGRADE, Lang::Strings::UPGRADE, "happy", Lang::Sounds::P3_UPGRADE);
                        int tick_counter = 0;
                        while(1){
                            if (left_flag){
                                display->SetChatMessage("system", "用户取消升级...");
                                break;
                            }
                            if (middle_flag){
                                Alert(Lang::Strings::OTA_UPGRADE, Lang::Strings::UPGRADE_START, "happy", Lang::Sounds::P3_UPGRADE_START);
                                vTaskDelay(pdMS_TO_TICKS(5000));
                                SetDeviceState(kDeviceStateUpgrading);
                                display->SetIcon(FONT_AWESOME_DOWNLOAD);
                                auto& board = Board::GetInstance();
                                board.SetPowerSaveMode(false);
                                vTaskDelay(pdMS_TO_TICKS(1000));
                                bool upgrade_success = ota.StartUpgrade([display](int progress, size_t speed) {
                                    std::thread([display, progress, speed]() {
                                        char buffer[32];
                                        snprintf(buffer, sizeof(buffer), "%d%% %uKB/s", progress, speed / 1024);
                                        display->SetChatMessage("system", buffer);
                                    }).detach();
                                });
                                if (!upgrade_success) {
                                    // Upgrade failed, restart audio service and continue running
                                    ESP_LOGE(TAG, "Firmware upgrade failed, restarting audio service and continuing operation...");
                                    Alert(Lang::Strings::ERROR, Lang::Strings::UPGRADE_FAILED, "sad", Lang::Sounds::P3_UPGRADE_FAILED);
                                    vTaskDelay(pdMS_TO_TICKS(5000));
                                    break;
                                    // Continue to normal operation (don't break, just fall through)
                                } else {
                                    // Upgrade success, reboot immediately
                                    ESP_LOGI(TAG, "Firmware upgrade successful, rebooting...");
                                    PlaySound(Lang::Sounds::P3_UPGRADE_SUCCESS);
                                    vTaskDelay(pdMS_TO_TICKS(3000)); // Brief pause to show message
                                    Reboot();
                                    return; // This line will never be reached after reboot
                                }
                            }
                            if (tick_counter >= 60 * 1000 / 200) { // 每200ms一次，满60秒
                                Alert(Lang::Strings::OTA_UPGRADE, Lang::Strings::UPGRADE, "happy", Lang::Sounds::P3_UPGRADE);
                                tick_counter = 0;
                            }

                            vTaskDelay(pdMS_TO_TICKS(200));
                            tick_counter++;
                        }
                    }else{
                        Alert(Lang::Strings::OTA_UPGRADE, Lang::Strings::UPGRADE_START, "happy", Lang::Sounds::P3_UPGRADE_START);
                        vTaskDelay(pdMS_TO_TICKS(5000));
                        SetDeviceState(kDeviceStateUpgrading);               
                        display->SetIcon(FONT_AWESOME_DOWNLOAD);
                        auto& board = Board::GetInstance();
                        board.SetPowerSaveMode(false);
                        vTaskDelay(pdMS_TO_TICKS(1000));
                        bool upgrade_success = ota.StartUpgrade([display](int progress, size_t speed) {
                            std::thread([display, progress, speed]() {
                                char buffer[32];
                                snprintf(buffer, sizeof(buffer), "%d%% %uKB/s", progress, speed / 1024);
                                display->SetChatMessage("system", buffer);
                            }).detach();
                        });
                        if (!upgrade_success) {
                            // Upgrade failed, restart audio service and continue running
                            ESP_LOGE(TAG, "Firmware upgrade failed, restarting audio service and continuing operation...");
                            Alert(Lang::Strings::ERROR, Lang::Strings::UPGRADE_FAILED, "sad", Lang::Sounds::P3_UPGRADE_FAILED);
                            vTaskDelay(pdMS_TO_TICKS(5000));
                            // Continue to normal operation (don't break, just fall through)
                        } else {
                            // Upgrade success, reboot immediately
                            ESP_LOGI(TAG, "Firmware upgrade successful, rebooting...");
                            PlaySound(Lang::Sounds::P3_UPGRADE_SUCCESS);
                            vTaskDelay(pdMS_TO_TICKS(3000)); // Brief pause to show message
                            Reboot();
                            return; // This line will never be reached after reboot
                        }
                    }
                }
            }
        }
        // No new version, mark the current version as valid
        ota.MarkCurrentVersionValid();
        xEventGroupSetBits(event_group_, CHECK_NEW_VERSION_DONE_EVENT);
        break;
    }
}


void Application::Alert(const char* status, const char* message, const char* emotion, const std::string_view& sound) {
    ESP_LOGW(TAG, "Alert %s: %s [%s]", status, message, emotion);
    auto display = Board::GetInstance().GetDisplay();
    display->SetStatus(status);
    display->SetEmotion(emotion);
    display->SetChatMessage("system", message);
    if (!sound.empty()) {
        ResetDecoder();
        PlaySound(sound);
    }
}

void Application::DismissAlert() {
    if (device_state_ == kDeviceStateIdle) {
        auto display = Board::GetInstance().GetDisplay();
        display->SetStatus(Lang::Strings::STANDBY);
        display->SetEmotion("neutral");
        display->SetChatMessage("system", "");
    }
}

void Application::PlaySound(const std::string_view& sound) {
    // Wait for the previous sound to finish
    {
        std::unique_lock<std::mutex> lock(mutex_);
        audio_decode_cv_.wait(lock, [this]() {
            return audio_decode_queue_.empty();
        });
    }
    background_task_->WaitForCompletion();
    const char* data = sound.data();
    size_t size = sound.size();
    for (const char* p = data; p < data + size; ) {
        auto p3 = (BinaryProtocol3*)p;
        p += sizeof(BinaryProtocol3);
        auto payload_size = ntohs(p3->payload_size);
        AudioStreamPacket packet;
        packet.sample_rate = 16000;
        packet.frame_duration = 60;
        packet.payload.resize(payload_size);
        memcpy(packet.payload.data(), p3->payload, payload_size);
        p += payload_size;
        std::lock_guard<std::mutex> lock(mutex_);
        audio_decode_queue_.emplace_back(std::move(packet));
    }
}


void Application::ToggleChatState() {
    // if (device_state_ == kDeviceStateActivating) {
    //     SetDeviceState(kDeviceStateIdle);
    //     return;
    // }
    if (!protocol_) {
        ESP_LOGE(TAG, "Protocol not initialized");
        return;
    }

    if (device_state_ == kDeviceStateIdle) {
        Schedule([this]() {
            if (!protocol_->IsAudioChannelOpened()) {
                SetDeviceState(kDeviceStateConnecting);
                if (!protocol_->OpenAudioChannel()) {
                    return;
                }
            }
            aborted_ = false;
            ResetDecoder();
            PlaySound(Lang::Sounds::P3_POPUP);
            vTaskDelay(pdMS_TO_TICKS(60));
            SetListeningMode(aec_mode_ == kAecOff ? kListeningModeAutoStop : kListeningModeRealtime);
        });
    } else if (device_state_ == kDeviceStateSpeaking) {
        Schedule([this]() {
            AbortSpeaking(kAbortReasonNone);
            if (talk_mode==false) {
                protocol_->CloseAudioChannel();
            }
        });
    } else if (device_state_ == kDeviceStateListening) {
        Schedule([this]() {
            protocol_->CloseAudioChannel();
        });
    }
}

void Application::StartListening() {
    if (device_state_ == kDeviceStateActivating) {
        SetDeviceState(kDeviceStateIdle);
        return;
    } else if (device_state_ == kDeviceStateWifiConfiguring) {
        // EnterAudioTestingMode();
        return;
    }

    if (!protocol_) {
        ESP_LOGE(TAG, "Protocol not initialized");
        return;
    }
    
    if (device_state_ == kDeviceStateIdle) {
        Schedule([this]() {
            if (!protocol_->IsAudioChannelOpened()) {
                SetDeviceState(kDeviceStateConnecting);
                if (!protocol_->OpenAudioChannel()) {
                    return;
                }
            }

            SetListeningMode(kListeningModeManualStop);
        });
    } else if (device_state_ == kDeviceStateSpeaking) {
        Schedule([this]() {
            AbortSpeaking(kAbortReasonNone);
            SetListeningMode(kListeningModeManualStop);
        });
    }
}

void Application::StopListening() {

    const std::array<int, 3> valid_states = {
        kDeviceStateListening,
        kDeviceStateSpeaking,
        kDeviceStateIdle,
    };
    // If not valid, do nothing
    if (std::find(valid_states.begin(), valid_states.end(), device_state_) == valid_states.end()) {
        return;
    }

    Schedule([this]() {
        if (device_state_ == kDeviceStateListening) {
            protocol_->SendStopListening();
            SetDeviceState(kDeviceStateIdle);
        }
    });
}
void Application::OnWakeWordTriggered() {
    if (!protocol_) {
        ESP_LOGE(TAG, "Protocol not initialized");
        return;
    }

    if (device_state_ == kDeviceStateIdle) {
        Schedule([this]() {
            if (!protocol_->IsAudioChannelOpened()) {
                SetDeviceState(kDeviceStateConnecting);
                if (!protocol_->OpenAudioChannel()) {
                    return;
                }
            }
            aborted_ = false;
            ResetDecoder();
            PlaySound(Lang::Sounds::P3_POPUP);
            vTaskDelay(pdMS_TO_TICKS(60));
            SetListeningMode(aec_mode_ == kAecOff ? kListeningModeAutoStop : kListeningModeRealtime);
        });
    }

}
void Application::Start() {
    vTaskDelay(pdMS_TO_TICKS(1000));
    adc_mutex_init();
    auto& board = Board::GetInstance();
    SetDeviceState(kDeviceStateStarting);
    /* Setup the display */
    auto display = board.GetDisplay();
    /* Setup the audio codec */
    auto codec = board.GetAudioCodec();
    opus_decoder_ = std::make_unique<OpusDecoderWrapper>(codec->output_sample_rate(), 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_ = std::make_unique<OpusEncoderWrapper>(16000, 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_->SetComplexity(0);

    if (codec->input_sample_rate() != 16000) {
        input_resampler_.Configure(codec->input_sample_rate(), 16000);
        reference_resampler_.Configure(codec->input_sample_rate(), 16000);
    }
    codec->Start();
    xTaskCreate([](void* arg) {
        Application* app = (Application*)arg;
        app->AudioLoop();
        vTaskDelete(NULL);
    }, "audio_loop", 4096 * 2, this, 8, &audio_loop_task_handle_);

    oled_jian = true;
    /* Start the clock timer to update the status bar */
    esp_timer_start_periodic(clock_timer_handle_, 1000000);

    /* Wait for the network to be ready */
    board.StartNetwork();

    // Update the status bar immediately to show the network state
    display->UpdateStatusBar(true);

    // Check for new firmware version or get the MQTT broker address
    Ota ota;
    CheckNewVersion(ota);

    // Initialize the protocol
    display->SetStatus(Lang::Strings::LOADING_PROTOCOL);

    // Add MCP common tools before initializing the protocol
    McpServer::GetInstance().AddCommonTools();
    if(ota.HasWebsocketConfig()) {
        ESP_LOGW(TAG, "using websocket");
        protocol_ = std::make_unique<WebsocketProtocol>();
    }else if (ota.HasMqttConfig()) {
        ESP_LOGW(TAG, "using MQTT");
        protocol_ = std::make_unique<MqttProtocol>();
    }else {
        ESP_LOGW(TAG, "No protocol specified in the OTA config, using MQTT");
        protocol_ = std::make_unique<MqttProtocol>();
    }

    protocol_->OnNetworkError([this](const std::string& message) {
        aborted_ = false;
        Board::GetInstance().Reset();
        auto display = Board::GetInstance().GetDisplay();
        SetDeviceState(kDeviceStateIdle);
        display->UpdateStatusBar(true);
        Alert(Lang::Strings::ERROR, message.c_str(), "sad", Lang::Sounds::P3_EXCLAMATION);
    });
    protocol_->OnIncomingAudio([this](AudioStreamPacket&& packet) {
        std::lock_guard<std::mutex> lock(mutex_);
        if (device_state_ == kDeviceStateSpeaking && audio_decode_queue_.size() < MAX_AUDIO_PACKETS_IN_QUEUE) {
            audio_decode_queue_.emplace_back(std::move(packet));
        }
    });
    protocol_->OnAudioChannelOpened([this, codec, &board]() {
        board.SetPowerSaveMode(false);
        if (protocol_->server_sample_rate() != codec->output_sample_rate()) {
            ESP_LOGW(TAG, "Server sample rate %d does not match device output sample rate %d, resampling may cause distortion",
                protocol_->server_sample_rate(), codec->output_sample_rate());
        }
    });
    protocol_->OnAudioChannelClosed([this, &board]() {
        board.SetPowerSaveMode(true);
        Schedule([this]() {
            auto display = Board::GetInstance().GetDisplay();
            display->SetChatMessage("system", "");
            SetDeviceState(kDeviceStateIdle);
        });
    });
    protocol_->OnIncomingJson([this, display](const cJSON* root) {
        // Parse JSON data
        auto type = cJSON_GetObjectItem(root, "type");
        if (strcmp(type->valuestring, "tts") == 0) {
            auto state = cJSON_GetObjectItem(root, "state");
            if (strcmp(state->valuestring, "start") == 0) {
                Schedule([this]() {
                    aborted_ = false;
                    if (this->eight_dance)
                    {
                    }else{
                        if (device_state_ == kDeviceStateIdle || device_state_ == kDeviceStateListening) {
                            SetDeviceState(kDeviceStateSpeaking);
                        }
                    }

                });
            } else if (strcmp(state->valuestring, "stop") == 0) {
                Schedule([this]() {
                    background_task_->WaitForCompletion();
                    if (device_state_ == kDeviceStateSpeaking) {
                        if (talk_mode) {
                            SetDeviceState(kDeviceStateListening);
                        } else { 
                            SetDeviceState(kDeviceStateIdle);
                        }
                    }
                });
            } else if (strcmp(state->valuestring, "sentence_start") == 0) {
                auto text = cJSON_GetObjectItem(root, "text");
                if (cJSON_IsString(text)) {
                    ESP_LOGI(TAG, "<< %s", text->valuestring);
                    Schedule([this, display, message = std::string(text->valuestring)]() {
                        display->SetAnswerMessage("assistant", message.c_str(),0);
                    });
                }
            }
        } else if (strcmp(type->valuestring, "stt") == 0) {
            auto text = cJSON_GetObjectItem(root, "text");
            if (cJSON_IsString(text)) {
                ESP_LOGI(TAG, ">> %s", text->valuestring);
                Schedule([this, display, message = std::string(text->valuestring)]() {
                    display->SetAskMessage("user", message.c_str());
                });
                
            }
        } else if (strcmp(type->valuestring, "llm") == 0) {
            auto emotion = cJSON_GetObjectItem(root, "emotion");
            if (cJSON_IsString(emotion)) {
                Schedule([this, display, emotion_str = std::string(emotion->valuestring)]() {
                    display->SetEmotion(emotion_str.c_str());
                });
            }

        } else if (strcmp(type->valuestring, "mcp") == 0) {
            auto payload = cJSON_GetObjectItem(root, "payload");
            if (cJSON_IsObject(payload)) {
                McpServer::GetInstance().ParseMessage(payload);
            }
        } else if (strcmp(type->valuestring, "system") == 0) {
            auto command = cJSON_GetObjectItem(root, "command");
            if (cJSON_IsString(command)) {
                ESP_LOGI(TAG, "System command: %s", command->valuestring);
                if (strcmp(command->valuestring, "reboot") == 0) {
                    // Do a reboot if user requests a OTA update
                    Schedule([this]() {
                        Reboot();
                    });
                } else {
                    ESP_LOGW(TAG, "Unknown system command: %s", command->valuestring);
                }
            }
        } else if (strcmp(type->valuestring, "alert") == 0) {
            auto status = cJSON_GetObjectItem(root, "status");
            auto message = cJSON_GetObjectItem(root, "message");
            auto emotion = cJSON_GetObjectItem(root, "emotion");
            if (cJSON_IsString(status) && cJSON_IsString(message) && cJSON_IsString(emotion)) {
                Alert(status->valuestring, message->valuestring, emotion->valuestring, Lang::Sounds::P3_VIBRATION);
            } else {
                ESP_LOGW(TAG, "Alert command requires status, message and emotion");
            }
        } else {
            ESP_LOGW(TAG, "Unknown message type: %s", type->valuestring);
        }
    });
    bool protocol_started = protocol_->Start();

    audio_debugger_ = std::make_unique<AudioDebugger>();
    audio_processor_->Initialize(codec);
    audio_processor_->OnOutput([this](std::vector<int16_t>&& data) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                ESP_LOGW(TAG, "Too many audio packets in queue, drop the newest packet");
                return;
            }
        }
        background_task_->Schedule([this, data = std::move(data)]() mutable {
            opus_encoder_->Encode(std::move(data), [this](std::vector<uint8_t>&& opus) {
                AudioStreamPacket packet;
                packet.payload = std::move(opus);
                std::lock_guard<std::mutex> lock(mutex_);
                if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                    ESP_LOGW(TAG, "Too many audio packets in queue, drop the oldest packet");
                    audio_send_queue_.pop_front();
                }
                audio_send_queue_.emplace_back(std::move(packet));
                xEventGroupSetBits(event_group_, SEND_AUDIO_EVENT);
            });
        });
    });
    audio_processor_->OnVadStateChange([this](bool speaking) {
        if (device_state_ == kDeviceStateListening) {
            Schedule([this, speaking]() {
                if (speaking) {
                    voice_detected_ = true;
                } else {
                    voice_detected_ = false;
                }
            });
        }
    });

    wake_word_->Initialize(codec);
    wake_word_->OnWakeWordDetected([this](const std::string& wake_word) {
        Schedule([this, &wake_word]() {
            if (!protocol_) {
                return;
            }

            if (device_state_ == kDeviceStateIdle) {
                wake_word_->EncodeWakeWordData();

                if (!protocol_->IsAudioChannelOpened()) {
                    SetDeviceState(kDeviceStateConnecting);
                    if (!protocol_->OpenAudioChannel()) {
                        wake_word_->StartDetection();
                        return;
                    }
                }

                ESP_LOGI(TAG, "Wake word detected: %s", wake_word.c_str());
                // Play the pop up sound to indicate the wake word is detected
                // And wait 60ms to make sure the queue has been processed by audio task
                ResetDecoder();
                PlaySound(Lang::Sounds::P3_POPUP);
                vTaskDelay(pdMS_TO_TICKS(60));
                SetListeningMode(aec_mode_ == kAecOff ? kListeningModeAutoStop : kListeningModeRealtime);
            } else if (device_state_ == kDeviceStateSpeaking) {
                AbortSpeaking(kAbortReasonWakeWordDetected);
            } else if (device_state_ == kDeviceStateActivating) {
                SetDeviceState(kDeviceStateIdle);
            }
        });
    });
    wake_word_->StartDetection();
    //初始化离线语音唤醒
    MyUart_.Initialize();
    // Wait for the new version check to finish
    xEventGroupWaitBits(event_group_, CHECK_NEW_VERSION_DONE_EVENT, pdTRUE, pdFALSE, portMAX_DELAY);
    SetDeviceState(kDeviceStateIdle);

    has_server_time_ = ota.HasServerTime();
    if (protocol_started) {
        std::string message = std::string(Lang::Strings::VERSION) + ota.GetEsp32CurrentVersion();
        display->ShowNotification(message.c_str());
        display->SetChatMessage("system", "");
        // Play the success sound to indicate the device is ready
        ResetDecoder();
        PlaySound(Lang::Sounds::P3_SUCCESS);
    }
    xTaskCreate([](void* arg) {
        Application* app = static_cast<Application*>(arg);
        auto display = Board::GetInstance().GetDisplay();
        while (true) {
            if(app->ping_flag==1){
                app->ping_flag = 0;
                display->ShowAskContainer();
            }
            else if(app->ping_flag==2){
                app->ping_flag = 0;
                display->ShowVolContainer();
            }
            else if (huanxingci) {
                huanxingci = false;  // 清除标志，防止重复触发
                app->clap_flag = false;
                app->sound_control = false;
                app->eight_dance = false;
                app->OnWakeWordTriggered();  // 模拟唤醒流程
            }
            else{
                switch (wakeword_steps)
                {
                case 0x01:
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_START_LEARN);
                    wakeword_steps= 0;
                    break;
                case 0x02:
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_LEARN_FAILED);
                    wakeword_steps= 0;
                    break;
                case 0x03:
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_LEARN_SUCCESS);
                    wakeword_steps= 0;
                    break;
                case 0x05:
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_LERN_QUIT);
                    wakeword_steps= 0;
                    break;
                case 0x06:
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_SAY_AGAIN);
                    wakeword_steps= 0;
                    break;
                case 0x07:
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_RESET_LEARN);
                    wakeword_steps= 0;
                    break;
                case 0x09:
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_DELETE_SUCCESS);
                    wakeword_steps= 0;
                    break;
                default:
                    wakeword_steps= 0;
                    break;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(50));  // 每100ms检查一次
        }
        vTaskDelete(NULL);
    }, "wake_word_check", 1024, this, 11, nullptr);

    // Print heap stats
    SystemInfo::PrintHeapStats();
    // Settings settings("network", true);
    // settings.SetInt("type", 1);
    // Enter the main event loop
    MainEventLoop();
}

void Application::Start_TEST0() {
    vTaskDelay(pdMS_TO_TICKS(1000));
    adc_mutex_init();
    MyUart_.Initialize();
    gpio_config_t gpio_cfg = {
        .pin_bit_mask = (1ULL << GPIO_NUM_21) | (1ULL << GPIO_NUM_0),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&gpio_cfg));
    gpio_set_level(GPIO_NUM_21, 0); 
    gpio_set_level(GPIO_NUM_0, 0); 
    auto& board = Board::GetInstance(); 
    auto codec = board.GetAudioCodec();
    opus_decoder_ = std::make_unique<OpusDecoderWrapper>(codec->output_sample_rate(), 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_ = std::make_unique<OpusEncoderWrapper>(16000, 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_->SetComplexity(0);
    if (codec->input_sample_rate() != 16000) {
        input_resampler_.Configure(codec->input_sample_rate(), 16000);
        reference_resampler_.Configure(codec->input_sample_rate(), 16000);
    }
    codec->Start();
    xTaskCreate([](void* arg) {
        Application* app = (Application*)arg;
        app->AudioLoop();
        vTaskDelete(NULL);
    }, "audio_loop", 4096 * 2, this, 8, &audio_loop_task_handle_);
    esp_timer_start_periodic(clock_timer_handle_, 1000000);
    audio_processor_->Initialize(codec);
    audio_processor_->OnOutput([this](std::vector<int16_t>&& data) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                ESP_LOGW(TAG, "Too many audio packets in queue, drop the newest packet");
                return;
            }
        }
        background_task_->Schedule([this, data = std::move(data)]() mutable {
            opus_encoder_->Encode(std::move(data), [this](std::vector<uint8_t>&& opus) {
                AudioStreamPacket packet;
                packet.payload = std::move(opus);
                std::lock_guard<std::mutex> lock(mutex_);
                if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                    ESP_LOGW(TAG, "Too many audio packets in queue, drop the oldest packet");
                    audio_send_queue_.pop_front();
                }
                audio_send_queue_.emplace_back(std::move(packet));
                xEventGroupSetBits(event_group_, SEND_AUDIO_EVENT);
            });
        });
    });
    audio_processor_->OnVadStateChange([this](bool speaking) {
        if (device_state_ == kDeviceStateListening) {
            Schedule([this, speaking]() {
                if (speaking) {
                    voice_detected_ = true;
                } else {
                    voice_detected_ = false;
                }
            });
        }
    });
    ROBOT_.si1init();
    ROBOT_.si2init();
    xTaskCreate([](void* arg) {
        Application* app = static_cast<Application*>(arg);
        uint8_t mac[6];
        esp_efuse_mac_get_default(mac);
        char mac_str[18];
        snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
        auto app_desc = esp_app_get_description();
        // Check if there is a new firmware version available
        std::string esp32_current_version_ = app_desc->version;
        std::string cw32_current_version_ = ROBOT_.getCurrentVersion();
        usb_serial_jtag_driver_config_t usb_serial_jtag_config = {
            .tx_buffer_size = 1024,
            .rx_buffer_size = 1024,
        };

        ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_serial_jtag_config));
        // Configure a temporary buffer for the incoming data
        char *data = (char *) malloc(1024);
        if (data == NULL) {
            return;
        }
        while (true) {
            int len = usb_serial_jtag_read_bytes(data, (1024 - 1), 20 / portTICK_PERIOD_MS);
            if (len > 0) {
                data[len] = '\0'; 
                if (strcmp((char*)data, "test1") == 0){
                    std::string board_json =
                        std::string("{\"type\":\"") + "test1" +
                        "\",\"flag\":\"" + "success" +
                        "\",\"MAC\":\"" + mac_str +
                        "\",\"esp32_version\":\"" + esp32_current_version_ +
                        "\",\"cw32_version\":\"" + cw32_current_version_ +
                        "\"}";
                    printf("%s\r\n", board_json.c_str());
                }else if(strcmp(data, "test2") == 0){
                    if(ROBOT_.getcharging()){
                        std::string board_json =
                            std::string("{\"type\":\"") + "test2" +
                            "\",\"flag\":\"" + "success" +
                            "\"}";
                        printf("%s\r\n", board_json.c_str());
                    }else{
                        std::string board_json =
                            std::string("{\"type\":\"") + "test2" +
                            "\",\"flag\":\"" + "failed" +
                            "\"}";
                        printf("%s\r\n", board_json.c_str());
                    }
                }else if(strcmp(data, "test4") == 0){
                    ROBOT_.move_forward(40);
                    vTaskDelay(pdMS_TO_TICKS(1000)); 
                    uint8_t s1 = ROBOT_.getsi1speed();
                    uint8_t s2 = ROBOT_.getsi2speed();
                    if ((s1 > 0 && s1 < 70) && (s2 > 0 && s2 < 70))
                    {
                        std::string board_json =
                            std::string("{\"type\":\"") + "test4" +
                            "\",\"flag\":\"" + "success" +
                            "\",\"s1\":\"" + std::to_string(s1)+
                            "\",\"s2\":\"" + std::to_string(s2) +
                            "\"}";
                        printf("%s\r\n", board_json.c_str());
                    }else{
                        std::string board_json =
                            std::string("{\"type\":\"") + "test4" +
                            "\",\"flag\":\"" + "failed" +
                            "\",\"s1\":\"" + std::to_string(s1)+
                            "\",\"s2\":\"" + std::to_string(s2) +
                            "\"}";
                        printf("%s\r\n", board_json.c_str());
                    }
                }else if(strcmp(data, "test5") == 0){
                    ROBOT_.move_stop();
                    huanxingci = false;
                    const int max_wait_ms = 30000;           // 最大等待时间：30秒
                    const int interval_ms = 1000;             // 检测间隔
                    int waited_ms = 0;
                    gpio_set_level(GPIO_NUM_0, 0); 
                    while (waited_ms < max_wait_ms) {
                        gpio_set_level(GPIO_NUM_0, 1);
                        vTaskDelay(pdMS_TO_TICKS(800)); 
                        if (huanxingci) {
                            huanxingci = false;
                            std::string board_json =
                                std::string("{\"type\":\"") + "test5" +
                                "\",\"flag\":\"" + "success" +
                                "\"}";
                            printf("%s\r\n", board_json.c_str());
                            break;
                        }
                        gpio_set_level(GPIO_NUM_0, 0); 
                        vTaskDelay(pdMS_TO_TICKS(500));
                        waited_ms += interval_ms;
                    }

                    if (waited_ms >= max_wait_ms) {
                        std::string board_json =
                            std::string("{\"type\":\"") + "test5" +
                            "\",\"flag\":\"" + "failed" +
                            "\"}";
                        printf("%s\r\n", board_json.c_str());
                    }
                }else if(strcmp(data, "test6") == 0){
                    gpio_set_level(GPIO_NUM_21, 0);
                    const int max_wait_ms = 30000;           // 最大等待时间：30秒
                    const int interval_ms = 1000;             // 检测间隔
                    int waited_ms = 0;
                    while (waited_ms < max_wait_ms) {
                        gpio_set_level(GPIO_NUM_21, 1);
                        vTaskDelay(pdMS_TO_TICKS(500));
                        if (adc_volume>40) {
                            std::string board_json =
                                std::string("{\"type\":\"") + "test6" +
                                "\",\"flag\":\"" + "success" +
                                "\"}";
                            printf("%s\r\n", board_json.c_str());
                            break;
                        }
                        vTaskDelay(pdMS_TO_TICKS(500));
                        gpio_set_level(GPIO_NUM_21, 0);
                        waited_ms += interval_ms;
                    }

                    if (waited_ms >= max_wait_ms) {
                        std::string board_json =
                            std::string("{\"type\":\"") + "test6" +
                            "\",\"flag\":\"" + "failed" +
                            "\"}";
                        printf("%s\r\n", board_json.c_str());
                    }
                    
                }else if(strcmp(data, "test7") == 0){
                    gpio_set_level(GPIO_NUM_21, 0);
                    app->StartLocalRecording();
                    gpio_set_level(GPIO_NUM_21, 1);
                    vTaskDelay(pdMS_TO_TICKS(1300)); 
                    app->StopLocalRecording();
                    app->PlayLocalRecording();
                }else if(strcmp(data, "success") == 0){
                    Settings mode("test",true);
                    mode.SetInt("mode", 1);
                    app->Reboot();
                }
            
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
     vTaskDelete(NULL);
    }, "wake_word_check", 10240, this, 11, nullptr);
    MainEventLoop();

}
void Application::Start_TEST1() {

    vTaskDelay(pdMS_TO_TICKS(1000));
    adc_mutex_init();
    auto& board = Board::GetInstance();
    SetDeviceState(kDeviceStateStarting);
    MyUart_.Initialize();
    /* Setup the display */
    auto display = board.GetDisplay();
    ROBOT_.init();  
    auto codec = board.GetAudioCodec();
    opus_decoder_ = std::make_unique<OpusDecoderWrapper>(codec->output_sample_rate(), 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_ = std::make_unique<OpusEncoderWrapper>(16000, 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_->SetComplexity(0);

    if (codec->input_sample_rate() != 16000) {
        input_resampler_.Configure(codec->input_sample_rate(), 16000);
        reference_resampler_.Configure(codec->input_sample_rate(), 16000);
    }
    codec->Start();
    xTaskCreate([](void* arg) {
        Application* app = (Application*)arg;
        app->AudioLoop();
        vTaskDelete(NULL);
    }, "audio_loop", 4096 * 2, this, 8, &audio_loop_task_handle_);


    /* Start the clock timer to update the status bar */
    esp_timer_start_periodic(clock_timer_handle_, 1000000);
    audio_processor_->Initialize(codec);
    audio_processor_->OnOutput([this](std::vector<int16_t>&& data) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                ESP_LOGW(TAG, "Too many audio packets in queue, drop the newest packet");
                return;
            }
        }
        background_task_->Schedule([this, data = std::move(data)]() mutable {
            opus_encoder_->Encode(std::move(data), [this](std::vector<uint8_t>&& opus) {
                AudioStreamPacket packet;
                packet.payload = std::move(opus);
                std::lock_guard<std::mutex> lock(mutex_);
                if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                    ESP_LOGW(TAG, "Too many audio packets in queue, drop the oldest packet");
                    audio_send_queue_.pop_front();
                }
                audio_send_queue_.emplace_back(std::move(packet));
                xEventGroupSetBits(event_group_, SEND_AUDIO_EVENT);
            });
        });
    });
    audio_processor_->OnVadStateChange([this](bool speaking) {
        if (device_state_ == kDeviceStateListening) {
            Schedule([this, speaking]() {
                if (speaking) {
                    voice_detected_ = true;
                } else {
                    voice_detected_ = false;
                }
            });
        }
    });
    // xEventGroupWaitBits(event_group_, CHECK_NEW_VERSION_DONE_EVENT, pdTRUE, pdFALSE, portMAX_DELAY);
    // SetDeviceState(kDeviceStateIdle);
    xTaskCreate([](void* arg) {
        Application* app = static_cast<Application*>(arg);
        auto& wifi_station = WifiStation::GetInstance();
        auto display = Board::GetInstance().GetDisplay();
        auto codec = Board::GetInstance().GetAudioCodec();
        char buffer1[64];
        char buffer2[64];
        int mode = 0;
        uart_config_t uart_config = {
            .baud_rate = 115200,          // 你模块的默认波特率
            .data_bits = UART_DATA_8_BITS,
            .parity    = UART_PARITY_DISABLE,
            .stop_bits = UART_STOP_BITS_1,
            .source_clk = UART_SCLK_DEFAULT,
        };
        uart_driver_install(UART_NUM_1, 1024 * 2, 0, 100, NULL, ESP_INTR_FLAG_IRAM);
        uart_param_config(UART_NUM_1, &uart_config);
        uart_set_pin(UART_NUM_1, 21, 20, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        ROBOT_.eye_mode(1);
        while (true) {
            if (mode ==0)
            {   
                app->PlaySound(Lang::Sounds::P3_STAR_1);
                mode =1;
            }
            else if (mode ==2) {
                wifi_station.OnScanBegin([]() {
                    auto display = Board::GetInstance().GetDisplay();
                    display->ShowNotification(Lang::Strings::SCANNING_WIFI, 30000);
                });
                wifi_station.OnConnect([](const std::string& ssid) {
                    auto display = Board::GetInstance().GetDisplay();
                    std::string notification = Lang::Strings::CONNECT_TO;
                    notification += ssid;
                    notification += "...";
                    display->ShowNotification(notification.c_str(), 30000);
                });
                wifi_station.OnConnected([](const std::string& ssid) {
                    auto display = Board::GetInstance().GetDisplay();
                    std::string notification = Lang::Strings::CONNECTED_TO;
                    notification += ssid;
                    display->ShowNotification(notification.c_str(), 30000);
                });
                wifi_station.Start();
                if (!wifi_station.WaitForConnected(30 * 1000)) {
                    wifi_station.Stop();
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_BATTERY_LOW);
                    snprintf(buffer1, sizeof(buffer1), "测试失败");
                    display->SetAskMessage("system", buffer1);
                    snprintf(buffer2, sizeof(buffer2), "A:重新测试");
                    display->SetAnswerMessage("system", buffer2,0);
                    while (true)
                    {
                        if (app->left_flag)
                        {
                            app->left_flag = false;    
                            mode =2; 
                            break;
                        }
                        vTaskDelay(pdMS_TO_TICKS(100)); 
                    }
                    continue;
                }
                while (true){
                    snprintf(buffer1, sizeof(buffer1), "信号%d",wifi_station.GetRssi());
                    display->SetAskMessage("system", buffer1);
                    if (wifi_station.GetRssi() > (-70)){
                        app->ResetDecoder();
                        app->PlaySound(Lang::Sounds::P3_SUCCESS);
                        mode = 3;
                        break;
                    }else{
                        snprintf(buffer1, sizeof(buffer1), "测试失败");
                        display->SetAskMessage("system", buffer1);
                        app->ResetDecoder();
                        app->PlaySound(Lang::Sounds::P3_BATTERY_LOW);
                        snprintf(buffer2, sizeof(buffer2), "A:重新测试");
                        display->SetAnswerMessage("system", buffer2,0);
                        while (true)
                        {
                            if (app->left_flag)
                            {
                                app->left_flag = false;     
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }
                    }
                }
            }
            else if (mode ==1) {
                while (true)
                {
                    const int baud_list[] = {115200, 921600, 460800, 230400, 57600, 38400, 19200, 9600};
                    const char* at_cmd = "AT\r\n";
                    const int max_attempts = sizeof(baud_list) / sizeof(baud_list[0]);

                    for (int i = 0; i < max_attempts; ++i) {
                        int baud = baud_list[i];
                        uart_set_baudrate(UART_NUM_1, baud);
                        uart_flush(UART_NUM_1);
                        vTaskDelay(pdMS_TO_TICKS(100));

                        uart_write_bytes(UART_NUM_1, at_cmd, strlen(at_cmd));
                        vTaskDelay(pdMS_TO_TICKS(2000));  // 等待模块响应

                        uint8_t resp[128] = {0};
                        int len = uart_read_bytes(UART_NUM_1, resp, sizeof(resp) - 1, pdMS_TO_TICKS(500));
                        if (len > 0) {
                            resp[len] = '\0';
                            if (strstr((char*)resp, "OK")) {
                                break;
                            }
                        }
                    }   
        
                    vTaskDelay(pdMS_TO_TICKS(500));  
                    char* cmd = "AT+CSQ\r\n";
                    uart_write_bytes(UART_NUM_1, cmd, strlen(cmd));
                    vTaskDelay(pdMS_TO_TICKS(3000));
                    uint8_t data[1024] = {0};
                    int len = uart_read_bytes(UART_NUM_1, data, 1024 - 1, pdMS_TO_TICKS(2000));
                    if (len > 0) {
                        data[len] = 0; // 添加字符串结束符
                        char* csq_ptr = strstr((char*)data, "+CSQ:");
                        if (csq_ptr) {
                            int rssi = 0, ber = 0;
                            if (sscanf(csq_ptr, "+CSQ: %d,%d", &rssi, &ber) == 2) {
                                if (rssi >= 25 && rssi <= 31){
                                    app->ResetDecoder();
                                    app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                    mode = 2;
                                    break;
                                }else if(rssi >= 15 && rssi <= 24) {
                                    snprintf(buffer1, sizeof(buffer1), "csq:%d",rssi);
                                    display->SetAskMessage("system", buffer1);
                                    snprintf(buffer2, sizeof(buffer2), "A:重新测试 B:通过测试");
                                    display->SetAnswerMessage("system", buffer2,0);
                                    while (true)
                                    {
                                        if (app->left_flag)
                                        {
                                            app->left_flag = false;
                                            break;
                                        }
                                        if (app->right_flag)
                                        {
                                            app->right_flag = false;
                                            app->ResetDecoder();
                                            app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                            mode = 2;
                                            break;
                                        }
                                        vTaskDelay(pdMS_TO_TICKS(100)); 
                                    }
                                    if(mode==2){
                                        break;
                                    }
                                }
                            } else {
                                display->SetAskMessage("system", "解析失败");
                            }
                        } 
                    } 
                    snprintf(buffer1, sizeof(buffer1), "测试失败");
                    display->SetAskMessage("system", buffer1);
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_BATTERY_LOW);
                    snprintf(buffer2, sizeof(buffer2), "A:重新测试");
                    display->SetAnswerMessage("system", buffer2,0);
                    while (true)
                    {
                        if (app->left_flag)
                        {
                            app->left_flag = false;
                            break;
                        }
                        vTaskDelay(pdMS_TO_TICKS(100)); 
                    }
                }
            }
            else if (mode ==3) {
                ROBOT_.move_forward(100);
                vTaskDelay(pdMS_TO_TICKS(1000));
                ROBOT_.move_stop();
                vTaskDelay(pdMS_TO_TICKS(500));
                ROBOT_.move_backward(100);
                vTaskDelay(pdMS_TO_TICKS(1000));
                ROBOT_.move_stop();
                mode = 4;

            }   
            else if (mode ==4) {
                snprintf(buffer1, sizeof(buffer1), "测试完成");
                snprintf(buffer2, sizeof(buffer2), "A:重新测试 B:进入下一测试");
                display->SetAskMessage("system", buffer1);
                display->SetAnswerMessage("system", buffer2,0);
                while (true)
                {
                    if (app->left_flag)
                    {
                        app->left_flag = false;
                        mode = 0;
                        break;
                    }else if(app->right_flag)
                    {
                        app->right_flag = false;
                        Settings mode("test",true);
                        mode.SetInt("mode", 2);
                        app->Reboot();
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(100)); 
                }
            }
            vTaskDelay(pdMS_TO_TICKS(100));  // 每100ms检查一次
        }
        vTaskDelete(NULL);
    }, "wake_word_check", 10240, this, 11, nullptr);
    MainEventLoop();
}

void Application::Start_TEST2() {

    vTaskDelay(pdMS_TO_TICKS(1000));
    adc_mutex_init();
    auto& board = Board::GetInstance();
    SetDeviceState(kDeviceStateStarting);
    MyUart_.Initialize();
    /* Setup the display */
    auto display = board.GetDisplay();
    ROBOT_.init();  
    auto codec = board.GetAudioCodec();
    opus_decoder_ = std::make_unique<OpusDecoderWrapper>(codec->output_sample_rate(), 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_ = std::make_unique<OpusEncoderWrapper>(16000, 1, OPUS_FRAME_DURATION_MS);
    opus_encoder_->SetComplexity(0);

    if (codec->input_sample_rate() != 16000) {
        input_resampler_.Configure(codec->input_sample_rate(), 16000);
        reference_resampler_.Configure(codec->input_sample_rate(), 16000);
    }
    codec->Start();
    xTaskCreate([](void* arg) {
        Application* app = (Application*)arg;
        app->AudioLoop();
        vTaskDelete(NULL);
    }, "audio_loop", 4096 * 2, this, 8, &audio_loop_task_handle_);


    /* Start the clock timer to update the status bar */
    esp_timer_start_periodic(clock_timer_handle_, 1000000);
    audio_processor_->Initialize(codec);
    audio_processor_->OnOutput([this](std::vector<int16_t>&& data) {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                ESP_LOGW(TAG, "Too many audio packets in queue, drop the newest packet");
                return;
            }
        }
        background_task_->Schedule([this, data = std::move(data)]() mutable {
            opus_encoder_->Encode(std::move(data), [this](std::vector<uint8_t>&& opus) {
                AudioStreamPacket packet;
                packet.payload = std::move(opus);
                std::lock_guard<std::mutex> lock(mutex_);
                if (audio_send_queue_.size() >= MAX_AUDIO_PACKETS_IN_QUEUE) {
                    ESP_LOGW(TAG, "Too many audio packets in queue, drop the oldest packet");
                    audio_send_queue_.pop_front();
                }
                audio_send_queue_.emplace_back(std::move(packet));
                xEventGroupSetBits(event_group_, SEND_AUDIO_EVENT);
            });
        });
    });
    audio_processor_->OnVadStateChange([this](bool speaking) {
        if (device_state_ == kDeviceStateListening) {
            Schedule([this, speaking]() {
                if (speaking) {
                    voice_detected_ = true;
                } else {
                    voice_detected_ = false;
                }
            });
        }
    });
    // xEventGroupWaitBits(event_group_, CHECK_NEW_VERSION_DONE_EVENT, pdTRUE, pdFALSE, portMAX_DELAY);
    // SetDeviceState(kDeviceStateIdle);
    xTaskCreate([](void* arg) {
        Application* app = static_cast<Application*>(arg);
        auto& wifi_station = WifiStation::GetInstance();
        auto display = Board::GetInstance().GetDisplay();
        auto codec = Board::GetInstance().GetAudioCodec();
        char buffer1[64];
        char buffer2[64];
        int mode = 0;
        uart_config_t uart_config = {
            .baud_rate = 115200,          // 你模块的默认波特率
            .data_bits = UART_DATA_8_BITS,
            .parity    = UART_PARITY_DISABLE,
            .stop_bits = UART_STOP_BITS_1,
            .source_clk = UART_SCLK_DEFAULT,
        };
        uart_driver_install(UART_NUM_1, 1024 * 2, 0, 100, NULL, ESP_INTR_FLAG_IRAM);
        uart_param_config(UART_NUM_1, &uart_config);
        uart_set_pin(UART_NUM_1, 21, 20, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
        ROBOT_.eye_mode(3);
        snprintf(buffer1, sizeof(buffer1), "老化测试");
        display->SetAskMessage("system", buffer1);  
        int mode_flag = 0;
        while (true){
            if (app->left_flag)
            {
                mode_flag = 0;
                break;
            }else if(app->middle_flag)
            {
                mode_flag = 1;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100)); 
        }
        while (true) {
            if (mode_flag ==1)
            {  
                ROBOT_.eye_mode(1);
                TickType_t start_tick = xTaskGetTickCount();
                const TickType_t timeout_ticks = pdMS_TO_TICKS(1200000); 
                while (true)
                {   
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_YONG1);
                    ROBOT_.move_forward(75);
                    vTaskDelay(pdMS_TO_TICKS(6000)); 
                    ROBOT_.move_stop();
                    vTaskDelay(pdMS_TO_TICKS(2000));
                    ROBOT_.move_backward(75);
                    vTaskDelay(pdMS_TO_TICKS(6000)); 
                    ROBOT_.move_stop();
                    vTaskDelay(pdMS_TO_TICKS(2000));
                    app->ResetDecoder();
                    app->PlaySound(Lang::Sounds::P3_YONG2);
                    ROBOT_.move_forward(75);
                    vTaskDelay(pdMS_TO_TICKS(6000)); 
                    ROBOT_.move_stop();
                    vTaskDelay(pdMS_TO_TICKS(2000));
                    ROBOT_.move_backward(75);
                    vTaskDelay(pdMS_TO_TICKS(6000)); 
                    ROBOT_.move_stop();
                    vTaskDelay(pdMS_TO_TICKS(2000));
                    TickType_t elapsed = xTaskGetTickCount() - start_tick;
                    if (elapsed >= timeout_ticks) {
                        break;
                    }
                    mode_flag =0;
                }
                
            }
            else if (mode_flag ==0) {
                snprintf(buffer1, sizeof(buffer1), "测试完成,请按中间按键检验。");
                display->SetAskMessage("system", buffer1); 
                int toggle = 0;  // 用于切换打印
                TickType_t lastWake = xTaskGetTickCount();
                while (true)
                {
                    if (app->middle_flag)
                    {
                        app->middle_flag = false;
                        break;
                    }

                    // 每 500ms 打印一次 1/2
                    if (xTaskGetTickCount() - lastWake >= pdMS_TO_TICKS(200))
                    {
                        ROBOT_.eye_mode(toggle);
                        toggle = (toggle == 0) ? 3 : 0;  // 切换 1 / 2
                        lastWake = xTaskGetTickCount();
                    }

                    vTaskDelay(pdMS_TO_TICKS(100));  // 小步延时，避免CPU占用过高，同时保证快速检测 middle_flag
                }
                while (true) {
                    if (mode ==0)
                    {   
                        snprintf(buffer1, sizeof(buffer1), "测试1:唤醒词");
                        display->SetAskMessage("system", buffer1);
                        while (true)
                        {
                            if (huanxingci) {
                                huanxingci = false;
                                mode = 1;
                                app->ResetDecoder();
                                app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }  
                    }
                    else if (mode ==1) {
                        snprintf(buffer1, sizeof(buffer1), "测试2:眨眼");
                        snprintf(buffer2, sizeof(buffer2), "A:重新测试  B:下一步测试");
                        display->SetAskMessage("system", buffer1);
                        vTaskDelay(pdMS_TO_TICKS(1000)); 
                        ROBOT_.eye_mode(1);
                        vTaskDelay(pdMS_TO_TICKS(1000)); 
                        ROBOT_.eye_mode(2);
                        vTaskDelay(pdMS_TO_TICKS(1000)); 
                        display->SetAnswerMessage("system", buffer2,0);
                        while (true)
                        {
                            if (app->left_flag)
                            {
                                app->left_flag = false;
                                mode = 1;
                                break;
                            }else if(app->right_flag)
                            {
                                app->right_flag = false;
                                app->ResetDecoder();
                                app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                mode = 2;
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }
                    }
                    else if (mode ==2) {
                        snprintf(buffer1, sizeof(buffer1), "测试3:音频测试");
                        snprintf(buffer2, sizeof(buffer2), "按下中间按键开始测试");
                        display->SetAskMessage("system", buffer1);
                        display->SetAnswerMessage("system", buffer2,0);
                        bool success = false; 
                        while (true)
                        {
                            if (app->middle_flag)
                            {
                                app->middle_flag = false;
                                snprintf(buffer2, sizeof(buffer2), "请说话");
                                display->SetAnswerMessage("system", buffer2,0);
                                app->StartLocalRecording();
                                vTaskDelay(pdMS_TO_TICKS(3000)); 
                                app->StopLocalRecording();
                                // 播放录音
                                app->PlayLocalRecording();
                                snprintf(buffer2, sizeof(buffer2), "A:重新测试  B:下一步测试");
                                display->SetAnswerMessage("system", buffer2,0);
                                while (true)
                                {
                                    if (app->left_flag)
                                    {
                                        app->left_flag = false;
                                        mode = 2;
                                        snprintf(buffer2, sizeof(buffer2), "按下中间按键开始测试");
                                        display->SetAnswerMessage("system", buffer2,0);
                                        break;
                                    }else if(app->right_flag)
                                    {
                                        app->right_flag = false;
                                        success = true;
                                        mode = 3;
                                        app->ResetDecoder();
                                        app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                        break;
                                    }
                                    vTaskDelay(pdMS_TO_TICKS(100)); 
                                }

                            }
                            else if(success){
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }
                    }
                    else if (mode ==3) {
                        snprintf(buffer1, sizeof(buffer1), "测试4:WIFI");
                        display->SetAskMessage("system", buffer1);
                        wifi_station.OnScanBegin([]() {
                            auto display = Board::GetInstance().GetDisplay();
                            display->ShowNotification(Lang::Strings::SCANNING_WIFI, 30000);
                        });
                        wifi_station.OnConnect([](const std::string& ssid) {
                            auto display = Board::GetInstance().GetDisplay();
                            std::string notification = Lang::Strings::CONNECT_TO;
                            notification += ssid;
                            notification += "...";
                            display->ShowNotification(notification.c_str(), 30000);
                        });
                        wifi_station.OnConnected([](const std::string& ssid) {
                            auto display = Board::GetInstance().GetDisplay();
                            std::string notification = Lang::Strings::CONNECTED_TO;
                            notification += ssid;
                            display->ShowNotification(notification.c_str(), 30000);
                        });
                        wifi_station.Start();
                        if (!wifi_station.WaitForConnected(30 * 1000)) {
                            wifi_station.Stop();
                            app->ResetDecoder();
                            app->PlaySound(Lang::Sounds::P3_BATTERY_LOW);
                            snprintf(buffer1, sizeof(buffer1), "测试失败");
                            display->SetAskMessage("system", buffer1);
                            snprintf(buffer2, sizeof(buffer2), "A:重新测试");
                            display->SetAnswerMessage("system", buffer2,0);
                            while (true)
                            {
                                if (app->left_flag)
                                {
                                    app->left_flag = false;    
                                    mode =3; 
                                    break;
                                }
                                vTaskDelay(pdMS_TO_TICKS(100)); 
                            }
                            continue;
                        }
                        while (true){
                            snprintf(buffer1, sizeof(buffer1), "信号%d",wifi_station.GetRssi());
                            display->SetAskMessage("system", buffer1);
                            if (wifi_station.GetRssi() > (-70)){
                                app->ResetDecoder();
                                app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                mode = 4;
                                break;
                            }else{
                                snprintf(buffer1, sizeof(buffer1), "测试失败");
                                display->SetAskMessage("system", buffer1);
                                app->ResetDecoder();
                                app->PlaySound(Lang::Sounds::P3_BATTERY_LOW);
                                snprintf(buffer2, sizeof(buffer2), "A:重新测试");
                                display->SetAnswerMessage("system", buffer2,0);
                                while (true)
                                {
                                    if (app->left_flag)
                                    {
                                        app->left_flag = false;     
                                        break;
                                    }
                                    vTaskDelay(pdMS_TO_TICKS(100)); 
                                }
                            }
                        }
                    }
                    else if (mode ==4) {
                        while (true)
                        {
                            const int baud_list[] = {115200, 921600, 460800, 230400, 57600, 38400, 19200, 9600};
                            const char* at_cmd = "AT\r\n";
                            const int max_attempts = sizeof(baud_list) / sizeof(baud_list[0]);

                            for (int i = 0; i < max_attempts; ++i) {
                                int baud = baud_list[i];
                                uart_set_baudrate(UART_NUM_1, baud);
                                uart_flush(UART_NUM_1);
                                vTaskDelay(pdMS_TO_TICKS(100));

                                uart_write_bytes(UART_NUM_1, at_cmd, strlen(at_cmd));
                                vTaskDelay(pdMS_TO_TICKS(2000));  // 等待模块响应

                                uint8_t resp[128] = {0};
                                int len = uart_read_bytes(UART_NUM_1, resp, sizeof(resp) - 1, pdMS_TO_TICKS(500));
                                if (len > 0) {
                                    resp[len] = '\0';
                                    if (strstr((char*)resp, "OK")) {
                                        break;
                                    }
                                }
                            }   
                
                            vTaskDelay(pdMS_TO_TICKS(500));  
                            char* cmd = "AT+CSQ\r\n";
                            uart_write_bytes(UART_NUM_1, cmd, strlen(cmd));
                            vTaskDelay(pdMS_TO_TICKS(3000));
                            uint8_t data[1024] = {0};
                            int len = uart_read_bytes(UART_NUM_1, data, 1024 - 1, pdMS_TO_TICKS(2000));
                            if (len > 0) {
                                data[len] = 0; // 添加字符串结束符
                                char* csq_ptr = strstr((char*)data, "+CSQ:");
                                if (csq_ptr) {
                                    int rssi = 0, ber = 0;
                                    if (sscanf(csq_ptr, "+CSQ: %d,%d", &rssi, &ber) == 2) {
                                        printf("%d\r\n",rssi);
                                        if (rssi >= 21 && rssi <= 31){
                                            app->ResetDecoder();
                                            app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                            mode = 5;
                                            break;
                                        }else if(rssi >= 15 && rssi <= 20) {
                                            snprintf(buffer1, sizeof(buffer1), "csq:%d",rssi);
                                            display->SetAskMessage("system", buffer1);
                                            snprintf(buffer2, sizeof(buffer2), "A:重新测试 B:通过测试");
                                            display->SetAnswerMessage("system", buffer2,0);
                                            while (true)
                                            {
                                                if (app->left_flag)
                                                {
                                                    app->left_flag = false;
                                                    break;
                                                }
                                                if (app->right_flag)
                                                {
                                                    app->right_flag = false;
                                                    app->ResetDecoder();
                                                    app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                                    mode = 5;
                                                    break;
                                                }
                                                vTaskDelay(pdMS_TO_TICKS(100)); 
                                            }
                                            if(mode==5){
                                                break;
                                            }
                                        }
                                    } else {
                                        display->SetAskMessage("system", "解析失败");
                                    }
                                } 
                            } 
                            snprintf(buffer1, sizeof(buffer1), "测试失败");
                            display->SetAskMessage("system", buffer1);
                            app->ResetDecoder();
                            app->PlaySound(Lang::Sounds::P3_BATTERY_LOW);
                            snprintf(buffer2, sizeof(buffer2), "A:重新测试");
                            display->SetAnswerMessage("system", buffer2,0);
                            while (true)
                            {
                                if (app->left_flag)
                                {
                                    app->left_flag = false;
                                    break;
                                }
                                vTaskDelay(pdMS_TO_TICKS(100)); 
                            }
                        }              
                    }
                    else if (mode ==5) {
                        snprintf(buffer1, sizeof(buffer1), "测试4:声音传感器");
                        display->SetAskMessage("system", buffer1);      
                        snprintf(buffer2, sizeof(buffer2), "A:重新测试  B:下一步测试");
                        display->SetAnswerMessage("system", buffer2,0);
                        vTaskDelay(pdMS_TO_TICKS(3000)); 
                        display->ShowVolContainer();
                        while (true)
                        {
                            if (app->left_flag)
                            {
                                app->left_flag = false;
                                mode = 5;
                                break;
                            }else if(app->right_flag)
                            {
                                app->right_flag = false;
                                mode = 6;
                                display->ShowAskContainer();
                                app->ResetDecoder();
                                app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }
                    }
                    else if (mode ==6) {
                        snprintf(buffer1, sizeof(buffer1), "测试4:电机测试");
                        display->SetAskMessage("system", buffer1);     
                        snprintf(buffer2, sizeof(buffer2), "点击中间按键开始");
                        display->SetAnswerMessage("system", buffer2,0);
                        while (true)
                        {
                            if (app->middle_flag)
                            {
                                app->middle_flag = false;
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }

                        ROBOT_.move_forward(100);
                        vTaskDelay(pdMS_TO_TICKS(1500));
                        ROBOT_.move_stop();
                        vTaskDelay(pdMS_TO_TICKS(1000));
                        ROBOT_.move_backward(100);
                        vTaskDelay(pdMS_TO_TICKS(1500));
                        ROBOT_.move_stop();

                        snprintf(buffer2, sizeof(buffer2), "A:重新测试  B:下一步测试");
                        display->SetAnswerMessage("system", buffer2,0);
                        while (true)
                        {
                            if (app->left_flag)
                            {
                                app->left_flag = false;
                                mode = 6;
                                break;
                            }else if(app->right_flag)
                            {
                                app->right_flag = false;
                                mode = 7;
                                app->ResetDecoder();
                                app->PlaySound(Lang::Sounds::P3_SUCCESS);
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }
                    }   
                    else if (mode ==7) {
                        snprintf(buffer1, sizeof(buffer1), "测试完成");
                        snprintf(buffer2, sizeof(buffer2), "A:重新测试 B:进入下一测试");
                        display->SetAskMessage("system", buffer1);
                        display->SetAnswerMessage("system", buffer2,0);
                        while (true)
                        {
                            if (app->left_flag)
                            {
                                app->left_flag = false;
                                app->Reboot();
                                break;
                            }else if(app->right_flag)
                            {
                                app->right_flag = false;
                                Settings mode("test",true);
                                mode.SetInt("mode", 3);
                                app->Reboot();
                                break;
                            }
                            vTaskDelay(pdMS_TO_TICKS(100)); 
                        }
                    }
                    vTaskDelay(pdMS_TO_TICKS(100));  // 每100ms检查一次
                }                
                snprintf(buffer2, sizeof(buffer2), "A:不合格  B:合格");
                display->SetAnswerMessage("system", buffer2,0);
                while (true)
                {
                    if (app->left_flag)
                    {
                        mode_flag = 1;
                        break;
                    }else if(app->right_flag)
                    {
                        Settings mode("test",true);
                        mode.SetInt("mode", 3);
                        app->Reboot();
                        break;
                    }
                    vTaskDelay(pdMS_TO_TICKS(100)); 
                }
            }
            vTaskDelay(pdMS_TO_TICKS(100)); 
        }
        vTaskDelete(NULL);
    }, "wake_word_check", 10240, this, 11, nullptr);
    MainEventLoop();

}

void Application::Start_TEST3() {
    vTaskDelay(pdMS_TO_TICKS(2000));
    adc_mutex_init();
    auto& board = Board::GetInstance();
    SetDeviceState(kDeviceStateStarting);
    MyUart_.Initialize();
    /* Setup the display */
    auto display = board.GetDisplay(); 
    uint8_t mac[6];
    esp_efuse_mac_get_default(mac);
    char mac_str[18];
    snprintf(mac_str, sizeof(mac_str), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    usb_serial_jtag_driver_config_t usb_serial_jtag_config = {
        .tx_buffer_size = 1024,
        .rx_buffer_size = 1024,
    };

    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_serial_jtag_config));
    uart_config_t uart_config = {
        .baud_rate = 115200,     
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .source_clk = UART_SCLK_DEFAULT,
    };
    uart_driver_install(UART_NUM_1, 1024 * 2, 0, 100, NULL, ESP_INTR_FLAG_IRAM);
    uart_param_config(UART_NUM_1, &uart_config);
    uart_set_pin(UART_NUM_1, 21, 20, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    const int baud_list[] = {115200, 921600, 460800, 230400, 57600, 38400, 19200, 9600};
    const char* at_cmd = "AT\r\n";
    const int max_attempts = sizeof(baud_list) / sizeof(baud_list[0]);
    char imei[20] = "UNKNOWN";
    char iccid[24] = "UNKNOWN";
    bool guo = false;
    while (true){
        for (int i = 0; i < max_attempts; ++i) {
            int baud = baud_list[i];
            uart_set_baudrate(UART_NUM_1, baud);
            uart_flush(UART_NUM_1);
            vTaskDelay(pdMS_TO_TICKS(100));
            uart_write_bytes(UART_NUM_1, at_cmd, strlen(at_cmd));
            vTaskDelay(pdMS_TO_TICKS(2000));  // 等待模块响应
            uint8_t resp[128] = {0};
            int len = uart_read_bytes(UART_NUM_1, resp, sizeof(resp) - 1, pdMS_TO_TICKS(500));
            if (len > 0) {
                resp[len] = '\0';
                if (strstr((char*)resp, "OK")) {
                    guo = true;
                    break;
                }
            }
        }  
        if(guo){
            break;
        } 

        vTaskDelay(pdMS_TO_TICKS(500));  
    }
    char *data = (char *) malloc(1024);
    if (data == NULL) {
        return;
    }
    while (1){
        char* cmd = "AT+CGSN=1\r\n";
        uart_write_bytes(UART_NUM_1, cmd, strlen(cmd));
        vTaskDelay(pdMS_TO_TICKS(2000));
        int len = uart_read_bytes(UART_NUM_1, data, 1024 - 1, pdMS_TO_TICKS(2000));
        if (len > 0) {
            data[len] = 0; // 添加字符串结束符
            char *p = strstr((char*)data, "+CGSN:");
            if (p) {
                p += strlen("+CGSN:");
                while (*p && isspace((unsigned char)*p)) p++;
                sscanf(p, "%19s", imei);
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500));  
    }
    while(1){
        char *cmd = "AT+ICCID\r\n";
        uart_write_bytes(UART_NUM_1, cmd, strlen(cmd));
        vTaskDelay(pdMS_TO_TICKS(2000));
        int len = uart_read_bytes(UART_NUM_1, data, 1024 - 1, pdMS_TO_TICKS(2000));
        if (len > 0) {
            data[len] = 0; // 添加字符串结束符
            char *p = strstr((char*)data, "+ICCID:");
            if (p) {
                p += strlen("+ICCID:");
                while (*p && isspace((unsigned char)*p)) p++;
                sscanf(p, "%23s", iccid);
                break;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(500)); 
    }
    // Configure a temporary buffer for the incoming data
    ROBOT_.eye_mode(3);
    while (1) {
        int len = usb_serial_jtag_read_bytes(data, (1024 - 1), 20 / portTICK_PERIOD_MS);
        if (len > 0) {
            data[len] = '\0'; 
            cJSON *root = cJSON_Parse(data);
            if (root == NULL) {
                printf("Failed\r\n");
            }
            cJSON *sn = cJSON_GetObjectItem(root, "SN");
            if (cJSON_IsString(sn)) {
                Settings DATA1("user_data",true);
                DATA1.SetString("sn",sn->valuestring);
            }
            cJSON *IMEI = cJSON_GetObjectItem(root, "IMEI");
            if (cJSON_IsString(IMEI)) {
                Settings DATA2("user_data",true);
                DATA2.SetString("imei",IMEI->valuestring);
            }
            Settings DATA("user_data",true);
            std::string board_json = std::string("{\"MAC\":\"") + mac_str +
                "\",\"SN\":\"" + DATA.GetString("sn") +
                "\",\"IMEI\":\"" + DATA.GetString("imei") + 
                "\",\"4G_IMEI\":\"" + imei +
                "\",\"ICCID\":\"" + iccid +
                "\"}";
            printf("%s\r\n", board_json.c_str());
            cJSON_Delete(root);
            break;
        }
        if(middle_flag){
            Settings DATA("user_data",true);
            std::string board_json = std::string("{\"MAC\":\"") + mac_str +
                "\",\"SN\":\"" + DATA.GetString("sn") +
                "\",\"IMEI\":\"" + DATA.GetString("imei") + 
                "\"}";
            printf("%s\r\n", board_json.c_str());
            middle_flag = false;
        }
        vTaskDelay(pdMS_TO_TICKS(100)); 
    }
    while(1){
        if(right_flag)
        {
            Settings mode("test",true);
            mode.SetInt("mode", 4);
            Reboot();
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100)); 
    }    
}

void Application::OnClockTimer() {
    clock_ticks_++;

    if (!screen_lock)
    {
        auto display = Board::GetInstance().GetDisplay();
        display->UpdateStatusBar();
    }
    // Print the debug info every 10 seconds
    if (clock_ticks_ % 10 == 0) {
        // SystemInfo::PrintTaskCpuUsage(pdMS_TO_TICKS(1000));
        // SystemInfo::PrintTaskList();
        SystemInfo::PrintHeapStats();

        // If we have synchronized server time, set the status to clock "HH:MM" if the device is idle
        if (has_server_time_) {
            if (device_state_ == kDeviceStateIdle) {
                Schedule([this]() {
                    // Set status to clock "HH:MM"
                    time_t now = time(NULL);
                    char time_str[64];
                    strftime(time_str, sizeof(time_str), "%H:%M  ", localtime(&now));
                    Board::GetInstance().GetDisplay()->SetStatus(time_str);
                });
            }
        }
    }
}

// Add a async task to MainLoop
void Application::Schedule(std::function<void()> callback) {
    {
        std::lock_guard<std::mutex> lock(mutex_);
        main_tasks_.push_back(std::move(callback));
    }
    xEventGroupSetBits(event_group_, SCHEDULE_EVENT);
}

// The Main Event Loop controls the chat state and websocket connection
// If other tasks need to access the websocket or chat state,
// they should use Schedule to call this function
void Application::MainEventLoop() {
    // Raise the priority of the main event loop to avoid being interrupted by background tasks (which has priority 2)
    vTaskPrioritySet(NULL, 3);

    while (true) {
        auto bits = xEventGroupWaitBits(event_group_, SCHEDULE_EVENT | SEND_AUDIO_EVENT, pdTRUE, pdFALSE, portMAX_DELAY);

        if (bits & SEND_AUDIO_EVENT) {
            std::unique_lock<std::mutex> lock(mutex_);
            auto packets = std::move(audio_send_queue_);
            lock.unlock();
            for (auto& packet : packets) {
                if (!protocol_->SendAudio(packet)) {
                    break;
                }
            }
        }

        if (bits & SCHEDULE_EVENT) {
            std::unique_lock<std::mutex> lock(mutex_);
            auto tasks = std::move(main_tasks_);
            lock.unlock();
            for (auto& task : tasks) {
                task();
            }
        }
    }
}

// The Audio Loop is used to input and output audio data
void Application::AudioLoop() {
    auto codec = Board::GetInstance().GetAudioCodec();
    while (true) {
        OnAudioInput();
        if (codec->output_enabled()) {
            OnAudioOutput();
        }
    }
}

void Application::OnAudioOutput() {
    if (busy_decoding_audio_) {
        return;
    }

    auto now = std::chrono::steady_clock::now();
    auto codec = Board::GetInstance().GetAudioCodec();
    const int max_silence_seconds = 10;

    std::unique_lock<std::mutex> lock(mutex_);
    if (audio_decode_queue_.empty()) {
        // Disable the output if there is no audio data for a long time
        if (device_state_ == kDeviceStateIdle) {
            auto duration = std::chrono::duration_cast<std::chrono::seconds>(now - last_output_time_).count();
            if (duration > max_silence_seconds) {
                codec->EnableOutput(false);
            }
        }
        return;
    }

    auto packet = std::move(audio_decode_queue_.front());
    audio_decode_queue_.pop_front();
    lock.unlock();
    audio_decode_cv_.notify_all();

    // Synchronize the sample rate and frame duration
    SetDecodeSampleRate(packet.sample_rate, packet.frame_duration);

    busy_decoding_audio_ = true;
    if (!background_task_->Schedule([this, codec, packet = std::move(packet)]() mutable {
        busy_decoding_audio_ = false;
        if (aborted_) {
            return;
        }

        std::vector<int16_t> pcm;
        if (!opus_decoder_->Decode(std::move(packet.payload), pcm)) {
            return;
        }
        // Resample if the sample rate is different
        if (opus_decoder_->sample_rate() != codec->output_sample_rate()) {
            int target_size = output_resampler_.GetOutputSamples(pcm.size());
            std::vector<int16_t> resampled(target_size);
            output_resampler_.Process(pcm.data(), pcm.size(), resampled.data());
            pcm = std::move(resampled);
        }
        codec->OutputData(pcm);
        last_output_time_ = std::chrono::steady_clock::now();
    })) {
        busy_decoding_audio_ = false;
    }
}

void Application::OnAudioInput() {
    if (wake_word_->IsDetectionRunning()) {
        std::vector<int16_t> data;
        int samples = wake_word_->GetFeedSize();
        if (samples > 0) {
            if (ReadAudio(data, 16000, samples)) {
                wake_word_->Feed(data);
                return;
            }
        }
    }

    if (audio_processor_->IsRunning()) {
        std::vector<int16_t> data;
        int samples = audio_processor_->GetFeedSize();
        if (samples > 0) {
            if (ReadAudio(data, 16000, samples)) {
                audio_processor_->Feed(data);
                return;
            }
        }
    }

    if (is_recording_) {
        std::vector<int16_t> data;
        int samples = 16000 * OPUS_FRAME_DURATION_MS / 1000;
        if (ReadAudio(data, 16000, samples)) {
            background_task_->Schedule([this, data = std::move(data)]() mutable {
                opus_encoder_->Encode(std::move(data), [this](std::vector<uint8_t>&& opus) {
                    std::lock_guard<std::mutex> lock(mutex_);
                    local_recorded_opus_.push_back(std::move(opus));
                });
            });
            return;
        }
    }
    vTaskDelay(pdMS_TO_TICKS(OPUS_FRAME_DURATION_MS / 2));
}

void Application::StartLocalRecording() {
    std::lock_guard<std::mutex> lock(mutex_);
    local_recorded_opus_.clear();
    is_recording_ = true;
    ESP_LOGI(TAG, "Start local recording");
}

void Application::StopLocalRecording() {
    std::lock_guard<std::mutex> lock(mutex_);
    is_recording_ = false;
    ESP_LOGI(TAG, "Stop local recording");
}
void Application::PlayLocalRecording() {
    ResetDecoder();
    background_task_->Schedule([this]() {
        for (auto& opus : local_recorded_opus_) {
            AudioStreamPacket packet;
            packet.sample_rate = 16000;
            packet.frame_duration = OPUS_FRAME_DURATION_MS;
            packet.payload = std::move(opus);
            
            std::lock_guard<std::mutex> lock(mutex_);
            audio_decode_queue_.push_back(std::move(packet));
        }
        audio_decode_cv_.notify_all();
    });
}
bool Application::ReadAudio(std::vector<int16_t>& data, int sample_rate, int samples) {
    auto codec = Board::GetInstance().GetAudioCodec();
    if (!codec->input_enabled()) {
        return false;
    }

    if (codec->input_sample_rate() != sample_rate) {
        data.resize(samples * codec->input_sample_rate() / sample_rate);
        if (!codec->InputData(data)) {
            return false;
        }
        if (codec->input_channels() == 2) {
            auto mic_channel = std::vector<int16_t>(data.size() / 2);
            auto reference_channel = std::vector<int16_t>(data.size() / 2);
            for (size_t i = 0, j = 0; i < mic_channel.size(); ++i, j += 2) {
                mic_channel[i] = data[j];
                reference_channel[i] = data[j + 1];
            }
            auto resampled_mic = std::vector<int16_t>(input_resampler_.GetOutputSamples(mic_channel.size()));
            auto resampled_reference = std::vector<int16_t>(reference_resampler_.GetOutputSamples(reference_channel.size()));
            input_resampler_.Process(mic_channel.data(), mic_channel.size(), resampled_mic.data());
            reference_resampler_.Process(reference_channel.data(), reference_channel.size(), resampled_reference.data());
            data.resize(resampled_mic.size() + resampled_reference.size());
            for (size_t i = 0, j = 0; i < resampled_mic.size(); ++i, j += 2) {
                data[j] = resampled_mic[i];
                data[j + 1] = resampled_reference[i];
            }
        } else {
            auto resampled = std::vector<int16_t>(input_resampler_.GetOutputSamples(data.size()));
            input_resampler_.Process(data.data(), data.size(), resampled.data());
            data = std::move(resampled);
        }
    } else {
        data.resize(samples);
        if (!codec->InputData(data)) {
            return false;
        }
    }
    
    // 音频调试：发送原始音频数据
    if (audio_debugger_) {
        audio_debugger_->Feed(data);
    }
    
    return true;
}

void Application::AbortSpeaking(AbortReason reason) {
    ESP_LOGI(TAG, "Abort speaking");
    aborted_ = true;
    protocol_->SendAbortSpeaking(reason);
}

void Application::SetListeningMode(ListeningMode mode) {
    listening_mode_ = mode;
    SetDeviceState(kDeviceStateListening);
}

void Application::SetDeviceState(DeviceState state) {
    if (device_state_ == state) {
        return;
    }
    clock_ticks_ = 0;
    auto previous_state = device_state_;
    device_state_ = state;
    ESP_LOGI(TAG, "STATE: %s", STATE_STRINGS[device_state_]);
    // The state is changed, wait for all background tasks to finish
    background_task_->WaitForCompletion();

    auto& board = Board::GetInstance();
    auto display = board.GetDisplay();
    switch (state) {
        case kDeviceStateUnknown:
        case kDeviceStateIdle:
            ROBOT_.eye_mode(0);
            display->SetStatus(Lang::Strings::STANDBY);
            // display->SetChatMessage("system", "");
            display->SetEmotion("neutral");
            audio_processor_->Stop();
            wake_word_->StartDetection();
            break;
        case kDeviceStateConnecting:
            display->SetStatus(Lang::Strings::CONNECTING);
            display->SetEmotion("neutral");
            display->SetChatMessage("system", "");
            timestamp_queue_.clear();
            break;
        case kDeviceStateListening:
            ROBOT_.eye_mode(1);
            display->SetStatus(Lang::Strings::LISTENING);
            display->SetEmotion("neutral");
            // Update the IoT states before sending the start listening command
            display->SetChatMessage("system", "");
            // Make sure the audio processor is running
            if (!audio_processor_->IsRunning()) {
                // Send the start listening command
                protocol_->SendStartListening(listening_mode_,board.exclusive_mode,board.voice_id);
                if (previous_state == kDeviceStateSpeaking) {
                    audio_decode_queue_.clear();
                    audio_decode_cv_.notify_all();
                    // FIXME: Wait for the speaker to empty the buffer
                    vTaskDelay(pdMS_TO_TICKS(120));
                }
                opus_encoder_->ResetState();
                audio_processor_->Start();
                wake_word_->StopDetection();
            }
            break;
        case kDeviceStateSpeaking:
            ROBOT_.eye_mode(2);
            display->SetStatus(Lang::Strings::SPEAKING);

            if (listening_mode_ != kListeningModeRealtime) {
                audio_processor_->Stop();
                // Only AFE wake word can be detected in speaking mode
                wake_word_->StopDetection();
            }
            ResetDecoder();
            break;
        default:
            // Do nothing
            break;
    }
}

void Application::ResetDecoder() {
    std::lock_guard<std::mutex> lock(mutex_);
    opus_decoder_->ResetState();
    audio_decode_queue_.clear();
    audio_decode_cv_.notify_all();
    last_output_time_ = std::chrono::steady_clock::now();
    auto codec = Board::GetInstance().GetAudioCodec();
    codec->EnableOutput(true);
}

void Application::SetDecodeSampleRate(int sample_rate, int frame_duration) {
    if (opus_decoder_->sample_rate() == sample_rate && opus_decoder_->duration_ms() == frame_duration) {
        return;
    }

    opus_decoder_.reset();
    opus_decoder_ = std::make_unique<OpusDecoderWrapper>(sample_rate, 1, frame_duration);

    auto codec = Board::GetInstance().GetAudioCodec();
    if (opus_decoder_->sample_rate() != codec->output_sample_rate()) {
        ESP_LOGI(TAG, "Resampling audio from %d to %d", opus_decoder_->sample_rate(), codec->output_sample_rate());
        output_resampler_.Configure(opus_decoder_->sample_rate(), codec->output_sample_rate());
    }
}

void Application::UpdateIotStates() {
}

void Application::Reboot() {
    ESP_LOGI(TAG, "Rebooting...");
    esp_restart();
}

void Application::WakeWordInvoke(const std::string& wake_word) {
    if (device_state_ == kDeviceStateIdle) {
        ToggleChatState();
        Schedule([this, wake_word]() {
            if (protocol_) {
                protocol_->SendWakeWordDetected(wake_word); 
            }
        }); 
    } else if (device_state_ == kDeviceStateSpeaking) {
        Schedule([this]() {
            AbortSpeaking(kAbortReasonNone);
        });
    } else if (device_state_ == kDeviceStateListening) {   
        Schedule([this]() {
            if (protocol_) {
                protocol_->CloseAudioChannel();
            }
        });
    }
}

bool Application::CanEnterSleepMode() {
    if (device_state_ != kDeviceStateIdle) {
        return false;
    }

    if (protocol_ && protocol_->IsAudioChannelOpened()) {
        return false;
    }

    // Now it is safe to enter sleep mode
    return true;
}

void Application::SendMcpMessage(const std::string& payload) {
    Schedule([this, payload]() {
        if (protocol_) {
            protocol_->SendMcpMessage(payload);
        }
    });
}

void Application::SetAecMode(AecMode mode) {
    aec_mode_ = mode;
    Schedule([this]() {
        auto& board = Board::GetInstance();
        auto display = board.GetDisplay();
        switch (aec_mode_) {
        case kAecOff:
            audio_processor_->EnableDeviceAec(false);
            display->ShowNotification(Lang::Strings::RTC_MODE_OFF);
            break;
        case kAecOnServerSide:
            audio_processor_->EnableDeviceAec(false);
            display->ShowNotification(Lang::Strings::RTC_MODE_ON);
            break;
        case kAecOnDeviceSide:
            audio_processor_->EnableDeviceAec(true);
            display->ShowNotification(Lang::Strings::RTC_MODE_ON);
            break;
        }

        // If the AEC mode is changed, close the audio channel
        if (protocol_ && protocol_->IsAudioChannelOpened()) {
            protocol_->CloseAudioChannel();
        }
    });
}
