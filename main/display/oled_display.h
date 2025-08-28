#ifndef OLED_DISPLAY_H
#define OLED_DISPLAY_H

#include "display.h"

#include <esp_lcd_panel_io.h>
#include <esp_lcd_panel_ops.h>
#include <vector>
#include <string>

class OledDisplay : public Display {
private:
    esp_lcd_panel_io_handle_t panel_io_ = nullptr;
    esp_lcd_panel_handle_t panel_ = nullptr;

    lv_obj_t* status_bar_ = nullptr;
    lv_obj_t* content_ = nullptr;
    lv_obj_t* content_left_ = nullptr;
    lv_obj_t* content_right_ = nullptr;
    lv_obj_t* ask_container_ = nullptr;
    lv_obj_t* one_container_ = nullptr;
    lv_obj_t* two_container_ = nullptr;
    lv_obj_t* answer_container_ = nullptr;
    lv_obj_t* container_ = nullptr;
    lv_obj_t* side_bar_ = nullptr;
    lv_obj_t* volume_spectrum_container_ = nullptr;
    lv_obj_t* beat_control_container_ = nullptr;
    lv_timer_t* volume_timer_ = nullptr;
    std::array<lv_obj_t*, 16> spectrum_bars_;
    DisplayFonts fonts_;
    std::vector<std::string> pages_;      // 分页后的内容
    size_t current_page_ = 0;             // 当前页索引
    lv_timer_t* paging_timer_ = nullptr;  // 翻页定时器

    void StartScrollAnimation_(lv_obj_t* label, int container_width, int pixel_per_sec);
    void SetupUI_128x64();
    void UpdateVolumeSpectrum(uint16_t adc_value);
    void StartPagingAnimation_(lv_obj_t* label, const std::string& full_text, int char_per_page, int interval_ms);

public:
    OledDisplay(esp_lcd_panel_io_handle_t panel_io, esp_lcd_panel_handle_t panel, int width, int height, bool mirror_x, bool mirror_y,
                DisplayFonts fonts);
    ~OledDisplay();
    virtual bool Lock(int timeout_ms = 0) override;
    virtual void Unlock() override;
    virtual void SetChatMessage(const char* role, const char* content) override;
    virtual void stop() override;
    virtual void resume() override;
    virtual void SetAskMessage(const char* role, const char* content) override;
    
    virtual void SetAnswerMessage(const char* role, const char* content,const int mode) override;
    virtual void ShowAskContainer() override;
    virtual void ShowBeatContainer() override;
    virtual void ShowVolContainer() override;
    virtual void Deinit() override;
};

#endif // OLED_DISPLAY_H
