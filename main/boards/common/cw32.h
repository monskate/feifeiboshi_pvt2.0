// xmodem_sender.h
#pragma once

#include "driver/uart.h"
#include <cstdint>
#include <cstddef>

// XMODEM错误码
enum XMResult {
    XM_OK = 0,
    XM_TIMEOUT_WAIT_START = -1,
    XM_RETRY_EXCEEDED = -2,
    XM_NO_ACK_AFTER_EOT = -3,
};

class XModemSender {
public:
    XModemSender(uart_port_t uart_num, int tx_pin, int rx_pin, int baud_rate = 115200);

    /**
     * 发送数据
     * @param data 指向要发送的数据
     * @param size 数据长度
     * @param timeout_ticks 接收起始字符等待时间（FreeRTOS Tick）
     * @return XMResult 错误码或成功
     */
    int send(const uint8_t *data, size_t size, TickType_t timeout_ticks);

private:
    uart_port_t uart_num_;

    uint8_t calc_checksum(const uint8_t *data, size_t len);
    bool wait_byte(uint8_t expected, TickType_t timeout_ticks);
    bool send_packet(uint8_t block_no, const uint8_t *data);
    void uart_write(const uint8_t *buf, size_t len);
    int uart_read(uint8_t *buf, size_t len, TickType_t timeout_ticks);
};

