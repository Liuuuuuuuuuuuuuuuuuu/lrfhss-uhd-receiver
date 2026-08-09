#include "lrfhss/decoder.hpp"
#include "lrfhss/autotx_payload.hpp"

#include <algorithm>
#include <cstdint>
#include <iostream>
#include <stdexcept>
#include <vector>

namespace {

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void append(std::vector<int>& bits, unsigned value, int width) {
    for (int bit = width - 1; bit >= 0; --bit) bits.push_back((value >> bit) & 1U);
}

} // namespace

int main() {
    try {
        const std::vector<std::uint8_t> whitened = {
            0x84,0x60,0xCF,0x03,0x1F,0x3E,0xB9,0xD8,0x2C,0x43,0x1B,0x44,0xE8,0xCB,0xEF,0xCC,
            0x5D,0x68,0x63,0x2A,0x74,0xDF,0x13,0xEF,0x17,0x18,0x58,0x4D,0x47,0x32,0xC1,0xC1};
        const std::vector<std::uint8_t> decoded = {
            0xB7,0xF8,0x00,0xC8,0x01,0x02,0x59,0x08,0xC9,0x23,0x9E,0x1A,0x32,0xC4,0x0F,0x2F,
            0x13,0x0B,0x2C,0x96,0x2F,0x2D,0x91,0xBE,0xF1,0x80,0x87,0xD0,0x7C,0x32,0x3F,0x5B};
        require(lrfhss::crc16(whitened) == 0x5094, "CRC-16 vector failed");
        require(lrfhss::dewhiten(whitened) == decoded, "dewhitening vector failed");

        require(lrfhss::crc32c(std::span<const std::uint8_t>(
                    reinterpret_cast<const std::uint8_t*>("123456789"), 9)) == 0xE3069283U,
                "CRC32C check vector failed");
        const auto app = lrfhss::make_autotx_payload('B', 0x12345678U, 42U, 9876U);
        const auto parsed = lrfhss::parse_autotx_payload(app);
        require(parsed.valid, "autonomous payload round trip failed");
        require(parsed.device_id == 'B' && parsed.session_id == 0x12345678U &&
                    parsed.sequence == 42U && parsed.tx_tick_ms == 9876U,
                "autonomous payload fields failed");
        auto damaged = app;
        damaged[20] ^= 0x01U;
        require(!lrfhss::parse_autotx_payload(damaged).valid,
                "autonomous payload corruption was not detected");

        std::vector<int> header_data;
        append(header_data, 32, 8);  // payload length
        append(header_data, 0, 3);   // GMSK
        append(header_data, 0, 2);   // CR 5/6
        append(header_data, 0, 1);   // FCC grid
        append(header_data, 1, 1);   // hopping enabled
        append(header_data, 9, 4);   // BW 1574.2 kHz
        append(header_data, 314, 9); // hop sequence 0x13A
        append(header_data, 2, 2);   // three Header replicas
        append(header_data, 0, 2);   // future use
        require(header_data.size() == 32, "Header test vector sizing failed");
        require(lrfhss::crc8(header_data) == 0xAF, "CRC-8 vector failed");

        const auto mask = lrfhss::payload_puncture_mask(834, 0);
        require(std::count(mask.begin(), mask.end(), true) == 334, "puncture sizing failed");
        const auto positions = lrfhss::payload_interleaver_positions(334);
        auto sorted = positions;
        std::sort(sorted.begin(), sorted.end());
        for (std::size_t k = 0; k < sorted.size(); ++k) require(sorted[k] == k, "interleaver permutation failed");

        std::cout << "all LR-FHSS unit vectors passed\n";
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
