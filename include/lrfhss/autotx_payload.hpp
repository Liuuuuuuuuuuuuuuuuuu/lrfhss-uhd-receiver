#pragma once

#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace lrfhss {

constexpr std::size_t kAutotxPayloadSize = 32;

struct AutotxPayload {
    bool valid = false;
    bool magic_ok = false;
    bool version_ok = false;
    bool crc_ok = false;
    bool pattern_ok = false;
    bool has_tx_profile = false;
    std::uint8_t version = 0;
    char device_id = '?';
    std::uint32_t session_id = 0;
    std::uint32_t sequence = 0;
    std::uint32_t tx_tick_ms = 0;
    std::uint16_t hop_sequence = 0;
    std::uint16_t gap_after_ms = 0;
    std::uint32_t crc_received = 0;
    std::uint32_t crc_calculated = 0;
    std::string error;
};

std::uint32_t crc32c(std::span<const std::uint8_t> data);
std::array<std::uint8_t, kAutotxPayloadSize> make_autotx_payload(
    char device_id,
    std::uint32_t session_id,
    std::uint32_t sequence,
    std::uint32_t tx_tick_ms);
std::array<std::uint8_t, kAutotxPayloadSize> make_autotx_payload_v2(
    char device_id,
    std::uint32_t session_id,
    std::uint32_t sequence,
    std::uint32_t tx_tick_ms,
    std::uint16_t hop_sequence,
    std::uint16_t gap_after_ms);
AutotxPayload parse_autotx_payload(std::span<const std::uint8_t> bytes);

} // namespace lrfhss
