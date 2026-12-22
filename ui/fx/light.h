#pragma once
// Motor de luz: color, energia y golpe. Matematica pura (sin ImGui), con pruebas.
// Limites para personas sensibles a los destellos, por construccion:
//  - el tono da como mucho una vuelta cada 12,5 s: un punto de la pantalla sube y baja de brillo 0,08 veces
//    por segundo;
//  - el golpe se repite como mucho cada 0,4 s (2,5 por segundo; el limite WCAG 2.3.1 es 3);
//  - el nivel baja con 0,6 s de inercia: un tremolo rapido no llega al 10 % de cambio de luminancia.
#include <algorithm>
#include <array>
#include <cmath>

namespace surge::fx {

enum class RgbMode : int { Off = 0, Soft = 1, Spectrum = 2, Music = 3, Single = 4 };

struct LightConfig {
    RgbMode mode = RgbMode::Spectrum;
    float intensity = 0.65f;     // 0..1
    unsigned accent = 0x8A63FF;  // acento del tema
    unsigned color = 0;          // "un color"; 0 = el acento
    bool reduceMotion = false;
    bool lightTheme = false;
    bool highContrast = false;
};

struct LightInput {
    float dt = 0;
    bool playing = false, recording = false, input = false, visible = true;
    float rmsDb = -120.0f;                 // nivel real del master
    float low = 0;                         // energia real de 40 a 130 Hz, 0..1 (bombo y bajo)
    const std::array<float, 48>* bands = nullptr;  // espectro real 0..1
};

unsigned huePalette(float turn, bool lightTheme);
float relativeLuminance(unsigned rgb);
float hueOf(unsigned rgb);  // vuelta 0..1 del tono mas parecido de la paleta

class LightEngine {
public:
    static constexpr float kPulseGap = 0.40f, kPulseTau = 0.14f;
    LightConfig cfg;
    void update(const LightInput& in);
    unsigned colorAt(float along) const;          // color en un punto del recorrido (1 = una vuelta)
    float brightness() const { return bright_; }  // 0..1, ya con la intensidad
    float level() const { return level_; }        // nivel del master suavizado
    float pulse() const { return pulse_; }        // golpe de graves, 0..1
    float drift() const { return phase_; }        // vuelta lenta 0..1 (fondos que se mueven)
    float band(float x) const;                    // espectro 0..1 en x = 0 (40 Hz) .. 1 (16 kHz)
    bool moving() const { return moving_; }       // la luz esta cambiando: pide 30 fotogramas por segundo
    bool off() const { return cfg.mode == RgbMode::Off || cfg.highContrast; }

private:
    float phase_ = 0, speed_ = 0, level_ = 0, bright_ = 0, sinceInput_ = 99;
    float pulse_ = 0, hit_ = 0, sinceHit_ = 9, lowSlow_ = 0;
    std::array<float, 48> bands_{};
    bool moving_ = false;
};

inline float easeOutCubic(float t) { t = std::clamp(t, 0.0f, 1.0f); const float u = 1 - t; return 1 - u * u * u; }
inline float approach(float v, float target, float dt, float tau) { return target + (v - target) * std::exp(-dt / tau); }

}  // namespace surge::fx
