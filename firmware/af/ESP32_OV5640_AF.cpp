/*
  ESP32_OV5640_AF.cpp - Library for OV5640 Auto Focus (ESP32 Camera)
  Created by Eric Nam, December 08, 2021.
  Released into the public domain.
*/

#include "ESP32_OV5640_AF.h"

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
  sensor = _sensor;
  if (!sensor) return false;
  const int vid = sensor->get_reg(sensor, OV5640_CHIPID_HIGH, 0xff);
  const int pid = sensor->get_reg(sensor, OV5640_CHIPID_LOW, 0xff);

  isOV5640 = (vid == 0x56) && (pid == 0x40);
  return isOV5640;
}

uint8_t OV5640::focusInit() {
  if (!isOV5640) return AF_UNSUPPORTED_SENSOR;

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

  return AF_OK;
}

uint8_t OV5640::autoFocusMode() {
  if (!isOV5640) return AF_UNSUPPORTED_SENSOR;

  int rc = 0;
  int temp = 0;
  uint16_t retry = 0;
  rc = sensor->set_reg(sensor, OV5640_CMD_MAIN, 0xff, 0x01);
  if (rc != 0) return AF_REGISTER_ERROR;
  rc = sensor->set_reg(sensor, OV5640_CMD_MAIN, 0xff, 0x08);
  if (rc != 0) return AF_REGISTER_ERROR;
  do {
    temp = sensor->get_reg(sensor, OV5640_CMD_ACK, 0xff);
    if(temp<0 || temp==0xff) return AF_REGISTER_ERROR;
    retry++;
    if (retry > 1000) return AF_TIMEOUT;
    delay(5);
  } while (temp != 0x00);
  rc = sensor->set_reg(sensor, OV5640_CMD_ACK, 0xff, 0x01);
  if (rc != 0) return AF_REGISTER_ERROR;
  rc = sensor->set_reg(sensor, OV5640_CMD_MAIN, 0xff, AF_CONTINUE_AUTO_FOCUS);
  if (rc != 0) return AF_REGISTER_ERROR;
  retry = 0;
  do {
    temp = sensor->get_reg(sensor, OV5640_CMD_ACK, 0xff);
    if(temp<0 || temp==0xff) return AF_REGISTER_ERROR;
    retry++;
    if (retry > 1000) return AF_TIMEOUT;
    delay(5);
  } while (temp != 0x00);
  return AF_OK;
}

uint8_t OV5640::getFWStatus() {
  if (!isOV5640) return AF_UNSUPPORTED_SENSOR;
  const int rc = sensor->get_reg(sensor, OV5640_CMD_FW_STATUS, 0xff);
  if (rc < 0 || rc == 0xff) return AF_REGISTER_ERROR;
  return static_cast<uint8_t>(rc);
}

uint8_t OV5640::Focus_Test() {
  if (!isOV5640) return AF_UNSUPPORTED_SENSOR;
  const int rc = sensor->set_reg(sensor, OV5640_CMD_MAIN,0xff, 0x03);
  return rc == 0 ? AF_OK : AF_REGISTER_ERROR;
}
