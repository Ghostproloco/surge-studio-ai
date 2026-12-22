#pragma once
// CRC-32 de los ZIP. Se empieza con 0xFFFFFFFF y al final se le da la vuelta (~).

#include <array>
#include <cstddef>
#include <cstdint>

namespace surge {

inline uint32_t crcUpdate(uint32_t crc, const uint8_t* p, size_t n) {
    static const auto table = [] {
        std::array<uint32_t, 256> t{};
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = c & 1 ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            t[i] = c;
        }
        return t;
    }();
    for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 255] ^ (crc >> 8);
    return crc;
}

}  // namespace surge
