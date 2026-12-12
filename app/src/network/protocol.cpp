#include "protocol.h"

#include <cstring>

namespace gw {
namespace {

inline uint16_t read_be16(const uint8_t* p) {
    return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | static_cast<uint16_t>(p[1]));
}

inline void write_be16(uint8_t* p, uint16_t val) {
    p[0] = static_cast<uint8_t>((val >> 8) & 0xFFu);
    p[1] = static_cast<uint8_t>(val & 0xFFu);
}

}  // namespace

uint16_t crc16_modbus(const uint8_t* data, size_t len) {
    uint16_t crc = 0xFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= static_cast<uint16_t>(data[i]);
        for (int bit = 0; bit < 8; ++bit) {
            if (crc & 0x0001u) {
                crc = static_cast<uint16_t>((crc >> 1) ^ 0xA001u);
            } else {
                crc = static_cast<uint16_t>(crc >> 1);
            }
        }
    }
    return crc;
}

bool encode_frame(uint8_t cmd, uint16_t seq, const uint8_t* payload, size_t payload_len,
                  std::vector<uint8_t>& out_bytes) {
    if (payload_len > kProtoMaxPayload) {
        return false;
    }
    if (payload_len > 0 && payload == nullptr) {
        return false;
    }

    const size_t total_len = kProtoHeaderLen + payload_len + kProtoCrcLen;
    out_bytes.resize(total_len);

    out_bytes[0] = kProtoMagicHi;
    out_bytes[1] = kProtoMagicLo;
    out_bytes[2] = kProtoVersion;
    out_bytes[3] = cmd;
    write_be16(&out_bytes[4], seq);
    write_be16(&out_bytes[6], static_cast<uint16_t>(payload_len));

    if (payload_len > 0) {
        std::memcpy(&out_bytes[kProtoHeaderLen], payload, payload_len);
    }

    const uint16_t crc = crc16_modbus(out_bytes.data(), kProtoHeaderLen + payload_len);
    write_be16(&out_bytes[kProtoHeaderLen + payload_len], crc);
    return true;
}

bool encode_frame(uint8_t cmd, uint16_t seq, const std::string& payload,
                  std::vector<uint8_t>& out_bytes) {
    return encode_frame(cmd, seq, reinterpret_cast<const uint8_t*>(payload.data()), payload.size(),
                        out_bytes);
}

ProtocolParser::ProtocolParser()
    : valid_frames_(0), crc_errors_(0), header_errors_(0), dropped_bytes_(0) {
    rx_buf_.reserve(kProtoMinFrameLen + 512u);
}

void ProtocolParser::reset() {
    rx_buf_.clear();
}

size_t ProtocolParser::feed(const uint8_t* data, size_t len, std::vector<ProtoFrame>& out_frames) {
    if (data != nullptr && len > 0) {
        rx_buf_.insert(rx_buf_.end(), data, data + len);
    }

    size_t parsed_now = 0;

    while (rx_buf_.size() >= 2u) {
        // 1. 寻找 0xAA 0x55 帧头，跳过前面的脏字节
        if (rx_buf_[0] != kProtoMagicHi || rx_buf_[1] != kProtoMagicLo) {
            rx_buf_.erase(rx_buf_.begin());
            ++dropped_bytes_;
            continue;
        }

        // 2. 帧头尚未收齐 8 字节，等待后续半包到达
        if (rx_buf_.size() < kProtoHeaderLen) {
            break;
        }

        const uint8_t version = rx_buf_[2];
        const uint8_t cmd = rx_buf_[3];
        const uint16_t seq = read_be16(&rx_buf_[4]);
        const uint16_t payload_len = read_be16(&rx_buf_[6]);

        // 3. 校验版本与载荷长度上限，防止畸形大包阻塞或 OOM
        if (version != kProtoVersion || payload_len > kProtoMaxPayload) {
            ++header_errors_;
            rx_buf_.erase(rx_buf_.begin());
            ++dropped_bytes_;
            continue;
        }

        const size_t frame_len = kProtoHeaderLen + static_cast<size_t>(payload_len) + kProtoCrcLen;

        // 4. 整帧尚未收齐，等待下一批 TCP 数据
        if (rx_buf_.size() < frame_len) {
            break;
        }

        // 5. CRC16 完整性校验
        const uint16_t expected_crc = crc16_modbus(rx_buf_.data(), kProtoHeaderLen + payload_len);
        const uint16_t actual_crc = read_be16(&rx_buf_[kProtoHeaderLen + payload_len]);
        if (expected_crc != actual_crc) {
            // 仅丢弃 1 字节重新滑窗同步，避免吞掉紧随其后的真实合法帧
            ++crc_errors_;
            rx_buf_.erase(rx_buf_.begin());
            ++dropped_bytes_;
            continue;
        }

        // 6. 解出完整合法帧
        ProtoFrame frame;
        frame.version = version;
        frame.cmd = cmd;
        frame.seq = seq;
        if (payload_len > 0) {
            frame.payload.assign(rx_buf_.begin() + kProtoHeaderLen,
                                 rx_buf_.begin() + kProtoHeaderLen + payload_len);
        }
        out_frames.push_back(frame);
        ++valid_frames_;
        ++parsed_now;

        rx_buf_.erase(rx_buf_.begin(), rx_buf_.begin() + frame_len);
    }

    // 防止只剩单个脏字节（非 0xAA）滞留缓冲区
    if (rx_buf_.size() == 1u && rx_buf_[0] != kProtoMagicHi) {
        rx_buf_.clear();
        ++dropped_bytes_;
    }

    return parsed_now;
}

}  // namespace gw