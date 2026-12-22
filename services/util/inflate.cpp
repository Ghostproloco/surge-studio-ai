#include "services/util/inflate.h"

#include <algorithm>
#include <array>
#include <vector>

namespace surge {

namespace {

constexpr int kMaxBits = 15, kFastBits = 10;
constexpr size_t kWindow = 32768;

// Codigo de Huffman canonico: los cortos salen de una tabla y los largos, bit a bit.
struct Huffman {
    std::array<uint16_t, kMaxBits + 1> count{};
    std::array<uint16_t, 288> symbol{};
    std::array<uint16_t, 1 << kFastBits> fast{};  // longitud << 9 | simbolo; 0 = codigo largo

    // Devuelve false si las longitudes no forman un codigo valido.
    bool build(const uint8_t* lengths, int n) {
        count.fill(0);
        fast.fill(0);
        for (int i = 0; i < n; ++i) ++count[lengths[i]];
        const int used = n - count[0];
        count[0] = 0;
        int left = 1;
        for (int len = 1; len <= kMaxBits; ++len) {
            left = (left << 1) - count[size_t(len)];
            if (left < 0) return false;
        }
        // Un codigo incompleto solo vale si tiene un unico simbolo (o ninguno: solo hay literales).
        if (left > 0 && (used > 1 || (used == 1 && count[1] != 1))) return false;
        std::array<uint16_t, kMaxBits + 2> offs{}, next{};
        int code = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            offs[size_t(len) + 1] = uint16_t(offs[size_t(len)] + count[size_t(len)]);
            code = (code + count[size_t(len) - 1]) << 1;
            next[size_t(len)] = uint16_t(code);
        }
        for (int i = 0; i < n; ++i) {
            const int len = lengths[i];
            if (!len) continue;
            symbol[offs[size_t(len)]++] = uint16_t(i);
            const int c = next[size_t(len)]++;
            if (len > kFastBits) continue;
            int rev = 0;
            for (int b = 0; b < len; ++b) rev |= ((c >> b) & 1) << (len - 1 - b);
            for (int k = rev; k < (1 << kFastBits); k += 1 << len) fast[size_t(k)] = uint16_t(len << 9 | i);
        }
        return true;
    }
};

constexpr uint16_t kLenBase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
constexpr uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
constexpr uint16_t kDistBase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
constexpr uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

class Inflater {
public:
    Inflater(const InflateRead& read, const InflateWrite& write) : read_(read), write_(write), in_(65536), win_(kWindow) {}

    bool run() {
        bool last = false;
        while (!last && ok_) {
            last = take(1) != 0;
            switch (take(2)) {
            case 0: stored(); break;
            case 1: fixed(); break;
            case 2: dynamic(); break;
            default: ok_ = false;
            }
        }
        if (ok_ && pos_ > 0) ok_ = write_(win_.data(), pos_);
        return ok_;
    }

private:
    // Intenta tener n bits; al final de los datos puede haber menos.
    void fill(int n) {
        while (bits_n_ < n) {
            if (inPos_ == inLen_) {
                inLen_ = read_(in_.data(), in_.size());
                inPos_ = 0;
                if (inLen_ == 0) return;
            }
            bits_ |= uint64_t(in_[inPos_++]) << bits_n_;
            bits_n_ += 8;
        }
    }
    void drop(int n) {
        bits_ >>= n;
        bits_n_ -= n;
    }
    unsigned take(int n) {
        if (n == 0) return 0;
        fill(n);
        if (bits_n_ < n) {
            ok_ = false;
            return 0;
        }
        const unsigned v = unsigned(bits_ & ((uint64_t(1) << n) - 1));
        drop(n);
        return v;
    }
    int decode(const Huffman& h) {
        fill(kMaxBits);
        if (const uint16_t e = h.fast[size_t(bits_ & ((1u << kFastBits) - 1))]) {
            const int len = e >> 9;
            if (len > bits_n_) return fail();
            drop(len);
            return e & 511;
        }
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= kMaxBits; ++len) {
            code |= int((bits_ >> (len - 1)) & 1);
            const int count = h.count[size_t(len)];
            if (code - count < first) {
                if (len > bits_n_) return fail();
                drop(len);
                return h.symbol[size_t(index + code - first)];
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        return fail();
    }
    int fail() {
        ok_ = false;
        return -1;
    }
    void put(uint8_t b) {
        win_[pos_++] = b;
        if (pos_ == kWindow) {
            if (!write_(win_.data(), kWindow)) ok_ = false;
            pos_ = 0;
            full_ = true;
        }
    }

    void stored() {
        drop(bits_n_ & 7);
        const unsigned len = take(16), inverse = take(16);
        if (!ok_ || len != (~inverse & 0xFFFFu)) {
            ok_ = false;
            return;
        }
        for (unsigned i = 0; i < len && ok_; ++i) put(uint8_t(take(8)));
    }
    void fixed() {
        static const auto tables = [] {
            std::array<Huffman, 2> t;
            uint8_t len[288];
            for (int i = 0; i < 288; ++i) len[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
            t[0].build(len, 288);
            std::fill(len, len + 32, uint8_t(5));
            t[1].build(len, 32);
            return t;
        }();
        codes(tables[0], tables[1]);
    }
    void dynamic() {
        static constexpr uint8_t kOrder[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = int(take(5)) + 257, ndist = int(take(5)) + 1, ncode = int(take(4)) + 4;
        if (!ok_ || nlen > 286 || ndist > 30) {
            ok_ = false;
            return;
        }
        uint8_t len[320] = {};
        for (int i = 0; i < ncode; ++i) len[kOrder[i]] = uint8_t(take(3));
        if (!ok_ || !lit_.build(len, 19)) {
            ok_ = false;
            return;
        }
        std::fill(std::begin(len), std::end(len), uint8_t(0));
        for (int i = 0; i < nlen + ndist && ok_;) {
            const int s = decode(lit_);
            if (s < 0) return;
            if (s < 16) {
                len[i++] = uint8_t(s);
                continue;
            }
            if (s == 16 && i == 0) {
                ok_ = false;
                return;
            }
            const uint8_t v = s == 16 ? len[i - 1] : uint8_t(0);
            int times = s == 16 ? 3 + int(take(2)) : s == 17 ? 3 + int(take(3)) : 11 + int(take(7));
            if (!ok_ || i + times > nlen + ndist) {
                ok_ = false;
                return;
            }
            while (times--) len[i++] = v;
        }
        if (!ok_ || len[256] == 0 || !lit_.build(len, nlen) || !dist_.build(len + nlen, ndist)) {
            ok_ = false;
            return;
        }
        codes(lit_, dist_);
    }
    void codes(const Huffman& lit, const Huffman& dist) {
        while (ok_) {
            const int s = decode(lit);
            if (s < 0 || s == 256) return;
            if (s < 256) {
                put(uint8_t(s));
                continue;
            }
            if (s > 285) {
                ok_ = false;
                return;
            }
            unsigned n = kLenBase[s - 257] + take(kLenExtra[s - 257]);
            const int d = decode(dist);
            if (d < 0 || d > 29) {
                ok_ = false;
                return;
            }
            const size_t back = kDistBase[d] + take(kDistExtra[d]);
            if (!ok_ || (!full_ && back > pos_)) {
                ok_ = false;
                return;
            }
            while (n-- && ok_) put(win_[(pos_ - back) & (kWindow - 1)]);
        }
    }

    const InflateRead& read_;
    const InflateWrite& write_;
    std::vector<uint8_t> in_, win_;
    size_t inPos_ = 0, inLen_ = 0, pos_ = 0;
    uint64_t bits_ = 0;
    int bits_n_ = 0;
    bool ok_ = true, full_ = false;
    Huffman lit_, dist_;
};

}  // namespace

bool inflateStream(const InflateRead& read, const InflateWrite& write) { return Inflater(read, write).run(); }

}  // namespace surge
