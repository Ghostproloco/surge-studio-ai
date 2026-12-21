#pragma once
// Filtro biquad (forma directa transpuesta II) con coeficientes del
// "Audio EQ Cookbook" de Robert Bristow-Johnson. Estado y coeficientes en
// doble precision: estable con frecuencias bajas a frecuencias de muestreo altas.

#include <cmath>

namespace surge {

enum class BqType { Peak, LowShelf, HighShelf, HighPass, LowPass };

struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
    double z1[2] = {0, 0}, z2[2] = {0, 0};

    void clear() { z1[0] = z1[1] = z2[0] = z2[1] = 0.0; }
    inline float tick(float x, int ch) {
        const double y = b0 * x + z1[ch];
        z1[ch] = b1 * x - a1 * y + z2[ch];
        z2[ch] = b2 * x - a2 * y;
        return float(y);
    }
    void design(BqType t, double freq, double q, double gainDb, double sampleRate);
    // Respuesta en magnitud (dB) a la frecuencia 'f'.
    double magnitudeDb(double f, double sampleRate) const;
};

inline void Biquad::design(BqType t, double freq, double q, double gainDb, double sr) {
    const double nyq = 0.5 * sr;
    freq = std::fmin(std::fmax(freq, 1.0), nyq * 0.98);
    q = std::fmax(q, 0.05);
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * 3.14159265358979323846 * freq / sr;
    const double cw = std::cos(w0), sw = std::sin(w0);
    const double alpha = sw / (2.0 * q);
    double B0 = 1, B1 = 0, B2 = 0, A0 = 1, A1 = 0, A2 = 0;
    switch (t) {
        case BqType::Peak:
            B0 = 1 + alpha * A;
            B1 = -2 * cw;
            B2 = 1 - alpha * A;
            A0 = 1 + alpha / A;
            A1 = -2 * cw;
            A2 = 1 - alpha / A;
            break;
        case BqType::LowShelf: {
            const double s = 2 * std::sqrt(A) * alpha;
            B0 = A * ((A + 1) - (A - 1) * cw + s);
            B1 = 2 * A * ((A - 1) - (A + 1) * cw);
            B2 = A * ((A + 1) - (A - 1) * cw - s);
            A0 = (A + 1) + (A - 1) * cw + s;
            A1 = -2 * ((A - 1) + (A + 1) * cw);
            A2 = (A + 1) + (A - 1) * cw - s;
            break;
        }
        case BqType::HighShelf: {
            const double s = 2 * std::sqrt(A) * alpha;
            B0 = A * ((A + 1) + (A - 1) * cw + s);
            B1 = -2 * A * ((A - 1) + (A + 1) * cw);
            B2 = A * ((A + 1) + (A - 1) * cw - s);
            A0 = (A + 1) - (A - 1) * cw + s;
            A1 = 2 * ((A - 1) - (A + 1) * cw);
            A2 = (A + 1) - (A - 1) * cw - s;
            break;
        }
        case BqType::HighPass:
            B0 = (1 + cw) / 2;
            B1 = -(1 + cw);
            B2 = (1 + cw) / 2;
            A0 = 1 + alpha;
            A1 = -2 * cw;
            A2 = 1 - alpha;
            break;
        case BqType::LowPass:
            B0 = (1 - cw) / 2;
            B1 = 1 - cw;
            B2 = (1 - cw) / 2;
            A0 = 1 + alpha;
            A1 = -2 * cw;
            A2 = 1 - alpha;
            break;
    }
    b0 = B0 / A0;
    b1 = B1 / A0;
    b2 = B2 / A0;
    a1 = A1 / A0;
    a2 = A2 / A0;
}

inline double Biquad::magnitudeDb(double f, double sr) const {
    const double w = 2.0 * 3.14159265358979323846 * f / sr;
    const double c1 = std::cos(w), s1 = std::sin(w), c2 = std::cos(2 * w), s2 = std::sin(2 * w);
    const double nr = b0 + b1 * c1 + b2 * c2, ni = -(b1 * s1 + b2 * s2);
    const double dr = 1 + a1 * c1 + a2 * c2, di = -(a1 * s1 + a2 * s2);
    const double num = nr * nr + ni * ni, den = dr * dr + di * di;
    return 10.0 * std::log10(std::fmax(num, 1e-30) / std::fmax(den, 1e-30));
}

}  // namespace surge
