#pragma once

#include <Arduino.h>

// Binary AS5600 telemetry from a remote I2C bridge (e.g. Seeeduino XIAO).
// Stream: bridge TX -> T-Display RX on the former SCL wire (GPIO44).
// Commands: T-Display TX (GPIO43) -> bridge RX (D7); replies on the stream wire.
// See docs/XIAO_UART_AS5600.md
namespace as5600_link {

constexpr uint8_t kSync0 = 0xA5;
constexpr uint8_t kSync1 = 0x56;
constexpr uint8_t kReplySync1 = 0x52;
constexpr uint8_t kFrameLen = 10;
constexpr uint32_t kDefaultBaud = 38400;
constexpr uint32_t kStaleMs = 100;
constexpr uint32_t kCmdTimeoutMs = 2000;
constexpr uint16_t kJitterDefaultMs = 500;
constexpr uint16_t kJitterMinMs = 100;
constexpr uint16_t kJitterMaxMs = 2000;
constexpr uint8_t kScanMaxAddrs = 12;

constexpr uint8_t kReplyPong = 0x01;
constexpr uint8_t kReplySnap = 0x02;
constexpr uint8_t kReplyJitter = 0x03;
constexpr uint8_t kReplyScan = 0x04;
constexpr uint8_t kReplyNack = 0xFE;

constexpr uint8_t kNackUnknown = 0;
constexpr uint8_t kNackI2c = 1;
constexpr uint8_t kNackBusy = 2;

constexpr uint8_t kReplyPongLen = 9;
constexpr uint8_t kReplySnapLen = 11;
constexpr uint8_t kReplyJitterLen = 13;
constexpr uint8_t kReplyNackLen = 6;

enum class BridgeCmd : uint8_t { Ping, Snap, Jitter, Scan };

struct Frame {
  uint8_t seq = 0;
  uint16_t raw = 0;
  uint8_t status = 0;
  uint8_t agc = 0;
  uint16_t magnitude = 0;
};

struct BridgeReply {
  bool valid = false;
  uint8_t req_id = 0;
  uint8_t type = 0;
  uint8_t nack_code = 0;
  uint32_t uptime_ms = 0;   // XIAO millis() at PONG (bridge boot uptime)
  uint32_t rtt_ms = 0;      // T-Display millis() from send to reply
  uint16_t snap_raw = 0;
  uint8_t snap_status = 0;
  uint8_t snap_agc = 0;
  uint16_t snap_magnitude = 0;
  uint16_t jitter_pp = 0;
  uint16_t jitter_samples = 0;
  uint16_t jitter_min = 0;
  uint16_t jitter_max = 0;
  uint8_t scan_count = 0;
  uint8_t scan_addrs[kScanMaxAddrs] = {};
};

// AS5600 STATUS bits: MD 0x20, ML 0x10, MH 0x08. MD must be set before ML/MH apply.
inline const char* magnetStatusLabel(uint8_t status) {
  if ((status & 0x20) == 0) {
    return "lost";
  }
  if ((status & 0x08) != 0) {
    return "too strong";
  }
  if ((status & 0x10) != 0) {
    return "too weak";
  }
  return "healthy";
}

inline bool magnetStatusOk(uint8_t status) {
  return (status & 0x20) != 0 && (status & 0x18) == 0;
}

inline uint8_t crc8(const uint8_t* data, size_t len) {
  uint8_t crc = 0;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (uint8_t bit = 0; bit < 8; ++bit) {
      crc = (crc & 0x80) != 0 ? static_cast<uint8_t>((crc << 1) ^ 0x07)
                              : static_cast<uint8_t>(crc << 1);
    }
  }
  return crc;
}

inline void encode(const Frame& in, uint8_t out[kFrameLen]) {
  out[0] = kSync0;
  out[1] = kSync1;
  out[2] = in.seq;
  out[3] = static_cast<uint8_t>((in.raw >> 8) & 0x0F);
  out[4] = static_cast<uint8_t>(in.raw & 0xFF);
  out[5] = in.status;
  out[6] = in.agc;
  out[7] = static_cast<uint8_t>((in.magnitude >> 8) & 0x0F);
  out[8] = static_cast<uint8_t>(in.magnitude & 0xFF);
  out[9] = crc8(out + 2, 7);
}

inline bool decode(const uint8_t buf[kFrameLen], Frame* out) {
  if (buf[0] != kSync0 || buf[1] != kSync1) {
    return false;
  }
  if (crc8(buf + 2, 7) != buf[9]) {
    return false;
  }
  out->seq = buf[2];
  out->raw = static_cast<uint16_t>(((buf[3] & 0x0F) << 8) | buf[4]);
  out->status = buf[5];
  out->agc = buf[6];
  out->magnitude = static_cast<uint16_t>(((buf[7] & 0x0F) << 8) | buf[8]);
  return true;
}

inline uint8_t replyFrameLen(const uint8_t* buf, uint8_t len) {
  if (len < 4 || buf[0] != kSync0 || buf[1] != kReplySync1) {
    return 0;
  }
  switch (buf[3]) {
    case kReplyPong:
      return kReplyPongLen;
    case kReplySnap:
      return kReplySnapLen;
    case kReplyJitter:
      return kReplyJitterLen;
    case kReplyNack:
      return kReplyNackLen;
    case kReplyScan:
      if (len < 5) {
        return 0;
      }
      return static_cast<uint8_t>(5 + buf[4] + 1);
    default:
      return 0;
  }
}

inline void encodeReply(uint8_t req_id, uint8_t type, const uint8_t* payload,
                        uint8_t payload_len, uint8_t* out, uint8_t out_len) {
  out[0] = kSync0;
  out[1] = kReplySync1;
  out[2] = req_id;
  out[3] = type;
  for (uint8_t i = 0; i < payload_len; ++i) {
    out[4 + i] = payload[i];
  }
  out[out_len - 1] = crc8(out + 2, out_len - 3);
}

inline bool decodeReply(const uint8_t* buf, uint8_t len, BridgeReply* out) {
  const uint8_t need = replyFrameLen(buf, len >= 5 ? 5 : len);
  if (need == 0 || len < need) {
    return false;
  }
  if (crc8(buf + 2, need - 3) != buf[need - 1]) {
    return false;
  }

  out->valid = true;
  out->req_id = buf[2];
  out->type = buf[3];
  out->nack_code = 0;
  out->uptime_ms = 0;
  out->rtt_ms = 0;
  out->snap_raw = 0;
  out->snap_status = 0;
  out->snap_agc = 0;
  out->snap_magnitude = 0;
  out->jitter_pp = 0;
  out->jitter_samples = 0;
  out->jitter_min = 0;
  out->jitter_max = 0;
  out->scan_count = 0;

  switch (buf[3]) {
    case kReplyPong:
      out->uptime_ms = static_cast<uint32_t>(buf[4]) |
                       (static_cast<uint32_t>(buf[5]) << 8) |
                       (static_cast<uint32_t>(buf[6]) << 16) |
                       (static_cast<uint32_t>(buf[7]) << 24);
      break;
    case kReplySnap:
      out->snap_raw =
          static_cast<uint16_t>(((buf[4] & 0x0F) << 8) | buf[5]);
      out->snap_status = buf[6];
      out->snap_agc = buf[7];
      out->snap_magnitude =
          static_cast<uint16_t>(((buf[8] & 0x0F) << 8) | buf[9]);
      break;
    case kReplyJitter:
      out->jitter_pp = static_cast<uint16_t>((buf[4] << 8) | buf[5]);
      out->jitter_samples = static_cast<uint16_t>((buf[6] << 8) | buf[7]);
      out->jitter_min = static_cast<uint16_t>((buf[8] << 8) | buf[9]);
      out->jitter_max = static_cast<uint16_t>((buf[10] << 8) | buf[11]);
      break;
    case kReplyScan:
      out->scan_count = buf[4];
      if (out->scan_count > kScanMaxAddrs) {
        out->scan_count = kScanMaxAddrs;
      }
      for (uint8_t i = 0; i < out->scan_count; ++i) {
        out->scan_addrs[i] = buf[5 + i];
      }
      break;
    case kReplyNack:
      out->nack_code = buf[4];
      break;
    default:
      return false;
  }
  return true;
}

}  // namespace as5600_link
