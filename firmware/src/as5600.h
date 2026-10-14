#pragma once

#include <Arduino.h>

#if defined(AS5600_UART_BRIDGE)
#include "as5600_link.h"
#endif

// AS5600 magnetic rotary encoder.
// Default: local I²C on the T-Display (see docs/T-Display-S3_Pinout.md).
// AS5600_UART_BRIDGE: remote bridge over UART (former SCL/SDA wires).
class As5600Sensor {
 public:
#if defined(AS5600_UART_BRIDGE)
  void begin(uint8_t rx_pin, uint8_t tx_pin,
             uint32_t baud = as5600_link::kDefaultBaud);
#else
  void begin(uint8_t sda, uint8_t scl, uint8_t addr = 0x36);
#endif
  bool update();

  bool ok() const { return ok_; }
  uint16_t rawAngle() const { return raw_angle_; }
  float angleDegrees() const { return raw_angle_ * (360.0f / 4096.0f); }

  bool statusOk() const { return status_ok_; }
  bool magnetDetected() const { return (status_ & 0x20) != 0; }
  bool magnetTooWeak() const { return (status_ & 0x10) != 0; }
  bool magnetTooStrong() const { return (status_ & 0x08) != 0; }
  uint8_t statusRaw() const { return status_; }

  uint8_t agc() const { return agc_; }
  uint16_t magnitude() const { return magnitude_; }

  bool linkOk() const { return ok_; }
#if defined(AS5600_UART_BRIDGE)
  uint32_t linkAgeMs() const;
  uint32_t streamFrameMs() const { return last_frame_ms_; }
  bool sendBridgeCommand(as5600_link::BridgeCmd cmd, uint8_t req_id,
                         uint16_t arg_ms = as5600_link::kJitterDefaultMs);
  bool bridgeBusy() const;
  bool bridgeReplyReady() const;
  const as5600_link::BridgeReply& bridgeReply() const;
  void clearBridgeReply();

  void applyStreamSample(uint16_t raw, uint8_t status, uint8_t agc,
                         uint16_t magnitude);
  void applyBridgeReply(const as5600_link::BridgeReply& reply);
#endif
  const char* linkLabel() const {
#if defined(AS5600_UART_BRIDGE)
    return "UART";
#else
    return "I2C";
#endif
  }

 private:
#if !defined(AS5600_UART_BRIDGE)
  bool readRegisters(uint8_t reg, uint8_t* buf, uint8_t len);
#endif
#if defined(AS5600_UART_BRIDGE)
  void pollUart();
  void logUartDiagnostics();
  struct UartDiagnostics {
    uint32_t bytes = 0, valid = 0, bad = 0, matched = 0, ignored = 0;
    uint32_t timeouts = 0, partial = 0, sent = 0, last_log = 0;
    uint8_t tail[16] = {}, tail_head = 0, tail_count = 0;
    uint8_t last_reply_id = 0, last_reply_type = 0;
    uint8_t rx_pin = 0, tx_pin = 0;
    uint32_t baud = 0;
  } diag_;
#endif

  uint8_t addr_ = 0x36;
  uint8_t field_div_ = 0;
  uint16_t raw_angle_ = 0;
  uint8_t status_ = 0;
  uint8_t agc_ = 0;
  uint16_t magnitude_ = 0;
  bool ok_ = false;
  bool status_ok_ = false;
#if defined(AS5600_UART_BRIDGE)
  HardwareSerial* uart_ = nullptr;
  uint32_t last_frame_ms_ = 0;
  uint8_t rx_buf_[6 + as5600_link::kScanMaxAddrs] = {};
  uint8_t rx_len_ = 0;
  uint8_t rx_mode_ = 0;
  uint32_t rx_last_byte_ms_ = 0;
  bool bridge_pending_ = false;
  uint8_t bridge_req_id_ = 0;
  uint32_t bridge_sent_ms_ = 0;
  as5600_link::BridgeReply bridge_reply_;
#endif
};
