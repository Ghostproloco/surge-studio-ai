// Mastering (fase 10): limitador true peak y mastering automatico.
#include <cmath>
#include <random>

#include "dsp/analysis/loudness.h"
#include "dsp/effects/fx_processor.h"
#include "engine/rendering/render_graph.h"
#include "services/export/exporter.h"
#include "services/mastering/mastering.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surgetest;

namespace {

constexpr double kPi = 3.14159265358979323846;

// "Cancion" sintetica: bombo (seno que cae), caja (ruido corto), bajo, acordes y una melodia.
// 'bright' cambia el reparto entre graves y agudos para las pruebas de equilibrio tonal.
std::shared_ptr<AudioBuffer> fakeSong(double seconds, float level, double bright = 0.0, uint32_t seed = 7) {
    const int sr = 48000;
    auto b = std::make_shared<AudioBuffer>();
    b->allocate(2, int64_t(seconds * sr), sr);
    std::mt19937 rng(seed);
    std::normal_distribution<float> nd(0.0f, 1.0f);
    const double beat = 0.5;  // 120 BPM
    float hp = 0, lpN = 0;
    const double chord[3] = {220.0, 277.18, 329.63};
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / sr;
        const double tb = std::fmod(t, beat);
        const int beatNo = int(t / beat);
        double kick = std::exp(-tb * 18.0) * std::sin(2 * kPi * (50.0 + 80.0 * std::exp(-tb * 30.0)) * tb);
        float n = nd(rng);
        hp = 0.7f * hp + 0.3f * n;
        const float hiN = n - hp;  // ruido brillante
        lpN = 0.98f * lpN + 0.02f * n;
        double snare = (beatNo % 2 == 1) ? std::exp(-tb * 25.0) * (0.6 * hiN + 0.4 * n) : 0.0;
        double hat = std::exp(-std::fmod(t, beat / 2) * 60.0) * hiN * (0.25 + 0.5 * bright);
        double bass = 0.5 * std::sin(2 * kPi * 55.0 * t) * (1.0 + 0.5 * bright < 0 ? 1.0 : 1.0);
        double pad = 0;
        for (double f : chord) pad += 0.12 * std::sin(2 * kPi * f * t) + 0.04 * std::sin(2 * kPi * 2 * f * t);
        double lead = 0.2 * std::sin(2 * kPi * (440.0 + 110.0 * (beatNo % 4)) * t) * (0.5 + 0.5 * std::sin(2 * kPi * 0.25 * t));
        double low = (1.0 - 0.6 * bright) * (0.9 * kick + 0.6 * bass + 0.3 * lpN * 4.0);
        double high = (1.0 + 1.5 * bright) * (0.5 * snare + hat);
        double v = low + high + pad + lead;
        b->channels[0][size_t(i)] = float(level * v);
        b->channels[1][size_t(i)] = float(level * (v * 0.9 + 0.1 * lead));
    }
    return b;
}

std::shared_ptr<AudioBuffer> runFx(FxType t, const FxParams& p, const AudioBuffer& in, int block) {
    auto proc = createFxProcessor(t, in.sampleRate);
    proc->reset();
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(2, in.frames, in.sampleRate);
    out->channels[0] = in.channels[0];
    out->channels[1] = in.channels[in.numChannels() > 1 ? 1 : 0];
    FxContext ctx;
    for (int64_t pos = 0; pos < in.frames; pos += block) {
        int n = int(std::min<int64_t>(block, in.frames - pos));
        proc->process(out->channels[0].data() + pos, out->channels[1].data() + pos, n, p, ctx);
    }
    return out;
}

}  // namespace

TEST(tp_limiter_respeta_el_techo_true_peak) {
    // Seno a fs/4 con fase de 45 grados: las muestras valen 0,707 pero el pico real es 1.
    const int sr = 48000;
    auto x = std::make_shared<AudioBuffer>();
    // Con fundidos de 20 ms y silencio al final: un corte brusco en el borde del archivo daria
    // un pico falso al medidor (el interpolador ve el corte), que no es lo que se mide aqui.
    x->allocate(2, sr * 2 + sr / 10, sr);
    for (int64_t i = 0; i < sr * 2; ++i) {
        const double fade = std::min({1.0, double(i) / (0.02 * sr), double(sr * 2 - i) / (0.02 * sr)});
        float v = float(fade) * 0.9f * float(std::sin(2 * kPi * 12000.0 * i / sr + kPi / 4));
        x->channels[0][size_t(i)] = v;
        x->channels[1][size_t(i)] = v;
    }
    auto song = fakeSong(6.0, 0.5f);
    for (const AudioBuffer* in : {x.get(), song.get()}) {
        FxParams p = fxDefaults(FxType::TpLimiter);
        p[fxp::TpGain] = 9.0f;
        p[fxp::TpCeil] = -1.0f;
        auto out = runFx(FxType::TpLimiter, p, *in, 512);
        const double tp = truePeak4x(*out);
        std::printf("  [info] limitador true peak: entrada %.2f dBTP (+9 dB), salida %.3f dBTP\n", truePeak4x(*in), tp);
        CHECK(tp <= -1.0 + 0.01);
        CHECK(tp > -1.6);  // no se queda muy por debajo
        // El limitador de pico de muestra deja pasar picos entre muestras por encima del techo.
        FxParams q = fxDefaults(FxType::Limiter);
        q[fxp::LimGain] = 9.0f;
        q[fxp::LimCeil] = -1.0f;
        auto old = runFx(FxType::Limiter, q, *in, 512);
        std::printf("  [info] limitador de pico de muestra: %.3f dBTP\n", truePeak4x(*old));
        if (in == x.get()) CHECK(truePeak4x(*old) > -0.5);
    }
}

TEST(tp_limiter_igual_con_cualquier_tamano_de_bloque) {
    auto song = fakeSong(3.0, 0.6f);
    FxParams p = fxDefaults(FxType::TpLimiter);
    p[fxp::TpGain] = 12.0f;
    auto a = runFx(FxType::TpLimiter, p, *song, 2048);
    for (int blk : {7, 333, 1000}) {
        auto b = runFx(FxType::TpLimiter, p, *song, blk);
        bool same = true;
        for (int c = 0; c < 2; ++c)
            for (int64_t i = 0; i < song->frames; ++i) same = same && a->channels[size_t(c)][size_t(i)] == b->channels[size_t(c)][size_t(i)];
        CHECK(same);
    }
}

TEST(tp_limiter_transparente_bajo_el_techo_y_latencia_fija) {
    const int sr = 48000;
    auto x = sine(2, sr, sr, 440.0, 0.3f);
    FxParams p = fxDefaults(FxType::TpLimiter);
    auto out = runFx(FxType::TpLimiter, p, *x, 256);
    const int lat = fxLatency(FxType::TpLimiter, sr);
    CHECK(lat == 12 + 96 - 1);
    double maxDiff = 0;
    for (int c = 0; c < 2; ++c)
        for (int64_t i = lat; i < x->frames; ++i)
            maxDiff = std::max(maxDiff, double(std::fabs(out->channels[size_t(c)][size_t(i)] - x->channels[size_t(c)][size_t(i - lat)])));
    CHECK(maxDiff == 0.0);  // por debajo del techo: la misma senal, retrasada
    for (int64_t i = 0; i < lat; ++i) CHECK(out->channels[0][size_t(i)] == 0.0f);
}

TEST(mastering_llega_al_objetivo_sin_pasar_el_techo) {
    struct Case {
        float level;
        double target, ceil;
    } cases[] = {{0.25f, -14.0, -1.0}, {0.25f, -9.0, -1.0}, {0.9f, -16.0, -1.0}, {0.05f, -14.0, -0.5}};
    for (const Case& k : cases) {
        auto song = fakeSong(12.0, k.level);
        MasterSettings s;
        s.targetLufs = k.target;
        s.ceilingDb = k.ceil;
        MasterPlan plan = planMaster(*song, s, 120.0);
        CHECK(plan.ok);
        if (!plan.ok) continue;
        std::printf("  [info] %.1f LUFS -> %.2f LUFS (objetivo %.1f), %.3f dBTP (techo %.1f), ganancia %+.1f dB, reduccion %.1f dB\n",
                    plan.before.lufs, plan.lufsAfter, k.target, plan.truePeakAfter, k.ceil, plan.gainDb, plan.maxGrDb);
        CHECK_NEAR(plan.lufsAfter, k.target, 0.15);
        CHECK(plan.truePeakAfter <= k.ceil + 0.01);
        CHECK(plan.chain.size() == 3);
        CHECK(plan.chain.back().type == FxType::TpLimiter);
        if (k.target == -9.0) {
            bool warned = false;
            for (auto& n : plan.notes) warned = warned || n.find("pierde pegada") != std::string::npos;
            CHECK(warned == (plan.maxGrDb < -6.0));
        }
        if (k.level == 0.9f) CHECK(plan.gainDb < 0.0);  // ya estaba fuerte: se baja
    }
}

TEST(mastering_correccion_tonal_suave) {
    auto dark = fakeSong(8.0, 0.3f, -0.6), bright = fakeSong(8.0, 0.3f, 1.5);
    MasterAnalysis ad = analyzeMaster(*dark), ab = analyzeMaster(*bright);
    std::printf("  [info] pendiente oscura %.2f dB/oct, brillante %.2f dB/oct\n", ad.slope, ab.slope);
    CHECK(ab.slope > ad.slope);
    MasterSettings s;
    MasterPlan pd = planMaster(*dark, s, 120.0), pb = planMaster(*bright, s, 120.0);
    std::printf("  [info] oscura: graves %+.1f agudos %+.1f; brillante: graves %+.1f agudos %+.1f\n", pd.lowShelfDb,
                pd.highShelfDb, pb.lowShelfDb, pb.highShelfDb);
    CHECK(pd.highShelfDb >= pb.highShelfDb);
    CHECK(std::fabs(pd.highShelfDb) <= 2.0 && std::fabs(pd.lowShelfDb) <= 2.0);
    CHECK(std::fabs(pb.highShelfDb) <= 2.0 && std::fabs(pb.lowShelfDb) <= 2.0);
    s.tonal = false;
    MasterPlan pn = planMaster(*bright, s, 120.0);
    CHECK(pn.highShelfDb == 0.0 && pn.lowShelfDb == 0.0);
    // Ruido rosa sintetico (pendiente 0 dB/oct en energia por octava) se mide como tal.
    auto pink = std::make_shared<AudioBuffer>();
    pink->allocate(2, 48000 * 8, 48000);
    std::mt19937 rng(3);
    std::normal_distribution<double> nd(0, 1);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (int64_t i = 0; i < pink->frames; ++i) {  // filtro de Paul Kellet
        double w = nd(rng);
        b0 = 0.99886 * b0 + w * 0.0555179;
        b1 = 0.99332 * b1 + w * 0.0750759;
        b2 = 0.96900 * b2 + w * 0.1538520;
        b3 = 0.86650 * b3 + w * 0.3104856;
        b4 = 0.55000 * b4 + w * 0.5329522;
        b5 = -0.7616 * b5 - w * 0.0168980;
        double v = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362) * 0.05;
        b6 = w * 0.115926;
        pink->channels[0][size_t(i)] = float(v);
        pink->channels[1][size_t(i)] = float(v);
    }
    MasterAnalysis ap = analyzeMaster(*pink);
    std::printf("  [info] ruido rosa: pendiente %.2f dB/oct\n", ap.slope);
    CHECK(std::fabs(ap.slope) < 0.6);
}

TEST(mastering_silencio_da_error) {
    auto z = constant(2, 48000 * 3, 48000, 0.0f);
    MasterPlan p = planMaster(*z, MasterSettings{}, 120.0);
    CHECK(!p.ok);
    CHECK(!p.error.empty());
}

TEST(mastering_en_el_proyecto_exporta_lo_previsto) {
    Project p;
    MediaPool pool;
    auto song = fakeSong(10.0, 0.3f);
    auto m = mediaFrom(song, "cancion.wav");
    pool.add(m);
    std::string tid = edit::addTrack(p, "Mezcla", TrackRole::Instrumental).id;
    edit::addClip(p, tid, *m, 0);
    TrackSlots slots;
    auto g0 = buildRenderGraph(p, pool, slots);
    auto mix = renderOffline(*g0, 0, p.contentEnd(), nullptr);
    CHECK(mix != nullptr);
    if (!mix) return;
    MasterSettings s;
    s.targetLufs = -12.0;
    MasterPlan plan = planMaster(*mix, s, p.bpm);
    CHECK(plan.ok);
    for (Effect e : plan.chain) {
        e.id = newId();
        p.masterInserts.push_back(e);
    }
    TrackSlots slots2;
    auto g1 = buildRenderGraph(p, pool, slots2);
    CHECK(g1->prerollFrames == fxLatency(FxType::TpLimiter, 48000));
    auto out = renderOffline(*g1, 0, p.contentEnd(), nullptr);
    LevelReport lv = measureLevels(*out);
    std::printf("  [info] previsto %.3f LUFS / %.3f dBTP; exportado %.3f LUFS / %.3f dBTP\n", plan.lufsAfter,
                plan.truePeakAfter, lv.integratedLufs, lv.truePeakDb);
    CHECK_NEAR(lv.integratedLufs, plan.lufsAfter, 0.02);
    CHECK(lv.truePeakDb <= -1.0 + 0.01);
    // Alineado y cebado: igual que la simulacion desde la primera muestra.
    auto sim = applyChain(*mix, plan.chain, p.bpm);
    double maxDiff = 0;
    for (int c = 0; c < 2; ++c)
        for (int64_t i = 0; i < out->frames; ++i)
            maxDiff = std::max(maxDiff, double(std::fabs(out->channels[size_t(c)][size_t(i)] - sim->channels[size_t(c)][size_t(i)])));
    std::printf("  [info] diferencia maxima exportacion/simulacion: %.2e\n", maxDiff);
    CHECK(maxDiff < 1e-4);
    CHECK(std::fabs(out->channels[0][0] - sim->channels[0][0]) < 1e-6);
}

TEST(mastering_se_guarda_en_el_proyecto) {
    Project p;
    p.name = "Master";
    std::string a = edit::addEffect(p.masterInserts, FxType::TpLimiter);
    p.mastering.active = true;
    p.mastering.preset = "streaming";
    p.mastering.fxIds = {a, "no-existe"};
    p.mastering.lufsAfter = -14.02;
    p.mastering.notes = {"nota"};
    MediaPool pool;
    std::string txt = serializeProject(p, pool, "/tmp");
    CHECK(txt.find("\"version\": 4") != std::string::npos);
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(txt, "/tmp", q, media, err));
    CHECK(q.mastering.active);
    CHECK(q.mastering.fxIds.size() == 1);  // el id que no esta en el master se descarta
    CHECK_NEAR(q.mastering.lufsAfter, -14.02, 1e-9);
    CHECK(q.masterInserts.size() == 1 && q.masterInserts[0].type == FxType::TpLimiter);
    // Sin mastering ni limitador true peak se sigue guardando en formatos anteriores.
    Project r;
    CHECK(serializeProject(r, pool, "/tmp").find("\"version\": 1") != std::string::npos);
}
