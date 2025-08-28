#ifndef UART_HANDLER_H_
#define UART_HANDLER_H_

#include <driver/uart.h>
#include <freertos/queue.h>
#include <vector>
#include <cstdint>

class MyUart {
 public:
    MyUart(uart_port_t uart_port, int tx_pin, int rx_pin, int baud_rate);
    ~MyUart();

  // 初始化UART接口
  void Initialize();

  // 发送指令
  bool SendCommand(uint8_t *cmd, int len);

 private:
  static constexpr int kMaxRetries = 5;
  static constexpr int kUartRxBufSize = 1024;
  
  uart_port_t uart_port_;
  int tx_pin_;
  int rx_pin_;
  int baud_rate_;
  
  uint8_t uart_rx_buffer_[kUartRxBufSize];
  QueueHandle_t uart_queue_;
  
  // 串口接收任务处理函数
  void UartReceiveTask();
  
  // 解析收到的数据帧
  void ParseFrame(const uint8_t* data);
};
extern MyUart MyUart_;
extern bool huanxingci;
extern uint8_t wakeword_steps;
#endif  // UART_HANDLER_H_
