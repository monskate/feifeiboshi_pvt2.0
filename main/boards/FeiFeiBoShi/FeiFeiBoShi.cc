#include "dual_network_board.h"
#include "audio_codecs/es8311_audio_codec.h"
#include "display/oled_display.h"
#include "system_reset.h"
#include "application.h"
#include "button.h"
#include "mcp_server.h"
#include "settings.h"
#include "config.h"
#include "adc_battery.h"
#include "power_save_timer.h"
#include "font_awesome_symbols.h"
#include "assets/lang_config.h"
#include <driver/rtc_io.h>
#include <esp_sleep.h>
#include <esp_log.h>
#include <wifi_station.h>
#include <esp_log.h>
#include <esp_efuse_table.h>
#include <driver/i2c_master.h>
#include <esp_lcd_panel_ops.h>
#include <esp_lcd_panel_vendor.h>
#include "myicrobot.h"
#include <esp_lvgl_port.h>
#include "adc_sound.h"
#define TAG "FeiFeiBoShi"

LV_FONT_DECLARE(font_puhui_16_4);
LV_FONT_DECLARE(font_awesome_16_4);
typedef enum {
    BSP_ADC_BUTTON_LEFT,
    BSP_ADC_BUTTON_MIDDLE,
    BSP_ADC_BUTTON_RIGHT,
    BSP_ADC_BUTTON_NUM
} bsp_adc_button_t;
extern uint16_t adc_volume;
extern uint16_t claps_num;
extern bool claps_flag;
class FeiFeiBoShi : public DualNetworkBoard {
private:
    bool oled_connected = false;
    i2c_master_bus_handle_t codec_i2c_bus_;
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;
    AdcBatteryMonitor*power_manager_= nullptr;
    Display* display_ = nullptr;
    Button* adc_button_[BSP_ADC_BUTTON_NUM];
    adc_oneshot_unit_handle_t bsp_adc_handle = NULL;
    adc_cali_handle_t cali_handle = NULL;
    int time_f_b = 300;
    int time_l_r = 420;
    int speed_f_b = 100;
    int speed_l_r = 100;
    struct SoundRule {
        int threshold;
        std::string op;
        std::string action;
    };
    std::vector<SoundRule> sound_rules;
    struct clapRule {
        int threshold;
        std::string action;
    };
    std::vector<clapRule> clap_rules;
    bool first_oled = false;
    void InitializePowerManager() {
        power_manager_ = new AdcBatteryMonitor(bsp_adc_handle,cali_handle,10000,10000,GPIO_NUM_12);
        power_manager_->OnLowBatteryStatusChanged([this](bool is_low) {
            if (is_low) {
                ROBOT_.light_mode(1);
            } else {
                ROBOT_.light_mode(0);
            }
        });
        power_manager_->OnShutBatteryStatusChanged([this](bool is_low) {
            if (is_low) {
                vTaskDelay(pdMS_TO_TICKS(2000));
                display_->Deinit();    
                vTaskDelay(pdMS_TO_TICKS(2000));  
                ROBOT_.shut_down();
                vTaskDelay(pdMS_TO_TICKS(2000));  
                esp_deep_sleep_start();
            }
        });
    }
    void InitializeCodecI2c() {
        // Initialize I2C peripheral
        i2c_master_bus_config_t i2c_bus_cfg = {
            .i2c_port = I2C_NUM_0,
            .sda_io_num = AUDIO_CODEC_I2C_SDA_PIN,
            .scl_io_num = AUDIO_CODEC_I2C_SCL_PIN,
            .clk_source = I2C_CLK_SRC_DEFAULT,
            .glitch_ignore_cnt = 7,
            .intr_priority = 0,
            .trans_queue_depth = 0,
            .flags = {
                .enable_internal_pullup = 0,
            },
        };
        ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_cfg, &codec_i2c_bus_));
    }
    void I2c_Detect() {
        bool found_01 = false;
        bool found_02 = false;
        uint8_t address;

        printf("     0  1  2  3  4  5  6  7  8  9  a  b  c  d  e  f\r\n");
        for (int i = 0; i < 128; i += 16) {
            printf("%02x: ", i);
            for (int j = 0; j < 16; j++) {
                fflush(stdout);
                address = i + j;
                esp_err_t ret = i2c_master_probe(codec_i2c_bus_, address, pdMS_TO_TICKS(1000));
                if (ret == ESP_OK) {
                    printf("%02x ", address);
                    if (address == 0x01) {
                        found_01 = true;
                    } else if (address == 0x02) {
                        found_02 = true;
                    }
                } else if (ret == ESP_ERR_TIMEOUT) {
                    printf("UU ");
                } else {
                    printf("-- ");
                }
            }
            printf("\r\n");
        }

        if (found_01 && found_02) {
            Settings mode("test",true);
            if (mode.GetInt("mode")!=2){
                mode.SetInt("mode", 2);
                esp_restart();
            }
        }
    }

    void InitializeSsd1306Display() {
        if (panel_ || panel_io_) {
            ESP_LOGW(TAG, "Display already initialized");
            return;
        }
        // SSD1306 config
        esp_lcd_panel_io_i2c_config_t io_config = {
            .dev_addr = 0x3C,
            .on_color_trans_done = nullptr,
            .user_ctx = nullptr,
            .control_phase_bytes = 1,
            .dc_bit_offset = 6,
            .lcd_cmd_bits = 8,
            .lcd_param_bits = 8,
            .flags = {
                .dc_low_on_data = 0,
                .disable_control_phase = 0,
            },
            .scl_speed_hz = 400 * 1000,
        };

        ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c_v2(codec_i2c_bus_, &io_config, &panel_io_));

        ESP_LOGI(TAG, "Install SSD1306 driver");
        esp_lcd_panel_dev_config_t panel_config = {};
        panel_config.reset_gpio_num = -1;
        panel_config.bits_per_pixel = 1;

        esp_lcd_panel_ssd1306_config_t ssd1306_config = {
            .height = static_cast<uint8_t>(DISPLAY_HEIGHT),
        };
        panel_config.vendor_config = &ssd1306_config;

        ESP_ERROR_CHECK(esp_lcd_new_panel_ssd1306(panel_io_, &panel_config, &panel_));
        ESP_LOGI(TAG, "SSD1306 driver installed");

        // Reset the display
        ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
        if (esp_lcd_panel_init(panel_) != ESP_OK) {
            ESP_LOGE(TAG, "Failed to initialize display初始化五屏幕");
            display_ = new NoDisplay();
            return;
        }

        // Set the display to on
        ESP_LOGI(TAG, "Turning display on");
        ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));

        display_ = new OledDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y,
            {&font_puhui_16_4, &font_awesome_16_4});
        first_oled = true;
        oled_connected = true;
    }
   
    void sound_control_thread() {
        auto& app = Application::GetInstance();
        while (app.sound_control) 
        {
            for (const auto& rule : sound_rules) {
                bool match = false;
                if (rule.op == ">" && adc_volume > rule.threshold) match = true;
                else if (rule.op == "<" && adc_volume < rule.threshold) match = true;
                else if ((rule.op == "==" || rule.op == "=") && adc_volume == rule.threshold) match = true;

                if (match) {
                    if (rule.action == "forward") {
                        ROBOT_.move_forward(80);
                        vTaskDelay(pdMS_TO_TICKS(200));
                        ROBOT_.move_stop();
                    } else if (rule.action == "backward") {
                        ROBOT_.move_backward(80);
                        vTaskDelay(pdMS_TO_TICKS(200));
                        ROBOT_.move_stop();
                    } else if (rule.action == "left") {
                        ROBOT_.turn_left(80);
                        vTaskDelay(pdMS_TO_TICKS(500));
                        ROBOT_.move_stop();
                    } else if (rule.action == "right") {
                        ROBOT_.turn_right(80);
                        vTaskDelay(pdMS_TO_TICKS(500));
                        ROBOT_.move_stop();
                    }
                }
                vTaskDelay(pdMS_TO_TICKS(10)); 
            }
            vTaskDelay(pdMS_TO_TICKS(100)); 
        }
        ROBOT_.move_stop();
        vTaskDelete(NULL);
    }
    void sound_control() {
        struct TaskData {
            FeiFeiBoShi* robot;
        };
    
        TaskData* taskData = new TaskData{this};
    
            // 捕获 taskData 并传递给 Lambda
        BaseType_t result = xTaskCreatePinnedToCore([](void* arg) {
            TaskData* data = static_cast<TaskData*>(arg);
            // 使用封装的 speed 参数
            data->robot->sound_control_thread();
            delete data;  // 任务结束后释放内存
        }, "sound_control_thread", 2048, taskData,3, nullptr, 0);

        if (result != pdPASS) {
        printf("xTaskCreatePinnedToCore failed\n");
        }
    }
    void eight_dance_thread() {
        auto& app = Application::GetInstance();
        app.aborted_ = false;
        const std::string_view my_sounds[] = {
            Lang::Sounds::P3_8_WU_1,
            Lang::Sounds::P3_8_WU_2,
            Lang::Sounds::P3_8_WU_3,
            Lang::Sounds::P3_8_WU_4,
            Lang::Sounds::P3_8_WU_5,
            Lang::Sounds::P3_8_WU_6
        };

        constexpr std::pair<int, int> my_speeds[] = {
            {0, 100},
            {100, 0},
            {0, 100},
            {100, 0},
            {0, 100},
            {100, 0}
        };

        constexpr size_t step_count = sizeof(my_sounds) / sizeof(my_sounds[0]);

        size_t step = 0;
        TickType_t step_start_tick = xTaskGetTickCount();
        const TickType_t duration_ticks = pdMS_TO_TICKS(3000);
        const TickType_t audio_play_early = pdMS_TO_TICKS(150);
        bool audio_played = false;

        app.ResetDecoder();
        app.PlaySound(my_sounds[step]);
        ROBOT_.send_speed(my_speeds[step].first, my_speeds[step].second);

        while (app.eight_dance) {
            TickType_t now = xTaskGetTickCount();
            TickType_t elapsed = now - step_start_tick;

            if (!audio_played && elapsed >= (duration_ticks - audio_play_early)) {
                if (step + 1 < step_count) {
                    // app.ResetDecoder();
                    app.PlaySound(my_sounds[step + 1]);
                }
                audio_played = true;
            }

            if (elapsed >= duration_ticks) {
                ROBOT_.move_stop();

                ++step;
                if (step >= step_count || !app.eight_dance)
                    break;

                ROBOT_.send_speed(my_speeds[step].first, my_speeds[step].second);
                step_start_tick = xTaskGetTickCount();
                audio_played = false;
            }

            vTaskDelay(pdMS_TO_TICKS(10));
        }
        app.eight_dance = false;
        app.ResetDecoder();
        ROBOT_.move_stop();
        app.screen_lock = false;
        ROBOT_.eye_mode(0);
        app.Alert(Lang::Strings::STANDBY,"","neutral");
        vTaskDelete(NULL);
    }
    void eight_dance() {
        struct TaskData {
            FeiFeiBoShi* robot;
        };
        TaskData* taskData = new TaskData{this};
            // 捕获 taskData 并传递给 Lambda
        BaseType_t result = xTaskCreatePinnedToCore([](void* arg) {
            TaskData* data = static_cast<TaskData*>(arg);
            // 使用封装的 speed 参数
            vTaskDelay(pdMS_TO_TICKS(1000));
            data->robot->eight_dance_thread();
            delete data;  // 任务结束后释放内存
        }, "eight_dance_thread", 1024*4, taskData,3, nullptr, 0);

        if (result != pdPASS) {
        printf("xTaskCreatePinnedToCore failed\n");
        }
    }
    void star_dance_thread() {
        auto& app = Application::GetInstance();
        app.aborted_ = false;
        const std::string_view music_list[] = {
            Lang::Sounds::P3_STAR_1,
            Lang::Sounds::P3_STAR_2,
            Lang::Sounds::P3_STAR_3,
            Lang::Sounds::P3_STAR_4,
            Lang::Sounds::P3_STAR_5,
            Lang::Sounds::P3_STAR_6,
            Lang::Sounds::P3_STAR_7
        };
            constexpr size_t music_count = sizeof(music_list) / sizeof(music_list[0]);

            size_t current_music_index = 0;
            TickType_t last_music_tick = xTaskGetTickCount();
            const TickType_t music_interval = pdMS_TO_TICKS(6000); // 7 秒

            // 播放第一首音乐
            app.ResetDecoder();
            app.PlaySound(music_list[current_music_index++]);

            TickType_t now;

            // 宏：非阻塞延迟（每 10ms 检查音乐切换和退出）
            #define SAFE_DELAY(ms) do {                             \
                for (int t = 0; t < ms; t += 10) {                  \
                    if (!app.eight_dance) goto exit_dance;          \
                    vTaskDelay(pdMS_TO_TICKS(10));                  \
                    now = xTaskGetTickCount();                      \
                    if (now - last_music_tick >= music_interval) {  \
                        if (current_music_index < music_count) {    \
                            app.PlaySound(music_list[current_music_index++]); \
                            last_music_tick = now;                  \
                        } else {                                    \
                            goto exit_dance; /* 播放完7首，退出任务 */ \
                        }                                           \
                    }                                               \
                }                                                   \
            } while (0)

            // 主舞步循环
            while (app.eight_dance) {
                ROBOT_.turn_left(100);     SAFE_DELAY(140);   ROBOT_.move_stop();
                ROBOT_.turn_right(100);    SAFE_DELAY(280);   ROBOT_.move_stop();
                ROBOT_.turn_left(100);     SAFE_DELAY(280);   ROBOT_.move_stop();
                ROBOT_.turn_right(100);    SAFE_DELAY(280);   ROBOT_.move_stop();
                ROBOT_.turn_left(100);     SAFE_DELAY(280);   ROBOT_.move_stop();
                ROBOT_.turn_right(100);    SAFE_DELAY(280);   ROBOT_.move_stop();
                ROBOT_.turn_left(100);     SAFE_DELAY(280);   ROBOT_.move_stop();
                ROBOT_.turn_right(100);    SAFE_DELAY(280);   ROBOT_.move_stop();
                ROBOT_.turn_left(100);     SAFE_DELAY(140);   ROBOT_.move_stop();

                ROBOT_.move_forward(100);  SAFE_DELAY(300);   ROBOT_.move_stop();
                ROBOT_.turn_left(100);     SAFE_DELAY(1650);  ROBOT_.move_stop();
                ROBOT_.turn_right(100);    SAFE_DELAY(1650);  ROBOT_.move_stop();
                ROBOT_.move_backward(100); SAFE_DELAY(300);   ROBOT_.move_stop();
            }

        exit_dance:
            // 清理阶段
            app.eight_dance = false;
            ROBOT_.move_stop();
            app.ResetDecoder();
            app.screen_lock = false;
            app.SetDeviceState(kDeviceStateIdle);
            vTaskDelete(NULL);
    }
    void star_dance() {
        struct TaskData {
            FeiFeiBoShi* robot;
        };
        TaskData* taskData = new TaskData{this};
            // 捕获 taskData 并传递给 Lambda
        BaseType_t result = xTaskCreatePinnedToCore([](void* arg) {
            TaskData* data = static_cast<TaskData*>(arg);
            // 使用封装的 speed 参数
            vTaskDelay(pdMS_TO_TICKS(1000));
            data->robot->star_dance_thread();
            delete data;  // 任务结束后释放内存
        }, "star_dance_thread", 1024*4, taskData,3, nullptr, 0);

        if (result != pdPASS) {
        printf("xTaskCreatePinnedToCore failed\n");
        }
    }
  
    void clap_detection_thread() {
        auto& app = Application::GetInstance();
        claps_flag = true;
        while (app.clap_flag) 
        {   

            for (const auto& rule : clap_rules) {
                bool match = false;
                if (rule.threshold == claps_num) 
                {
                    match = true;
                    claps_flag = false;
                }
                if (match) {
                    if (rule.action == "forward") {
                        ROBOT_.move_forward(100);
                        vTaskDelay(pdMS_TO_TICKS(200));
                        ROBOT_.move_stop();
                    } else if (rule.action == "backward") {
                        ROBOT_.move_backward(80);
                        vTaskDelay(pdMS_TO_TICKS(200));
                        ROBOT_.move_stop();
                    } else if (rule.action == "left") {
                        ROBOT_.turn_left(100);
                        vTaskDelay(pdMS_TO_TICKS(420));
                        ROBOT_.move_stop();
                    } else if (rule.action == "right") {
                        ROBOT_.turn_right(100);
                        vTaskDelay(pdMS_TO_TICKS(420));
                        ROBOT_.move_stop();
                    }
                    claps_flag = true;
                    claps_num = 0;
                }
                vTaskDelay(pdMS_TO_TICKS(10)); 
            }
            vTaskDelay(pdMS_TO_TICKS(10)); 
        }
        claps_flag = false;
        ROBOT_.move_stop();
        vTaskDelete(NULL);
    }
    void clap_detection() {
        struct TaskData {
            FeiFeiBoShi* robot;
        };
    
        TaskData* taskData = new TaskData{this};
    
            // 捕获 taskData 并传递给 Lambda
        BaseType_t result = xTaskCreatePinnedToCore([](void* arg) {
            TaskData* data = static_cast<TaskData*>(arg);
            // 使用封装的 speed 参数
            data->robot->clap_detection_thread();
            delete data;  // 任务结束后释放内存
        }, "clap_detection_thread", 2048, taskData,3, nullptr, 0);

        if (result != pdPASS) {
        printf("xTaskCreatePinnedToCore failed\n");
        }
    }
    
    void InitializeButtons() {

        // button_adc_config_t adc_cfg = {};
        // adc_cfg.adc_channel = ADC_CHANNEL_0; // ADC1 channel 0 is GPIO0
        const adc_oneshot_unit_init_cfg_t init_config1 = {
            .unit_id = ADC_UNIT_1,
        };
        adc_oneshot_new_unit(&init_config1, &bsp_adc_handle);
        // adc_cfg.adc_handle = &bsp_adc_handle;
        adc_oneshot_chan_cfg_t chan_config = {
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
        };
        ESP_ERROR_CHECK(adc_oneshot_config_channel(bsp_adc_handle, ADC_CHANNEL_1, &chan_config));
        ESP_ERROR_CHECK(adc_oneshot_config_channel(bsp_adc_handle, ADC_CHANNEL_2, &chan_config));
        adc_cali_curve_fitting_config_t cali_config = {
            .unit_id = ADC_UNIT_1,
            .chan = ADC_CHANNEL_2,
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_12,
        };
        ESP_ERROR_CHECK(adc_cali_create_scheme_curve_fitting(&cali_config, &cali_handle));
        button_adc_config_t cfg_left = {};
        cfg_left.unit_id = ADC_UNIT_1; 
        cfg_left.adc_channel = ADC_CHANNEL_0;   // GPIO0
        cfg_left.adc_handle = &bsp_adc_handle;
        cfg_left.button_index = BSP_ADC_BUTTON_LEFT;
        cfg_left.min = 1500;
        cfg_left.max = 1700;
        adc_button_[BSP_ADC_BUTTON_LEFT] = new AdcButton(cfg_left);

        button_adc_config_t cfg_middle = {};
        cfg_middle.unit_id = ADC_UNIT_1; 
        cfg_middle.adc_channel = ADC_CHANNEL_0; // 同一个通道
        cfg_middle.adc_handle = &bsp_adc_handle;
        cfg_middle.button_index = BSP_ADC_BUTTON_MIDDLE;
        cfg_middle.min = 0;
        cfg_middle.max = 100;
        adc_button_[BSP_ADC_BUTTON_MIDDLE] = new AdcButton(cfg_middle);

    // ---------- RIGHT BUTTON ----------
        button_adc_config_t cfg_right = {};
        cfg_right.unit_id = ADC_UNIT_1; 
        cfg_right.adc_channel = ADC_CHANNEL_0;  // 同一个通道
        cfg_right.adc_handle = &bsp_adc_handle;
        cfg_right.button_index = BSP_ADC_BUTTON_RIGHT;
        cfg_right.min = 2100;
        cfg_right.max = 2300;
        adc_button_[BSP_ADC_BUTTON_RIGHT] = new AdcButton(cfg_right);

        auto left_key = adc_button_[BSP_ADC_BUTTON_LEFT];
        left_key->OnPressDown([this]() {
            auto& app = Application::GetInstance();
            app.left_flag = true;
        });
        left_key->OnPressUp([this]() {
            auto& app = Application::GetInstance();
            app.left_flag = false;
        });

        auto right_key = adc_button_[BSP_ADC_BUTTON_RIGHT];
        right_key->OnPressDown([this]() {
            // printf("右按键按下\r\n");
            auto& app = Application::GetInstance();
            app.right_flag = true;
            app.StopListening();
        });
        right_key->OnPressUp([this]() {
            // printf("右按键松开\r\n");
            auto& app = Application::GetInstance();
            app.right_flag = false;
        });
        auto middle_key = adc_button_[BSP_ADC_BUTTON_MIDDLE];

        middle_key->OnPressDown([this]() {
            auto& app = Application::GetInstance();
            app.middle_flag = true;
            if (app.eight_dance){
                app.eight_dance = false;
            }else{
                if (!app.remove_voiceprint_){
                    app.ToggleChatState();
                    app.clap_flag = false;
                    app.sound_control = false;
                }
            }
            
        });
        middle_key->OnPressUp([this]() {
            auto& app = Application::GetInstance();
            app.middle_flag = false;
        });


    }
    void InitializeTools() {
        auto& mcp_server = McpServer::GetInstance();
        mcp_server.AddTool("self.robot.forward_for_distance",
        "Move the robot forward at a given speed for a certain distance (in centimeters).",
        PropertyList({
            Property("distance_cm", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int distance = properties["distance_cm"].value<int>();
            ROBOT_.move_forward(speed_f_b);
            float distance_f = static_cast<float>(distance);
            int delay_ms = static_cast<int>((distance_f / 10) * time_f_b); 
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
            ROBOT_.move_stop();
            return true;
        });
        mcp_server.AddTool("self.robot.forward_for_time",
        "Move the robot forward at a given speed for a specific time (in seconds).",
        PropertyList({
            Property("speed", kPropertyTypeInteger, 0, 100),
            Property("seconds", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int speed = properties["speed"].value<int>();
            int seconds = properties["seconds"].value<int>();
            ROBOT_.move_forward(speed);
            vTaskDelay(pdMS_TO_TICKS(seconds*1000));
            ROBOT_.move_stop();
            return true;
        });
        mcp_server.AddTool("self.robot.backward_for_distance",
        "Move the robot backward at a given speed for a certain distance (in centimeters).",
        PropertyList({
            Property("distance_cm", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int distance = properties["distance_cm"].value<int>();
            ROBOT_.move_backward(speed_f_b);
            float distance_f = static_cast<float>(distance);
            int delay_ms = static_cast<int>((distance_f / 10) * time_f_b); 
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
            ROBOT_.move_stop();
            return true;
        });
        mcp_server.AddTool("self.robot.backward_for_time",
        "Move the robot backward at a given speed for a specific time (in seconds).",
        PropertyList({
            Property("speed", kPropertyTypeInteger, 0, 100),
            Property("seconds", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int speed = properties["speed"].value<int>();
            int seconds = properties["seconds"].value<int>();
            ROBOT_.move_backward(speed);
            vTaskDelay(pdMS_TO_TICKS(seconds*1000));
            ROBOT_.move_stop();
            return true;
        });
        mcp_server.AddTool("self.robot.turn_left_for_time",
        "Turn the robot left at a specific speed for a specific time (in seconds).",
        PropertyList({
            Property("seconds", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int seconds = properties["seconds"].value<int>();
            ROBOT_.turn_left(100);
            vTaskDelay(pdMS_TO_TICKS(seconds*1000));
            ROBOT_.move_stop();
            return true;
        });
        mcp_server.AddTool("self.robot.turn_left_for_angle",
       "Turn the robot left at a specific speed for a specific angle (in degrees).",
        PropertyList({
            Property("angle_deg", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int angle = properties["angle_deg"].value<int>();
            float angle_f = static_cast<float>(angle);
            int delay_ms = static_cast<int>((angle_f / 90.0f) * time_l_r);  //
            ROBOT_.turn_left(speed_l_r);
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
            ROBOT_.move_stop();
            return true;
        });
        mcp_server.AddTool("self.robot.turn_right_for_time",
        "Turn the robot right at a specific speed for a specific time (in seconds).",
        PropertyList({
            Property("seconds", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int seconds = properties["seconds"].value<int>();
            ROBOT_.turn_right(100);
            vTaskDelay(pdMS_TO_TICKS(seconds*1000));
            ROBOT_.move_stop();
            return true;
        });
        mcp_server.AddTool("self.robot.turn_right_for_angle",
       "Turn the robot right at a specific speed for a specific angle (in degrees).",
        PropertyList({
            Property("angle_deg", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int angle = properties["angle_deg"].value<int>();
            float angle_f = static_cast<float>(angle);
            int delay_ms = static_cast<int>((angle_f / 90.0f) * time_l_r);  // 假设 90 度 = 1 秒
            ROBOT_.turn_right(speed_l_r);
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
            ROBOT_.move_stop();
            return true;
        });
        // 校准函数
        mcp_server.AddTool(
            "self.robot.calibrate_distance",
            "Calibrate distance traveled by speed and actual running time(in milliseconds)",
            PropertyList({
                Property("speed", kPropertyTypeInteger, 0, 100),
                Property("milliseconds", kPropertyTypeInteger, 1, 60000) // 时间单位改为毫秒
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                int speed = properties["speed"].value<int>();
                int milliseconds = properties["milliseconds"].value<int>();

                if (speed < 0 || speed > 100 || milliseconds <= 0) {
                    return false; // 参数不合法
                }

                ROBOT_.move_forward(speed);
                vTaskDelay(pdMS_TO_TICKS(milliseconds)); // 直接使用毫秒
                ROBOT_.move_stop();

                speed_f_b = speed;
                time_f_b = milliseconds; // 保存毫秒单位

                return true;
            }
        );
        mcp_server.AddTool(
            "self.robot.calibrate_angle",
            "Calibrate angle rotated by speed and actual running time(in milliseconds)",
            PropertyList({
                Property("speed", kPropertyTypeInteger, 0, 100),   
                Property("milliseconds", kPropertyTypeInteger, 1, 60000) // 时间单位毫秒
            }),
            [this](const PropertyList& properties) -> ReturnValue {
                int speed = properties["speed"].value<int>();
                int milliseconds = properties["milliseconds"].value<int>();

                if (speed < 0 || speed > 100 || milliseconds <= 0) {
                    return false; // 参数不合法
                }

                ROBOT_.turn_left(speed);
                vTaskDelay(pdMS_TO_TICKS(milliseconds));
                ROBOT_.move_stop();

                speed_l_r = speed;          // 保存旋转速度
                time_l_r = milliseconds;    // 保存旋转时间

                return true;
            }
        );
        mcp_server.AddTool("self.robot.clap_control",
        "Detect claps and perform mapped action (e.g., '1:forward,2:backward,3:left,4:right').",
        PropertyList({
            Property("clap_actions", kPropertyTypeString)  // String-encoded mappings
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            auto& app = Application::GetInstance();
            std::string mapping_str = properties["clap_actions"].value<std::string>();
            clap_rules.clear();
            app.clap_flag = false;
            std::istringstream ss(mapping_str);
            std::string token;
            while (std::getline(ss, token, ',')) {
                auto pos = token.find(':');
                if (pos == std::string::npos) continue;
                try {
                    int claps = std::stoi(token.substr(0, pos));
                    std::string action = token.substr(pos + 1);
                    printf("次数%d,dongzuo%s\r\n",claps,action.c_str());
                    clap_rules.push_back({claps, action});
                } catch (...) {
                    printf("解析失败：%s\r\n", token.c_str());
                    continue;
                }
            }
            app.clap_flag = true;
            clap_detection();
            return true;
        }
        );
        mcp_server.AddTool("self.robot.sound_control",
        "Detect sound level and perform mapped action (e.g., '60:>:forward','30:<:backward','50:>:left','40:=:right').",
        PropertyList({
            Property("sound_mappings", kPropertyTypeString)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            auto& app = Application::GetInstance();
            std::string mapping_str = properties["sound_mappings"].value<std::string>();
            sound_rules.clear();
            app.sound_control= false;
            std::istringstream ss(mapping_str);
            std::string token;
            while (std::getline(ss, token, ',')) {
                size_t first_colon = token.find(':');
                size_t second_colon = token.find(':', first_colon + 1);
                if (first_colon == std::string::npos || second_colon == std::string::npos) continue;

                try {
                    int threshold = std::stoi(token.substr(0, first_colon));
                    std::string op = token.substr(first_colon + 1, second_colon - first_colon - 1);
                    std::string action = token.substr(second_colon + 1);

                    printf("音量阈值：%d，操作符：%s，动作：%s\r\n", threshold, op.c_str(), action.c_str());
                    
                    sound_rules.push_back({ threshold, op, action });
                } catch (...) {
                    printf("解析失败：%s\r\n", token.c_str());
                    continue;
                }
            }
            app.sound_control = true;
            sound_control();
            return true;
            }
        );
        mcp_server.AddTool("self.robot.eight_dance",
        "Instruct the robot to perform a 'figure-eight' style dance. ",
        PropertyList(),
        [this](const PropertyList&) -> ReturnValue {
            auto& app = Application::GetInstance();
            app.screen_lock = true;
            app.eight_dance = true;
            eight_dance();
            app.ToggleChatState();
            return true;
        });
        mcp_server.AddTool("self.robot.star_dance",
        "Command the robot to perform a 'star-shaped' dance pattern. ",
        PropertyList(),
        [this](const PropertyList&) -> ReturnValue {
            auto& app = Application::GetInstance();
            app.screen_lock = true;
            app.eight_dance = true;
            star_dance();
            app.ToggleChatState();
            return true;
        });
        // mcp_server.AddTool("self.robot.stop",
        // "Stop all robot movement immediately.",
        // PropertyList(),
        // [this](const PropertyList&) -> ReturnValue {
        //     ROBOT_.move_stop();
        //     return true;
        // });
        mcp_server.AddTool("self.robot.stop_for_time",
        "Stop all robot movement immediately for a specific time (in seconds).",
        PropertyList({
            Property("seconds", kPropertyTypeInteger, 1, 60000)
        }),
        [this](const PropertyList& properties) -> ReturnValue {
            int seconds = properties["seconds"].value<int>();
            ROBOT_.move_stop();
            vTaskDelay(pdMS_TO_TICKS(seconds*1000));
            ROBOT_.move_stop();
            return true;
        });
        // Show sound waveform
        mcp_server.AddTool("self.robot.show_sound_waveform",
            "Enable real-time sound waveform visualization.",
            PropertyList(),  // No parameters
            [this](const PropertyList&) -> ReturnValue {
                auto& app = Application::GetInstance();
                app.ping_flag=2;
                return true;
            }
        );

        // Hide sound waveform
        mcp_server.AddTool("self.robot.hide_sound_waveform",
            "Disable sound waveform visualization.",
            PropertyList(),  // No parameters
            [this](const PropertyList&) -> ReturnValue {
                auto& app = Application::GetInstance();
                app.ping_flag=1;
                return true;
            }
        );

}

    void InitializeADC_MIC(){
        ADCSoundDetector::Config config = {
            .channel = ADC_CHANNEL_1,     // 只需指定通道
            .sample_count = 10,
            .sample_interval_ms = 20,
        };
        auto *detector = new ADCSoundDetector(bsp_adc_handle, config);
        ESP_ERROR_CHECK(detector->start());
    }
    void oled_hotplug_task() {
        auto& app = Application::GetInstance();
        static int fail_count = 0;
        while (1) {
            if (app.oled_jian){
                bool found = false;
                if (i2c_master_probe(codec_i2c_bus_, 0x3c, pdMS_TO_TICKS(200)) == ESP_OK) {
                    fail_count = 0;   // 成功就清零
                } else {
                    if (i2c_master_probe(codec_i2c_bus_, 0x3c, pdMS_TO_TICKS(200)) == ESP_OK) {
                        fail_count = 0;   // 成功就清零
                    } else {
                        if (i2c_master_probe(codec_i2c_bus_, 0x3c, pdMS_TO_TICKS(200)) == ESP_OK) {
                            fail_count = 0;   // 成功就清零
                        } else {
                            fail_count =3;
                        }
                    }
                }
                if (fail_count == 0 && !oled_connected) {
                    ESP_LOGI(TAG, "检测到 OLED，开始初始化");
                    ESP_ERROR_CHECK(esp_lcd_panel_reset(panel_));
                    ESP_ERROR_CHECK(esp_lcd_panel_init(panel_));
                    ESP_ERROR_CHECK(esp_lcd_panel_disp_on_off(panel_, true));
                    if (!first_oled){
                        if(display_ != nullptr){
                            display_ =nullptr;
                            display_ = new OledDisplay(panel_io_, panel_, DISPLAY_WIDTH, DISPLAY_HEIGHT, DISPLAY_MIRROR_X, DISPLAY_MIRROR_Y,
                                {&font_puhui_16_4, &font_awesome_16_4});
                            first_oled = true;
                        }
                    }else{
                        vTaskDelay(pdMS_TO_TICKS(100));
                        display_->resume();
                    }
                    oled_connected = true;
                    app.screen_lock = false;
                    display_->SetEmotion(Lang::Strings::STANDBY);
                    display_->SetChatMessage("system", "");
                }
                else if (fail_count >= 3 && oled_connected) {
                    ESP_LOGI(TAG, "检测不到 OLED");
                    app.screen_lock = true;
                    display_->stop();
                    oled_connected = false;
                }
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    }
    void oled_task() {
        struct TaskData {
            FeiFeiBoShi* robot;
        };
        TaskData* taskData = new TaskData{this};
            // 捕获 taskData 并传递给 Lambda
        BaseType_t result = xTaskCreatePinnedToCore([](void* arg) {
            TaskData* data = static_cast<TaskData*>(arg);
            data->robot->oled_hotplug_task();
            delete data;  // 任务结束后释放内存
        }, "oled_hotplug_task", 1024*4, taskData,10, nullptr, 0);

        if (result != pdPASS) {
        printf("xTaskCreatePinnedToCore failed\n");
        }
    }  
public:
    FeiFeiBoShi() : DualNetworkBoard(ML307_TX_PIN, ML307_RX_PIN, 8192){  
        InitializeCodecI2c();
        I2c_Detect(); 
        ROBOT_.init();  
        InitializeTools();
        Settings mode("test",true);
        if(mode.GetInt("mode")!=0){
            InitializeButtons();
            InitializePowerManager();
            InitializeADC_MIC();
        }else{
            const adc_oneshot_unit_init_cfg_t init_config1 = {
                .unit_id = ADC_UNIT_1,
            };
            adc_oneshot_new_unit(&init_config1, &bsp_adc_handle);
                    adc_oneshot_chan_cfg_t chan_config = {
                .atten = ADC_ATTEN_DB_12,
                .bitwidth = ADC_BITWIDTH_12,
            };
            ESP_ERROR_CHECK(adc_oneshot_config_channel(bsp_adc_handle, ADC_CHANNEL_1, &chan_config));
            InitializeADC_MIC();
        }
        cw32_current_version_ = ROBOT_.getCurrentVersion();
        InitializeSsd1306Display();
        
        oled_task();
    }

    virtual Display* GetDisplay() override {
        return display_;
    }

    virtual AudioCodec* GetAudioCodec() override {
        static Es8311AudioCodec audio_codec(codec_i2c_bus_, I2C_NUM_0, AUDIO_INPUT_SAMPLE_RATE, AUDIO_OUTPUT_SAMPLE_RATE,
            AUDIO_I2S_GPIO_MCLK, AUDIO_I2S_GPIO_BCLK, AUDIO_I2S_GPIO_WS, AUDIO_I2S_GPIO_DOUT, AUDIO_I2S_GPIO_DIN,
            AUDIO_CODEC_PA_PIN, AUDIO_CODEC_ES8311_ADDR);
        return &audio_codec;
    }
    virtual bool GetBatteryLevel(int &level, bool &charging, bool &discharging) override {
        charging = power_manager_->IsCharging();
        discharging = power_manager_->IsDischarging();
        level = power_manager_->GetBatteryLevel();
        return true;
    }
};

DECLARE_BOARD(FeiFeiBoShi);
