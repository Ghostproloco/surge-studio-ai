// Pruebas de SURGE TUNE (v0.7): deteccion de tono, notas, escalas, tonalidad y PSOLA,
// con senales sinteticas.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cmath>
#include <vector>

#include "dsp/pitch/pitch.h"
#include "dsp/effects/fx_processor.h"
#include "dsp/pitch/psola.h"
#include "engine/rendering/renderer.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge::pitch;

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

// "Voz" sintetica: armonicos con amplitud 1/k^1.2 hasta 5 kHz, altura por tramos
// (midi <= 0 = silencio) y vibrato opcional.
struct Seg {
    double secs, midi;
};
std::vector<float> voice(const std::vector<Seg>& segs, double vibCents = 0.0, double vibHz = 5.5, float amp = 0.3f,
                         int sr = kSr) {
    std::vector<float> out;
    double phase = 0.0, t = 0.0;
    for (const Seg& s : segs) {
        const int64_t n = int64_t(s.secs * sr);
        for (int64_t i = 0; i < n; ++i, t += 1.0 / sr) {
            if (s.midi <= 0) {
                out.push_back(0.0f);
                continue;
            }
            const double m = s.midi + vibCents / 100.0 * std::sin(2 * kPi * vibHz * t);
            const double f = midiToHz(m);
            phase += 2 * kPi * f / sr;
            if (phase > 2 * kPi * 1000) phase -= 2 * kPi * 1000;
            double v = 0.0;
            for (int k = 1; k * f < 5000.0; ++k) v += std::sin(k * phase) / std::pow(k, 1.2);
            out.push_back(float(v) * amp * 0.5f);
        }
    }
    return out;
}

std::vector<float> sineSig(double hz, double secs, float amp = 0.5f) {
    std::vector<float> v(size_t(secs * kSr));
    for (size_t i = 0; i < v.size(); ++i) v[i] = amp * float(std::sin(2 * kPi * hz * double(i) / kSr));
    return v;
}

double cents(double a, double b) { return 1200.0 * std::log2(a / b); }

double rms(const std::vector<float>& v, size_t a, size_t b) {
    double s = 0;
    for (size_t i = a; i < b; ++i) s += double(v[i]) * v[i];
    return std::sqrt(s / double(std::max<size_t>(1, b - a)));
}

// Altura mediana detectada en un tramo.
double medianHz(const std::vector<float>& v, size_t from, size_t to) {
    Detector d(kSr);
    std::vector<double> hz;
    for (size_t s = from; s + size_t(d.windowSize()) < to; s += 480) {
        auto r = d.detect(v.data() + s);
        if (r.voiced) hz.push_back(r.hz);
    }
    if (hz.empty()) return 0.0;
    std::sort(hz.begin(), hz.end());
    return hz[hz.size() / 2];
}

std::vector<float> shifted(const std::vector<float>& in, float semis, Track* trackOut = nullptr) {
    Track t = analyze(in.data(), int64_t(in.size()), kSr);
    std::vector<float> sh(t.size(), 0.0f);
    for (size_t k = 0; k < t.size(); ++k) sh[k] = t.voiced(k) ? semis : 0.0f;
    std::vector<float> out(in.size(), 0.0f);
    const float* ip[1] = {in.data()};
    float* op[1] = {out.data()};
    CHECK(renderShift(ip, 1, int64_t(in.size()), kSr, t, sh, op));
    if (trackOut) *trackOut = t;
    return out;
}

}  // namespace

TEST(tono_detecta_senos_y_voces) {
    Detector d(kSr);
    for (double hz : {70.0, 82.4, 110.0, 196.0, 261.6, 440.0, 659.3, 932.3}) {
        auto s = sineSig(hz, 0.2);
        auto r = d.detect(s.data() + 1000);
        CHECK(r.voiced);
        CHECK_NEAR(cents(r.hz, hz), 0.0, 2.0);
        auto v = voice({{0.2, hzToMidi(hz)}});
        auto rv = d.detect(v.data() + 1000);
        CHECK(rv.voiced);
        CHECK_NEAR(cents(rv.hz, hz), 0.0, 3.0);
    }
    // Otras frecuencias de muestreo.
    for (int sr : {44100, 96000}) {
        Detector d2(sr);
        std::vector<float> s(size_t(sr / 5));
        for (size_t i = 0; i < s.size(); ++i) s[i] = 0.4f * float(std::sin(2 * kPi * 147.0 * double(i) / sr));
        auto r = d2.detect(s.data() + 100);
        CHECK(r.voiced);
        CHECK_NEAR(cents(r.hz, 147.0), 0.0, 2.0);
    }
}

TEST(tono_silencio_y_ruido_sin_tono) {
    Detector d(kSr);
    std::vector<float> z(size_t(d.windowSize()), 0.0f);
    CHECK(!d.detect(z.data()).voiced);
    uint32_t seed = 12345;
    std::vector<float> noise(size_t(d.windowSize()));
    for (auto& x : noise) {
        seed = seed * 1664525u + 1013904223u;
        x = (float(seed >> 8) / 16777216.0f - 0.5f) * 0.6f;
    }
    CHECK(!d.detect(noise.data()).voiced);
    // Muy bajo (por debajo de la puerta): sin tono.
    auto quiet = sineSig(220.0, 0.1, 0.001f);
    CHECK(!d.detect(quiet.data()).voiced);
}

TEST(tono_pista_y_notas) {
    // La3, Do4, Re4 (+35 cents), Mi4 con silencios entre medias.
    auto v = voice({{0.15, 0}, {0.4, 57}, {0.1, 0}, {0.4, 60}, {0.1, 0}, {0.4, 62.35}, {0.1, 0}, {0.4, 64}, {0.15, 0}});
    Track t = analyze(v.data(), int64_t(v.size()), kSr);
    CHECK(t.hop == 240);
    CHECK(t.size() == (v.size() + 239) / 240);
    auto notes = segmentNotes(t);
    CHECK(notes.size() == 4);
    const double expect[4] = {57, 60, 62.35, 64};
    const double starts[4] = {0.15, 0.65, 1.15, 1.65};
    for (size_t i = 0; i < std::min<size_t>(4, notes.size()); ++i) {
        CHECK_NEAR(notes[i].center, expect[i], 0.05);
        CHECK_NEAR(t.timeOf(size_t(notes[i].first)), starts[i], 0.03);
        CHECK_NEAR(double(notes[i].frames()) * t.hop / kSr, 0.4, 0.05);
        CHECK(notes[i].target == notes[i].center);
    }
    // Una nota con vibrato de +-50 cents sigue siendo una sola nota.
    auto vib = voice({{0.1, 0}, {1.0, 62}, {0.1, 0}}, 50.0);
    Track tv = analyze(vib.data(), int64_t(vib.size()), kSr);
    auto nv = segmentNotes(tv);
    CHECK(nv.size() == 1);
    if (!nv.empty()) CHECK_NEAR(nv[0].center, 62.0, 0.15);
}

TEST(tono_salto_de_octava_corregido) {
    Track t;
    t.midi = {0, 60, 60.1f, 60, 72.05f, 60, 59.9f, 60, 60.1f, 60, 0};
    t.clarity.assign(t.midi.size(), 0.9f);
    t.rms.assign(t.midi.size(), 0.1f);
    cleanTrack(t);
    CHECK_NEAR(t.midi[4], 60.05, 0.2);
    CHECK(t.midi[0] == 0.0f);
}

TEST(tono_escalas_y_nombres) {
    CHECK(scaleMask(Scale::Major, 0) == 0b101010110101);
    CHECK(scaleMask(Scale::Minor, 9) == scaleMask(Scale::Major, 0));  // La menor = Do mayor
    CHECK(scaleMask(Scale::Chromatic, 3) == 0x0FFF);
    CHECK(nearestInScale(61.0f, 0, Scale::Major) == 60.0f || nearestInScale(61.0f, 0, Scale::Major) == 62.0f);
    CHECK(nearestInScale(61.4f, 0, Scale::Major) == 62.0f);
    CHECK(nearestInScale(60.6f, 0, Scale::Major) == 60.0f);
    CHECK(nearestInScale(66.2f, 0, Scale::Major) == 65.0f || nearestInScale(66.2f, 0, Scale::Major) == 67.0f);
    CHECK(nearestInScale(63.3f, 9, Scale::MinorPentatonic) == 64.0f);  // La pent. menor: La Do Re Mi Sol
    CHECK(nearestInScale(61.7f, 0, Scale::Chromatic) == 62.0f);
    CHECK(noteName(69.0f) == "La4");
    CHECK(noteName(60.0f) == "Do4");
    CHECK(noteName(61.0f) == "Do#4");
    CHECK(keyName(9, Scale::Minor) == "La menor");
    CHECK(keyName(1, Scale::Major) == "Do# mayor");
    int k;
    Scale s;
    CHECK(parseKey("La menor", k, s) && k == 9 && s == Scale::Minor);
    CHECK(parseKey("Am", k, s) && k == 9 && s == Scale::Minor);
    CHECK(parseKey("F#", k, s) && k == 6 && s == Scale::Major);
    CHECK(parseKey("sib mayor", k, s) && k == 10 && s == Scale::Major);
    CHECK(parseKey("Do# menor", k, s) && k == 1 && s == Scale::Minor);
    CHECK(parseKey("C#m", k, s) && k == 1 && s == Scale::Minor);
    CHECK(parseKey("Bb minor", k, s) && k == 10 && s == Scale::Minor);
    CHECK(parseKey("Sol", k, s) && k == 7 && s == Scale::Major);
    CHECK(parseKey("B", k, s) && k == 11);
    CHECK(!parseKey("xyz", k, s));
    CHECK(!parseKey("", k, s));
}

TEST(tono_detecta_tonalidad) {
    // Melodia en La menor que reposa en La.
    std::vector<Seg> segs;
    const double mel[] = {57, 60, 64, 62, 60, 59, 57, 64, 65, 64, 62, 60, 59, 57, 57, 52, 57};
    const double dur[] = {0.6, 0.3, 0.3, 0.3, 0.3, 0.3, 0.6, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.6, 0.3, 0.3, 0.8};
    for (size_t i = 0; i < std::size(mel); ++i) {
        segs.push_back({dur[i], mel[i]});
        segs.push_back({0.05, 0});
    }
    auto v = voice(segs);
    Track t = analyze(v.data(), int64_t(v.size()), kSr);
    auto notes = segmentNotes(t);
    auto g = detectKey(t, notes);
    CHECK(g.ok);
    CHECK(g.key == 9 && g.scale == Scale::Minor);
    // Sin notas suficientes no adivina.
    CHECK(!detectKey(t, {}).ok);
}

// La mayor y Mi mayor solo se distinguen en una nota: el Re natural dice cuál es, aunque lo que más se cante sea el Mi.
TEST(tono_no_confunde_dos_tonalidades_vecinas) {
    const auto guess = [](std::initializer_list<std::pair<int, int>> sung) {
        std::vector<Note> notes;
        int at = 0;
        for (const auto& [midi, frames] : sung) {
            Note n;
            n.first = at, n.last = at + frames - 1, n.center = n.target = float(midi);
            notes.push_back(n), at += frames;
        }
        return detectKey(Track{}, notes);
    };
    const KeyGuess la = guess({{64, 300}, {59, 150}, {56, 130}, {57, 170}, {61, 130}, {66, 60}, {62, 115}});
    CHECK(la.ok && la.key == 9 && la.scale == Scale::Major);
    const KeyGuess mi = guess({{64, 300}, {59, 150}, {56, 130}, {57, 100}, {61, 100}, {66, 90}, {63, 115}});
    CHECK(mi.ok && mi.key == 4 && mi.scale == Scale::Major);
}

TEST(tono_curva_de_correccion) {
    Track t;
    t.hop = 240;
    const int n = 200;
    t.midi.assign(n, 0.0f);
    for (int k = 20; k < 100; ++k) t.midi[size_t(k)] = 60.3f + 0.2f * float(std::sin(k * 0.3));
    for (int k = 110; k < 180; ++k) t.midi[size_t(k)] = 63.6f;
    std::vector<Note> notes = {{20, 99, 60.3f, 60.0f}, {110, 179, 63.6f, 64.0f}};
    Correction c;
    c.transitionMs = 0.0f;
    auto sh = correctionCurve(t, notes, c);
    CHECK_NEAR(sh[50], -0.3, 1e-4);
    CHECK_NEAR(sh[150], 0.4, 1e-4);
    CHECK(sh[5] == 0.0f && sh[105] == 0.0f);  // sin tono: sin cambio
    c.amount = 0.5f;
    sh = correctionCurve(t, notes, c);
    CHECK_NEAR(sh[50], -0.15, 1e-4);
    // Aplanar del todo: la salida (midi + shift) queda fija en el objetivo pese al vibrato.
    c.amount = 1.0f;
    c.flatten = 1.0f;
    sh = correctionCurve(t, notes, c);
    for (int k = 25; k < 95; ++k) CHECK_NEAR(t.midi[size_t(k)] + sh[size_t(k)], 60.0, 1e-4);
    // Con transicion: el cambio entre notas es gradual y sin saltos grandes.
    c.flatten = 0.0f;
    c.transitionMs = 40.0f;
    sh = correctionCurve(t, notes, c);
    CHECK_NEAR(sh[60], -0.3, 0.01);
    CHECK(sh[110] > -0.3f && sh[110] < 0.4f);
    // Cantidad 0: nada cambia.
    c.amount = 0.0f;
    sh = correctionCurve(t, notes, c);
    for (float s : sh) CHECK_NEAR(s, 0.0, 1e-6);
    // Ajustar a la escala: Do mayor lleva 60.3 -> 60 y 63.6 -> 64.
    snapNotes(notes, 0, Scale::Major);
    CHECK(notes[0].target == 60.0f && notes[1].target == 64.0f);
}

TEST(psola_latencia_fija) {
    CHECK(PsolaShifter::latencyFor(48000) == 2 * maxPeriodFor(48000) + hopFor(48000) + 32);
    PsolaShifter p(44100, 2);
    CHECK(p.latency() == PsolaShifter::latencyFor(44100));
    CHECK(p.latency() < int(0.04 * 48000));  // < 40 ms
}

TEST(psola_sin_tono_es_exacto) {
    // Ruido (sin tono): la salida es la entrada.
    uint32_t seed = 777;
    std::vector<float> in(48000);
    for (auto& x : in) {
        seed = seed * 1664525u + 1013904223u;
        x = (float(seed >> 8) / 16777216.0f - 0.5f) * 0.5f;
    }
    auto out = shifted(in, 5.0f);
    double maxErr = 0;
    for (size_t i = 0; i < in.size(); ++i) maxErr = std::max(maxErr, double(std::fabs(out[i] - in[i])));
    CHECK(maxErr < 1e-5);
}

TEST(psola_sin_cambio_es_transparente) {
    auto in = voice({{0.1, 0}, {0.8, 57}, {0.1, 0}, {0.8, 64.5}, {0.1, 0}}, 30.0);
    auto out = shifted(in, 0.0f);
    double err = 0, sig = 0;
    for (size_t i = 0; i < in.size(); ++i) {
        err += double(out[i] - in[i]) * (out[i] - in[i]);
        sig += double(in[i]) * in[i];
    }
    const double snr = 10 * std::log10(sig / std::max(err, 1e-20));
    std::printf("  [info] PSOLA sin cambio: SNR %.1f dB\n", snr);
    CHECK(snr > 30.0);
}

TEST(psola_cambia_el_tono_y_conserva_duracion) {
    auto in = voice({{0.1, 0}, {1.2, 57}, {0.1, 0}});  // La3, 220 Hz
    for (float semis : {3.0f, -5.0f, 7.0f, -1.0f, 0.5f}) {
        auto out = shifted(in, semis);
        CHECK(out.size() == in.size());
        const double hz = medianHz(out, size_t(0.3 * kSr), size_t(1.1 * kSr));
        const double want = 220.0 * std::pow(2.0, semis / 12.0);
        std::printf("  [info] PSOLA %+.1f st: %.2f Hz (esperado %.2f, %+.1f cents)\n", semis, hz, want,
                    cents(hz, want));
        CHECK_NEAR(cents(hz, want), 0.0, 5.0);
        const double rIn = rms(in, size_t(0.3 * kSr), size_t(1.1 * kSr));
        const double rOut = rms(out, size_t(0.3 * kSr), size_t(1.1 * kSr));
        std::printf("  [info] nivel %+.2f dB\n", 20 * std::log10(rOut / rIn));
        CHECK_NEAR(20 * std::log10(rOut / rIn), 0.0, 2.0);
        // Antes y despues de la nota: silencio.
        CHECK(rms(out, 0, size_t(0.08 * kSr)) < 1e-4);
        CHECK(rms(out, size_t(1.33 * kSr), in.size()) < 1e-3);
        // La nota empieza donde empezaba (sin desplazamiento en el tiempo).
        size_t onIn = 0, onOut = 0;
        while (onIn < in.size() && std::fabs(in[onIn]) < 0.01f) ++onIn;
        while (onOut < out.size() && std::fabs(out[onOut]) < 0.01f) ++onOut;
        CHECK(std::llabs((long long)onIn - (long long)onOut) < 400);
    }
}

TEST(tono_notas_ligadas_y_rapidez) {
    // Legato: sin silencios entre notas.
    auto v = voice({{0.1, 0}, {0.35, 55}, {0.35, 57}, {0.35, 59}, {0.35, 60}, {0.35, 58.7}, {0.1, 0}});
    Track t = analyze(v.data(), int64_t(v.size()), kSr);
    auto notes = segmentNotes(t);
    CHECK(notes.size() == 5);
    const double expect[5] = {55, 57, 59, 60, 58.7};
    for (size_t i = 0; i < std::min<size_t>(5, notes.size()); ++i) {
        CHECK_NEAR(notes[i].center, expect[i], 0.08);
        CHECK_NEAR(t.timeOf(size_t(notes[i].first)), 0.1 + 0.35 * double(i), 0.03);
    }
    // 20 s de audio: tiempo de analisis.
    auto longV = voice({{20.0, 57}}, 30.0);
    const auto t0 = surgetest::CpuClock::now();
    Track tl = analyze(longV.data(), int64_t(longV.size()), kSr);
    const double secs = std::chrono::duration<double>(surgetest::CpuClock::now() - t0).count();
    std::printf("  [info] analisis de 20 s de voz: %.2f s\n", secs);
    CHECK(tl.size() == 4000);
    CHECK(secs < 10.0);
    // PSOLA de 20 s con +2 semitonos.
    std::vector<float> sh(tl.size(), 2.0f), out(longV.size());
    const float* ip[1] = {longV.data()};
    float* op[1] = {out.data()};
    const auto t1 = surgetest::CpuClock::now();
    CHECK(renderShift(ip, 1, int64_t(longV.size()), kSr, tl, sh, op));
    const double secs2 = std::chrono::duration<double>(surgetest::CpuClock::now() - t1).count();
    std::printf("  [info] PSOLA de 20 s: %.2f s\n", secs2);
    CHECK(secs2 < 10.0);
}

// ---------------------------------------------------------------------------
// Efecto de afinacion automatica y compensacion de latencia
// ---------------------------------------------------------------------------

namespace {

using surge::FxType;
namespace fxp = surge::fxp;

// Pasa una voz mono por el efecto (bloques de 'block') y devuelve el canal izquierdo.
std::vector<float> tuneFx(const std::vector<float>& in, const surge::FxParams& p, int block = 512,
                          surge::FxProcessor** keep = nullptr) {
    static std::unique_ptr<surge::FxProcessor> proc;
    proc = surge::createFxProcessor(FxType::Tune, kSr);
    proc->reset();
    std::vector<float> L = in, R = in;
    for (size_t d = 0; d < L.size(); d += size_t(block)) {
        const int n = int(std::min<size_t>(size_t(block), L.size() - d));
        proc->process(L.data() + d, R.data() + d, n, p, surge::FxContext{});
    }
    if (keep) *keep = proc.get();
    return L;
}

// Desviacion tipica (cents) de la altura detectada respecto a 'midi' en un tramo.
double centsSpread(const std::vector<float>& v, size_t from, size_t to, double midi, double* meanOut = nullptr) {
    Detector d(kSr);
    std::vector<double> c;
    for (size_t s = from; s + size_t(d.windowSize()) < to; s += 240) {
        auto r = d.detect(v.data() + s);
        if (r.voiced) c.push_back(100.0 * (hzToMidi(r.hz) - midi));
    }
    double m = 0;
    for (double x : c) m += x;
    m /= double(std::max<size_t>(1, c.size()));
    double var = 0;
    for (double x : c) var += (x - m) * (x - m);
    if (meanOut) *meanOut = m;
    return std::sqrt(var / double(std::max<size_t>(1, c.size())));
}

}  // namespace

TEST(afinacion_lleva_la_voz_a_la_escala) {
    surge::FxParams p = surge::fxDefaults(FxType::Tune);
    CHECK(surge::fxInfo(FxType::Tune).numParams == 5);
    p[fxp::TuneKey] = 0;  // Do mayor
    p[fxp::TuneScale] = 1;
    p[fxp::TuneSpeed] = 0;
    // Do#4 + 40 cents (61.4) -> Re4 (62); La3 - 30 cents (56.7) -> La3 (57).
    for (auto [in, want] : {std::pair{61.4, 62.0}, std::pair{56.7, 57.0}, std::pair{64.2, 64.0}}) {
        auto v = voice({{0.1, 0}, {1.0, in}, {0.1, 0}});
        surge::FxProcessor* proc = nullptr;
        auto out = tuneFx(v, p, 512, &proc);
        double mean = 0;
        centsSpread(out, size_t(0.4 * kSr), size_t(1.0 * kSr), want, &mean);
        std::printf("  [info] afinacion %.1f -> %.1f: %+.1f cents\n", in, want, mean);
        CHECK_NEAR(mean, 0.0, 6.0);
        float det = 0, tgt = 0;
        CHECK(surge::tuneMonitor(proc, det, tgt));
        CHECK(tgt == float(want) || det == 0.0f);
    }
    // Cromatica: a la nota mas cercana.
    p[fxp::TuneScale] = 0;
    auto v = voice({{0.1, 0}, {1.0, 61.4}, {0.1, 0}});
    double mean = 0;
    centsSpread(tuneFx(v, p), size_t(0.4 * kSr), size_t(1.0 * kSr), 61.0, &mean);
    CHECK_NEAR(mean, 0.0, 6.0);
    float a = 0, b = 0;
    CHECK(!surge::tuneMonitor(surge::createFxProcessor(FxType::Eq, kSr).get(), a, b));
}

TEST(afinacion_velocidad_rapida_aplana_y_lenta_conserva_vibrato) {
    surge::FxParams p = surge::fxDefaults(FxType::Tune);
    p[fxp::TuneKey] = 9;
    p[fxp::TuneScale] = 2;  // La menor
    auto v = voice({{0.1, 0}, {1.5, 57}, {0.1, 0}}, 40.0, 5.0);  // vibrato +-40 cents
    const double inSpread = centsSpread(v, size_t(0.4 * kSr), size_t(1.5 * kSr), 57.0);
    p[fxp::TuneSpeed] = 0;
    const double hard = centsSpread(tuneFx(v, p), size_t(0.4 * kSr), size_t(1.5 * kSr), 57.0);
    p[fxp::TuneSpeed] = 400;
    const double slow = centsSpread(tuneFx(v, p), size_t(0.4 * kSr), size_t(1.5 * kSr), 57.0);
    std::printf("  [info] vibrato: entrada %.1f cents, rapida %.1f, lenta %.1f\n", inSpread, hard, slow);
    CHECK(inSpread > 20.0);
    CHECK(hard < 8.0);
    CHECK(slow > 0.6 * inSpread);
    // Cantidad 0: no cambia nada (salida = entrada retrasada).
    p[fxp::TuneAmount] = 0;
    surge::FxProcessor* proc = nullptr;
    auto same = tuneFx(v, p, 512, &proc);
    const int L = proc->latency();
    CHECK(L == surge::fxLatency(FxType::Tune, kSr));
    double maxErr = 0;
    for (size_t i = size_t(L); i < v.size(); ++i) maxErr = std::max(maxErr, double(std::fabs(same[i] - v[i - size_t(L)])));
    CHECK(maxErr < 1e-4);
    // Mezcla 0: la entrada retrasada exacta.
    p[fxp::TuneAmount] = 100;
    p[fxp::TuneMix] = 0;
    auto dry = tuneFx(v, p, 300);
    maxErr = 0;
    for (size_t i = size_t(L); i < v.size(); ++i) maxErr = std::max(maxErr, double(std::fabs(dry[i] - v[i - size_t(L)])));
    CHECK(maxErr < 1e-6);
}

TEST(afinacion_compensada_en_la_mezcla) {
    // Un clip que empieza en 0 con el efecto: la mezcla queda alineada con la de sin efecto
    // (lectura por delante + cebado), tanto activo con cantidad 0 como puenteado.
    using namespace surge;
    auto v = voice({{1.2, 57}, {0.1, 0}}, 20.0);
    auto buf = std::make_shared<AudioBuffer>();
    buf->allocate(1, int64_t(v.size()), kSr);
    std::copy(v.begin(), v.end(), buf->channels[0].begin());
    Project pr;
    pr.sampleRate = kSr;
    MediaPool pool;
    TrackSlots slots;
    auto m = surgetest::mediaFrom(buf, "voz.wav");
    pool.add(m);
    surge::Track& t = edit::addTrack(pr, "Voz", TrackRole::LeadVocal);
    const std::string tid = t.id;
    edit::addClip(pr, tid, *m, 0);
    auto renderAll = [&](int block) {
        auto g = buildRenderGraph(pr, pool, slots, nullptr);
        Renderer ren;
        ren.setSampleRate(kSr);
        ren.reset();
        std::vector<float> L(v.size()), R(v.size());
        for (size_t d = 0; d < v.size(); d += size_t(block)) {
            const int n = int(std::min<size_t>(size_t(block), v.size() - d));
            ren.render(*g, int64_t(d), n, L.data() + d, R.data() + d, nullptr);
        }
        return L;
    };
    const auto ref = renderAll(1024);
    surge::Track* tp = pr.findTrack(tid);
    edit::addEffect(tp->inserts, FxType::Tune);
    tp->inserts.back().params[fxp::TuneAmount] = 0;
    auto g = buildRenderGraph(pr, pool, slots, nullptr);
    CHECK(g->tracks[0].readAhead == fxLatency(FxType::Tune, kSr));
    for (int block : {1024, 333}) {
        const auto out = renderAll(block);
        double maxErr = 0;
        for (size_t i = 0; i < v.size(); ++i) maxErr = std::max(maxErr, double(std::fabs(out[i] - ref[i])));
        std::printf("  [info] compensacion (bloque %d): error maximo %.2e\n", block, maxErr);
        CHECK(maxErr < 1e-4);
    }
    tp->inserts.back().params[fxp::TuneAmount] = 100;
    tp->inserts.back().enabled = false;
    const auto byp = renderAll(512);
    double maxErr = 0;
    for (size_t i = 0; i < v.size(); ++i) maxErr = std::max(maxErr, double(std::fabs(byp[i] - ref[i])));
    std::printf("  [info] puenteado: error maximo %.2e\n", maxErr);
    CHECK(maxErr < 1e-6);
    // En el master tambien se compensa (todas las pistas leen por delante).
    tp->inserts.clear();
    edit::addEffect(pr.masterInserts, FxType::Tune);
    pr.masterInserts.back().params[fxp::TuneMix] = 0;
    g = buildRenderGraph(pr, pool, slots, nullptr);
    CHECK(g->tracks[0].readAhead == fxLatency(FxType::Tune, kSr));
    const auto mst = renderAll(512);
    maxErr = 0;
    for (size_t i = size_t(fxLatency(FxType::Tune, kSr)); i < v.size(); ++i)
        maxErr = std::max(maxErr, double(std::fabs(mst[i] - ref[i])));
    CHECK(maxErr < 1e-6);
}

TEST(afinacion_coste_en_tiempo_real) {
    auto v = voice({{10.0, 57}}, 30.0);
    surge::FxParams p = surge::fxDefaults(FxType::Tune);
    const auto t0 = surgetest::CpuClock::now();
    auto out = tuneFx(v, p, 256);
    const double secs = std::chrono::duration<double>(surgetest::CpuClock::now() - t0).count();
    std::printf("  [info] afinacion automatica: 10 s de audio en %.3f s (%.1f %% de un nucleo)\n", secs, secs * 10.0);
    CHECK(out.size() == v.size());
    CHECK(secs < 2.0);
}
