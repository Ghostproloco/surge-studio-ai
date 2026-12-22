#include "services/export/flac_writer.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>

namespace surge {

namespace {

constexpr int kBlockSize = 4096;

// ---------------------------------------------------------------- MD5 (RFC 1321)
class Md5 {
public:
    void update(const uint8_t* p, size_t n) {
        bytes_ += n;
        while (n > 0) {
            const size_t take = std::min(n, size_t(64) - fill_);
            std::memcpy(block_ + fill_, p, take);
            fill_ += take;
            p += take;
            n -= take;
            if (fill_ == 64) {
                transform(block_);
                fill_ = 0;
            }
        }
    }
    std::array<uint8_t, 16> finish() {
        const uint64_t bits = bytes_ * 8;
        const uint8_t one = 0x80, zero = 0;
        update(&one, 1);
        while (fill_ != 56) update(&zero, 1);
        uint8_t len[8];
        for (int i = 0; i < 8; ++i) len[i] = uint8_t(bits >> (8 * i));
        update(len, 8);
        std::array<uint8_t, 16> out{};
        for (int i = 0; i < 4; ++i)
            for (int j = 0; j < 4; ++j) out[size_t(i * 4 + j)] = uint8_t(h_[i] >> (8 * j));
        return out;
    }

private:
    uint32_t h_[4] = {0x67452301u, 0xefcdab89u, 0x98badcfeu, 0x10325476u};
    uint8_t block_[64] = {};
    size_t fill_ = 0;
    uint64_t bytes_ = 0;

    static uint32_t rotl(uint32_t x, int c) { return (x << c) | (x >> (32 - c)); }
    void transform(const uint8_t* b) {
        static const uint32_t K[64] = {
            0xd76aa478, 0xe8c7b756, 0x242070db, 0xc1bdceee, 0xf57c0faf, 0x4787c62a, 0xa8304613, 0xfd469501,
            0x698098d8, 0x8b44f7af, 0xffff5bb1, 0x895cd7be, 0x6b901122, 0xfd987193, 0xa679438e, 0x49b40821,
            0xf61e2562, 0xc040b340, 0x265e5a51, 0xe9b6c7aa, 0xd62f105d, 0x02441453, 0xd8a1e681, 0xe7d3fbc8,
            0x21e1cde6, 0xc33707d6, 0xf4d50d87, 0x455a14ed, 0xa9e3e905, 0xfcefa3f8, 0x676f02d9, 0x8d2a4c8a,
            0xfffa3942, 0x8771f681, 0x6d9d6122, 0xfde5380c, 0xa4beea44, 0x4bdecfa9, 0xf6bb4b60, 0xbebfbc70,
            0x289b7ec6, 0xeaa127fa, 0xd4ef3085, 0x04881d05, 0xd9d4d039, 0xe6db99e5, 0x1fa27cf8, 0xc4ac5665,
            0xf4292244, 0x432aff97, 0xab9423a7, 0xfc93a039, 0x655b59c3, 0x8f0ccc92, 0xffeff47d, 0x85845dd1,
            0x6fa87e4f, 0xfe2ce6e0, 0xa3014314, 0x4e0811a1, 0xf7537e82, 0xbd3af235, 0x2ad7d2bb, 0xeb86d391};
        static const int R[64] = {7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22, 7, 12, 17, 22,
                                  5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20, 5, 9,  14, 20,
                                  4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23, 4, 11, 16, 23,
                                  6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21, 6, 10, 15, 21};
        uint32_t m[16];
        for (int i = 0; i < 16; ++i)
            m[i] = uint32_t(b[i * 4]) | (uint32_t(b[i * 4 + 1]) << 8) | (uint32_t(b[i * 4 + 2]) << 16) |
                   (uint32_t(b[i * 4 + 3]) << 24);
        uint32_t a = h_[0], bb = h_[1], c = h_[2], d = h_[3];
        for (int i = 0; i < 64; ++i) {
            uint32_t f;
            int g;
            if (i < 16) {
                f = (bb & c) | (~bb & d);
                g = i;
            } else if (i < 32) {
                f = (d & bb) | (~d & c);
                g = (5 * i + 1) % 16;
            } else if (i < 48) {
                f = bb ^ c ^ d;
                g = (3 * i + 5) % 16;
            } else {
                f = c ^ (bb | ~d);
                g = (7 * i) % 16;
            }
            const uint32_t t = d;
            d = c;
            c = bb;
            bb = bb + rotl(a + f + K[i] + m[g], R[i]);
            a = t;
        }
        h_[0] += a;
        h_[1] += bb;
        h_[2] += c;
        h_[3] += d;
    }
};

// ---------------------------------------------------------------- CRC
uint8_t crc8(const uint8_t* p, size_t n) {
    uint8_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = uint8_t((c & 0x80) ? ((c << 1) ^ 0x07) : (c << 1));
    }
    return c;
}

uint16_t crc16(const uint8_t* p, size_t n) {
    uint16_t c = 0;
    for (size_t i = 0; i < n; ++i) {
        c ^= uint16_t(p[i]) << 8;
        for (int k = 0; k < 8; ++k) c = uint16_t((c & 0x8000) ? ((c << 1) ^ 0x8005) : (c << 1));
    }
    return c;
}

// ---------------------------------------------------------------- Bits
class BitWriter {
public:
    std::vector<uint8_t> bytes;
    void put(uint64_t v, int n) {  // n <= 32
        if (n == 0) return;
        acc_ = (acc_ << n) | (v & ((uint64_t(1) << n) - 1));
        nbits_ += n;
        while (nbits_ >= 8) {
            nbits_ -= 8;
            bytes.push_back(uint8_t(acc_ >> nbits_));
        }
        acc_ &= (uint64_t(1) << nbits_) - 1;
    }
    void putSigned(int64_t v, int n) { put(uint64_t(v), n); }
    void unary(uint32_t zeros) {  // 'zeros' ceros y un uno
        while (zeros >= 32) {
            put(0, 32);
            zeros -= 32;
        }
        put(1, int(zeros) + 1);
    }
    void align() {
        if (nbits_ > 0) put(0, 8 - nbits_);
    }

private:
    uint64_t acc_ = 0;
    int nbits_ = 0;
};

void putUtf8(BitWriter& w, uint64_t v) {
    if (v < 0x80) {
        w.put(v, 8);
        return;
    }
    int n = v < 0x800 ? 2 : v < 0x10000 ? 3 : v < 0x200000 ? 4 : v < 0x4000000 ? 5 : v < 0x80000000ull ? 6 : 7;
    const uint32_t first = n == 7 ? 0xFE : ((0xFF00u >> n) & 0xFF) | uint32_t(v >> (6 * (n - 1)));
    w.put(first, 8);
    for (int i = n - 2; i >= 0; --i) w.put(0x80 | ((v >> (6 * i)) & 0x3F), 8);
}

// ---------------------------------------------------------------- Subtramas
inline uint32_t zigzag(int32_t r) { return (uint32_t(r) << 1) ^ uint32_t(r >> 31); }

void fixedResidual(const int32_t* x, int n, int order, std::vector<int32_t>& e) {
    e.resize(size_t(n));
    for (int i = order; i < n; ++i) {
        int64_t r;
        switch (order) {
            case 0: r = x[i]; break;
            case 1: r = int64_t(x[i]) - x[i - 1]; break;
            case 2: r = int64_t(x[i]) - 2 * int64_t(x[i - 1]) + x[i - 2]; break;
            case 3: r = int64_t(x[i]) - 3 * int64_t(x[i - 1]) + 3 * int64_t(x[i - 2]) - x[i - 3]; break;
            default:
                r = int64_t(x[i]) - 4 * int64_t(x[i - 1]) + 6 * int64_t(x[i - 2]) - 4 * int64_t(x[i - 3]) + x[i - 4];
                break;
        }
        e[size_t(i)] = int32_t(r);
    }
}

struct RicePlan {
    int partitionOrder = 0;
    bool rice2 = false;
    std::vector<int> params;
    uint64_t bits = std::numeric_limits<uint64_t>::max();
};

// Elige orden de particion y parametro Rice de cada particion (coste exacto).
RicePlan planRice(const std::vector<int32_t>& e, int n, int predOrder) {
    RicePlan best;
    for (int po = 0; po <= 8; ++po) {
        if (n % (1 << po) != 0) break;
        const int per = n >> po;
        if (per <= predOrder) break;
        RicePlan plan;
        plan.partitionOrder = po;
        uint64_t total = 0;
        int maxK = 0;
        for (int p = 0; p < (1 << po); ++p) {
            const int s0 = p == 0 ? predOrder : p * per;
            const int s1 = (p + 1) * per;
            uint64_t sum = 0;
            for (int i = s0; i < s1; ++i) sum += zigzag(e[size_t(i)]);
            const uint64_t cnt = uint64_t(s1 - s0);
            // Parametro de partida a partir de la media; se prueba alrededor.
            int k0 = 0;
            if (cnt > 0)
                while (k0 < 30 && (uint64_t(1) << (k0 + 1)) * cnt <= sum) ++k0;
            int bestK = k0;
            uint64_t bestBits = std::numeric_limits<uint64_t>::max();
            for (int k = std::max(0, k0 - 1); k <= std::min(30, k0 + 1); ++k) {
                uint64_t b = cnt * uint64_t(k + 1);
                for (int i = s0; i < s1; ++i) b += zigzag(e[size_t(i)]) >> k;
                if (b < bestBits) {
                    bestBits = b;
                    bestK = k;
                }
            }
            plan.params.push_back(bestK);
            maxK = std::max(maxK, bestK);
            total += bestBits;
        }
        plan.rice2 = maxK > 14;
        total += uint64_t(1 << po) * (plan.rice2 ? 5 : 4) + 2 + 4;
        plan.bits = total;
        if (plan.bits < best.bits) best = std::move(plan);
    }
    return best;
}

struct SubframeChoice {
    enum Kind { Constant, Verbatim, Fixed } kind = Verbatim;
    int order = 0;
    RicePlan rice;
    uint64_t bits = 0;
};

SubframeChoice chooseSubframe(const int32_t* x, int n, int bps, std::vector<int32_t>& tmp) {
    SubframeChoice best;
    best.kind = SubframeChoice::Verbatim;
    best.bits = 8 + uint64_t(n) * uint64_t(bps);
    bool constant = true;
    for (int i = 1; i < n && constant; ++i) constant = x[i] == x[0];
    if (constant) {
        best.kind = SubframeChoice::Constant;
        best.bits = 8 + uint64_t(bps);
        return best;
    }
    for (int order = 0; order <= 4 && order < n; ++order) {
        fixedResidual(x, n, order, tmp);
        RicePlan plan = planRice(tmp, n, order);
        if (plan.params.empty()) continue;
        const uint64_t bits = 8 + uint64_t(order) * uint64_t(bps) + plan.bits;
        if (bits < best.bits) {
            best.kind = SubframeChoice::Fixed;
            best.order = order;
            best.rice = std::move(plan);
            best.bits = bits;
        }
    }
    return best;
}

void writeSubframe(BitWriter& w, const int32_t* x, int n, int bps, const SubframeChoice& c, std::vector<int32_t>& tmp) {
    w.put(0, 1);  // relleno
    if (c.kind == SubframeChoice::Constant) {
        w.put(0x00, 6);
        w.put(0, 1);  // sin bits desperdiciados
        w.putSigned(x[0], bps);
        return;
    }
    if (c.kind == SubframeChoice::Verbatim) {
        w.put(0x01, 6);
        w.put(0, 1);
        for (int i = 0; i < n; ++i) w.putSigned(x[i], bps);
        return;
    }
    w.put(0x08 | uint32_t(c.order), 6);
    w.put(0, 1);
    for (int i = 0; i < c.order; ++i) w.putSigned(x[i], bps);
    fixedResidual(x, n, c.order, tmp);
    w.put(c.rice.rice2 ? 1 : 0, 2);
    w.put(uint32_t(c.rice.partitionOrder), 4);
    const int parts = 1 << c.rice.partitionOrder;
    const int per = n >> c.rice.partitionOrder;
    for (int p = 0; p < parts; ++p) {
        const int k = c.rice.params[size_t(p)];
        w.put(uint32_t(k), c.rice.rice2 ? 5 : 4);
        const int s0 = p == 0 ? c.order : p * per;
        const int s1 = (p + 1) * per;
        for (int i = s0; i < s1; ++i) {
            const uint32_t u = zigzag(tmp[size_t(i)]);
            w.unary(u >> k);
            if (k > 0) w.put(u & ((uint32_t(1) << k) - 1), k);
        }
    }
}

uint32_t sampleRateCode(int sr) {
    switch (sr) {
        case 88200: return 1;
        case 176400: return 2;
        case 192000: return 3;
        case 8000: return 4;
        case 16000: return 5;
        case 22050: return 6;
        case 24000: return 7;
        case 32000: return 8;
        case 44100: return 9;
        case 48000: return 10;
        case 96000: return 11;
        default: return 0;  // se toma de STREAMINFO
    }
}

class FlacStream {
public:
    FlacStream(std::fstream& f, int channels, int sampleRate, int bps)
        : f_(f), ch_(channels), sr_(sampleRate), bps_(bps) {
        // Cabecera provisional; finish() reescribe STREAMINFO con los valores finales.
        writeHeader();
    }

    // 'x' intercalado, 'n' tramas (n <= kBlockSize).
    void block(const int32_t* x, int n) {
        if (n <= 0) return;
        // MD5 del audio sin codificar: muestras con signo, little-endian, bps/8 bytes.
        md5buf_.clear();
        const int bpsBytes = bps_ / 8;
        for (int i = 0; i < n * ch_; ++i)
            for (int b = 0; b < bpsBytes; ++b) md5buf_.push_back(uint8_t(uint32_t(x[i]) >> (8 * b)));
        md5_.update(md5buf_.data(), md5buf_.size());

        for (int c = 0; c < ch_; ++c) {
            chan_[c].resize(size_t(n));
            for (int i = 0; i < n; ++i) chan_[c][size_t(i)] = x[i * ch_ + c];
        }
        // Estereo: se elige la combinacion de canales que menos ocupa.
        int assignment = ch_ - 1;  // independiente
        const int32_t* src[2] = {chan_[0].data(), ch_ > 1 ? chan_[1].data() : nullptr};
        int bpsCh[2] = {bps_, bps_};
        SubframeChoice choice[2];
        if (ch_ == 2) {
            side_.resize(size_t(n));
            mid_.resize(size_t(n));
            for (int i = 0; i < n; ++i) {
                const int32_t l = chan_[0][size_t(i)], r = chan_[1][size_t(i)];
                side_[size_t(i)] = l - r;
                mid_[size_t(i)] = int32_t((int64_t(l) + r) >> 1);
            }
            const SubframeChoice cl = chooseSubframe(chan_[0].data(), n, bps_, tmp_);
            const SubframeChoice cr = chooseSubframe(chan_[1].data(), n, bps_, tmp_);
            const SubframeChoice cs = chooseSubframe(side_.data(), n, bps_ + 1, tmp_);
            const SubframeChoice cm = chooseSubframe(mid_.data(), n, bps_, tmp_);
            const uint64_t costs[4] = {cl.bits + cr.bits, cl.bits + cs.bits, cs.bits + cr.bits, cm.bits + cs.bits};
            const int pick = int(std::min_element(costs, costs + 4) - costs);
            if (pick == 0) {
                assignment = 1;
                choice[0] = cl;
                choice[1] = cr;
            } else if (pick == 1) {  // izquierda / lateral
                assignment = 8;
                choice[0] = cl;
                choice[1] = cs;
                src[1] = side_.data();
                bpsCh[1] = bps_ + 1;
            } else if (pick == 2) {  // lateral / derecha
                assignment = 9;
                choice[0] = cs;
                choice[1] = cr;
                src[0] = side_.data();
                bpsCh[0] = bps_ + 1;
            } else {  // medio / lateral
                assignment = 10;
                choice[0] = cm;
                choice[1] = cs;
                src[0] = mid_.data();
                src[1] = side_.data();
                bpsCh[1] = bps_ + 1;
            }
        } else {
            choice[0] = chooseSubframe(chan_[0].data(), n, bps_, tmp_);
        }

        BitWriter w;
        w.put(0x3FFE, 14);  // sincronia
        w.put(0, 1);
        w.put(0, 1);  // tamano de bloque fijo
        w.put(7, 4);  // tamano de bloque: 16 bits al final de la cabecera
        const uint32_t src_code = sampleRateCode(sr_);
        w.put(src_code, 4);
        w.put(uint32_t(assignment), 4);
        w.put(bps_ == 16 ? 4 : 6, 3);
        w.put(0, 1);
        putUtf8(w, frameNumber_++);
        w.put(uint32_t(n - 1), 16);
        w.put(crc8(w.bytes.data(), w.bytes.size()), 8);
        for (int c = 0; c < ch_; ++c) writeSubframe(w, src[c], n, bpsCh[c], choice[c], tmp_);
        w.align();
        const uint16_t crc = crc16(w.bytes.data(), w.bytes.size());
        w.put(crc, 16);
        f_.write(reinterpret_cast<const char*>(w.bytes.data()), std::streamsize(w.bytes.size()));
        const uint32_t sz = uint32_t(w.bytes.size());
        minFrame_ = std::min(minFrame_, sz);
        maxFrame_ = std::max(maxFrame_, sz);
        total_ += uint64_t(n);
    }

    void finish() {
        md5sum_ = md5_.finish();
        f_.seekp(0);
        writeHeader();
        f_.seekp(0, std::ios::end);
    }

private:
    std::fstream& f_;
    int ch_, sr_, bps_;
    uint64_t frameNumber_ = 0, total_ = 0;
    uint32_t minFrame_ = 0xFFFFFFu, maxFrame_ = 0;
    Md5 md5_;
    std::array<uint8_t, 16> md5sum_{};
    std::vector<uint8_t> md5buf_;
    std::vector<int32_t> chan_[2], side_, mid_, tmp_;

    void writeHeader() {
        BitWriter w;
        w.put('f', 8);
        w.put('L', 8);
        w.put('a', 8);
        w.put('C', 8);
        w.put(1, 1);   // ultimo bloque de metadatos
        w.put(0, 7);   // STREAMINFO
        w.put(34, 24);
        w.put(kBlockSize, 16);
        w.put(kBlockSize, 16);
        w.put(maxFrame_ == 0 ? 0 : minFrame_, 24);
        w.put(maxFrame_, 24);
        w.put(uint32_t(sr_), 20);
        w.put(uint32_t(ch_ - 1), 3);
        w.put(uint32_t(bps_ - 1), 5);
        w.put(uint32_t(total_ >> 32) & 0xF, 4);
        w.put(uint32_t(total_ & 0xFFFFFFFFu), 32);
        for (uint8_t b : md5sum_) w.put(b, 8);
        f_.write(reinterpret_cast<const char*>(w.bytes.data()), std::streamsize(w.bytes.size()));
    }
};

// El archivo entero: junta las muestras en bloques y los codifica.
class FlacFile {
public:
    bool open(const fs::path& path, int channels, int sampleRate, int bps, std::string& error) {
        if (channels < 1 || channels > 2) {
            error = "Número de canales no soportado";
            return false;
        }
        if (bps != 16 && bps != 24) {
            error = "FLAC solo se exporta a 16 o 24 bits";
            return false;
        }
        if (sampleRate <= 0 || sampleRate > 655350) {
            error = "Frecuencia de muestreo no válida para FLAC";
            return false;
        }
        if (!file_.open(path, 0, error)) return false;
        ch_ = channels;
        block_.reserve(size_t(kBlockSize) * size_t(channels));
        stream_ = std::make_unique<FlacStream>(file_.out(), channels, sampleRate, bps);
        return true;
    }

    void put(int32_t sample) {
        block_.push_back(sample);
        if (block_.size() == size_t(kBlockSize) * size_t(ch_)) flush();
    }

    bool good(std::string& error) {
        if (file_.out()) return true;
        error = "No se ha podido escribir el audio: el disco está lleno o no deja escribir";
        return false;
    }

    bool finish(std::string& error) {
        flush();
        stream_->finish();
        return file_.commit(error);
    }

private:
    void flush() {
        stream_->block(block_.data(), int(block_.size() / size_t(ch_)));
        block_.clear();
    }

    PartFile file_;
    std::unique_ptr<FlacStream> stream_;
    std::vector<int32_t> block_;
    int ch_ = 1;
};

class FlacSink : public AudioSink {
public:
    FlacSink(int channels, const WavWriteOptions& opt) : quant_(opt.format, opt.dither, opt.ditherSeed), channels_(channels) {}
    FlacFile file;

    bool write(const float* const* ch, int64_t frames, std::string& error) override {
        for (int64_t i = 0; i < frames; ++i)
            for (int c = 0; c < channels_; ++c) file.put(quant_(ch[c][i]));
        return file.good(error);
    }
    bool finish(std::string& error) override { return file.finish(error); }

private:
    SampleQuantizer quant_;
    int channels_;
};

}  // namespace

std::unique_ptr<AudioSink> openFlac(const fs::path& path, const AudioShape& shape, const WavWriteOptions& opt, std::string& error) {
    if (opt.format == WavFormat::Float32) {
        error = "FLAC no admite coma flotante: elige 16 o 24 bits";
        return nullptr;
    }
    auto s = std::make_unique<FlacSink>(shape.channels, opt);
    if (!s->file.open(path, shape.channels, shape.sampleRate, opt.format == WavFormat::Pcm16 ? 16 : 24, error)) return nullptr;
    return s;
}

bool writeFlac(const fs::path& path, const AudioBuffer& buf, const WavWriteOptions& opt, std::string& error) {
    return writeAll(openFlac(path, {buf.numChannels(), buf.sampleRate, buf.frames}, opt, error), buf, error);
}

bool writeFlacInt(const fs::path& path, const std::vector<int32_t>& interleaved, int channels, int sampleRate,
                  int bitsPerSample, std::string& error) {
    if (channels < 1 || interleaved.size() % size_t(channels) != 0) {
        error = "Datos intercalados no válidos";
        return false;
    }
    FlacFile f;
    if (!f.open(path, channels, sampleRate, bitsPerSample, error)) return false;
    for (int32_t x : interleaved) f.put(x);
    return f.finish(error);
}

}  // namespace surge
