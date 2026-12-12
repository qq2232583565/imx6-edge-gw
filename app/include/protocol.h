#ifndef IMX6_EDGE_GW_PROTOCOL_H_
#define IMX6_EDGE_GW_PROTOCOL_H_

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace gw {

constexpr uint8_t kProtoMagicHi = 0xAAu;
constexpr uint8_t kProtoMagicLo = 0x55u;
constexpr uint8_t kProtoVersion = 0x01u;
constexpr size_t kProtoHeaderLen = 8u;
constexpr size_t kProtoCrcLen = 2u;
constexpr size_t kProtoMinFrameLen = kProtoHeaderLen + kProtoCrcLen;  // 10 Bytes
constexpr uint16_t kProtoMaxPayload = 4096u;
constexpr uint8_t kProtoAckFlag = 0x80u;

enum ProtoCmd : uint8_t {
    kCmdHeartbeat = 0x01u,
    kCmdTelemetry = 0x02u,
    kCmdAlarm = 0x03u,
    kCmdRemoteCtrl = 0x04u,
};

struct ProtoFrame {
    uint8_t version;
    uint8_t cmd;
    uint16_t seq;
    std::vector<uint8_t> payload;

    ProtoFrame() : version(kProtoVersion), cmd(0), seq(0) {}

    std::string payload_str() const {
        return std::string(reinterpret_cast<const char*>(payload.data()), payload.size());
    }
};

// 标准 CRC16-Modbus（多项式 0xA001，初值 0xFFFF，"123456789" -> 0x4B37）
uint16_t crc16_modbus(const uint8_t* data, size_t len);

// 封包：失败返回 false（如 payload 超过 kProtoMaxPayload）
bool encode_frame(uint8_t cmd, uint16_t seq, const uint8_t* payload, size_t payload_len,
                  std::vector<uint8_t>& out_bytes);

bool encode_frame(uint8_t cmd, uint16_t seq, const std::string& payload,
                  std::vector<uint8_t>& out_bytes);

// 流式帧解析器：自动处理粘包、半包、错位脏字节、CRC 错误与畸形大包
class ProtocolParser {
public:
    ProtocolParser();

    // 喂入任意长度的原始 TCP 字节流，将所有完整合法帧追加输出到 out_frames，返回本次解出的帧数
    size_t feed(const uint8_t* data, size_t len, std::vector<ProtoFrame>& out_frames);

    void reset();

    size_t buffered_bytes() const {
        return rx_buf_.size();
    }
    uint64_t valid_frames() const {
        return valid_frames_;
    }
    uint64_t crc_errors() const {
        return crc_errors_;
    }
    uint64_t header_errors() const {
        return header_errors_;
    }
    uint64_t dropped_bytes() const {
        return dropped_bytes_;
    }

private:
    std::vector<uint8_t> rx_buf_;
    uint64_t valid_frames_;
    uint64_t crc_errors_;
    uint64_t header_errors_;
    uint64_t dropped_bytes_;
};

}  // namespace gw

#endif  // IMX6_EDGE_GW_PROTOCOL_H_