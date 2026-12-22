#include "ui/fx/light.h"

namespace surge::fx {

// 24 tonos calculados en OKLCH (oscuro: L = 0,72 con los amarillos hasta 0,85; claro: L = 0,56). Los
// amarillos y verdes oliva ocupan menos recorrido que el resto para que la mezcla se vea limpia.
static const unsigned kDark[24] = {0xFF68A0, 0xFE6E83, 0xFF7365, 0xFF7941, 0xFD8605, 0xF8A00B, 0xF8BD0E, 0xD8D402,
                                   0x85D83F, 0x2CD86D, 0x09D198, 0x05D0B4, 0x00CECB, 0x10C6D9, 0x07BDE5, 0x06B4F7,
                                   0x4CABFF, 0x72A3FE, 0x8D9BFF, 0xA591FE, 0xBE83FE, 0xD775F4, 0xEA6DDB, 0xF867BF};
static const unsigned kLight[24] = {0xC92A70, 0xCF2850, 0xD12E29, 0xC74A03, 0xBC6203, 0xB37207, 0xA27A07, 0x7F7D05,
                                    0x4A8702, 0x048C41, 0x018A62, 0x038875, 0x008683, 0x0B8490, 0x02829E, 0x007EAF,
                                    0x0178C8, 0x2D6AE7, 0x5B5FE6, 0x7855DF, 0x8F4BD1, 0xA341BE, 0xB338A7, 0xC0308D};

static unsigned mixRgb(unsigned a, unsigned b, float t) {
    auto ch = [&](int sh) {
        const float x = float((a >> sh) & 0xFF), y = float((b >> sh) & 0xFF);
        return unsigned(x + (y - x) * t + 0.5f) & 0xFF;
    };
    return (ch(16) << 16) | (ch(8) << 8) | ch(0);
}

unsigned huePalette(float turn, bool lightTheme) {
    const unsigned* p = lightTheme ? kLight : kDark;
    float x = (turn - std::floor(turn)) * 24.0f;
    const int i = int(x) % 24;
    return mixRgb(p[i], p[(i + 1) % 24], x - std::floor(x));
}

float relativeLuminance(unsigned rgb) {
    auto lin = [](unsigned c) {
        const float v = float(c) / 255.0f;
        return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
    };
    return 0.2126f * lin((rgb >> 16) & 0xFF) + 0.7152f * lin((rgb >> 8) & 0xFF) + 0.0722f * lin(rgb & 0xFF);
}

float hueOf(unsigned rgb) {
    // Mismo tono HSV que el elemento mas parecido de la paleta.
    auto hsv = [](unsigned c) {
        const float r = float((c >> 16) & 0xFF), g = float((c >> 8) & 0xFF), b = float(c & 0xFF);
        const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
        if (d < 1e-3f) return 0.0f;
        float h = mx == r ? (g - b) / d : (mx == g ? 2 + (b - r) / d : 4 + (r - g) / d);
        h /= 6;
        return h < 0 ? h + 1 : h;
    };
    const float h = hsv(rgb);
    int best = 0;
    float bd = 9;
    for (int i = 0; i < 24; ++i) {
        float d = std::fabs(hsv(kDark[i]) - h);
        d = std::min(d, 1 - d);
        if (d < bd) bd = d, best = i;
    }
    return float(best) / 24.0f;
}

void LightEngine::update(const LightInput& in) {
    const float dt = std::clamp(in.dt, 0.0f, 0.1f);
    sinceInput_ = in.input ? 0.0f : sinceInput_ + std::max(0.0f, in.dt);  // tiempo real aunque haya pocos fotogramas
    // Nivel real: -42..-6 dBFS RMS. Sube en 40 ms y baja en 600 ms.
    const float target = in.playing ? std::clamp((in.rmsDb + 42.0f) / 36.0f, 0.0f, 1.0f) : 0.0f;
    level_ = approach(level_, target, dt, target > level_ ? 0.04f : 0.60f);
    if (level_ < 0.004f && target == 0.0f) level_ = 0;
    // Golpe: subida real de los graves (40-130 Hz) por encima de su media reciente, con reposo de 0,4 s.
    sinceHit_ += dt;
    if (in.playing && !cfg.reduceMotion && in.low > 0.25f && in.low - lowSlow_ > 0.12f && sinceHit_ >= kPulseGap) {
        hit_ = std::clamp((in.low - lowSlow_) * 2.2f, 0.35f, 1.0f);
        sinceHit_ = 0;
    }
    lowSlow_ = approach(lowSlow_, in.playing ? in.low : 0.0f, dt, 0.18f);
    pulse_ = cfg.reduceMotion ? 0.0f : hit_ * std::exp(-sinceHit_ / kPulseTau);
    if (pulse_ < 0.004f) pulse_ = 0;
    float top = 0;
    for (size_t i = 0; i < bands_.size(); ++i) {
        const float b = in.bands && !cfg.reduceMotion ? (*in.bands)[i] : 0.0f;
        bands_[i] = b;
        top = std::max(top, b);
    }
    // Velocidad del tono (vueltas por segundo). Sin musica ni raton durante 6 s se detiene poco a poco.
    const bool awake = in.visible && (in.playing || in.recording || sinceInput_ < 6.0f);
    float sp = 0;
    if (!cfg.reduceMotion && awake) {
        if (cfg.mode == RgbMode::Soft) sp = 0.035f;
        if (cfg.mode == RgbMode::Spectrum) sp = 0.05f;
        if (cfg.mode == RgbMode::Music) sp = 0.02f + 0.06f * level_;
    }
    if (off()) sp = 0;
    speed_ = approach(speed_, sp, dt, 0.5f);
    if (sp == 0 && speed_ < 0.002f) speed_ = 0;
    phase_ += speed_ * dt;
    phase_ -= std::floor(phase_);
    float b = 0;
    switch (cfg.mode) {
        case RgbMode::Off: b = 0; break;
        case RgbMode::Soft: b = 0.60f; break;
        case RgbMode::Spectrum: b = 0.80f; break;
        case RgbMode::Music: b = cfg.reduceMotion ? 0.6f : 0.34f + 0.46f * level_ + 0.20f * pulse_; break;
        case RgbMode::Single: b = cfg.reduceMotion ? 0.6f : 0.55f + 0.25f * level_; break;
    }
    bright_ = off() ? 0.0f : std::clamp(b, 0.0f, 1.0f) * (0.35f + 0.65f * std::clamp(cfg.intensity, 0.0f, 1.0f));
    moving_ = !off() && in.visible && (speed_ > 0 || (!in.playing && (level_ > 0 || pulse_ > 0 || top > 0.01f)));
}

float LightEngine::band(float x) const {
    const float p = std::clamp(x, 0.0f, 1.0f) * float(bands_.size() - 1);
    const size_t i = size_t(p);
    const size_t j = std::min(i + 1, bands_.size() - 1);
    return bands_[i] + (bands_[j] - bands_[i]) * (p - float(i));
}

unsigned LightEngine::colorAt(float along) const {
    const unsigned base = cfg.color && cfg.mode == RgbMode::Single ? cfg.color : cfg.accent;
    switch (cfg.mode) {
        case RgbMode::Off: return cfg.accent;
        case RgbMode::Single: return base;
        case RgbMode::Soft: {
            // Vecinos del acento (+-40 grados): cambia sin salir de su familia.
            const float s = std::sin((along + phase_) * 6.2831853f);
            return huePalette(hueOf(base) + 0.11f * s, cfg.lightTheme);
        }
        default: return huePalette(along + phase_, cfg.lightTheme);
    }
}

}  // namespace surge::fx
