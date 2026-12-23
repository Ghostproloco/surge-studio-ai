#include "services/export/audio_sink.h"

#include <vector>

namespace surge {

bool writeAll(std::unique_ptr<AudioSink> sink, const AudioBuffer& buf, std::string& error) {
    if (!sink) return false;
    std::vector<const float*> ch;
    for (int c = 0; c < buf.numChannels(); ++c) ch.push_back(buf.channel(c));
    return sink->write(ch.data(), buf.frames, error) && sink->finish(error);
}

PartFile::~PartFile() {
    if (part_.empty()) return;
    f_.close();
    std::error_code ec;
    fs::remove(part_, ec);
}

bool PartFile::open(const fs::path& path, uint64_t size, std::string& error) {
    path_ = path;
    fs::path part = path;
    part += ".part";
    f_.open(part, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!f_) {
        error = "No se puede crear el archivo. Comprueba que la carpeta existe y que se puede escribir en ella";
        return false;
    }
    part_ = std::move(part);
#ifdef __EMSCRIPTEN__
    if (size > 0) {
        f_.close();
        std::error_code sized;
        fs::resize_file(part_, size, sized);
        f_.open(part_, std::ios::binary | std::ios::in | std::ios::out);
    }
#else
    (void)size;
#endif
    return true;
}

bool PartFile::commit(std::string& error, uint64_t size) {
    f_.flush();
    bool ok = bool(f_);
    f_.close();
    ok = ok && f_;
    std::error_code sized;
    if (ok && size > 0 && fs::file_size(part_, sized) > size) fs::resize_file(part_, size, sized), ok = !sized;
    if (!ok) error = "No se ha podido escribir el audio: el disco está lleno o no deja escribir";
    if (!ok || !replaceFileAtomic(part_, path_, error)) return false;  // el destructor borra lo escrito
    part_.clear();
    return true;
}

}  // namespace surge
