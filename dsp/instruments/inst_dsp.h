#pragma once
// Piezas de sintesis que comparten los instrumentos de la familia SURGE (808, kits, teclas, piano, cuerda pulsada,
// conjuntos, viento, lead y transiciones). Todo es calculo propio: ni muestras ni tablas de nadie.
//
// Reglas del hilo de audio: nada de aqui reserva memoria, bloquea ni mira el reloj. La variacion de cada golpe sale del
// sitio de la nota en la cancion (noteSeed) y no de un contador: asi suena igual en directo, al exportar y al
// empezar a mitad.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace surge::inst {

inline constexpr float kPiF = 3.14159265358979f;
inline constexpr float kTauF = 6.28318530717959f;
inline constexpr int kCtl = 16;    // muestras entre dos calculos de control de una voz
inline constexpr int kChunk = 64;  // muestras que se calculan de una vez

inline float dbGain(float db) { return std::pow(10.0f, db / 20.0f); }
inline float mix(float a, float b, float t) { return a + (b - a) * t; }
inline float clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }
inline float ratioOf(float semitones) { return std::exp2(semitones / 12.0f); }
inline float noteHz(float pitch) { return 440.0f * std::exp2((pitch - 69.0f) / 12.0f); }
// Coeficiente por muestra de una caida que llega a -60 dB en 'ms'.
inline float fall60(float ms, float sr) { return std::exp(-6.9078f / (std::max(0.05f, ms) * 0.001f * sr)); }
// Coeficiente de un filtro de un polo que alcanza el 63 % en 'ms'.
inline float glideCoef(float ms, float sr) { return 1.0f - std::exp(-1.0f / (std::max(0.02f, ms) * 0.001f * sr)); }

// ---- Azar repetible ----
inline uint32_t hash32(uint32_t x) {
    x ^= x >> 16;
    x *= 0x7FEB352Du;
    x ^= x >> 15;
    x *= 0x846CA68Bu;
    x ^= x >> 16;
    return x;
}
inline uint32_t noteSeed(int64_t start, int pitch) {
    const uint32_t a = uint32_t(uint64_t(start) & 0xFFFFFFFFu), b = uint32_t(uint64_t(start) >> 32);
    const uint32_t h = hash32(a ^ hash32(b + 0x9E3779B9u) ^ (uint32_t(pitch) * 2654435761u));
    return h ? h : 1u;
}
inline uint32_t nextRand(uint32_t& s) {
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    return s;
}
inline float noise1(uint32_t& s) { return float(int32_t(nextRand(s))) * (1.0f / 2147483648.0f); }  // -1..1
inline float rand01(uint32_t& s) { return float(nextRand(s) >> 8) * (1.0f / 16777216.0f); }         // 0..1

// ---- Osciladores: fase entera de 32 bits (una vuelta = 2^32), asi nunca pierde precision ni hay que envolverla ----
inline uint32_t phaseInc(double hz, double sr) { return uint32_t(int64_t(hz / sr * 4294967296.0)); }
inline uint32_t phaseOf(float turns) { return uint32_t(int64_t(double(turns) * 4294967296.0)); }
// Seno de una fase entera. Error menor que 4e-6.
inline float sinP(uint32_t ph) {
    const float x = float(int32_t(ph)) * (1.0f / 4294967296.0f);  // -0.5..0.5
    const float a = std::fabs(x);
    const float t = a > 0.25f ? std::copysign(0.5f - a, x) : x;
    const float t2 = t * t;
    return t * (6.28318531f + t2 * (-41.3417023f + t2 * (81.6052493f + t2 * (-76.7058598f + t2 * 42.0586940f))));
}
// Seno con modulacion de fase 'mod' en vueltas.
inline float sinPm(uint32_t ph, float mod) { return sinP(ph + uint32_t(int64_t(mod * 4294967296.0f))); }

// Ondas periodicas sin aliasing: una tabla cada media octava, con los armonicos que caben.
struct WaveBank {
    enum Wave : int { Saw, Square, Tri, Soft, Count };  // Soft: armonicos en 1/h^1.6 (voz, metal suave)
    static constexpr int kBits = 11, kSize = 1 << kBits, kLevels = 19, kTopHarm = 512;
    static const WaveBank& get();  // la primera llamada la calcula: hazla fuera del hilo de audio
    // Tabla para un incremento dado (frecuencia / frecuencia de muestreo).
    const float* pick(int wave, float inc) const {
        const float x = float(kTopHarm) * std::max(inc, 1e-6f) / 0.47f;
        const int lv = x <= 1.0f ? 0 : std::min(kLevels - 1, int(std::ceil(2.0f * std::log2(x))));
        return t_[size_t(wave)][size_t(lv)].data();
    }

private:
    WaveBank();
    std::vector<float> t_[Count][kLevels];
};
inline float waveAt(const float* t, uint32_t ph) {
    constexpr int sh = 32 - WaveBank::kBits;
    const uint32_t i = ph >> sh;
    const float f = float(ph & ((1u << sh) - 1u)) * (1.0f / float(1u << sh));
    return t[i] + f * (t[i + 1] - t[i]);
}

// ---- Filtros ----
// Variables de estado con integracion trapezoidal: estable aunque el corte se mueva.
struct SvfK {
    float k = 1.0f, a1 = 1.0f, a2 = 0.0f, a3 = 0.0f;
    void set(float hz, float q, float sr) {
        const float g = std::tan(kPiF * std::clamp(hz, 10.0f, 0.46f * sr) / sr);
        k = 1.0f / std::max(0.05f, q);
        a1 = 1.0f / (1.0f + g * (g + k));
        a2 = g * a1;
        a3 = g * a2;
    }
};
struct Svf {
    float s1 = 0.0f, s2 = 0.0f;
    void run(const SvfK& c, float x, float& lp, float& bp) {
        const float v3 = x - s2;
        const float v1 = c.a1 * s1 + c.a2 * v3;
        const float v2 = s2 + c.a2 * s1 + c.a3 * v3;
        s1 = 2.0f * v1 - s1;
        s2 = 2.0f * v2 - s2;
        bp = v1;
        lp = v2;
    }
    float low(const SvfK& c, float x) {
        float lp, bp;
        run(c, x, lp, bp);
        return lp;
    }
    float high(const SvfK& c, float x) {
        float lp, bp;
        run(c, x, lp, bp);
        return x - c.k * bp - lp;
    }
    // Paso banda con ganancia 1 en el centro.
    float band(const SvfK& c, float x) {
        float lp, bp;
        run(c, x, lp, bp);
        return c.k * bp;
    }
    void clear() { s1 = s2 = 0.0f; }
};
// Un polo: paso bajo (low) y su resta (high).
struct Pole {
    float z = 0.0f;
    float low(float a, float x) { return z += a * (x - z); }
    float high(float a, float x) { return x - low(a, x); }
};
inline float poleCoef(float hz, float sr) { return 1.0f - std::exp(-kTauF * std::min(hz, 0.45f * sr) / sr); }

// Quita la componente continua (corte de unos 8 Hz a 48 kHz).
struct DcBlock {
    float x1 = 0.0f, y1 = 0.0f;
    float run(float x) {
        const float y = x - x1 + 0.999f * y1;
        x1 = x;
        y1 = y;
        return y;
    }
};

// ---- Saturacion ----
// tanh aproximada (error menor del 2,5 %), barata.
inline float softSat(float x) {
    x = std::clamp(x, -3.0f, 3.0f);
    const float x2 = x * x;
    return x * (27.0f + x2) / (27.0f + 9.0f * x2);
}
// tanh con la antiderivada (ADAA de primer orden): distorsiona con mucho menos aliasing. Retrasa media muestra.
struct AdaaTanh {
    float x1 = 0.0f, f1 = 0.0f;
    static float prim(float x) {
        const float a = std::fabs(x);
        return a + std::log1p(std::exp(-2.0f * a)) - 0.69314718f;
    }
    float run(float x) {
        const float f = prim(x), d = x - x1;
        const float y = std::fabs(d) > 1e-3f ? (f - f1) / d : std::tanh(0.5f * (x + x1));
        x1 = x;
        f1 = f;
        return y;
    }
};

// Linea de retardo sobre memoria reservada de antemano (tamano potencia de 2).
struct DelayLine {
    std::vector<float> buf;
    int mask = 0, w = 0;
    void allocate(int minSize) {
        int n = 1;
        while (n < minSize + 4) n <<= 1;
        buf.assign(size_t(n), 0.0f);
        mask = n - 1;
        w = 0;
    }
    void clear() { std::fill(buf.begin(), buf.end(), 0.0f); }
    void push(float x) {
        buf[size_t(w)] = x;
        w = (w + 1) & mask;
    }
    float at(int d) const { return buf[size_t((w - 1 - d) & mask)]; }  // d = 0: lo ultimo que entro
    float atFrac(float d) const {
        const int i = int(d);
        const float f = d - float(i);
        return at(i) + f * (at(i + 1) - at(i));
    }
};

// Envolvente ADSR con curvas naturales (el ataque es una curva que se frena, no una recta).
struct Adsr {
    enum Stage : uint8_t { Idle, Attack, Decay, Release } stage = Idle;
    float v = 0.0f;
    float aA = 1.0f, aD = 0.0f, aR = 0.0f, sus = 1.0f;
    void set(float atkMs, float decMs, float susLevel, float relMs, float sr) {
        aA = 1.0f - std::exp(-1.6f / (std::max(0.05f, atkMs) * 0.001f * sr));
        aD = 1.0f - fall60(decMs * 1.5f, sr);
        aR = fall60(relMs * 1.5f, sr);
        sus = susLevel;
    }
    void on() { stage = Attack; }
    void off() {
        if (stage != Idle) stage = Release;
    }
    float run() {
        switch (stage) {
            case Attack:
                v += aA * (1.25f - v);
                if (v >= 1.0f) {
                    v = 1.0f;
                    stage = Decay;
                }
                break;
            case Decay: v += aD * (sus - v); break;
            case Release:
                v *= aR;
                if (v < 3e-5f) {
                    v = 0.0f;
                    stage = Idle;
                }
                break;
            default: break;
        }
        return v;
    }
    // Punto que le toca a los 'n' muestras de haber empezado (entrar a mitad de nota).
    void jump(float n) {
        const float attackN = std::log(0.2f) / std::log(1.0f - aA);  // muestras hasta llegar a 1
        if (n < attackN) {
            v = 1.25f * (1.0f - std::pow(1.0f - aA, n));
            stage = Attack;
        } else {
            v = sus + (1.0f - sus) * std::pow(1.0f - aD, n - attackN);
            stage = Decay;
        }
    }
};

// Oscilador lento cuya fase sale de la posicion en la cancion: en el mismo compas suena siempre igual.
inline uint32_t lfoPhase(int64_t pos, uint32_t inc) { return uint32_t(uint64_t(pos) * uint64_t(inc)); }

// Chorus estereo: una copia por lado con un retardo que se mece. Ensancha sin tocar los graves (paso alto a 'cut').
struct Chorus {
    DelayLine dl, dr;
    Pole hl, hr;
    uint32_t inc = 0;
    float sr = 48000, a = 0, tl = 0, tr = 0, slew = 0;
    void init(float sampleRate, float rateHz, float cut) {
        sr = sampleRate;
        dl.allocate(int(0.03f * sr) + 8);
        dr.allocate(int(0.03f * sr) + 8);
        inc = phaseInc(rateHz, sr);
        a = poleCoef(cut, sr);
        slew = glideCoef(12.0f, sr);
        tl = tr = 0.009f * sr;
    }
    void run(int64_t pos, int n, float wet, float depthMs, float* L, float* R) {
        const float base = 0.009f * sr, dep = std::min(6.0f, depthMs) * 0.001f * sr;
        for (int k = 0; k < n; ++k) {
            const uint32_t ph = lfoPhase(pos + k, inc);
            tl += slew * (base + dep * sinP(ph) - tl);
            tr += slew * (base + dep * sinP(ph + 0x55555555u) - tr);
            dl.push(hl.high(a, L[k]));
            dr.push(hr.high(a, R[k]));
            const float x = dl.atFrac(tl), y = dr.atFrac(tr);
            L[k] = L[k] * (1.0f - 0.22f * wet) + wet * (0.62f * x - 0.18f * y);
            R[k] = R[k] * (1.0f - 0.22f * wet) + wet * (0.62f * y - 0.18f * x);
        }
    }
};

}  // namespace surge::inst
