#pragma once
// Descompresion DEFLATE (RFC 1951), la de los archivos ZIP. Codigo propio y por trozos: ni lo que entra ni lo que sale
// tiene que caber en memoria.

#include <cstddef>
#include <cstdint>
#include <functional>

namespace surge {

using InflateRead = std::function<size_t(uint8_t* out, size_t max)>;       // cuantos bytes ha leido; 0 = no hay mas
using InflateWrite = std::function<bool(const uint8_t* data, size_t n)>;   // false = parar

// false si los datos estan danados o incompletos, o si 'write' ha parado.
bool inflateStream(const InflateRead& read, const InflateWrite& write);

}  // namespace surge
