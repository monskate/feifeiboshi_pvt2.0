#include "myicrobot.h"


static const char* TAG = "Myrobot";
bool robot_move_ = false;
ROBOT ROBOT_ = ROBOT();
i2c_master_bus_handle_t handle;
i2c_master_dev_handle_t cw32_handle;
i2c_master_dev_handle_t si1_handle;
i2c_master_dev_handle_t si2_handle;
ROBOT::ROBOT(){}

void ROBOT::init(){
    ESP_ERROR_CHECK(i2c_master_get_bus_handle(0, &handle));
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x05,
        .scl_speed_hz = 100 * 1000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(handle, &dev_cfg, &cw32_handle));
}
void ROBOT::si1init(){
    ESP_ERROR_CHECK(i2c_master_get_bus_handle(0, &handle));
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x51,
        .scl_speed_hz = 100 * 1000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(handle, &dev_cfg, &si1_handle));
}
void ROBOT::si2init(){
    ESP_ERROR_CHECK(i2c_master_get_bus_handle(0, &handle));
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x53,
        .scl_speed_hz = 100 * 1000,
    };
    ESP_ERROR_CHECK(i2c_master_bus_add_device(handle, &dev_cfg, &si2_handle));
}
uint8_t ROBOT::getsi1speed() {
    char buffer[6] = {0};
    i2c_master_receive(si1_handle, reinterpret_cast<uint8_t*>(buffer), 6, -1);

    int8_t raw_speed = static_cast<int8_t>(buffer[0]);  // 当成有符号数
    uint8_t speed = static_cast<uint8_t>(std::abs(raw_speed));  // 取绝对值后再转无符号

    return speed;
}

uint8_t ROBOT::getsi2speed() {
    char buffer[6] = {0};
    i2c_master_receive(si1_handle, reinterpret_cast<uint8_t*>(buffer), 6, -1);

    int8_t raw_speed = static_cast<int8_t>(buffer[0]);  // 当成有符号数
    uint8_t speed = static_cast<uint8_t>(std::abs(raw_speed));  // 取绝对值后再转无符号

    return speed;
}
void ROBOT::eye_mode(int mode){
    int8_t data[5] = {0x01,0x00,0x00,0x00,0x00};
    data[1] = mode;
    esp_err_t err = i2c_master_transmit(cw32_handle, (uint8_t *)data, 5, -1);
    if (err != ESP_OK) {
        ESP_LOGE("CW32", "I2C transmit failed: %s", esp_err_to_name(err));
    }
}
void ROBOT::ota(){
    int8_t data[5] = {0x03,0x00,0x00,0x00,0x00};
    esp_err_t err = i2c_master_transmit(cw32_handle, (uint8_t *)data, 5, -1);
    if (err != ESP_OK) {
        ESP_LOGE("CW32", "I2C transmit failed: %s", esp_err_to_name(err));
    }
}
void ROBOT::shut_down(){
    int8_t data[5] = {0x04,0x00,0x00,0x00,0x00};
    esp_err_t err = i2c_master_transmit(cw32_handle, (uint8_t *)data, 5, -1);
    if (err != ESP_OK) {
        ESP_LOGE("CW32", "I2C transmit failed: %s", esp_err_to_name(err));
    }
}
void ROBOT::light_mode(int mode){
    int8_t data[5] = {0x02,0x00,0x00,0x00,0x00};
    data[1] = mode;
    esp_err_t err = i2c_master_transmit(cw32_handle, (uint8_t *)data, 5, -1);
    if (err != ESP_OK) {
        ESP_LOGE("CW32", "I2C transmit failed: %s", esp_err_to_name(err));
    }
}
std::string ROBOT::getCurrentVersion() {
    char buffer[5] = {0};
    i2c_master_receive(cw32_handle, reinterpret_cast<uint8_t*>(buffer), 5, -1);
    int major = static_cast<uint8_t>(buffer[0]);
    int minor = static_cast<uint8_t>(buffer[1]);
    int patch = static_cast<uint8_t>(buffer[2]);
    char version_str[16] = {0};
    snprintf(version_str, sizeof(version_str), "%d.%d.%d", major, minor, patch);

    return std::string(version_str);
}
bool ROBOT::getcharging() {
    char buffer[5] = {0};
    i2c_master_receive(cw32_handle, reinterpret_cast<uint8_t*>(buffer), 5, -1);
    int major = static_cast<uint8_t>(buffer[3]);
    if (major==1){
        return true;
    }

    return false;
}
uint16_t ROBOT::getmotor_current() {
    char buffer[5] = {0};
    i2c_master_receive(cw32_handle, reinterpret_cast<uint8_t*>(buffer), 5, -1);
    uint16_t major = static_cast<uint16_t>(buffer[4]);
    return major;
}
void ROBOT::send_speed(int8_t left_speed, int8_t right_speed) {
    int8_t data[5] = {0};
    data[1] = left_speed;
    data[2] = right_speed;
    esp_err_t err = i2c_master_transmit(cw32_handle, (uint8_t *)data, 5, -1);
    if (err != ESP_OK) {
        ESP_LOGE("CW32", "I2C transmit failed: %s", esp_err_to_name(err));
    }
}
void ROBOT::move_forward(int speed) { 
    send_speed(speed, speed); 
    robot_move_ = true;
}
void ROBOT::move_backward(int speed) { 
    send_speed(-speed, -speed); 
    robot_move_ = true;
}
void ROBOT::turn_left(int speed) { 
    send_speed(-speed, speed);
    robot_move_ = true;
}
void ROBOT::turn_right(int speed) { 
    send_speed(speed, -speed); 
    robot_move_ = true;
}
void ROBOT::move_stop() { 
    send_speed(0, 0); 
    robot_move_ = false;
}