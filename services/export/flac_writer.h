#pragma once
// Codificador FLAC propio, sin dependencias: sin perdida, 16 o 24 bits, 1 o 2
// canales. Usa predictores fijos (orden 0 a 4) con codigo Rice por particiones y
// decorrelacion estereo (izquierda/lateral, lateral/derecha, medio/lateral).
// Comprime algo menos que libFLAC (que ademas usa LPC), pero el resultado es FLAC
// estandar, con CRC por trama y MD5 del audio en STREAMINFO.
// Escritura atomica como el WAV: el archivo solo aparece cuando esta completo.

#include <cstdint>
#include <string>
#include <vector>

#include "services/export/wav_writer.h"

namespace surge {

// Escribe el bufer cuantizado a 16 o 24 bits (con el mismo dither que el WAV).
// Float32 no existe en FLAC: devuelve error.
bool writeFlac(const fs::path& path, const AudioBuffer& buf, const WavWriteOptions& opt, std::string& error);
// Lo mismo por trozos. nullptr si no se puede.
std::unique_ptr<AudioSink> openFlac(const fs::path& path, const AudioShape& shape, const WavWriteOptions& opt, std::string& error);

// Codifica muestras enteras ya cuantizadas (intercaladas). Para pruebas y para
// quien ya tenga enteros. bitsPerSample: 16 o 24.
bool writeFlacInt(const fs::path& path, const std::vector<int32_t>& interleaved, int channels, int sampleRate,
                  int bitsPerSample, std::string& error);

}  // namespace surge
