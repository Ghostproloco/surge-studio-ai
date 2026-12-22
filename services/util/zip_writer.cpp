#include "services/util/zip_writer.h"

#include <algorithm>
#include <ctime>

#include "services/util/crc32.h"

namespace surge {

namespace {

constexpr uint64_t kMax32 = 0xFFFFFFFFu;

struct Bytes {
    std::string s;
    Bytes& n(uint64_t v, int bytes) {
        for (int i = 0; i < bytes; ++i) s += char((v >> (8 * i)) & 255);
        return *this;
    }
    Bytes& t(const std::string& v) {
        s += v;
        return *this;
    }
};

uint32_t dosTime() {
    const std::time_t now = std::time(nullptr);
    const std::tm t = *std::localtime(&now);
    return uint32_t((t.tm_year - 80) << 25 | (t.tm_mon + 1) << 21 | t.tm_mday << 16 | t.tm_hour << 11 | t.tm_min << 5 | t.tm_sec / 2);
}

// El principio de cada archivo dentro del ZIP. Se escribe dos veces: el CRC no se sabe hasta haberlo leido.
std::string localHeader(const ZipEntry& e, uint32_t when) {
    const bool big = e.size >= kMax32;
    Bytes b;
    b.n(0x04034B50, 4).n(big ? 45 : 20, 2).n(0x0800, 2).n(0, 2).n(when, 4).n(e.crc, 4);
    b.n(big ? kMax32 : e.size, 4).n(big ? kMax32 : e.size, 4).n(e.name.size(), 2).n(big ? 20 : 0, 2).t(e.name);
    if (big) b.n(1, 2).n(16, 2).n(e.size, 8).n(e.size, 8);
    return b.s;
}

}  // namespace

ZipWriter::ZipWriter(const fs::path& zip, uint64_t expected) : zip_(zip), part_(zip) {
    part_ += ".part";
    f_.open(part_, std::ios::binary | std::ios::trunc);
    if (!f_) error_ = "No se puede crear el archivo ZIP";
#ifdef __EMSCRIPTEN__
    std::error_code ec;
    if (f_ && expected > 0) fs::resize_file(part_, expected, ec), sized_ = !ec;
#else
    (void)expected;
#endif
}

ZipWriter::~ZipWriter() {
    if (done_) return;
    f_.close();
    std::error_code ec;
    fs::remove(part_, ec);
}

bool ZipWriter::put(const void* data, size_t n) {
    f_.write(static_cast<const char*>(data), std::streamsize(n));
    if (!f_) error_ = "No se pudo escribir el ZIP (¿disco lleno?)";
    pos_ += n;
    return error_.empty();
}

bool ZipWriter::begin(ZipEntry& e) {
    if (!error_.empty()) return false;
    e.offset = pos_;
    e.packed = e.size;
    const std::string h = localHeader(e, dosTime());
    return put(h.data(), h.size());
}

bool ZipWriter::end(ZipEntry& e) {
    f_.seekp(std::streamoff(e.offset + 14));
    const std::string crc = Bytes().n(e.crc, 4).s;
    f_.write(crc.data(), 4);
    f_.seekp(std::streamoff(pos_));
    if (!f_) error_ = "No se pudo escribir el ZIP (¿disco lleno?)";
    entries_.push_back(e);
    return error_.empty();
}

bool ZipWriter::add(const std::string& name, const std::string& text) {
    ZipEntry e;
    e.name = name;
    e.size = text.size();
    e.crc = ~crcUpdate(0xFFFFFFFFu, reinterpret_cast<const uint8_t*>(text.data()), text.size());
    return begin(e) && put(text.data(), text.size()) && end(e);
}

bool ZipWriter::addFile(const std::string& name, const fs::path& file, const std::atomic<bool>* cancel, std::atomic<uint64_t>* written,
                        const std::function<void()>& tick) {
    if (!error_.empty()) return false;
    std::error_code ec;
    std::ifstream in(file, std::ios::binary);
    ZipEntry e;
    e.name = name;
    e.size = fs::file_size(file, ec);
    if (!in || ec) {
        error_ = "No se puede leer " + pathToUtf8(file.filename());
        return false;
    }
    if (!begin(e)) return false;
    std::vector<char> buf(size_t(1) << 18);
    uint32_t crc = 0xFFFFFFFFu;
    for (uint64_t left = e.size; left > 0;) {
        if (cancel && cancel->load()) {
            error_ = "Cancelado";
            return false;
        }
        in.read(buf.data(), std::streamsize(std::min<uint64_t>(left, buf.size())));
        const auto n = size_t(in.gcount());
        if (n == 0) {
            error_ = "No se puede leer entero " + pathToUtf8(file.filename());
            return false;
        }
        crc = crcUpdate(crc, reinterpret_cast<const uint8_t*>(buf.data()), n);
        if (!put(buf.data(), n)) return false;
        left -= n;
        if (written) written->fetch_add(n);
        if (tick) tick();
    }
    e.crc = ~crc;
    return end(e);
}

bool ZipWriter::finish() {
    if (!error_.empty()) return false;
    const uint64_t from = pos_;
    const uint32_t when = dosTime();
    for (const ZipEntry& e : entries_) {
        const bool bigSize = e.size >= kMax32, bigAt = e.offset >= kMax32;
        Bytes b;
        b.n(0x02014B50, 4).n(bigSize || bigAt ? 45 : 20, 2).n(bigSize || bigAt ? 45 : 20, 2).n(0x0800, 2).n(0, 2).n(when, 4).n(e.crc, 4);
        b.n(bigSize ? kMax32 : e.size, 4).n(bigSize ? kMax32 : e.size, 4).n(e.name.size(), 2).n((bigSize || bigAt ? 4 : 0) + (bigSize ? 16 : 0) + (bigAt ? 8 : 0), 2);
        b.n(0, 2).n(0, 2).n(0, 2).n(0, 4).n(bigAt ? kMax32 : e.offset, 4).t(e.name);
        if (bigSize || bigAt) b.n(1, 2).n((bigSize ? 16 : 0) + (bigAt ? 8 : 0), 2);
        if (bigSize) b.n(e.size, 8).n(e.size, 8);
        if (bigAt) b.n(e.offset, 8);
        if (!put(b.s.data(), b.s.size())) return false;
    }
    const uint64_t size = pos_ - from, count = entries_.size();
    Bytes b;
    if (from >= kMax32 || size >= kMax32 || count >= 0xFFFF) {
        b.n(0x06064B50, 4).n(44, 8).n(45, 2).n(45, 2).n(0, 4).n(0, 4).n(count, 8).n(count, 8).n(size, 8).n(from, 8);
        b.n(0x07064B50, 4).n(0, 4).n(pos_, 8).n(1, 4);
    }
    const uint64_t few = std::min<uint64_t>(count, 0xFFFF);
    b.n(0x06054B50, 4).n(0, 2).n(0, 2).n(few, 2).n(few, 2).n(std::min(size, kMax32), 4).n(std::min(from, kMax32), 4).n(0, 2);
    if (!put(b.s.data(), b.s.size())) return false;
    f_.close();
    if (f_.fail()) error_ = "No se pudo escribir el ZIP (¿disco lleno?)";
    std::error_code ec;
    if (sized_) fs::resize_file(part_, pos_, ec);
    std::string why;
    if (!error_.empty() || !replaceFileAtomic(part_, zip_, why)) {
        if (error_.empty()) error_ = why;
        return false;
    }
    return done_ = true;
}

}  // namespace surge
