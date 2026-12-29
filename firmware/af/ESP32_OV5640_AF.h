/*
  ESP32_OV5640_AF.h - Library for OV5640 Auto Focus (ESP32 Camera)
  Created by Eric Nam, December 08, 2021.
  Released into the public domain.
*/

#ifndef ESP32_OV5640_AF_h
#define ESP32_OV5640_AF_h

#include <Arduino.h>
#include <cstdint>
#include "ESP32_OV5640_cfg.h"
#include "esp_camera.h"

enum class AfPoll : uint8_t {Pending,Qualified,Failed};
enum class AfStage : uint8_t {Idle,Trigger,Result,Qualified,Failed};
struct AfObservation {
  AfStage stage=AfStage::Idle;
  int status=-1,ack=-1,command=-1;
  bool busy_seen=false,params_valid=false;
  int params[5]={-1,-1,-1,-1,-1};
  int live_result4=-1;
  const char* failure="none";
};
class OV5640 {
private:
  sensor_t* sensor=nullptr;
  bool isOV5640;
  AfObservation observation_{};
  std::uint32_t started_=0;
  bool release_needed_=false,single_initialized_=false;
  bool command(uint8_t cmd);
  bool idleWithin(std::uint32_t timeout_ms,int expected_status=-1);
  bool shortCommand(uint8_t cmd);
  AfPoll fail(const char* reason);

public:
  OV5640();
  bool start(sensor_t* _sensor);
  uint8_t focusInit();
  uint8_t getFWStatus();
  uint8_t Focus_Test();
  AfPoll pollFocus();
  const AfObservation& observation() const {return observation_;}
  bool singleQualified() const {return single_initialized_&&observation_.stage==AfStage::Qualified&&release_needed_;}
  bool verifySingleFocus();
  bool releasePending() const {return release_needed_;}
  bool releaseFocus();
  bool relaunchZones();
};

#endif