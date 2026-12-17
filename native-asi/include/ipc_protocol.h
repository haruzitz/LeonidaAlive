#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace leonida::ipc {

constexpr const char* kPipeName = R"(\\.\pipe\LeonidaAliveIPC)";
constexpr const char* kModVersion = "1.3.0";
constexpr uint32_t kFrameHeaderSize = 9;
constexpr uint32_t kAudioHeaderSize = 20;
constexpr uint32_t kMaxFramePayload = 4u * 1024u * 1024u;

enum Opcode : uint8_t {
    OP_HELLO_ASI       = 0x01,
    OP_HELLO_DAEMON    = 0x02,
    OP_HEARTBEAT       = 0x03,
    OP_SELF_SHUTDOWN   = 0x04,
    OP_WORLD_SNAPSHOT  = 0x10,
    OP_WORLD_EVENT     = 0x11,
    OP_PTT_START       = 0x12,
    OP_PTT_STOP        = 0x13,
    OP_TEXT_CHAT       = 0x14,
    OP_CANCEL_SPEECH   = 0x15,
    OP_CONFIG_PATCH    = 0x16,
    OP_UI_COMMAND      = 0x17,
    OP_VISION_FRAME    = 0x18,
    OP_HUD_STATE_PUSH  = 0x20,
    OP_STT_RESULT      = 0x21,
    OP_NPC_ACTION_CMD  = 0x22,
    OP_PHONE_SYNC      = 0x23,
    OP_KEY_HEALTH_PUSH = 0x24,
    OP_WORLD_SIM_PUSH  = 0x25,
    OP_AUDIO_PCM_CHUNK = 0x80
};

enum AudioFlags : uint16_t {
    AUDIO_FLAG_EOF             = 1u << 0,
    AUDIO_FLAG_CANCEL_PREVIOUS = 1u << 1
};

struct Frame {
    uint8_t opcode = 0;
    uint32_t corr_id = 0;
    std::vector<uint8_t> payload;
};

struct AudioChunkHeader {
    uint32_t speech_id = 0;
    uint32_t npc_handle = 0;
    uint32_t seq = 0;
    uint32_t sample_rate = 24000;
    uint16_t flags = 0;
    uint16_t emotion_id = 0;
};

inline void write_u32_le(uint8_t* dst, uint32_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
    dst[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
    dst[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

inline void write_u16_le(uint8_t* dst, uint16_t v) {
    dst[0] = static_cast<uint8_t>(v & 0xFFu);
    dst[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

inline uint32_t read_u32_le(const uint8_t* src) {
    return static_cast<uint32_t>(src[0]) |
           (static_cast<uint32_t>(src[1]) << 8) |
           (static_cast<uint32_t>(src[2]) << 16) |
           (static_cast<uint32_t>(src[3]) << 24);
}

inline uint16_t read_u16_le(const uint8_t* src) {
    return static_cast<uint16_t>(src[0]) | (static_cast<uint16_t>(src[1]) << 8);
}

inline std::vector<uint8_t> encode_frame(uint8_t opcode, uint32_t corr_id, const uint8_t* data, size_t len) {
    std::vector<uint8_t> out(kFrameHeaderSize + len);
    write_u32_le(out.data(), static_cast<uint32_t>(len));
    out[4] = opcode;
    write_u32_le(out.data() + 5, corr_id);
    if (len > 0 && data != nullptr) {
        std::memcpy(out.data() + kFrameHeaderSize, data, len);
    }
    return out;
}

inline std::vector<uint8_t> encode_json_frame(uint8_t opcode, uint32_t corr_id, const std::string& json) {
    return encode_frame(opcode, corr_id, reinterpret_cast<const uint8_t*>(json.data()), json.size());
}

inline bool decode_audio_header(const uint8_t* payload, size_t len, AudioChunkHeader& out) {
    if (!payload || len < kAudioHeaderSize) return false;
    out.speech_id   = read_u32_le(payload + 0);
    out.npc_handle  = read_u32_le(payload + 4);
    out.seq         = read_u32_le(payload + 8);
    out.sample_rate = read_u32_le(payload + 12);
    out.flags       = read_u16_le(payload + 16);
    out.emotion_id  = read_u16_le(payload + 18);
    return true;
}

} // namespace leonida::ipc
