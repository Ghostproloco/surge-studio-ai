#pragma once
// SHA-256 (FIPS 180-4): la huella con la que se comprueba que un documento o un archivo no ha cambiado.
#include <array>
#include <cstdint>
#include <string>
#include <string_view>

#include "services/util/paths.h"

namespace surge {

class Sha256 {
public:
    void update(const void* data, size_t bytes);
    std::string hex();  // cierra la cuenta: después ya no se puede seguir

private:
    void block(const unsigned char* p);
    std::array<uint32_t, 8> h_{0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    unsigned char rest_[64];
    size_t kept_ = 0;
    uint64_t bytes_ = 0;
};

std::string sha256(std::string_view data);
// Huella de un archivo en hexadecimal, o vacío (con 'error') si no se puede leer.
std::string sha256File(const fs::path& file, std::string& error);

}  // namespace surge
