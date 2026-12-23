// Produccion vocal inteligente (1.2): analisis de una toma sintetica con problemas conocidos y cadena propuesta.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>

#include "dsp/effects/biquad.h"
#include "dsp/effects/fx_params.h"
#include "dsp/pitch/pitch.h"
#include "engine/rendering/render_graph.h"
#include "services/vocal/vocal_analysis.h"
#include "services/vocal/vocal_parts.h"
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

// ---- Dobles y armonias ----

TEST(vocal_grados_de_la_escala) {
    using pitch::Scale;
    const int la = 9;  // La menor
    CHECK(vocal::scaleStepShift(57, la, Scale::Minor, 2) == 3);   // La -> Do
    CHECK(vocal::scaleStepShift(60, la, Scale::Minor, 2) == 4);   // Do -> Mi
    CHECK(vocal::scaleStepShift(64, la, Scale::Minor, 2) == 3);   // Mi -> Sol
    CHECK(vocal::scaleStepShift(62, la, Scale::Minor, 2) == 3);   // Re -> Fa
    CHECK(vocal::scaleStepShift(55, la, Scale::Minor, 2) == 4);   // Sol -> Si
    CHECK(vocal::scaleStepShift(57, la, Scale::Minor, -2) == -4); // La -> Fa
    CHECK(vocal::scaleStepShift(57, la, Scale::Minor, 4) == 7);   // La -> Mi
    CHECK(vocal::scaleStepShift(59, la, Scale::Minor, 4) == 6);   // Si -> Fa (quinta disminuida, en la escala)
    // Una nota algo desafinada se cuenta desde la nota de la escala mas cercana.
    CHECK(vocal::scaleStepShift(57.3f, la, Scale::Minor, 2) == 3);
    // Do mayor: Mi -> Sol (3), Si -> Re (3), Fa -> La (4).
    CHECK(vocal::scaleStepShift(64, 0, Scale::Major, 2) == 3);
    CHECK(vocal::scaleStepShift(71, 0, Scale::Major, 2) == 3);
    CHECK(vocal::scaleStepShift(65, 0, Scale::Major, 2) == 4);
}

namespace {
// Altura mediana de la salida en el centro de cada nota de la toma sintetica.
std::vector<float> noteCenters(const AudioBuffer& b) {
    const int nNotes = 12;
    const int noteLen = int(0.38 * kSr), gap = int(0.42 * kSr);
    pitch::Track t = pitch::analyze(b.channel(0), b.frames, b.sampleRate);
    std::vector<float> out;
    for (int n = 0; n < nNotes; ++n) {
        const int64_t a = int64_t(n) * (noteLen + gap) + kSr / 4 + noteLen / 4;
        const int64_t e = a + noteLen / 2;
        std::vector<float> v;
        for (size_t k = 0; k < t.size(); ++k) {
            const int64_t at = int64_t(k) * t.hop;
            if (at >= a && at < e && t.voiced(k)) v.push_back(t.midi[k]);
        }
        std::sort(v.begin(), v.end());
        out.push_back(v.empty() ? 0.0f : v[v.size() / 2]);
    }
    return out;
}

double rmsDb(const AudioBuffer& b) {
    double e = 0;
    for (int64_t i = 0; i < b.frames; ++i) e += double(b.channel(0)[i]) * b.channel(0)[i];
    return 10.0 * std::log10(e / double(std::max<int64_t>(1, b.frames)) + 1e-20);
}
}  // namespace

TEST(vocal_armonia_tercera_en_la_tonalidad) {
    Spec sp;
    sp.clips = 0;
    AudioBuffer b = makeTake(sp);
    vocal::PartsResult r = vocal::makeParts(b, {vocal::PartKind::ThirdUp, vocal::PartKind::ThirdDown}, {});
    CHECK(r.ok);
    if (!r.ok) {
        std::printf("  error: %s\n", r.error.c_str());
        return;
    }
    CHECK(r.key == 9 && r.scale == pitch::Scale::Minor);
    CHECK(r.parts.size() == 2);
    const int notes[] = {57, 60, 64, 62, 60, 57, 55, 57, 64, 60, 62, 57};
    for (auto& p : r.parts) {
        CHECK(p.ok && p.audio && p.audio->frames == b.frames && p.role == TrackRole::Harmonies);
        if (!p.audio) continue;
        const int steps = vocal::partSteps(p.kind);
        auto got = noteCenters(*p.audio);
        int good = 0;
        for (int n = 0; n < 12; ++n) {
            const float want = float(notes[n] + vocal::scaleStepShift(float(notes[n]), 9, pitch::Scale::Minor, steps));
            if (std::fabs(got[size_t(n)] - want) < 0.35f) ++good;
        }
        std::printf("  %s: %d/12 notas en su sitio, nivel %.1f dB (original %.1f)\n", vocal::partName(p.kind), good,
                    rmsDb(*p.audio), rmsDb(b));
        CHECK(good == 12);
        CHECK_NEAR(rmsDb(*p.audio), rmsDb(b), 1.5);
    }
}

TEST(vocal_armonias_errores_claros) {
    // Ruido sin tono: las armonias lo dicen; el doble si se puede hacer.
    AudioBuffer n;
    n.allocate(1, kSr * 3, kSr);
    Rng rng;
    for (auto& v : n.channels[0]) v = 0.05f * rng.next();
    vocal::PartsResult r = vocal::makeParts(n, {vocal::PartKind::ThirdUp}, {});
    CHECK(!r.ok && !r.error.empty());
    r = vocal::makeParts(n, {vocal::PartKind::DoubleLeft}, {});
    CHECK(r.ok && r.parts.size() == 1);
    r = vocal::makeParts(n, {}, {});
    CHECK(!r.ok && !r.error.empty());
    // Escala cromatica elegida a mano: no hay grados.
    Spec sp;
    sp.clips = 0;
    vocal::PartOptions o;
    o.keyKnown = true;
    o.scale = pitch::Scale::Chromatic;
    r = vocal::makeParts(makeTake(sp), {vocal::PartKind::FifthUp}, o);
    CHECK(!r.ok && r.error.find("cromática") != std::string::npos);
}

TEST(vocal_dobles_retardo_variable) {
    Spec sp;
    sp.clips = 0;
    AudioBuffer b = makeTake(sp);
    vocal::PartsResult r = vocal::makeParts(b, {vocal::PartKind::DoubleLeft, vocal::PartKind::DoubleRight}, {});
    CHECK(r.ok && r.parts.size() == 2);
    if (r.parts.size() != 2) return;
    CHECK(r.parts[0].pan < 0 && r.parts[1].pan > 0);
    CHECK(r.parts[0].role == TrackRole::Doubles);
    for (auto& p : r.parts) {
        CHECK(p.audio->frames == b.frames);
        CHECK_NEAR(rmsDb(*p.audio), rmsDb(b), 0.5);
    }
    // Retardo medido con ruido blanco (correlacion con un solo maximo) cada segundo durante 10 s:
    // siempre entre 12 y 22 ms, cambia con el tiempo y es distinto en cada doble.
    AudioBuffer n;
    n.allocate(1, kSr * 10, kSr);
    Rng rng;
    for (auto& v : n.channels[0]) v = 0.1f * rng.next();
    r = vocal::makeParts(n, {vocal::PartKind::DoubleLeft, vocal::PartKind::DoubleRight}, {});
    CHECK(r.ok && r.parts.size() == 2);
    if (r.parts.size() != 2) return;
    double lo[2] = {1e9, 1e9}, hi[2] = {0, 0}, diff = 0;
    for (int w = 0; w < 9; ++w) {
        const int64_t at = int64_t(w) * kSr + 1000;
        double lag[2];
        for (int k = 0; k < 2; ++k) {
            const AudioBuffer& d = *r.parts[size_t(k)].audio;
            double best = -1e30;
            int bl = 0;
            for (int L = 0; L <= int(0.03 * kSr); ++L) {
                double c = 0;
                for (int i = 0; i < kSr / 50; ++i) c += double(n.channel(0)[at + i]) * d.channel(0)[at + i + L];
                if (c > best) {
                    best = c;
                    bl = L;
                }
            }
            lag[k] = 1000.0 * bl / kSr;
            lo[k] = std::min(lo[k], lag[k]);
            hi[k] = std::max(hi[k], lag[k]);
        }
        diff = std::max(diff, std::fabs(lag[0] - lag[1]));
    }
    for (int k = 0; k < 2; ++k) {
        std::printf("  doble %d: retardo de %.1f a %.1f ms\n", k, lo[k], hi[k]);
        CHECK(lo[k] >= 11.9 && hi[k] <= 22.1);
        CHECK(hi[k] - lo[k] > 1.0);
    }
    CHECK(diff > 1.0);
}

TEST(vocal_lista_de_voces) {
    std::vector<vocal::PartKind> k;
    std::string e;
    CHECK(vocal::parsePartList("dobles tercera", k, e) && k.size() == 3);
    CHECK(vocal::parsePartList("Quinta, octava-abajo", k, e) && k.size() == 2 && k[0] == vocal::PartKind::FifthUp);
    CHECK(vocal::parsePartList("terceras", k, e) && k.size() == 2);
    CHECK(!vocal::parsePartList("septima", k, e) && e.find("septima") != std::string::npos);
    CHECK(!vocal::parsePartList("", k, e));
}

TEST(vocal_voz_mono_desde_el_render) {
    // Un clip mono al centro sale a cos(pi/4) por canal; la voz consolidada recupera el nivel original.
    AudioBuffer r;
    r.allocate(2, 100, kSr);
    float l = 0, rr = 0;
    panGainsMono(0.0f, l, rr);
    for (int i = 0; i < 100; ++i) {
        r.channels[0][size_t(i)] = 0.5f * l;
        r.channels[1][size_t(i)] = 0.5f * rr;
    }
    auto m = vocal::consolidateMono(r, true);
    CHECK(m->numChannels() == 1);
    CHECK_NEAR(m->channels[0][50], 0.5f, 1e-4);
    // Fuente estereo: media de los canales.
    m = vocal::consolidateMono(r, false);
    CHECK_NEAR(m->channels[0][50], 0.5f * l, 1e-4);
}

TEST(vocal_pista_nueva_para_cada_voz) {
    Project p;
    Track& src = edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    src.volumeDb = -2.0f;
    edit::addEffect(src.inserts, FxType::Compressor);
    const std::string srcId = src.id;
    edit::addTrack(p, "Beat", TrackRole::Instrumental);
    MediaItem m;
    m.id = "m1";
    m.name = "doble.wav";
    auto buf = std::make_shared<AudioBuffer>();
    buf->allocate(1, 4800, kSr);
    m.buffer = buf;
    auto a = edit::addVocalPart(p, srcId, srcId, m, 9600, "Voz - Doble izquierda", TrackRole::Doubles, -7.0f, -0.6f);
    CHECK(!a.trackId.empty());
    auto b = edit::addVocalPart(p, srcId, a.trackId, m, 9600, "Voz - Doble derecha", TrackRole::Doubles, -7.0f, 0.6f);
    CHECK(p.tracks.size() == 4);
    // Orden: Voz, doble izq, doble der, Beat.
    CHECK(p.tracks[1].id == a.trackId && p.tracks[2].id == b.trackId && p.tracks[3].name == "Beat");
    const Track& t = p.tracks[1];
    CHECK_NEAR(t.volumeDb, -9.0f, 1e-4);
    CHECK_NEAR(t.pan, -0.6f, 1e-4);
    CHECK(t.role == TrackRole::Doubles);
    CHECK(t.inserts.size() == 1 && t.inserts[0].type == FxType::Compressor && t.inserts[0].id != p.tracks[0].inserts[0].id);
    CHECK(t.clips.size() == 1 && t.clips[0].start == 9600 && t.clips[0].length == 4800 && t.clips[0].mediaId == "m1");
    // Fuente inexistente o de instrumento: nada.
    CHECK(edit::addVocalPart(p, "no", srcId, m, 0, "x", TrackRole::Doubles, 0, 0).trackId.empty());
}

// Una voz se reconoce por cómo suena, se llame como se llame el archivo.
TEST(vocal_se_reconoce_una_voz_por_como_suena) {
    CHECK(vocal::soundsLikeVoice(vocal::analyze(makeTake(Spec{}))));
    const auto audio = [](auto f) {
        AudioBuffer b;
        b.allocate(1, 10 * kSr, kSr);
        for (int64_t i = 0; i < b.frames; ++i) b.channels[0][size_t(i)] = float(f(double(i) / kSr));
        return b;
    };
    Rng rng;
    // Una batería: golpes de ruido. Un bajo: todo por debajo de donde está una voz. Un acorde con bajo y charles: una mezcla. Y nada.
    const AudioBuffer drums = audio([&](double t) { const double k = std::fmod(t, 0.25); return 0.5 * rng.next() * std::exp(-k * 30) + 0.6 * std::sin(2 * kPiV * 55 * k) * std::exp(-k * 12); });
    const AudioBuffer bass = audio([&](double t) { return 0.5 * std::sin(2 * kPiV * 55 * t) + 0.1 * std::sin(2 * kPiV * 110 * t); });
    const AudioBuffer mix = audio([&](double t) {
        double v = 0.45 * std::sin(2 * kPiV * 49 * t) + 0.15 * rng.next() * std::exp(-std::fmod(t, 0.125) * 40);
        for (double hz : {196.0, 233.1, 293.7, 349.2}) v += 0.05 * std::sin(2 * kPiV * hz * t);
        return v;
    });
    const AudioBuffer none = audio([](double) { return 0.0; });
    for (const AudioBuffer* b : {&drums, &bass, &mix, &none}) CHECK(!vocal::soundsLikeVoice(vocal::analyze(*b)));
}
