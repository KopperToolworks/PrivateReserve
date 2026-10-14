#include "as5600.h"

#if defined(AS5600_UART_BRIDGE)
#include "as5600_link.h"
#include "soc/uart_struct.h"
#include "soc/gpio_struct.h"
#include "soc/gpio_sig_map.h"
#include "soc/io_mux_reg.h"
#else
#include <Wire.h>
#endif

namespace {

#if !defined(AS5600_UART_BRIDGE)
constexpr uint8_t kRegStatus = 0x0B;
constexpr uint8_t kRegRawAngle = 0x0C;
constexpr uint8_t kRegAgc = 0x1A;
constexpr uint8_t kRegMagnitude = 0x1B;
#endif

#if defined(AS5600_UART_BRIDGE)
enum class RxMode : uint8_t { Hunt, Stream, Reply };
#endif

}  // namespace

#if defined(AS5600_UART_BRIDGE)

void As5600Sensor::applyStreamSample(uint16_t raw, uint8_t status, uint8_t agc,
                                     uint16_t magnitude) {
  raw_angle_ = raw;
  status_ = status;
  agc_ = agc;
  magnitude_ = magnitude;
  status_ok_ = true;
  ok_ = true;
  last_frame_ms_ = millis();
}

void As5600Sensor::applyBridgeReply(const as5600_link::BridgeReply& reply) {
  if (!bridge_pending_ || reply.req_id != bridge_req_id_) {
    ++diag_.ignored;
    return;
  }
  ++diag_.matched;
  bridge_reply_ = reply;
  bridge_reply_.valid = true;
  bridge_reply_.rtt_ms = millis() - bridge_sent_ms_;
  bridge_pending_ = false;
}

void As5600Sensor::begin(uint8_t rx_pin, uint8_t tx_pin, uint32_t baud) {
  static HardwareSerial bridge_serial(1);
  uart_ = &bridge_serial;
  uart_->begin(baud, SERIAL_8N1, rx_pin, tx_pin);
  diag_ = {};
  diag_.rx_pin = rx_pin;
  diag_.tx_pin = tx_pin;
  diag_.baud = baud;
  ok_ = false;
  status_ok_ = false;
  raw_angle_ = 0;
  status_ = 0;
  agc_ = 0;
  magnitude_ = 0;
  last_frame_ms_ = 0;
  rx_mode_ = static_cast<uint8_t>(RxMode::Hunt);
  rx_len_ = 0;
  rx_last_byte_ms_ = 0;
  bridge_pending_ = false;
  bridge_req_id_ = 0;
  bridge_sent_ms_ = 0;
  bridge_reply_ = {};
}

void As5600Sensor::pollUart() {
  if (!uart_) {
    ok_ = false;
    return;
  }
#if !defined(TDISPLAY_S3_PROD)
  // Legacy bench shortcut. Production USB input belongs to its command parser;
  // consuming even one byte here corrupts line-oriented trace commands.
  if (Serial && Serial.available()) {
    const int command = Serial.read();
    if (command == 'p' && !bridge_pending_) {
      sendBridgeCommand(as5600_link::BridgeCmd::Ping, 250);
    }

  }
#endif

  if (rx_len_ > 0 && rx_last_byte_ms_ != 0 &&
      (millis() - rx_last_byte_ms_) > 50) {
    rx_len_ = 0;
    rx_mode_ = static_cast<uint8_t>(RxMode::Hunt);
    ++diag_.partial;
  }

  while (uart_->available() > 0) {
    const int value = uart_->read();
    if (value < 0) break;
    const uint8_t b = static_cast<uint8_t>(value);
    ++diag_.bytes;
    diag_.tail[diag_.tail_head] = b;
    diag_.tail_head = (diag_.tail_head + 1) % sizeof(diag_.tail);
    if (diag_.tail_count < sizeof(diag_.tail)) ++diag_.tail_count;
    rx_last_byte_ms_ = millis();
    RxMode rx = static_cast<RxMode>(rx_mode_);

    if (rx == RxMode::Hunt) {
      if (b != as5600_link::kSync0) {
        continue;
      }
      rx_buf_[0] = b;
      rx_len_ = 1;
      rx_mode_ = static_cast<uint8_t>(RxMode::Stream);
      continue;
    }

    if (rx_len_ == 1) {
      if (b == as5600_link::kSync1) {
        rx_buf_[1] = b;
        rx_len_ = 2;
        rx_mode_ = static_cast<uint8_t>(RxMode::Stream);
        continue;
      }
      if (b == as5600_link::kReplySync1) {
        rx_buf_[1] = b;
        rx_len_ = 2;
        rx_mode_ = static_cast<uint8_t>(RxMode::Reply);
        continue;
      }
      rx_len_ = (b == as5600_link::kSync0) ? 1 : 0;
      rx_mode_ = static_cast<uint8_t>(RxMode::Hunt);
      if (rx_len_ == 1) {
        rx_buf_[0] = as5600_link::kSync0;
      }
      continue;
    }

    rx_buf_[rx_len_++] = b;
    rx = static_cast<RxMode>(rx_mode_);

    if (rx == RxMode::Stream) {
      if (rx_len_ < as5600_link::kFrameLen) {
        continue;
      }
      rx_len_ = 0;
      rx_mode_ = static_cast<uint8_t>(RxMode::Hunt);

      as5600_link::Frame frame;
      if (!as5600_link::decode(rx_buf_, &frame)) {
        ++diag_.bad;
        continue;
      }
      applyStreamSample(frame.raw, frame.status, frame.agc, frame.magnitude);
      continue;
    }

    const uint8_t need = as5600_link::replyFrameLen(rx_buf_, rx_len_);
    if (need == 0) {
      if (rx_len_ >= 5) {
        ++diag_.bad;
        rx_len_ = 0;
        rx_mode_ = static_cast<uint8_t>(RxMode::Hunt);
      }
      continue;
    }
    if (rx_len_ < need) {
      continue;
    }

    as5600_link::BridgeReply reply;
    if (as5600_link::decodeReply(rx_buf_, need, &reply)) {
      ++diag_.valid;
      diag_.last_reply_id = reply.req_id;
      diag_.last_reply_type = reply.type;
      applyBridgeReply(reply);
    } else {
      ++diag_.bad;
    }
    rx_len_ = 0;
    rx_mode_ = static_cast<uint8_t>(RxMode::Hunt);
  }

  if (bridge_pending_ &&
      (millis() - bridge_sent_ms_) > as5600_link::kCmdTimeoutMs) {
    bridge_reply_.valid = true;
    bridge_reply_.type = as5600_link::kReplyNack;
    bridge_reply_.nack_code = 0xFF;
    bridge_reply_.req_id = bridge_req_id_;
    bridge_reply_.rtt_ms = millis() - bridge_sent_ms_;
    bridge_pending_ = false;
    ++diag_.timeouts;
  }

  if (ok_ && (millis() - last_frame_ms_) > as5600_link::kStaleMs) {
    ok_ = false;
    status_ok_ = false;
  }
#if !defined(TDISPLAY_S3_PROD)
  logUartDiagnostics(); // Bench stream must not interleave production USB records.
#endif
}

void As5600Sensor::logUartDiagnostics() {
  const uint32_t now = millis();
  if (now - diag_.last_log < 1000 || !Serial) return;
  diag_.last_log = now;
  char tail[sizeof(diag_.tail) * 3 + 1] = {};
  for (uint8_t i = 0; i < diag_.tail_count; ++i) {
    const uint8_t index = (diag_.tail_head + sizeof(diag_.tail) -
                           diag_.tail_count + i) % sizeof(diag_.tail);
    snprintf(tail + i * 3, 4, "%02X ", diag_.tail[index]);
  }
  Serial.printf("[uart-diag-v3] ms=%lu RX=%u TX=%u baud=%lu sent=%lu bytes=%lu "
                "valid=%lu bad=%lu matched=%lu ignored=%lu timeout=%lu partial=%lu "
                "pending=%u req=%u last_id=%u type=%02X tail=[%s]\n",
                (unsigned long)now, diag_.rx_pin, diag_.tx_pin,
                (unsigned long)diag_.baud, (unsigned long)diag_.sent,
                (unsigned long)diag_.bytes, (unsigned long)diag_.valid,
                (unsigned long)diag_.bad, (unsigned long)diag_.matched,
                (unsigned long)diag_.ignored, (unsigned long)diag_.timeouts,
                (unsigned long)diag_.partial, bridge_pending_, bridge_req_id_,
                diag_.last_reply_id, diag_.last_reply_type, tail);
  Serial.printf("[uart-reg] baud=%lu conf0=%08lx matrix=%08lx gpio44=%d iomux=%08lx\n",
                (unsigned long)uart_->baudRate(), (unsigned long)UART1.conf0.val,
                (unsigned long)GPIO.func_in_sel_cfg[U1RXD_IN_IDX].val,
                digitalRead(44), (unsigned long)REG_READ(GPIO_PIN_MUX_REG[44]));
}

bool As5600Sensor::update() {
  pollUart();
  return ok_;
}

uint32_t As5600Sensor::linkAgeMs() const {
  if (last_frame_ms_ == 0) {
    return UINT32_MAX;
  }
  return millis() - last_frame_ms_;
}

bool As5600Sensor::bridgeBusy() const { return bridge_pending_; }

bool As5600Sensor::bridgeReplyReady() const {
  return bridge_reply_.valid && !bridge_pending_;
}

const as5600_link::BridgeReply& As5600Sensor::bridgeReply() const {
  return bridge_reply_;
}

void As5600Sensor::clearBridgeReply() { bridge_reply_ = {}; }

bool As5600Sensor::sendBridgeCommand(as5600_link::BridgeCmd cmd, uint8_t req_id,
                                     uint16_t arg_ms) {
  if (!uart_ || bridge_pending_) {
    return false;
  }
  char line[32];
  switch (cmd) {
    case as5600_link::BridgeCmd::Ping:
      snprintf(line, sizeof(line), "PING %u\n", req_id);
      break;
    case as5600_link::BridgeCmd::Snap:
      snprintf(line, sizeof(line), "SNAP %u\n", req_id);
      break;
    case as5600_link::BridgeCmd::Jitter:
      snprintf(line, sizeof(line), "JITTER %u %u\n", req_id, arg_ms);
      break;
    case as5600_link::BridgeCmd::Scan:
      snprintf(line, sizeof(line), "SCAN %u\n", req_id);
      break;
    default:
      return false;
  }
  bridge_reply_ = {};
  bridge_req_id_ = req_id;
  bridge_sent_ms_ = millis();
  bridge_pending_ = true;
  uart_->print(line);
  ++diag_.sent;
  return true;
}

#else

bool As5600Sensor::readRegisters(uint8_t reg, uint8_t* buf, uint8_t len) {
  Wire.beginTransmission(addr_);
  Wire.write(reg);
  if (Wire.endTransmission(true) != 0) {
    return false;
  }
  const size_t n = Wire.requestFrom(addr_, len);
  if (n != len) {
    return false;
  }
  for (uint8_t i = 0; i < len; ++i) {
    buf[i] = Wire.read();
  }
  return true;
}

void As5600Sensor::begin(uint8_t sda, uint8_t scl, uint8_t addr) {
  addr_ = addr;
  Wire.begin(sda, scl);
  Wire.setClock(100000);
  Wire.setTimeOut(10);
  ok_ = false;
  status_ok_ = false;
  raw_angle_ = 0;
  status_ = 0;
  agc_ = 0;
  magnitude_ = 0;
  field_div_ = 0;
  update();
}

bool As5600Sensor::update() {
  uint8_t head[3];
  if (!readRegisters(kRegStatus, head, 3)) {
    ok_ = false;
    status_ok_ = false;
    return false;
  }
  status_ = head[0];
  status_ok_ = true;
  raw_angle_ = static_cast<uint16_t>(((head[1] & 0x0F) << 8) | head[2]);
  ok_ = true;

  if ((++field_div_ & 0x0F) == 0) {
    uint8_t field[3];
    if (readRegisters(kRegAgc, field, 3)) {
      agc_ = field[0];
      magnitude_ = static_cast<uint16_t>(((field[1] & 0x0F) << 8) | field[2]);
    }
  }

  return true;
}

#endif
