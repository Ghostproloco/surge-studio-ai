#include "services/util/zip_reader.h"

#include <algorithm>
#include <array>
#include <fstream>

#include "services/util/inflate.h"

namespace surge {

namespace {

uint32_t crcUpdate(uint32_t crc, const uint8_t* p, size_t n) {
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

uint64_t le(const uint8_t* p, int bytes) {
    uint64_t v = 0;
    for (int i = 0; i < bytes; ++i) v |= uint64_t(p[i]) << (8 * i);
    return v;
}

bool readAt(std::ifstream& f, uint64_t pos, uint8_t* out, size_t n) {
    f.clear();
    f.seekg(std::streamoff(pos));
    f.read(reinterpret_cast<char*>(out), std::streamsize(n));
    return size_t(f.gcount()) == n;
}

bool validUtf8(const std::string& s) {
    for (size_t i = 0; i < s.size();) {
        const auto c = static_cast<unsigned char>(s[i]);
        const int more = c < 0x80 ? 0 : (c >> 5) == 6 ? 1 : (c >> 4) == 14 ? 2 : (c >> 3) == 30 ? 3 : -1;
        if (more < 0 || i + size_t(more) >= s.size() + (more == 0 ? 1 : 0)) return false;
        for (int k = 1; k <= more; ++k)
            if ((static_cast<unsigned char>(s[i + size_t(k)]) & 0xC0) != 0x80) return false;
        i += size_t(more) + 1;
    }
    return true;
}

// Los ZIP sin marca de UTF-8 llevan los nombres en la pagina de codigos 437: aqui, las letras del espanol y el portugues.
std::string fromCp437(const std::string& s) {
    static constexpr const char* kHigh[128] = {
        "Ç", "ü", "é", "â", "ä", "à", "å", "ç", "ê", "ë", "è", "ï", "î", "ì", "Ä", "Å", "É", "æ", "Æ", "ô", "ö", "ò", "û", "ù", "ÿ", "Ö", "Ü", "¢", "£", "¥", "_", "_",
        "á", "í", "ó", "ú", "ñ", "Ñ", "ª", "º", "¿", "_", "¬", "½", "¼", "¡", "«", "»"};
    std::string out;
    for (char c : s) {
        const auto u = static_cast<unsigned char>(c);
        out += u < 0x80 ? std::string(1, c) : std::string(kHigh[u - 0x80] ? kHigh[u - 0x80] : "_");
    }
    return out;
}

}  // namespace

bool zipList(const fs::path& zip, std::vector<ZipEntry>& out, std::string& error) {
    out.clear();
    std::ifstream f(zip, std::ios::binary);
    std::error_code ec;
    const uint64_t size = fs::file_size(zip, ec);
    if (!f || ec) {
        error = "No se puede abrir el ZIP";
        return false;
    }
    const auto broken = [&] {
        error = "El ZIP está dañado o incompleto: vuelve a descargarlo";
        out.clear();
        return false;
    };
    // El indice esta al final; detras puede haber un comentario de hasta 65535 bytes.
    std::vector<uint8_t> tail(size_t(std::min<uint64_t>(size, 65557)));
    if (tail.size() < 22 || !readAt(f, size - tail.size(), tail.data(), tail.size())) return broken();
    int64_t at = -1;
    for (int64_t i = int64_t(tail.size()) - 22; i >= 0 && at < 0; --i)
        if (le(&tail[size_t(i)], 4) == 0x06054b50u) at = i;
    if (at < 0) return broken();
    const uint8_t* e = &tail[size_t(at)];
    uint64_t count = le(e + 10, 2), dirSize = le(e + 12, 4), dirAt = le(e + 16, 4);
    if (at >= 20 && le(e - 20, 4) == 0x07064b50u && (count == 0xFFFF || dirSize == 0xFFFFFFFFu || dirAt == 0xFFFFFFFFu)) {
        uint8_t z[56];
        if (!readAt(f, le(e - 20 + 8, 8), z, sizeof z) || le(z, 4) != 0x06064b50u) return broken();
        count = le(z + 32, 8);
        dirSize = le(z + 40, 8);
        dirAt = le(z + 48, 8);
    }
    if (dirAt > size || dirSize > size - dirAt || dirSize > (uint64_t(1) << 28)) return broken();
    std::vector<uint8_t> dir(static_cast<size_t>(dirSize));
    if (!dir.empty() && !readAt(f, dirAt, dir.data(), dir.size())) return broken();
    size_t p = 0;
    for (uint64_t i = 0; i < count; ++i) {
        if (p + 46 > dir.size() || le(&dir[p], 4) != 0x02014b50u) return broken();
        const uint8_t* h = &dir[p];
        const size_t nameLen = size_t(le(h + 28, 2)), extraLen = size_t(le(h + 30, 2)), commentLen = size_t(le(h + 32, 2));
        if (p + 46 + nameLen + extraLen + commentLen > dir.size()) return broken();
        ZipEntry z;
        const unsigned flags = unsigned(le(h + 8, 2));
        z.encrypted = flags & 1;
        z.method = uint16_t(le(h + 10, 2));
        z.crc = uint32_t(le(h + 16, 4));
        z.packed = le(h + 20, 4);
        z.size = le(h + 24, 4);
        z.offset = le(h + 42, 4);
        z.name.assign(reinterpret_cast<const char*>(h + 46), nameLen);
        // Extra 1: los tamanos de 64 bits que no caben arriba, en este orden.
        for (size_t x = 46 + nameLen; x + 4 <= 46 + nameLen + extraLen;) {
            const unsigned id = unsigned(le(h + x, 2));
            const size_t n = size_t(le(h + x + 2, 2));
            if (x + 4 + n > 46 + nameLen + extraLen) break;
            if (id == 1) {
                size_t q = x + 4;
                for (uint64_t* v : {&z.size, &z.packed, &z.offset})
                    if (*v == 0xFFFFFFFFu && q + 8 <= x + 4 + n) {
                        *v = le(h + q, 8);
                        q += 8;
                    }
            }
            x += 4 + n;
        }
        if (!(flags & 0x800) && !validUtf8(z.name)) z.name = fromCp437(z.name);
        std::replace(z.name.begin(), z.name.end(), '\\', '/');
        z.directory = !z.name.empty() && z.name.back() == '/';
        if (z.offset > size) return broken();
        out.push_back(std::move(z));
        p += 46 + nameLen + extraLen + commentLen;
    }
    return true;
}

bool zipExtract(const fs::path& zip, const ZipEntry& z, const fs::path& dest, std::string& error, const std::atomic<bool>* cancel, std::atomic<uint64_t>* written) {
    if (z.encrypted) {
        error = "El ZIP tiene contraseña: descomprímelo y arrastra la carpeta";
        return false;
    }
    if (z.method != 0 && z.method != 8) {
        error = "El ZIP usa una compresión poco común: descomprímelo y arrastra la carpeta";
        return false;
    }
    std::ifstream f(zip, std::ios::binary);
    uint8_t head[30];
    if (!f || !readAt(f, z.offset, head, sizeof head) || le(head, 4) != 0x04034b50u) {
        error = "El ZIP está dañado o incompleto: vuelve a descargarlo";
        return false;
    }
    f.clear();
    f.seekg(std::streamoff(z.offset + 30 + le(head + 26, 2) + le(head + 28, 2)));
    std::ofstream o(dest, std::ios::binary | std::ios::trunc);
    if (!o) {
        error = "No se puede escribir en " + pathToUtf8(dest.parent_path());
        return false;
    }
    uint64_t left = z.packed, made = 0;
    uint32_t crc = 0xFFFFFFFFu;
    bool stopped = false, noSpace = false;
    const InflateRead read = [&](uint8_t* p, size_t n) {
        n = size_t(std::min<uint64_t>(n, left));
        if (n == 0) return size_t(0);
        f.read(reinterpret_cast<char*>(p), std::streamsize(n));
        const size_t got = size_t(f.gcount());
        left -= got;
        return got;
    };
    const InflateWrite write = [&](const uint8_t* p, size_t n) {
        if (cancel && cancel->load()) return !(stopped = true);
        // Nunca escribe mas de lo que el indice promete (un ZIP malicioso puede hincharse sin fin).
        if (made + n > z.size) return false;
        o.write(reinterpret_cast<const char*>(p), std::streamsize(n));
        if (!o) return !(noSpace = true);
        crc = crcUpdate(crc, p, n);
        made += n;
        if (written) written->fetch_add(n);
        return true;
    };
    bool ok = true;
    if (z.method == 8) {
        ok = inflateStream(read, write);
    } else {
        std::vector<uint8_t> buf(65536);
        for (size_t n; ok && (n = read(buf.data(), buf.size())) > 0;) ok = write(buf.data(), n);
    }
    o.close();
    if (!o) noSpace = true;
    ok = ok && o && made == z.size && (crc ^ 0xFFFFFFFFu) == z.crc;
    if (!ok) {
        std::error_code ec;
        fs::remove(dest, ec);
        error = stopped ? "Cancelado" : noSpace ? "No queda sitio en el disco" : "\"" + z.name + "\" está dañado dentro del ZIP: vuelve a descargarlo";
    }
    return ok;
}

}  // namespace surge
