#ifndef MY_ICROBOT_H_
#define MY_ICROBOT_H_

#include <driver/i2c_master.h>
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include <vector>
#include <cstdint>
#include <string> 
#include <esp_log.h>
class ROBOT {
 public:
   ROBOT();
   void init();
   void si1init();
   void si2init();
   void eye_mode(int mode);
   void light_mode(int mode);
   std::string getCurrentVersion();
   uint16_t getmotor_current();
   bool getcharging();
   uint8_t getsi1speed();
   uint8_t getsi2speed();
   void move_forward(int speed);
   void move_backward(int speed);
   void turn_left(int speed);
   void turn_right(int speed);
   void move_stop();
   void ota();
   void shut_down();
   void send_speed(int8_t left_speed, int8_t right_speed);
 private:
    

};
extern ROBOT ROBOT_;
extern bool robot_move_;
#endif 
