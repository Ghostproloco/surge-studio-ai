// Produccion vocal inteligente (1.2): analisis de una toma sintetica con problemas conocidos y cadena propuesta.
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "dsp/effects/biquad.h"
#include "dsp/effects/fx_params.h"
#include "dsp/pitch/pitch.h"
#include "services/vocal/vocal_analysis.h"
#include "test_framework.h"

namespace {
constexpr double kPiV = 3.14159265358979323846;  // M_PI no existe en MinGW sin _USE_MATH_DEFINES
}

using namespace surge;

namespace {

constexpr int kSr = 48000;

struct Rng {
    uint32_t s = 12345;
    float next() {  // -1..1
        s = s * 1664525u + 1013904223u;
        return float(int32_t(s)) / 2147483648.0f;
    }
};

struct Spec {
    int sibilants = 6;     // "s" de 90 ms (como mucho 4: un hueco de cada 3)
    int breaths = 4;       // respiraciones de 300 ms
    int plosives = 3;      // golpes de 40 ms
    int clips = 2;         // tramos recortados
    double floorDb = -62;  // ruido de fondo
    double sibGainDb = 0;  // nivel de las eses
    double sibHz = 7000;
};

// Fuerza de cada nota (una toma real no canta todo igual): de 0 a -10 dB.
const double kLevel[6] = {1.0, 0.45, 0.8, 0.32, 1.0, 0.6};

// Frase: notas de La menor (La3 Do4 Mi4 Re4 Do4 La3 Sol3 La3), 380 ms cada una con 120 ms de hueco.
// En los huecos van eses, respiraciones y golpes de aire.
AudioBuffer makeTake(const Spec& sp, std::vector<double>* sibTimes = nullptr) {
    const int notes[] = {57, 60, 64, 62, 60, 57, 55, 57, 64, 60, 62, 57};
    const int nNotes = int(sizeof notes / sizeof notes[0]);
    const int noteLen = int(0.38 * kSr), gap = int(0.42 * kSr);
    const int64_t total = int64_t(nNotes) * (noteLen + gap) + kSr / 2;
    AudioBuffer b;
    b.allocate(1, total, kSr);
    float* x = b.channels[0].data();
    Rng rng;
    const float floorAmp = float(std::pow(10.0, sp.floorDb / 20.0) * 1.7);
    for (int64_t i = 0; i < total; ++i) x[i] = floorAmp * rng.next();
    // Vocales: armonicos 1/n con vibrato suave y envolvente.
    for (int n = 0; n < nNotes; ++n) {
        const int64_t a = int64_t(n) * (noteLen + gap) + kSr / 4;
        const double f0 = pitch::midiToHz(notes[n]);
        double ph = 0;
        for (int i = 0; i < noteLen; ++i) {
            const double env = std::min({1.0, i / 960.0, (noteLen - i) / 960.0});
            const double f = f0 * (1.0 + 0.004 * std::sin(2 * kPiV * 5.5 * i / kSr));
            ph += 2 * kPiV * f / kSr;
            double v = 0;
            for (int h = 1; h <= 24 && h * f < 0.45 * kSr; ++h) v += std::sin(h * ph) / h * (h > 6 ? 0.6 : 1.0);
            x[a + i] += float(0.18 * kLevel[n % 6] * env * v);
        }
    }
    // Huecos: eses, respiraciones y golpes alternados.
    Biquad sh1, sh2, sl1, br1, br2;
    sh1.design(BqType::HighPass, sp.sibHz * 0.8, 0.707, 0, kSr);
    sh2.design(BqType::HighPass, sp.sibHz * 0.8, 0.707, 0, kSr);
    sl1.design(BqType::LowPass, sp.sibHz * 1.25, 0.707, 0, kSr);
    br1.design(BqType::HighPass, 500, 0.707, 0, kSr);
    br2.design(BqType::LowPass, 3000, 0.707, 0, kSr);
    int sDone = 0, bDone = 0, pDone = 0;
    for (int n = 0; n < nNotes; ++n) {
        const int64_t g = int64_t(n) * (noteLen + gap) + kSr / 4 + noteLen + int64_t(0.04 * kSr);
        const int kind = n % 3;
        if (kind == 0 && sDone < sp.sibilants) {
            const int len = int(0.09 * kSr);
            const float amp = float(0.35 * std::pow(10.0, sp.sibGainDb / 20.0));
            for (int i = 0; i < len; ++i) {
                const double env = std::sin(kPiV * i / len);
                float v = sl1.tick(sh2.tick(sh1.tick(rng.next(), 0), 0), 0);
                x[g + i] += float(amp * env) * v * 3.0f;
            }
            if (sibTimes) sibTimes->push_back(double(g) / kSr);
            ++sDone;
        } else if (kind == 1 && bDone < sp.breaths) {
            const int len = int(0.30 * kSr);
            for (int i = 0; i < len; ++i) {
                const double env = std::sin(kPiV * i / len);
                x[g + i] += float(0.02 * env) * br2.tick(br1.tick(rng.next(), 0), 0) * 3.0f;
            }
            ++bDone;
        } else if (kind == 2 && pDone < sp.plosives) {
            const int len = int(0.04 * kSr);
            for (int i = 0; i < len; ++i) {
                const double env = std::exp(-double(i) / (0.012 * kSr));
                x[g + i] += float(0.5 * env * std::sin(2 * kPiV * 45.0 * i / kSr));
            }
            ++pDone;
        }
    }
    // Recortes: 2 ms a fondo de escala dentro de dos notas.
    for (int c = 0; c < sp.clips; ++c) {
        const int64_t a = int64_t(2 + 4 * c) * (noteLen + gap) + kSr / 4 + noteLen / 2;
        for (int i = 0; i < 96; ++i) x[a + i] = (i / 48) % 2 ? -1.0f : 1.0f;
    }
    return b;
}

}  // namespace

TEST(vocal_analiza_toma_sintetica) {
    Spec sp;
    std::vector<double> sibT;
    AudioBuffer b = makeTake(sp, &sibT);
    vocal::Report r = vocal::analyze(b);
    CHECK(r.ok);
    if (!r.ok) {
        std::printf("  error: %s\n", r.error.c_str());
        return;
    }
    CHECK(r.clipEvents == sp.clips);
    CHECK_NEAR(r.floorDb, sp.floorDb, 5.0);
    CHECK(r.snrDb > 30.0);
    CHECK(r.pitchOk);
    CHECK_NEAR(r.lowMidi, 55.0, 1.0);   // Sol3
    CHECK_NEAR(r.highMidi, 64.0, 1.0);  // Mi4
    CHECK(r.meanDetuneCents < 15.0);    // notas exactas (vibrato centrado)
    CHECK(r.keyOk);
    const int placed = int(sibT.size());
    CHECK(placed == 4);  // 4 huecos de ese tipo en la frase
    CHECK(r.sibilantEvents >= placed - 1 && r.sibilantEvents <= placed + 1);
    CHECK(r.sibFreqHz > 5000.0 && r.sibFreqHz < 9500.0);
    CHECK(r.breaths >= sp.breaths - 1 && r.breaths <= sp.breaths + 1);
    CHECK(r.plosives >= sp.plosives - 1 && r.plosives <= sp.plosives + 1);
    bool hasClip = false;
    for (auto& i : r.issues) hasClip = hasClip || (i.code == "clip" && i.severity == vocal::Severity::Problem);
    CHECK(hasClip);
    // Las eses encontradas estan donde se pusieron.
    int found = 0;
    for (auto& s : r.sibilantRanges)
        for (double t : sibT)
            if (std::fabs(s.start - t) < 0.05) ++found;
    CHECK(found >= placed - 1);
    CHECK(!vocal::describe(r).empty());
}

TEST(vocal_toma_limpia_sin_avisos_falsos) {
    Spec sp;
    sp.sibilants = 0;
    sp.plosives = 0;
    sp.clips = 0;
    sp.breaths = 0;
    vocal::Report r = vocal::analyze(makeTake(sp));
    CHECK(r.ok);
    CHECK(r.clipEvents == 0);
    CHECK(r.sibilantEvents == 0);
    CHECK(r.plosives == 0);
    for (auto& i : r.issues) {
        CHECK(i.code != "clip" && i.code != "sibilance" && i.code != "noise" && i.code != "plosive");
        if (i.code == "clip" || i.code == "sibilance" || i.code == "noise") std::printf("  aviso: %s\n", i.text.c_str());
    }
}

TEST(vocal_ruido_alto_se_avisa) {
    Spec sp;
    sp.floorDb = -32;
    vocal::Report r = vocal::analyze(makeTake(sp));
    CHECK(r.ok);
    CHECK(r.snrDb < 30.0);
    bool noise = false;
    for (auto& i : r.issues) noise = noise || i.code == "noise";
    CHECK(noise);
    vocal::ChainOptions o;
    vocal::ChainPlan p = vocal::planChain(r, o);
    CHECK(p.ok && !p.chain.empty() && p.chain.front().type == FxType::Gate);
}

TEST(vocal_errores_claros) {
    AudioBuffer silent;
    silent.allocate(1, kSr * 2, kSr);
    vocal::Report r = vocal::analyze(silent);
    CHECK(!r.ok && !r.error.empty());
    AudioBuffer shortB;
    shortB.allocate(1, kSr / 4, kSr);
    r = vocal::analyze(shortB);
    CHECK(!r.ok && !r.error.empty());
    CHECK(!vocal::planChain(r, vocal::ChainOptions{}).ok);
}

TEST(vocal_cadena_usa_lo_medido_y_lo_comprueba) {
    Spec sp;
    sp.sibGainDb = 4;  // eses fuertes
    sp.clips = 0;      // los recortes cuadrados a fondo de escala no son lo que se quiere medir aqui
    AudioBuffer b = makeTake(sp);
    vocal::Report r = vocal::analyze(b);
    CHECK(r.ok);
    CHECK(r.sibilanceDb > -12.0);
    vocal::ChainOptions o;
    o.style = vocal::Style::Urban;
    o.autotune = true;
    vocal::ChainPlan p = vocal::planChain(r, o);
    CHECK(p.ok);
    CHECK(int(p.chain.size()) <= kMaxInserts);
    const Effect *tune = nullptr, *eq = nullptr, *de = nullptr, *comp = nullptr;
    for (auto& e : p.chain) {
        if (e.type == FxType::Tune) tune = &e;
        if (e.type == FxType::Eq && !eq) eq = &e;
        if (e.type == FxType::DeEsser) de = &e;
        if (e.type == FxType::Compressor) comp = &e;
    }
    CHECK(tune && eq && de && comp);
    if (!(tune && eq && de && comp)) return;
    CHECK(int(tune->params[fxp::TuneKey]) == r.key);
    // El corte de graves queda por debajo de la nota mas grave.
    CHECK(eq->params[fxp::EqHpf] < pitch::midiToHz(r.lowMidi));
    CHECK(eq->params[fxp::EqHpf] >= 60.0f);
    CHECK_NEAR(de->params[fxp::DsFreq], r.sibFreqHz, 1.0);
    CHECK(de->params[fxp::DsThr] < r.sibPeakP75Db);
    CHECK(de->params[fxp::DsThr] > r.voicedHfP90Db);
    CHECK(comp->params[fxp::CompThr] < r.activeDb);
    CHECK(comp->params[fxp::CompRatio] >= 4.0f);
    // Simulacion: las eses bajan y la dinamica se reduce.
    vocal::simulate(b, r, 120.0, p);
    CHECK(p.simulated);
    std::printf("  eses %.1f -> %.1f dB, dinamica %.1f -> %.1f dB\n", r.sibilanceDb, p.sibilanceAfter, r.dynamicsDb,
                p.dynamicsAfter);
    CHECK(p.sibilanceAfter < r.sibilanceDb - 2.0);
    // La voz sale igual de fuerte (ganancia de salida medida).
    std::printf("  sonoridad %.1f -> %.1f LUFS\n", r.lufs, p.lufsAfter);
    CHECK_NEAR(p.lufsAfter, r.lufs, 1.0);
    CHECK(p.dynamicsAfter < r.dynamicsDb - 1.0);  // el compresor trabaja de verdad
    CHECK(p.truePeakAfter < r.truePeakDb + 8.0);  // sin ganancia desmedida
    std::printf("  true peak %.1f -> %.1f dBTP\n", r.truePeakDb, p.truePeakAfter);
}

TEST(vocal_estilos_por_texto) {
    vocal::Style s;
    CHECK(vocal::styleFromText("Reggaeton", s) && s == vocal::Style::Urban);
    CHECK(vocal::styleFromText("trap", s) && s == vocal::Style::Urban);
    CHECK(vocal::styleFromText("R&B", s) && s == vocal::Style::RnB);
    CHECK(vocal::styleFromText("balada", s) && s == vocal::Style::RnB);
    CHECK(vocal::styleFromText("hip hop", s) && s == vocal::Style::Rap);
    CHECK(vocal::styleFromText("podcast", s) && s == vocal::Style::Podcast);
    CHECK(vocal::styleFromText("POP", s) && s == vocal::Style::Pop);
    CHECK(!vocal::styleFromText("jazz", s));
    for (int i = 0; i < int(vocal::Style::Count); ++i) {
        vocal::Style t;
        CHECK(vocal::styleFromText(vocal::styleKey(vocal::Style(i)), t) && t == vocal::Style(i));
    }
}

TEST(vocal_solo_crudo_sin_efectos) {
    Project p;
    Track a, b;
    a.id = "a";
    b.id = "b";
    a.volumeDb = -6;
    a.pan = 0.5f;
    edit::addEffect(a.inserts, FxType::Compressor);
    p.tracks = {a, b};
    edit::addEffect(p.masterInserts, FxType::Limiter);
    Project s = vocal::rawSoloProject(p, "a");
    CHECK(s.masterInserts.empty());
    CHECK(s.tracks[0].inserts.empty() && s.tracks[0].volumeDb == 0.0f && s.tracks[0].pan == 0.0f && !s.tracks[0].mute);
    CHECK(s.tracks[1].mute);
    CHECK(p.tracks[0].inserts.size() == 1);  // el original no se toca
}

TEST(vocal_recortes_tras_bajar_el_volumen) {
    // Una toma recortada que despues pasa por la ley de panorama (-3 dB) sigue mostrando sus recortes.
    Spec sp;
    AudioBuffer b = makeTake(sp);
    for (float& v : b.channels[0]) v *= 0.7071f;
    vocal::Report r = vocal::analyze(b);
    CHECK(r.ok && r.clipEvents == sp.clips);
    // En estereo (lo que da el render de la pista) cada recorte cuenta una vez, no una por canal.
    AudioBuffer st;
    st.allocate(2, b.frames, b.sampleRate);
    st.channels[0] = b.channels[0];
    st.channels[1] = b.channels[0];
    r = vocal::analyze(st);
    CHECK(r.ok && r.clipEvents == sp.clips && int(r.clipTimes.size()) == sp.clips);
    // Sin recortes no inventa ninguno aunque la toma este alta.
    sp.clips = 0;
    AudioBuffer c = makeTake(sp);
    float pk = 0;
    for (float v : c.channels[0]) pk = std::max(pk, std::fabs(v));
    for (float& v : c.channels[0]) v *= 0.98f / pk;
    r = vocal::analyze(c);
    CHECK(r.ok && r.clipEvents == 0);
}
