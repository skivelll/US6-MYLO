/*
  ESP32_OV5640_AF.cpp - Library for OV5640 Auto Focus (ESP32 Camera)
  Created by Eric Nam, December 08, 2021.
  Released into the public domain.
*/

#include "ESP32_OV5640_AF.h"
#include "mylo/focus_gate.hpp"

namespace {
constexpr uint8_t AF_OK = 0;
// Firmware status uses 0x00..0x0f and 0x80..0x8f while focusing, so errors
// must stay outside that range when getFWStatus() is consumed by main.cpp.
constexpr uint8_t AF_REGISTER_ERROR = 0xff;
constexpr uint8_t AF_TIMEOUT = 0xfe;
constexpr uint8_t AF_UNSUPPORTED_SENSOR = 0xfd;
}

OV5640::OV5640() {
  isOV5640 = false;
}

bool OV5640::start(sensor_t* _sensor) {
  single_initialized_=false;release_needed_=false;observation_={};isOV5640=false;
  sensor = _sensor;
  if (!sensor) return false;
  const int vid = sensor->get_reg(sensor, OV5640_CHIPID_HIGH, 0xff);
  const int pid = sensor->get_reg(sensor, OV5640_CHIPID_LOW, 0xff);

  isOV5640 = (vid == 0x56) && (pid == 0x40);
  return isOV5640;
}

uint8_t OV5640::focusInit() {
  single_initialized_=false;release_needed_=false;observation_={};
  if (!isOV5640) return AF_UNSUPPORTED_SENSOR;
  static_assert(sizeof(OV5640_AF_Config)==4077,"AF R2 qualifies only the reviewed single-mode blob");

  uint16_t i;
  uint16_t addr = 0x8000;
  int state = 0x8F;
  int rc = 0;
  rc = sensor->set_reg(sensor, 0x3000, 0xff, 0x20);  //reset
  if (rc != 0) return AF_REGISTER_ERROR;

  for (i = 0; i < sizeof(OV5640_AF_Config); i++) {
    rc = sensor->set_reg(sensor, addr, 0xff, OV5640_AF_Config[i]);
    if (rc != 0) return AF_REGISTER_ERROR;

    addr++;
  }

  if(sensor->set_reg(sensor, OV5640_CMD_MAIN, 0xff, 0x00) ||
     sensor->set_reg(sensor, OV5640_CMD_ACK, 0xff, 0x00) ||
     sensor->set_reg(sensor, OV5640_CMD_PARA0, 0xff, 0x00) ||
     sensor->set_reg(sensor, OV5640_CMD_PARA1, 0xff, 0x00) ||
     sensor->set_reg(sensor, OV5640_CMD_PARA2, 0xff, 0x00) ||
     sensor->set_reg(sensor, OV5640_CMD_PARA3, 0xff, 0x00) ||
     sensor->set_reg(sensor, OV5640_CMD_PARA4, 0xff, 0x00) ||
     sensor->set_reg(sensor, OV5640_CMD_FW_STATUS, 0xff, 0x7f) ||
     sensor->set_reg(sensor, 0x3000, 0xff, 0x00)) return AF_REGISTER_ERROR;

  i = 0;
  do {
    state = sensor->get_reg(sensor, 0x3029, 0xff);
    if(state<0 || state==0xff) return AF_REGISTER_ERROR;
    delay(5);
    i++;
    if (i > 1000) return AF_TIMEOUT;
  } while (state != FW_STATUS_S_IDLE);

  if(sensor->get_reg(sensor,OV5640_CMD_ACK,0xff)!=0 ||
     sensor->get_reg(sensor,OV5640_CMD_MAIN,0xff)!=0)return AF_REGISTER_ERROR;
  // Download/reset zeroes internal continuous-enable bit03. No CAF API here.
  single_initialized_=true;
  return AF_OK;
}

uint8_t OV5640::getFWStatus() {
  if (!isOV5640) return AF_UNSUPPORTED_SENSOR;
  const int rc = sensor->get_reg(sensor, OV5640_CMD_FW_STATUS, 0xff);
  if (rc < 0 || rc == 0xff) return AF_REGISTER_ERROR;
  return static_cast<uint8_t>(rc);
}


AfPoll OV5640::fail(const char* reason) {
  observation_.failure=reason;
  observation_.stage=AfStage::Failed;
  return AfPoll::Failed;
}

// OmniVision firmware user guide: host sets ACK before MAIN, and waits
// for MAIN and ACK to clear. Never overwrite a pending command.
bool OV5640::command(uint8_t cmd) {
  if(!isOV5640||!single_initialized_||(cmd!=0x03&&cmd!=0x07&&cmd!=0x08&&cmd!=0x12))return false;
  if(sensor->get_reg(sensor,OV5640_CMD_ACK,0xff)!=0 ||
     sensor->get_reg(sensor,OV5640_CMD_MAIN,0xff)!=0)return false;
  if(sensor->set_reg(sensor,OV5640_CMD_ACK,0xff,1)!=0)return false;
  return sensor->set_reg(sensor,OV5640_CMD_MAIN,0xff,cmd)==0;
}
bool OV5640::idleWithin(std::uint32_t timeout_ms,int expected_status) {
  if(!isOV5640||!single_initialized_)return false;
  const auto started=static_cast<std::uint32_t>(millis());
  do {
    const int ack=sensor->get_reg(sensor,OV5640_CMD_ACK,0xff);
    const int cmd=sensor->get_reg(sensor,OV5640_CMD_MAIN,0xff);
    observation_.ack=ack;observation_.command=cmd;
    if(ack<0||cmd<0||ack>1||cmd==0xff)return false;
    if(ack==0&&cmd==0){
      if(expected_status<0)return true;
      observation_.status=sensor->get_reg(sensor,OV5640_CMD_FW_STATUS,0xff);
      if(observation_.status<0||observation_.status==0xff)return false;
      if(observation_.status==expected_status)return true;
    }
    if(std::uint32_t(millis()-started)>=timeout_ms)return false;
    delay(5);
  }while(true);
}
bool OV5640::shortCommand(uint8_t cmd) {
  return command(cmd)&&idleWithin(500,FW_STATUS_S_IDLE);
}
bool OV5640::verifySingleFocus() {
  if(!singleQualified())return false;
  observation_.status=sensor->get_reg(sensor,OV5640_CMD_FW_STATUS,0xff);
  observation_.ack=sensor->get_reg(sensor,OV5640_CMD_ACK,0xff);
  observation_.command=sensor->get_reg(sensor,OV5640_CMD_MAIN,0xff);
  observation_.live_result4=sensor->get_reg(sensor,OV5640_CMD_PARA4,0xff);
  if(observation_.status!=FW_STATUS_S_FOCUSED||observation_.ack!=0||observation_.command!=0||observation_.live_result4!=0){
    fail("single_qualification_lost");return false;
  }
  return true;
}
bool OV5640::releaseFocus() {
  if(!release_needed_)return true;
  // Do not overwrite a pending command. The exact 08 path releases the
  // scan and sets status70; ACK completion alone is not enough.
  if(!idleWithin(500)||!shortCommand(0x08))return false;
  release_needed_=false;
  observation_.stage=AfStage::Idle;
  return true;
}
bool OV5640::relaunchZones() {
  return single_initialized_&&!release_needed_&&shortCommand(0x12);
}
uint8_t OV5640::Focus_Test() {
  if (!isOV5640) return AF_UNSUPPORTED_SENSOR;
  if(!single_initialized_){fail("single_blob_not_initialized");return AF_REGISTER_ERROR;}
  if(release_needed_&&!releaseFocus()){fail("release_unverified");return AF_REGISTER_ERROR;}
  observation_={};
  const int state=sensor->get_reg(sensor,OV5640_CMD_FW_STATUS,0xff);
  if(state!=FW_STATUS_S_IDLE){fail("not_idle");return AF_REGISTER_ERROR;}
  // Track possible command side effects even if the ACK or MAIN write fails.
  if(sensor->get_reg(sensor,OV5640_CMD_ACK,0xff)!=0||
     sensor->get_reg(sensor,OV5640_CMD_MAIN,0xff)!=0){fail("command_busy");return AF_REGISTER_ERROR;}
  release_needed_=true;
  started_=static_cast<std::uint32_t>(millis());
  if(!command(AF_TRIG_SINGLE_AUTO_FOCUS)){fail("trigger_write");return AF_REGISTER_ERROR;}
  observation_.stage=AfStage::Trigger;
  observation_.status=sensor->get_reg(sensor,OV5640_CMD_FW_STATUS,0xff);
  if(observation_.status<0||observation_.status==0xff){fail("status_read");return AF_REGISTER_ERROR;}
  observation_.busy_seen=mylo::focus_firmware_busy(static_cast<std::uint8_t>(observation_.status));
  return AF_OK;
}
AfPoll OV5640::pollFocus() {
  if(observation_.stage==AfStage::Qualified)return AfPoll::Qualified;
  if(observation_.stage==AfStage::Idle||observation_.stage==AfStage::Failed)return AfPoll::Failed;
  const auto elapsed=std::uint32_t(millis()-started_);
  if(elapsed>=3000)return fail("focus_timeout");
  observation_.status=sensor->get_reg(sensor,OV5640_CMD_FW_STATUS,0xff);
  observation_.ack=sensor->get_reg(sensor,OV5640_CMD_ACK,0xff);
  observation_.command=sensor->get_reg(sensor,OV5640_CMD_MAIN,0xff);
  const auto state=observation_.status;
  if(state<0||state==0xff||observation_.ack<0||observation_.ack>1||
     observation_.command<0||observation_.command==0xff)return fail("register_read");
  if(observation_.stage==AfStage::Trigger&&mylo::focus_firmware_busy(static_cast<std::uint8_t>(state)))
    observation_.busy_seen=true;
  if(observation_.ack||observation_.command)return AfPoll::Pending;
  switch(observation_.stage) {
    case AfStage::Trigger:
      // Completion status is not a focus result. Retain the fresh-busy gate.
      if(state!=FW_STATUS_S_FOCUSED||!observation_.busy_seen||elapsed<50)return AfPoll::Pending;
      if(!command(0x07))return fail("result_write");
      observation_.stage=AfStage::Result;
      return AfPoll::Pending;
    case AfStage::Result: {
      if(state!=FW_STATUS_S_FOCUSED)return fail("result_status");
      for(unsigned i=0;i<5;++i){
        const int value=sensor->get_reg(sensor,OV5640_CMD_PARA0+i,0xff);
        if(value<0||value>255)return fail("result_read");
        observation_.params[i]=value;
      }
      observation_.params_valid=true;
      observation_.live_result4=observation_.params[4];
      // This exact MCU image's 07 handler returns bit37 in PARA4. It
      // echoes PARA0..3 unchanged: those zeros do NOT establish focus.
      // Single 03 clears scan-active on completion. 06 is a CAF-bit
      // clear that returns without clearing ACK; never send it here.
      if(observation_.params[4]!=0)return fail("single_result4_failed");
      observation_.stage=AfStage::Qualified;
      return AfPoll::Qualified;
    }
    default:return fail("invalid_stage");
  }
}