#pragma once
// Escribir un ZIP: sin comprimir (el audio apenas encoge), con CRC, nombres en UTF-8 y ZIP64 si pasa de 4 GB.

#include <atomic>
#include <cstdint>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "services/util/paths.h"
#include "services/util/zip_reader.h"

namespace surge {

class ZipWriter {
public:
    // Escribe al lado, en 'zip.part'. Sin finish() no queda nada. 'expected' es lo que va a ocupar como mucho: en el navegador
    // los archivos viven en memoria, y crecer a trozos la gasta dos veces.
    explicit ZipWriter(const fs::path& zip, uint64_t expected = 0);
    ~ZipWriter();
    ZipWriter(const ZipWriter&) = delete;
    ZipWriter& operator=(const ZipWriter&) = delete;

    bool add(const std::string& name, const std::string& text);
    bool addFile(const std::string& name, const fs::path& file, const std::atomic<bool>* cancel = nullptr, std::atomic<uint64_t>* written = nullptr,
                 const std::function<void()>& tick = nullptr);
    bool finish();
    const std::string& error() const { return error_; }  // "" = todo bien

private:
    bool begin(ZipEntry& e);
    bool end(ZipEntry& e);
    bool put(const void* data, size_t n);

    fs::path zip_, part_;
    std::ofstream f_;
    std::vector<ZipEntry> entries_;
    uint64_t pos_ = 0;
    std::string error_;
    bool done_ = false, sized_ = false;
};

}  // namespace surge
