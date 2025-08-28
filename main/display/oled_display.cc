#include "oled_display.h"
#include "font_awesome_symbols.h"
#include "assets/lang_config.h"
#include <array>
#include <string>
#include <algorithm>
#include <iostream>
#include <random>
#include <esp_log.h>
#include <esp_err.h>
#include <esp_lvgl_port.h>
#include "adc_sound.h"
#include <driver/i2c_master.h>
#include "application.h"
extern "C" {
#include "lvgl.h"
}
#define TAG "OledDisplay"
extern uint16_t adc_volume;
LV_FONT_DECLARE(font_awesome_30_1);

OledDisplay::OledDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel,
    int width, int height, bool mirror_x, bool mirror_y, DisplayFonts fonts)
    : panel_io_(panel_io), panel_(panel), fonts_(fonts) {
    width_ = width;
    height_ = height;

    ESP_LOGI(TAG, "Initialize LVGL");
    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 3;
    port_cfg.task_stack = 8192;
    port_cfg.timer_period_ms = 50;
    lvgl_port_init(&port_cfg);

    ESP_LOGI(TAG, "Adding OLED display");
    const lvgl_port_display_cfg_t display_cfg = {
        .io_handle = panel_io_,
        .panel_handle = panel_,
        .control_handle = nullptr,
        .buffer_size = static_cast<uint32_t>(width_ * height_),
        .double_buffer = false,
        .trans_size = 0,
        .hres = static_cast<uint32_t>(width_),
        .vres = static_cast<uint32_t>(height_),
        .monochrome = true,
        .rotation = {
            .swap_xy = false,
            .mirror_x = mirror_x,
            .mirror_y = mirror_y,
        },
        .flags = {
            .buff_dma = 1,
            .buff_spiram = 0,
            .sw_rotate = 0,
            .full_refresh = 0,
            .direct_mode = 0,
        },
    };

    display_ = lvgl_port_add_disp(&display_cfg);
    if (display_ == nullptr) {
        ESP_LOGE(TAG, "Failed to add display");
        lvgl_port_deinit();
        return;
    }

    if (height_ == 64) {
        SetupUI_128x64();
    }
}

OledDisplay::~OledDisplay() {
    if (content_ != nullptr) {
        lv_obj_del(content_);
    }
    if (status_bar_ != nullptr) {
        lv_obj_del(status_bar_);
    }
    if (side_bar_ != nullptr) {
        lv_obj_del(side_bar_);
    }
    if (container_ != nullptr) {
        lv_obj_del(container_);
    }

    if (panel_ != nullptr) {
        esp_lcd_panel_del(panel_);
    }
    if (panel_io_ != nullptr) {
        esp_lcd_panel_io_del(panel_io_);
    }
    lvgl_port_deinit();
}

void OledDisplay::Deinit() {
    vTaskDelay(pdMS_TO_TICKS(100)); 
    lvgl_port_lock(3000);
    if (container_ != nullptr) {
        // lvgl_port_lock(3000);
        lv_obj_del(container_);
        // lvgl_port_unlock();
        container_ = nullptr; 
    }
    vTaskDelay(pdMS_TO_TICKS(100)); 
    if (volume_timer_) {
        // lvgl_port_lock(3000);
        lv_timer_del(volume_timer_);
        // lvgl_port_unlock();
        volume_timer_ = nullptr;
    }
    lv_obj_clean(lv_scr_act());

    lvgl_port_unlock();
    lvgl_port_stop();
    lvgl_port_deinit();
    vTaskDelay(pdMS_TO_TICKS(100)); 
    if (panel_ != nullptr) {
        esp_lcd_panel_del(panel_);
        panel_= nullptr;

    }
    vTaskDelay(pdMS_TO_TICKS(100)); 
    if (panel_io_ != nullptr) {
        esp_lcd_panel_io_del(panel_io_);
        panel_io_ = nullptr;

    }

}

void OledDisplay::stop(){
    lvgl_port_stop();
}

void OledDisplay::resume(){
    lvgl_port_resume();
}
bool OledDisplay::Lock(int timeout_ms) {
    return lvgl_port_lock(timeout_ms);
}

void OledDisplay::Unlock() {
    lvgl_port_unlock();
}

// 自定义滚动动画，控制 label X 位置，实现可变速度滚动
void OledDisplay::StartScrollAnimation_(lv_obj_t* label, int container_width, int pixel_per_sec) {
    lv_obj_update_layout(label);
    lv_coord_t text_width = lv_obj_get_content_width(label);

    // 删除已有动画，避免重复
    lv_anim_del(label, nullptr);

    if (text_width <= container_width) {
        lv_obj_set_x(label, 0);  // 不滚动，复位位置
        return;
    }

    int distance = container_width + text_width;

    // 最低限制 20 像素/秒，避免除 0 或太快
    if (pixel_per_sec < 20) pixel_per_sec = 20;

    int duration = (distance * 1000) / pixel_per_sec;

    // 初始位置：label 完全在右侧容器外
    lv_obj_set_x(label, container_width);

    // 使用局部变量，避免多个动画冲突
    lv_anim_t anim;
    lv_anim_init(&anim);
    lv_anim_set_var(&anim, label);
    lv_anim_set_values(&anim, container_width, -text_width);
    lv_anim_set_time(&anim, duration);

    // 用线性路径，省资源、避免抖动
    lv_anim_set_path_cb(&anim, lv_anim_path_linear);

    // 每 30ms 执行一次，相当于最大 ~33 FPS（适合 I²C OLED）
    lv_anim_set_playback_delay(&anim, 0);
    lv_anim_set_repeat_delay(&anim, 0);

    // 设置无限循环
    lv_anim_set_repeat_count(&anim, LV_ANIM_REPEAT_INFINITE);

    // 执行回调：更新 label X 位置
    lv_anim_set_exec_cb(&anim, [](void* var, int32_t value) {
        lv_obj_set_x(static_cast<lv_obj_t*>(var), value);
    });

    lv_anim_start(&anim);
}
static uint32_t GetUtf8CharLength(const char* s) {
    uint8_t c = static_cast<uint8_t>(*s);
    if (c < 0x80) return 1;
    else if ((c & 0xE0) == 0xC0) return 2;
    else if ((c & 0xF0) == 0xE0) return 3;
    else if ((c & 0xF8) == 0xF0) return 4;
    else return 1;  // fallback
}
void OledDisplay::StartPagingAnimation_(lv_obj_t* label, const std::string& full_text, int max_pixel_width, int interval_ms) {
    if (paging_timer_) {
        lv_timer_del(paging_timer_);
        paging_timer_ = nullptr;
    }

    pages_.clear();

    const lv_font_t* font = lv_obj_get_style_text_font(label, LV_PART_MAIN);
    int letter_space = lv_obj_get_style_text_letter_space(label, LV_PART_MAIN);

    std::string current_page;
    uint32_t i = 0;

    while (i < full_text.size()) {
        uint32_t char_len = GetUtf8CharLength(&full_text[i]);
        std::string next_char = full_text.substr(i, char_len);

        // 测试当前页面加上此字符的宽度
        int32_t width = lv_text_get_width((current_page + next_char).c_str(), (current_page + next_char).size(), font, letter_space);

        if (width <= max_pixel_width) {
            current_page += next_char;
            i += char_len;
        } else {
            if (!current_page.empty()) {
                pages_.push_back(current_page);
                current_page.clear();
            } else {
                // 当前字符本身就超出 max_pixel_width，只能强塞进去避免死循环
                pages_.push_back(next_char);
                i += char_len;
            }
        }
    }

    if (!current_page.empty()) {
        pages_.push_back(current_page);
    }

    current_page_ = 0;
    if (!pages_.empty()) {
        lv_label_set_text(label, pages_[current_page_].c_str());
    }

    // 启动定时器翻页
    paging_timer_ = lv_timer_create([](lv_timer_t* timer) {
        OledDisplay* self = static_cast<OledDisplay*>(lv_timer_get_user_data(timer));
        if (self->pages_.empty()) return;

        self->current_page_ = (self->current_page_ + 1) % self->pages_.size();
        lv_label_set_text(self->chat_message_label2_, self->pages_[self->current_page_].c_str());
    }, interval_ms, this);
}
void OledDisplay::SetChatMessage(const char* role, const char* content) { 
    auto& app = Application::GetInstance();
    if (app.screen_lock){
        return;
    }
    DisplayLockGuard lock(this);
    if (chat_message_label_ == nullptr) {
        return;
    }
    // Replace all newlines with spaces
    std::string content_str = content;
    std::replace(content_str.begin(), content_str.end(), '\n', ' ');

    if (content_right_ == nullptr) {
        lv_label_set_text(chat_message_label_, content_str.c_str());
    } else {
        if (content == nullptr || content[0] == '\0') {
            lv_obj_add_flag(content_right_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text(chat_message_label_, content_str.c_str());
            lv_obj_add_flag(two_container_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(one_container_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(content_right_, LV_OBJ_FLAG_HIDDEN);
            StartScrollAnimation_(chat_message_label_, width_ - 32, 65);
        }
    }
}

void OledDisplay::SetAnswerMessage(const char* role, const char* content,const int mode) {
    auto& app = Application::GetInstance();
    if (app.screen_lock){
        return;
    }
    DisplayLockGuard lock(this);
    if (chat_message_label2_ == nullptr) {
        return;
    }

    // 替换换行符为空格
    std::string content_str = content ? content : "";
    std::replace(content_str.begin(), content_str.end(), '\n', ' ');

    if (answer_container_ == nullptr) {
        lv_label_set_text(chat_message_label2_, content_str.c_str());
    } else {
        if (content == nullptr || content[0] == '\0') {
            lv_obj_add_flag(content_right_, LV_OBJ_FLAG_HIDDEN);
        } else {
            // lv_label_set_text(chat_message_label2_, content_str.c_str());
            lv_obj_add_flag(one_container_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(two_container_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(content_right_, LV_OBJ_FLAG_HIDDEN);
            if (mode==1){
                StartScrollAnimation_(chat_message_label2_, width_ - 32, 80);
            }else if (mode==0)
            {
                StartPagingAnimation_(chat_message_label2_, content_str,90, 800);
            }
            
        }
    }
}

void OledDisplay::SetAskMessage(const char* role, const char* content) {
    auto& app = Application::GetInstance();
    if (app.screen_lock){
        return;
    }
    DisplayLockGuard lock(this);
    if (chat_message_label1_ == nullptr) {
        return;
    }

    // 替换换行符为空格
    std::string content_str = content ? content : "";
    std::replace(content_str.begin(), content_str.end(), '\n', ' ');

    if (ask_container_ == nullptr) {
        lv_label_set_text(chat_message_label1_, content_str.c_str());
    } else {
        if (content == nullptr || content[0] == '\0') {
            lv_obj_add_flag(content_right_, LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_label_set_text(chat_message_label1_, content_str.c_str());
            pages_.clear();
            lv_label_set_text(chat_message_label2_, "");
            lv_obj_add_flag(one_container_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(two_container_, LV_OBJ_FLAG_HIDDEN);
            lv_obj_clear_flag(content_right_, LV_OBJ_FLAG_HIDDEN);
            StartScrollAnimation_(chat_message_label1_, width_ - 32, 80);
        }
    }
}
void OledDisplay::UpdateVolumeSpectrum(uint16_t adc_value) {
    // Normalize to 0 ~ 100
    uint16_t normalized = std::min(adc_value, (uint16_t)100) * 100 / 100;
    for (int i = 0; i < spectrum_bars_.size(); ++i) {
        
        // 模拟一个“频谱效果”：使用随机扰动
        uint16_t bar_height = (normalized * (std::rand() % 100)) / 100;

        // 映射到像素高度，最大为 40 像素
        uint16_t pixel_height = 5 + (bar_height * 30 / 100); // 高度5~40像素之间
        lv_obj_set_height(spectrum_bars_[i], pixel_height);
    }
}
void OledDisplay::SetupUI_128x64() {
    DisplayLockGuard lock(this);

    auto screen = lv_screen_active();
    lv_obj_set_style_text_font(screen, fonts_.text_font, 0);
    lv_obj_set_style_text_color(screen, lv_color_black(), 0);

    /* Container */
    container_ = lv_obj_create(screen);
    lv_obj_set_size(container_, LV_HOR_RES, LV_VER_RES);
    lv_obj_set_flex_flow(container_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(container_, 0, 0);
    lv_obj_set_style_border_width(container_, 0, 0);
    lv_obj_set_style_pad_row(container_, 0, 0);

    /* Status bar */
    status_bar_ = lv_obj_create(container_);
    lv_obj_set_size(status_bar_, LV_HOR_RES, 18);
    lv_obj_set_style_border_width(status_bar_, 0, 0);
    lv_obj_set_style_pad_all(status_bar_, 0, 0);
    lv_obj_set_style_radius(status_bar_, 0, 0);

    lv_obj_t* separator_line = lv_obj_create(container_);
    lv_obj_set_size(separator_line, LV_HOR_RES, 1);
    lv_obj_set_style_bg_color(separator_line, lv_color_black(), 0);
    lv_obj_set_style_border_width(separator_line, 0, 0);
    lv_obj_set_style_pad_all(separator_line, 0, 0);
    lv_obj_set_style_radius(separator_line, 0, 0);

    volume_spectrum_container_ = lv_obj_create(container_);
    lv_obj_set_size(volume_spectrum_container_, 128, 45); // 扣除状态栏和分割线的高度
    lv_obj_set_style_pad_all(volume_spectrum_container_, 0, 0);
    lv_obj_set_style_border_width(volume_spectrum_container_, 0, 0);
    lv_obj_set_layout(volume_spectrum_container_, LV_LAYOUT_FLEX);
    lv_obj_set_flex_flow(volume_spectrum_container_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(volume_spectrum_container_,
                        LV_FLEX_ALIGN_START,
                        LV_FLEX_ALIGN_END,
                        LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(volume_spectrum_container_, 4, 0);  
    lv_obj_add_flag(volume_spectrum_container_, LV_OBJ_FLAG_HIDDEN); // 初始隐藏
    for (int i = 0; i < 16; ++i) {
        lv_obj_t* bar = lv_obj_create(volume_spectrum_container_);
        lv_obj_set_width(bar, 4);
        lv_obj_set_style_bg_color(bar, lv_color_black(), 0);
        lv_obj_set_style_border_width(bar, 0, 0);
        // lv_obj_set_flex_grow(bar, 1);
        spectrum_bars_[i] = bar;
    }
    
    volume_timer_ = lv_timer_create([](lv_timer_t* timer) {
        auto* display = static_cast<OledDisplay*>(lv_timer_get_user_data(timer));
        int adc_value = adc_volume;
        display->UpdateVolumeSpectrum(adc_value);
    }, 100, this);
    lv_timer_pause(volume_timer_); 

    /* Content */
    content_ = lv_obj_create(container_);
    lv_obj_set_scrollbar_mode(content_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_radius(content_, 0, 0);
    lv_obj_set_style_pad_all(content_, 0, 0);
    lv_obj_set_width(content_, LV_HOR_RES);
    lv_obj_set_flex_grow(content_, 1);
    lv_obj_set_flex_flow(content_, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_flex_main_place(content_, LV_FLEX_ALIGN_CENTER, 0);

    // 左侧固定宽度容器
    content_left_ = lv_obj_create(content_);
    lv_obj_set_size(content_left_, 32, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(content_left_, 0, 0);
    lv_obj_set_style_border_width(content_left_, 0, 0);

    emotion_label_ = lv_label_create(content_left_);
    lv_obj_set_style_text_font(emotion_label_, &font_awesome_30_1, 0);
    lv_label_set_text(emotion_label_, FONT_AWESOME_AI_CHIP);
    lv_obj_center(emotion_label_);
    lv_obj_set_style_pad_top(emotion_label_, 8, 0);

    content_right_ = lv_obj_create(content_);
    lv_obj_set_size(content_right_, LV_SIZE_CONTENT, 44);
    lv_obj_set_style_pad_all(content_right_, 0, 0);
    lv_obj_set_style_border_width(content_right_, 0, 0);
    lv_obj_set_flex_grow(content_right_, 1);
    lv_obj_set_flex_flow(content_right_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content_right_, 0, 0);
    lv_obj_add_flag(content_right_, LV_OBJ_FLAG_HIDDEN);

    // 单个容器
    one_container_ = lv_obj_create(content_right_);
    lv_obj_set_size(one_container_, 96, 44);
    lv_obj_set_style_pad_all(one_container_, 0, 0);
    lv_obj_set_style_border_width(one_container_, 0, 0);
    lv_obj_set_flex_grow(one_container_, 1);
    lv_obj_set_flex_flow(one_container_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(one_container_, 0, 0);
    lv_obj_add_flag(one_container_, LV_OBJ_FLAG_HIDDEN);

    // 添加裁剪遮罩容器用于滚动裁剪（ask）
    lv_obj_t* all_mask = lv_obj_create(one_container_);
    lv_obj_set_size(all_mask, width_ - 32, 44);
    lv_obj_set_style_border_width(all_mask, 0, 0);
    lv_obj_set_style_pad_all(all_mask, 0, 0);
    lv_obj_set_scrollbar_mode(all_mask, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_clip_corner(all_mask, true, 0);

    // 单个标签
    chat_message_label_ = lv_label_create(all_mask);
    lv_label_set_text(chat_message_label_, "");
    lv_obj_set_style_text_align(chat_message_label_, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_pad_top(chat_message_label_, 12, 0);

    // 双个容器
    two_container_ = lv_obj_create(content_right_);
    lv_obj_set_size(two_container_, 96, 44);
    lv_obj_set_style_pad_all(two_container_, 0, 0);
    lv_obj_set_style_border_width(two_container_, 0, 0);
    lv_obj_set_flex_grow(two_container_, 1);
    lv_obj_set_flex_flow(two_container_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(two_container_, 0, 0);
    lv_obj_add_flag(two_container_, LV_OBJ_FLAG_HIDDEN);

    // 提问容器
    ask_container_ = lv_obj_create(two_container_);
    lv_obj_set_size(ask_container_, LV_PCT(100), 20);
    lv_obj_set_style_pad_all(ask_container_, 0, 0);
    lv_obj_set_style_border_width(ask_container_, 0, 0);

    // 添加裁剪遮罩容器用于滚动裁剪（ask）
    lv_obj_t* ask_mask = lv_obj_create(ask_container_);
    lv_obj_set_size(ask_mask, width_ - 32, 20);
    lv_obj_set_style_border_width(ask_mask, 0, 0);
    lv_obj_set_style_pad_all(ask_mask, 0, 0);
    lv_obj_set_scrollbar_mode(ask_mask, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_style_clip_corner(ask_mask, true, 0);

    // 提问标签
    chat_message_label1_ = lv_label_create(ask_mask);
    lv_label_set_text(chat_message_label1_, "");
    lv_obj_set_style_text_align(chat_message_label1_, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_pad_top(chat_message_label1_, 0, 0);

    // 分割线容器
    lv_obj_t* line_container = lv_obj_create(two_container_);
    lv_obj_set_size(line_container, LV_PCT(100), 2);
    lv_obj_set_style_pad_all(line_container, 0, 0);
    lv_obj_set_style_border_width(line_container, 0, 0);

    // 虚线
    static const lv_point_precise_t line_points[] = { {0, 1}, {width_ - 32, 1} };
    lv_obj_t* dashed_line = lv_line_create(line_container);
    lv_line_set_points(dashed_line, line_points, 2);
    lv_obj_set_style_line_color(dashed_line, lv_color_black(), 0);
    lv_obj_set_style_line_width(dashed_line, 2, 0);
    lv_obj_set_style_line_dash_gap(dashed_line, 4, 0);
    lv_obj_set_style_line_dash_width(dashed_line, 2, 0);
    lv_obj_center(dashed_line);

    // 回答容器
    answer_container_ = lv_obj_create(two_container_);
    lv_obj_set_size(answer_container_, LV_PCT(100), 20);
    lv_obj_set_style_pad_all(answer_container_, 0, 0);
    lv_obj_set_style_border_width(answer_container_, 0, 0);

    // 回答标签
    chat_message_label2_ = lv_label_create(answer_container_);
    lv_label_set_text(chat_message_label2_, "");
    lv_obj_set_style_text_align(chat_message_label2_, LV_TEXT_ALIGN_LEFT, 0);
    lv_obj_set_style_pad_top(chat_message_label2_, 0, 0);

    /* Status bar */
    lv_obj_set_flex_flow(status_bar_, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(status_bar_, 0, 0);
    lv_obj_set_style_border_width(status_bar_, 0, 0);
    lv_obj_set_style_pad_column(status_bar_, 0, 0);

    network_label_ = lv_label_create(status_bar_);
    lv_label_set_text(network_label_, "");
    lv_obj_set_style_text_font(network_label_, fonts_.icon_font, 0);

    notification_label_ = lv_label_create(status_bar_);
    lv_obj_set_flex_grow(notification_label_, 1);
    lv_obj_set_style_text_align(notification_label_, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_text(notification_label_, "");
    lv_obj_add_flag(notification_label_, LV_OBJ_FLAG_HIDDEN);

    status_label_ = lv_label_create(status_bar_);
    lv_obj_set_flex_grow(status_label_, 1);
    lv_label_set_text(status_label_, Lang::Strings::INITIALIZING);
    lv_obj_set_style_text_align(status_label_, LV_TEXT_ALIGN_CENTER, 0);
    mute_label_ = lv_label_create(status_bar_);
    lv_label_set_text(mute_label_, "");
    lv_obj_set_style_text_font(mute_label_, fonts_.icon_font, 0);

    battery_label_ = lv_label_create(status_bar_);
    lv_label_set_text(battery_label_, "");
    lv_obj_set_style_text_font(battery_label_, fonts_.icon_font, 0);

    low_battery_popup_ = lv_obj_create(screen);
    lv_obj_set_scrollbar_mode(low_battery_popup_, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_size(low_battery_popup_, LV_HOR_RES * 0.9, fonts_.text_font->line_height * 2);
    lv_obj_align(low_battery_popup_, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_style_bg_color(low_battery_popup_, lv_color_black(), 0);
    lv_obj_set_style_radius(low_battery_popup_, 10, 0);
    
    low_battery_label_ = lv_label_create(low_battery_popup_);
    lv_label_set_text(low_battery_label_, Lang::Strings::BATTERY_NEED_CHARGE);
    lv_obj_set_style_text_color(low_battery_label_, lv_color_white(), 0);
    lv_obj_center(low_battery_label_);
    lv_obj_add_flag(low_battery_popup_, LV_OBJ_FLAG_HIDDEN);
    // lv_scr_load(lv_scr_act());
}

void OledDisplay::ShowVolContainer() {
    DisplayLockGuard lock(this);
    lv_obj_add_flag(content_, LV_OBJ_FLAG_HIDDEN);
    // lv_obj_add_flag(beat_control_container_, LV_OBJ_FLAG_HIDDEN);
    // 显示自己 + 恢复定时器
    lv_timer_resume(volume_timer_);
    lv_obj_clear_flag(volume_spectrum_container_, LV_OBJ_FLAG_HIDDEN);
    

}

// 例：切换显示内容区，隐藏折线图
void OledDisplay::ShowAskContainer() {
    DisplayLockGuard lock(this);
    lv_timer_pause(volume_timer_);
    lv_obj_add_flag(volume_spectrum_container_, LV_OBJ_FLAG_HIDDEN);
    // lv_obj_add_flag(beat_control_container_, LV_OBJ_FLAG_HIDDEN);
    // 显示自己 + 恢复定时器
    lv_obj_clear_flag(content_, LV_OBJ_FLAG_HIDDEN);
}

void OledDisplay::ShowBeatContainer() {
    // DisplayLockGuard lock(this);
    // lv_timer_pause(volume_timer_);
    // lv_obj_add_flag(volume_spectrum_container_, LV_OBJ_FLAG_HIDDEN);
    // lv_obj_add_flag(content_, LV_OBJ_FLAG_HIDDEN);
    // // 显示自己 + 恢复定时器
    // lv_obj_clear_flag(beat_control_container_, LV_OBJ_FLAG_HIDDEN);
}
