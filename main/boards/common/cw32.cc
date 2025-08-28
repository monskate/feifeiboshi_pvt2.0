// xmodem_sender.cc
#include "cw32.h"
#include "freertos/task.h"
#include <cstring>

#define PACKET_SIZE 128
#define MAX_RETRY 10

#define XMODEM_SOH 0x01
#define XMODEM_EOT 0x04
#define XMODEM_ACK 0x06
#define XMODEM_NAK 0x15
#define XMODEM_CAN 0x18
#define XMODEM_EOF 0x1A

XModemSender::XModemSender(uart_port_t uart_num, int tx_pin, int rx_pin, int baud_rate)
    : uart_num_(uart_num)
{
    uart_config_t uart_config = {
        .baud_rate = baud_rate,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_APB,
    };
    uart_param_config(uart_num_, &uart_config);
    uart_set_pin(uart_num_, tx_pin, rx_pin, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE);
    uart_driver_install(uart_num_, 2048, 0, 0, nullptr, 0);
}

int XModemSender::send(const uint8_t *data, size_t size, TickType_t timeout_ticks) {
    size_t offset = 0;
    uint8_t block_no = 1;
    uint8_t buffer[PACKET_SIZE];

    // 等待 NAK 启动传输
    int retries = 10;
    while (retries--) {
        if (wait_byte(XMODEM_NAK, timeout_ticks)) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (retries < 0) {
        return XM_TIMEOUT_WAIT_START;
    }

    while (offset < size) {
        size_t chunk = size - offset;
        if (chunk > PACKET_SIZE) chunk = PACKET_SIZE;

        memcpy(buffer, data + offset, chunk);
        if (chunk < PACKET_SIZE) {
            memset(buffer + chunk, XMODEM_EOF, PACKET_SIZE - chunk);
        }
        bool sent_ok = false;
        for (int retry = 0; retry < MAX_RETRY; retry++) {
            if (send_packet(block_no, buffer)) {
                sent_ok = true;
                break;
            }
            vTaskDelay(pdMS_TO_TICKS(100));
        }

        if (!sent_ok) {
            uint8_t can = XMODEM_CAN;
            for (int i = 0; i < 3; i++) {
                uart_write(&can, 1);
                vTaskDelay(pdMS_TO_TICKS(10));
            }
            return XM_RETRY_EXCEEDED;
        }

        offset += chunk;
        block_no++;
        if (block_no == 0) block_no = 1; // 避免回绕到0
    }

    vTaskDelay(pdMS_TO_TICKS(300));
    uint8_t eot = XMODEM_EOT;
    uart_write(&eot, 1);

    if (!wait_byte(XMODEM_ACK, timeout_ticks)) {
        return XM_NO_ACK_AFTER_EOT;
    }

    return XM_OK;
}

uint8_t XModemSender::calc_checksum(const uint8_t *data, size_t len) {
    uint8_t sum = 0;
    while (len--) {
        sum += *data++;
    }
    return sum;
}

bool XModemSender::wait_byte(uint8_t expected, TickType_t timeout_ticks) {
    uint8_t received = 0;
    int len = uart_read(&received, 1, timeout_ticks);
    return (len == 1 && received == expected);
}

bool XModemSender::send_packet(uint8_t block_no, const uint8_t *data) {
    uint8_t frame[132];
    frame[0] = XMODEM_SOH;
    frame[1] = block_no;
    frame[2] = 255 - block_no;
    memcpy(&frame[3], data, PACKET_SIZE);
    frame[131] = calc_checksum(data, PACKET_SIZE);
    uart_write(frame, sizeof(frame));
    return wait_byte(XMODEM_ACK, pdMS_TO_TICKS(1000));
}

void XModemSender::uart_write(const uint8_t *buf, size_t len) {
    uart_write_bytes(uart_num_, (const char *)buf, len);
}

int XModemSender::uart_read(uint8_t *buf, size_t len, TickType_t timeout_ticks) {
    return uart_read_bytes(uart_num_, buf, len, timeout_ticks);
}
