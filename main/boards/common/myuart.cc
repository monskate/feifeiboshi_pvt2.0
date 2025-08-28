#include "myuart.h"
#include <driver/uart.h>
#include <esp_log.h>
#include <string.h>
static const char* TAG = "MyUart";

MyUart MyUart_ = MyUart(UART_NUM_0, -1, 5, 9600);
bool huanxingci = false;
uint8_t wakeword_steps = 0;
MyUart::MyUart(uart_port_t uart_port, int tx_pin, int rx_pin, int baud_rate)
    : uart_port_(uart_port), tx_pin_(tx_pin), rx_pin_(rx_pin), baud_rate_(baud_rate){
}

MyUart::~MyUart() {
    uart_driver_delete(uart_port_);
}

void MyUart::Initialize() {
    uart_config_t uart_config = {
        .baud_rate = baud_rate_,
        .data_bits = UART_DATA_8_BITS,
        .parity    = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_APB,
    };
    ESP_ERROR_CHECK(uart_driver_install(uart_port_, 2048, 0, 20, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(uart_port_, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(uart_port_, tx_pin_, rx_pin_, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
    // 启动接收任务
    xTaskCreate([](void* arg) {
        static_cast<MyUart*>(arg)->UartReceiveTask();
    }, "uart_rx_task", 4096, this, 10, nullptr);
}

bool MyUart::SendCommand(uint8_t *cmd, int len) {
    uart_write_bytes(uart_port_, (const char *)cmd, len);
    return true;
}


void MyUart::UartReceiveTask() {
    ESP_LOGI(TAG, "UartReceiveTask started.");
    uint8_t buffer[128];
    int state = 0;
    uint8_t frame[5];

    while (true) {
        int len = uart_read_bytes(uart_port_, buffer, sizeof(buffer), pdMS_TO_TICKS(100));
        for (int i = 0; i < len; ++i) {
            uint8_t byte = buffer[i];
            switch (state) {
                case 0:
                    if (byte == 0xAA) {
                        frame[0] = byte;
                        state = 1;
                    }
                    break;
                case 1:  // 等待第二个帧头 0x55
                    if (byte == 0x55) {
                        frame[1] = byte;
                        state = 2;
                    } else {
                        state = 0;  // 错误，重新开始
                    }
                    break;
                case 2:  // 接收数据字节
                    frame[2] = byte;
                    state = 3;
                    break;
                case 3:  // 等待第一个帧尾 0x66
                    if (byte == 0x66) {
                        frame[3] = byte;
                        state = 4;
                    } else {
                        state = 0;  // 错误，重新开始
                    }
                    break;

                case 4:  // 等待第二个帧尾 0xBB
                    if (byte == 0xBB) {
                        frame[4] = byte;
                        // 接收成功，处理帧
                        ParseFrame(frame);
                    }
                    // 无论是否正确，都回到起始状态
                    state = 0;
                    break;
            }
        }
    }
}

void MyUart::ParseFrame(const uint8_t* data) {
    uint8_t type = data[2];
    switch (type) {
        case 0x00:
            printf("%d\r\n",data[2]);
            huanxingci = true;
            break;
        default:
            printf("%d\r\n",data[2]);
            wakeword_steps = data[2];
            break;
    }
}
