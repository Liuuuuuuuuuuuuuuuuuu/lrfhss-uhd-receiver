#include "lrfhss/autotx_payload.hpp"

#include <algorithm>
#include <sstream>

namespace lrfhss {
namespace {

void put_u32(std::span<std::uint8_t> out, std::size_t offset, std::uint32_t value) {
    out[offset] = static_cast<std::uint8_t>(value >> 24U);
    out[offset + 1] = static_cast<std::uint8_t>(value >> 16U);
    out[offset + 2] = static_cast<std::uint8_t>(value >> 8U);
    out[offset + 3] = static_cast<std::uint8_t>(value);
}

void put_u16(std::span<std::uint8_t> out, std::size_t offset, std::uint16_t value) {
    out[offset] = static_cast<std::uint8_t>(value >> 8U);
    out[offset + 1] = static_cast<std::uint8_t>(value);
}

std::uint32_t get_u32(std::span<const std::uint8_t> in, std::size_t offset) {
    return (static_cast<std::uint32_t>(in[offset]) << 24U) |
           (static_cast<std::uint32_t>(in[offset + 1]) << 16U) |
           (static_cast<std::uint32_t>(in[offset + 2]) << 8U) |
           static_cast<std::uint32_t>(in[offset + 3]);
}

std::uint16_t get_u16(std::span<const std::uint8_t> in, std::size_t offset) {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(in[offset]) << 8U) |
        static_cast<std::uint16_t>(in[offset + 1]));
}

std::uint32_t next_prbs(std::uint32_t& state) {
    if (state == 0) state = 0x6D2B79F5U;
    state ^= state << 13U;
    state ^= state >> 17U;
    state ^= state << 5U;
    return state;
}

void fill_pattern(std::span<std::uint8_t> out, char device_id,
                  std::uint32_t session_id, std::uint32_t sequence,
                  std::size_t first_offset) {
    std::uint32_t state = session_id ^ (sequence * 0x9E3779B9U) ^
                          (static_cast<std::uint32_t>(static_cast<unsigned char>(device_id)) << 24U);
    for (std::size_t offset = first_offset; offset < 28; offset += 4) {
        put_u32(out, offset, next_prbs(state));
    }
}

} // namespace

std::uint32_t crc32c(std::span<const std::uint8_t> data) {
    std::uint32_t crc = 0xFFFFFFFFU;
    for (const auto byte : data) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            const std::uint32_t mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0x82F63B78U & mask);
        }
    }
    return ~crc;
}

std::array<std::uint8_t, kAutotxPayloadSize> make_autotx_payload(
    char device_id, std::uint32_t session_id, std::uint32_t sequence,
    std::uint32_t tx_tick_ms) {
    std::array<std::uint8_t, kAutotxPayloadSize> result{};
    result[0] = 'L';
    result[1] = 'F';
    result[2] = 1;
    result[3] = static_cast<std::uint8_t>(device_id);
    put_u32(result, 4, session_id);
    put_u32(result, 8, sequence);
    put_u32(result, 12, tx_tick_ms);
    fill_pattern(result, device_id, session_id, sequence, 16);
    put_u32(result, 28, crc32c(std::span<const std::uint8_t>(result.data(), 28)));
    return result;
}

std::array<std::uint8_t, kAutotxPayloadSize> make_autotx_payload_v2(
    char device_id, std::uint32_t session_id, std::uint32_t sequence,
    std::uint32_t tx_tick_ms, std::uint16_t hop_sequence,
    std::uint16_t gap_after_ms) {
    std::array<std::uint8_t, kAutotxPayloadSize> result{};
    result[0] = 'L';
    result[1] = 'F';
    result[2] = 2;
    result[3] = static_cast<std::uint8_t>(device_id);
    put_u32(result, 4, session_id);
    put_u32(result, 8, sequence);
    put_u32(result, 12, tx_tick_ms);
    put_u16(result, 16, hop_sequence);
    put_u16(result, 18, gap_after_ms);
    fill_pattern(result, device_id, session_id, sequence, 20);
    put_u32(result, 28, crc32c(std::span<const std::uint8_t>(result.data(), 28)));
    return result;
}

AutotxPayload parse_autotx_payload(std::span<const std::uint8_t> bytes) {
    AutotxPayload result;
    if (bytes.size() != kAutotxPayloadSize) {
        result.error = "expected 32 application bytes, got " + std::to_string(bytes.size());
        return result;
    }
    result.magic_ok = bytes[0] == 'L' && bytes[1] == 'F';
    result.version = bytes[2];
    result.version_ok = result.version == 1 || result.version == 2;
    result.device_id = static_cast<char>(bytes[3]);
    result.session_id = get_u32(bytes, 4);
    result.sequence = get_u32(bytes, 8);
    result.tx_tick_ms = get_u32(bytes, 12);
    if (result.version == 2) {
        result.has_tx_profile = true;
        result.hop_sequence = get_u16(bytes, 16);
        result.gap_after_ms = get_u16(bytes, 18);
    }
    result.crc_received = get_u32(bytes, 28);
    result.crc_calculated = crc32c(bytes.first(28));
    result.crc_ok = result.crc_received == result.crc_calculated;

    if (result.version == 1) {
        const auto expected = make_autotx_payload(result.device_id, result.session_id,
                                                   result.sequence, result.tx_tick_ms);
        result.pattern_ok = std::equal(bytes.begin() + 16, bytes.begin() + 28,
                                       expected.begin() + 16);
    } else if (result.version == 2) {
        const auto expected = make_autotx_payload_v2(
            result.device_id, result.session_id, result.sequence, result.tx_tick_ms,
            result.hop_sequence, result.gap_after_ms);
        result.pattern_ok = std::equal(bytes.begin() + 20, bytes.begin() + 28,
                                       expected.begin() + 20);
    }
    result.valid = result.magic_ok && result.version_ok && result.crc_ok && result.pattern_ok;
    if (!result.valid) {
        std::ostringstream why;
        if (!result.magic_ok) why << "magic ";
        if (!result.version_ok) why << "version ";
        if (!result.crc_ok) why << "crc32c ";
        if (!result.pattern_ok) why << "pattern ";
        result.error = why.str();
        if (!result.error.empty()) result.error.pop_back();
    }
    return result;
}

} // namespace lrfhss
