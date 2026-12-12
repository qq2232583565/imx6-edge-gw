#include "protocol.h"

#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

namespace {

void test_crc16_standard_vector() {
    const char* vec = "123456789";
    const uint16_t crc = gw::crc16_modbus(reinterpret_cast<const uint8_t*>(vec), 9);
    assert(crc == 0x4B37u);
    std::cout << "[PASS] test_crc16_standard_vector (0x4B37)\n";
}

void test_fragmented_byte_by_byte() {
    std::vector<uint8_t> raw;
    assert(gw::encode_frame(gw::kCmdTelemetry, 1001, "{\"als\":320,\"ps\":15}", raw));

    // 核对大端序字节排布：magic=0xAA 0x55, seq=1001 (0x03 0xE9)
    assert(raw[0] == 0xAAu && raw[1] == 0x55u);
    assert(raw[4] == 0x03u && raw[5] == 0xE9u);

    gw::ProtocolParser parser;
    std::vector<gw::ProtoFrame> frames;

    // 每次只喂 1 个字节（极端拆包/半包场景）
    for (size_t i = 0; i < raw.size(); ++i) {
        size_t n = parser.feed(&raw[i], 1, frames);
        if (i + 1 < raw.size()) {
            assert(n == 0);
        } else {
            assert(n == 1);
        }
    }

    assert(frames.size() == 1u);
    assert(frames[0].cmd == gw::kCmdTelemetry);
    assert(frames[0].seq == 1001u);
    assert(frames[0].payload_str() == "{\"als\":320,\"ps\":15}");
    assert(parser.buffered_bytes() == 0u);
    std::cout << "[PASS] test_fragmented_byte_by_byte\n";
}

void test_sticky_three_frames() {
    std::vector<uint8_t> f1, f2, f3;
    assert(gw::encode_frame(gw::kCmdHeartbeat, 1, "", f1));
    assert(gw::encode_frame(gw::kCmdTelemetry, 2, "{\"als\":180}", f2));
    assert(gw::encode_frame(gw::kCmdAlarm, 3, "ALS_LOW", f3));

    std::vector<uint8_t> glued;
    glued.insert(glued.end(), f1.begin(), f1.end());
    glued.insert(glued.end(), f2.begin(), f2.end());
    glued.insert(glued.end(), f3.begin(), f3.end());

    gw::ProtocolParser parser;
    std::vector<gw::ProtoFrame> frames;
    assert(parser.feed(glued.data(), glued.size(), frames) == 3u);
    assert(frames.size() == 3u);
    assert(frames[0].cmd == gw::kCmdHeartbeat && frames[0].seq == 1u && frames[0].payload.empty());
    assert(frames[1].cmd == gw::kCmdTelemetry && frames[1].seq == 2u &&
           frames[1].payload_str() == "{\"als\":180}");
    assert(frames[2].cmd == gw::kCmdAlarm && frames[2].seq == 3u &&
           frames[2].payload_str() == "ALS_LOW");
    assert(parser.buffered_bytes() == 0u);
    std::cout << "[PASS] test_sticky_three_frames\n";
}

void test_dirty_bytes_and_fake_magic_resync() {
    std::vector<uint8_t> good;
    assert(gw::encode_frame(gw::kCmdRemoteCtrl, 77, "{\"led\":1}", good));

    // 在合法帧前塞入随机脏字节 + 单个伪 0xAA + 假帧头 0xAA 0x55 坏版本号 0xFF
    std::vector<uint8_t> stream = {0x00, 0x13, 0xAA, 0xAA, 0x55, 0xFF,
                                   0x02, 0x00, 0x01, 0x00, 0x00, 0xAA};
    stream.insert(stream.end(), good.begin(), good.end());
    stream.push_back(0x99);  // 尾部孤立脏字节

    gw::ProtocolParser parser;
    std::vector<gw::ProtoFrame> frames;
    assert(parser.feed(stream.data(), stream.size(), frames) == 1u);
    assert(frames[0].cmd == gw::kCmdRemoteCtrl);
    assert(frames[0].seq == 77u);
    assert(frames[0].payload_str() == "{\"led\":1}");
    assert(parser.header_errors() >= 1u);
    assert(parser.dropped_bytes() == 13u);
    assert(parser.buffered_bytes() == 0u);
    std::cout << "[PASS] test_dirty_bytes_and_fake_magic_resync\n";
}

void test_corrupted_crc_then_recover_next_frame() {
    std::vector<uint8_t> bad, good;
    assert(gw::encode_frame(gw::kCmdTelemetry, 10, "PAYLOAD_BAD", bad));
    assert(gw::encode_frame(gw::kCmdTelemetry, 11, "PAYLOAD_OK", good));

    // 人为翻转载荷中 1 个 bit 破坏 CRC 校验
    bad[10] ^= 0x01u;

    std::vector<uint8_t> stream;
    stream.insert(stream.end(), bad.begin(), bad.end());
    stream.insert(stream.end(), good.begin(), good.end());

    gw::ProtocolParser parser;
    std::vector<gw::ProtoFrame> frames;
    assert(parser.feed(stream.data(), stream.size(), frames) == 1u);
    assert(parser.crc_errors() == 1u);
    assert(frames[0].seq == 11u);
    assert(frames[0].payload_str() == "PAYLOAD_OK");
    std::cout << "[PASS] test_corrupted_crc_then_recover_next_frame\n";
}

void test_oversized_malformed_length_rejected() {
    std::vector<uint8_t> big_payload(gw::kProtoMaxPayload + 1u, 0x41u);
    std::vector<uint8_t> out;
    assert(!gw::encode_frame(gw::kCmdTelemetry, 1, big_payload.data(), big_payload.size(), out));

    // 构造 length = 65535 (0xFF 0xFF) 畸形包头，后紧跟合法帧
    std::vector<uint8_t> good;
    assert(gw::encode_frame(gw::kCmdHeartbeat, 55, "PING", good));

    std::vector<uint8_t> stream = {0xAA, 0x55, 0x01, 0x02, 0x00, 0x01, 0xFF, 0xFF};
    stream.insert(stream.end(), good.begin(), good.end());

    gw::ProtocolParser parser;
    std::vector<gw::ProtoFrame> frames;
    assert(parser.feed(stream.data(), stream.size(), frames) == 1u);
    assert(parser.header_errors() == 1u);
    assert(frames[0].seq == 55u && frames[0].payload_str() == "PING");
    std::cout << "[PASS] test_oversized_malformed_length_rejected\n";
}

}  // namespace

int main() {
    test_crc16_standard_vector();
    test_fragmented_byte_by_byte();
    test_sticky_three_frames();
    test_dirty_bytes_and_fake_magic_resync();
    test_corrupted_crc_then_recover_next_frame();
    test_oversized_malformed_length_rejected();
    std::cout << "=== ALL PROTOCOL TESTS PASSED ===\n";
    return 0;
}