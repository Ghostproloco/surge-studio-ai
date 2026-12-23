// Tempo, primer tiempo y tonalidad de beats sinteticos (bateria, bajo y acordes generados aqui).
#include <cmath>
#include <random>
#include <string>
#include <vector>

#include "dsp/analysis/tempo_key.h"
#include "dsp/pitch/pitch.h"
#include "test_framework.h"

using namespace surge;

namespace {

constexpr double kPi = 3.14159265358979323846;

struct Beat {
    std::vector<float> x;
    int sr = 48000;
};

// style: dembow, house, trap, drill (platos en 3-3-2), boombap o pads (sin bateria). lead: silencio antes del compas 1.
Beat makeBeat(const std::string& style, double bpm, int key, bool minor, double lead, double seconds, int sr,
              unsigned seed, double swing = 0, double cents = 0) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> noise(0, 1);
    Beat b;
    b.sr = sr;
    b.x.assign(size_t(seconds * sr), 0.0f);
    const double beat = 60 / bpm;
    auto add = [&](double t, double dur, auto f) {
        const int64_t a = std::llround(t * sr), len = int64_t(dur * sr);
        for (int64_t i = std::max<int64_t>(0, -a); i < len && a + i < int64_t(b.x.size()); ++i)
            b.x[size_t(a + i)] += float(f(double(i) / sr));
    };
    auto kick = [&](double t) {
        add(t, 0.3, [&](double u) {
            return 0.7 * std::sin(2 * kPi * (48 * u + 3.2 * (1 - std::exp(-28 * u)))) * std::exp(-u * 11);
        });
    };
    auto snare = [&](double t) {
        add(t, 0.18,
            [&](double u) { return (0.3 * noise(rng) + 0.3 * std::sin(2 * kPi * 190 * u)) * std::exp(-u * 26); });
    };
    auto hat = [&](double t) {
        float last = 0;
        add(t, 0.05, [&](double u) {
            const float n = noise(rng), d = n - last;
            last = n;
            return 0.14 * d * std::exp(-u * 90);
        });
    };
    auto tone = [&](double t, double dur, double midi, double level, double decay, int harmonics) {
        const double f = 440 * std::pow(2, (midi + cents / 100 - 69) / 12);
        add(t, dur, [&](double u) {
            double s = 0;
            for (int h = 1; h <= harmonics; ++h) s += std::sin(2 * kPi * f * h * u) / std::pow(h, 1.4);
            return level * s * std::min(1.0, u * 120) * std::min(1.0, (dur - u) * 60) * std::exp(-u * decay);
        });
    };
    static const int kMinorRoots[4] = {0, 8, 3, 10}, kMajorRoots[4] = {0, 7, 9, 5};  // i VI III VII / I V vi IV
    const int bars = int((seconds - lead) / (4 * beat)) + 1;
    for (int n = 0; n < bars; ++n) {
        const double t0 = lead + n * 4 * beat;
        const int degree = (minor ? kMinorRoots : kMajorRoots)[n % 4], root = 48 + key + degree;
        const bool minorChord = minor ? degree == 0 : degree == 9;
        for (int k : {0, minorChord ? 3 : 4, 7})
            tone(t0, 4 * beat * 0.98, root + k + (root + k > 62 ? 0 : 12), 0.07, 0.7, 5);
        auto at = [&](int s) { return t0 + (s + (s % 2 ? swing : 0)) * beat / 4; };
        if (style == "pads") {
            for (int i = 0; i < 4; ++i) tone(t0 + i * beat, beat * 0.5, root + 24, 0.05, 6, 3);
            continue;
        }
        const std::vector<int> three{0, 3, 6, 8, 11, 14};   // 3-3-2
        for (int s : style == "drill" ? three : std::vector<int>{0, 6, 10}) tone(at(s), beat * 0.75, root - 12, 0.3, 2.5, 3);
        if (style == "dembow") {
            for (int s : {0, 4, 8, 12}) kick(at(s));
            for (int s : {3, 6, 11, 14}) snare(at(s));
        } else if (style == "house") {
            for (int s : {0, 4, 8, 12}) kick(at(s));
            for (int s : {4, 12}) snare(at(s));
        } else if (style == "trap") {
            kick(at(0));
            kick(at(n % 2 ? 7 : 10));
            snare(at(8));
        } else if (style == "drill") {
            kick(at(0));
            if (n % 2) kick(at(10));
            snare(at(8)), snare(at(n % 2 ? 11 : 14));
            for (int s : three) hat(at(s)), hat(at(s)), tone(at(s), beat * 0.4, root + 24, 0.06, 6, 4);
            continue;
        } else {
            for (int s : {0, 7, 10}) kick(at(s));
            for (int s : {4, 12}) snare(at(s));
        }
        for (int s = 0; s < 16; s += 2) hat(at(s));
    }
    float peak = 0;
    for (float v : b.x) peak = std::max(peak, std::fabs(v));
    for (float& v : b.x) v *= 0.85f / peak;
    return b;
}

analysis::TempoResult tempoOf(const Beat& b) {
    return analysis::detectTempo(b.x.data(), int64_t(b.x.size()), b.sr);
}

// Error del primer tiempo respecto al compas real mas cercano (segundos).
double downbeatError(const analysis::TempoResult& r, double lead, double bpm) {
    return std::remainder(r.firstDownbeat - lead, 240 / bpm);
}

}  // namespace

TEST(tempo_y_primer_tiempo_de_beats_con_bateria) {
    struct Case {
        const char* style;
        double bpm, swing, lead;
        int sr;
    };
    for (const Case& c :
         {Case{"dembow", 93, 0, 0.35, 48000}, Case{"dembow", 96.37, 0, 0.72, 44100}, Case{"house", 124, 0, 0, 48000},
          Case{"boombap", 86, 0.3, 0.21, 48000}, Case{"boombap", 92, 0.2, 0, 44100}}) {
        const Beat b = makeBeat(c.style, c.bpm, 9, true, c.lead, 32, c.sr, 3, c.swing);
        const auto r = tempoOf(b);
        CHECK(r.ok);
        CHECK_NEAR(r.bpm, c.bpm, 0.02);
        CHECK_NEAR(downbeatError(r, c.lead, c.bpm), 0.0, 0.02);
        CHECK(r.confidence > 0.3f);
    }
}

// Los platos en 3-3-2 se repiten cada tres semicorcheas: antes se leía a 2/3 (un drill a 142, a 93), y se daba por bueno.
TEST(tempo_de_un_drill_y_un_trap_no_sale_a_dos_tercios) {
    for (const char* style : {"drill", "trap"})
        for (double bpm : {133.0, 142.0, 151.0}) {
            const auto r = tempoOf(makeBeat(style, bpm, 10, true, 0.2, 40, 48000, 7));
            const double times = r.bpm / bpm;
            CHECK(r.ok && r.confidence > 0.35f);
            CHECK(std::fabs(times - 1) < 1e-3 || std::fabs(times - 0.5) < 1e-3);
        }
}

TEST(tempo_a_mitad_o_doble_queda_en_las_alternativas) {
    // 174 BPM se puede contar a 87: la lectura buena tiene que estar a un boton de distancia.
    const Beat b = makeBeat("house", 174, 0, true, 0, 32, 48000, 5);
    const auto r = tempoOf(b);
    CHECK(r.ok);
    double nearest = std::fabs(r.bpm - 174);
    for (double a : r.alternatives) nearest = std::min(nearest, std::fabs(a - 174));
    CHECK(nearest < 0.05);
}

TEST(tonalidad_de_beats_y_su_afinacion) {
    int exact = 0, total = 0;
    for (int key : {0, 3, 7, 9}) {
        for (bool minor : {false, true}) {
            const double cents = key == 3 ? 18 : key == 7 ? -12 : 0;
            const Beat b = makeBeat("dembow", 93, key, minor, 0.35, 24, 48000, unsigned(10 + key), 0, cents);
            const auto tempo = tempoOf(b);
            const auto k = analysis::detectMixKey(b.x.data(), int64_t(b.x.size()), b.sr, &tempo);
            CHECK(k.ok);
            CHECK_NEAR(k.tuningCents, cents, 4.0);
            const bool same = k.key == key && k.minor == minor;
            const bool relative = k.minor != minor && k.key == (minor ? (key + 3) % 12 : (key + 9) % 12);
            CHECK(same || relative);
            exact += same;
            ++total;
        }
    }
    CHECK(exact >= total - 1);
}

TEST(tempo_y_tonalidad_no_inventan) {
    const int sr = 48000;
    std::vector<float> silence(size_t(sr) * 20, 0.0f);
    CHECK(!analysis::detectTempo(silence.data(), int64_t(silence.size()), sr).ok);
    CHECK(!analysis::detectMixKey(silence.data(), int64_t(silence.size()), sr).ok);
    const Beat b = makeBeat("house", 120, 0, true, 0, 5, sr, 1);
    CHECK(!analysis::detectTempo(b.x.data(), int64_t(b.x.size()), sr).ok);  // menos de 6 s: no se dice nada
    CHECK(!analysis::detectTempo(nullptr, 0, sr).ok);
}

TEST(tempo_se_puede_cancelar) {
    const Beat b = makeBeat("house", 120, 0, true, 0, 30, 48000, 1);
    int calls = 0;
    const auto r = analysis::detectTempo(b.x.data(), int64_t(b.x.size()), b.sr, [&](float) { return ++calls < 2; });
    CHECK(!r.ok);
    CHECK(calls == 2);
}

TEST(nombres_de_tonalidad_como_los_de_la_barra) {
    for (int k = 0; k < 12; ++k)
        for (bool minor : {false, true}) {
            int key = -1;
            pitch::Scale scale = pitch::Scale::Chromatic;
            CHECK(pitch::parseKey(analysis::projectKeyName(k, minor), key, scale));
            CHECK(key == k);
            CHECK(scale == (minor ? pitch::Scale::Minor : pitch::Scale::Major));
        }
    CHECK(analysis::projectKeyName(8, true) == "G#m" && analysis::projectKeyName(8, false) == "Ab");
}
