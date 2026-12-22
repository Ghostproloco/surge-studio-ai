// Pruebas de los efectos SURGE (v0.4) con senales sinteticas.
#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "dsp/effects/fx_processor.h"
#include "engine/rendering/renderer.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::fxp;
using namespace surgetest;

namespace {

constexpr int kSr = 48000;
constexpr double kPi = 3.14159265358979323846;

struct Sig {
    std::vector<float> L, R;
    explicit Sig(size_t n = 0) : L(n, 0.0f), R(n, 0.0f) {}
};

Sig sineSig(double hz, float amp, size_t n) {
    Sig s(n);
    for (size_t i = 0; i < n; ++i) s.L[i] = s.R[i] = amp * float(std::sin(2 * kPi * hz * double(i) / kSr));
    return s;
}

// Procesa con bloques de 'block' muestras (0 = todo de una vez en trozos de 2048).
Sig run(FxType t, const FxParams& p, Sig in, int block = 0, FxProcessor** keep = nullptr) {
    static std::unique_ptr<FxProcessor> last;
    last = createFxProcessor(t, kSr);
    last->reset();
    const size_t n = in.L.size();
    const int b = block > 0 ? block : 2048;
    for (size_t d = 0; d < n; d += size_t(b)) {
        const int m = int(std::min<size_t>(size_t(b), n - d));
        last->process(in.L.data() + d, in.R.data() + d, m, p, FxContext{});
    }
    if (keep) *keep = last.get();
    return in;
}

float peakDb(const std::vector<float>& v, size_t from, size_t to) {
    float m = 0;
    for (size_t i = from; i < to && i < v.size(); ++i) m = std::max(m, std::fabs(v[i]));
    return 20.0f * std::log10(std::max(m, 1e-12f));
}

float rmsDb(const std::vector<float>& v, size_t from, size_t to) {
    double s = 0;
    size_t c = 0;
    for (size_t i = from; i < to && i < v.size(); ++i, ++c) s += double(v[i]) * v[i];
    return float(10.0 * std::log10(std::max(s / double(std::max<size_t>(c, 1)), 1e-24)));
}

// Nivel de una sinusoide de frecuencia 'hz' en el tramo (correlacion en cuadratura), en dB de pico.
float toneDb(const std::vector<float>& v, double hz, size_t from, size_t to) {
    double re = 0, im = 0;
    for (size_t i = from; i < to; ++i) {
        const double ph = 2 * kPi * hz * double(i) / kSr;
        re += v[i] * std::cos(ph);
        im += v[i] * std::sin(ph);
    }
    const double amp = 2.0 * std::sqrt(re * re + im * im) / double(to - from);
    return float(20.0 * std::log10(std::max(amp, 1e-12)));
}

}  // namespace

// ---------------------------------------------------------------------------
// Parametros
// ---------------------------------------------------------------------------

TEST(fx_tabla_de_parametros_coherente) {
    for (int i = 0; i < int(FxType::Count); ++i) {
        const FxInfo& f = fxInfo(FxType(i));
        CHECK(f.numParams > 0 && f.numParams <= kFxMaxParams);
        FxType back;
        CHECK(fxTypeFromKey(f.key, back) && back == FxType(i));
        FxParams d = fxDefaults(FxType(i));
        for (int k = 0; k < f.numParams; ++k) {
            const FxParamInfo& p = f.params[k];
            CHECK(p.min < p.max);
            CHECK(d[size_t(k)] >= p.min && d[size_t(k)] <= p.max);
            if (p.scale == FxScale::Log) CHECK(p.min > 0);
            CHECK(!fxFormatParam(FxType(i), k, d[size_t(k)]).empty());
        }
    }
    FxType dummy;
    CHECK(!fxTypeFromKey("no-existe", dummy));
    CHECK(fxClampParam(FxType::Compressor, CompRatio, 500.0f) == 20.0f);
    CHECK(fxClampParam(FxType::Compressor, CompRatio, NAN) == 4.0f);
    CHECK(fxFormatParam(FxType::Eq, EqHpf, 20.0f) == "Apagado");
    CHECK(fxFormatParam(FxType::Eq, EqP1F, 1500.0f) == "1,50 kHz");
}

// ---------------------------------------------------------------------------
// EQ
// ---------------------------------------------------------------------------

TEST(eq_plano_es_transparente) {
    Sig in = sineSig(440, 0.5f, 20000);
    Sig out = run(FxType::Eq, fxDefaults(FxType::Eq), in);
    for (size_t i = 0; i < in.L.size(); ++i) CHECK_NEAR(out.L[i], in.L[i], 1e-7);
}

TEST(eq_banda_de_6_db_a_1khz) {
    FxParams p = fxDefaults(FxType::Eq);
    p[EqP2F] = 1000;
    p[EqP2G] = 6;
    p[EqP2Q] = 1;
    Sig o1 = run(FxType::Eq, p, sineSig(1000, 0.25f, 48000));
    CHECK_NEAR(toneDb(o1.L, 1000, 24000, 48000), 20 * std::log10(0.25) + 6.0, 0.1);
    // Dos octavas por debajo apenas cambia.
    Sig o2 = run(FxType::Eq, p, sineSig(250, 0.25f, 48000));
    CHECK_NEAR(toneDb(o2.L, 250, 24000, 48000), 20 * std::log10(0.25), 0.6);
    // La curva calculada coincide con la medida.
    EqDesign d;
    d.design(p.data(), kSr);
    CHECK_NEAR(d.magnitudeDb(1000, kSr), 6.0, 0.01);
}

TEST(eq_corte_de_graves_24_db_por_octava) {
    FxParams p = fxDefaults(FxType::Eq);
    p[EqHpf] = 200;
    Sig lo = run(FxType::Eq, p, sineSig(50, 0.5f, 96000));
    Sig hi = run(FxType::Eq, p, sineSig(2000, 0.5f, 96000));
    const float ref = 20 * std::log10(0.5f);
    // Dos octavas por debajo del corte: unos -48 dB.
    CHECK(toneDb(lo.L, 50, 48000, 96000) - ref < -45.0f);
    CHECK_NEAR(toneDb(hi.L, 2000, 48000, 96000), ref, 0.1);
    EqDesign d;
    d.design(p.data(), kSr);
    CHECK_NEAR(d.magnitudeDb(200, kSr), -3.0, 0.05);  // Butterworth: -3 dB en el corte
}

TEST(eq_corte_de_agudos_como_el_diseno) {
    FxParams p = fxDefaults(FxType::Eq);
    p[EqLpf] = 2000;
    EqDesign d;
    d.design(p.data(), kSr);
    for (double hz : {300.0, 2000.0, 4000.0, 9000.0}) {
        const Sig s = run(FxType::Eq, p, sineSig(hz, 0.5f, 24000));
        CHECK_NEAR(toneDb(s.L, hz, 12000, 24000) - (-6.0206), d.magnitudeDb(hz, kSr), 0.1);
    }
}

// Un barrido de filtro (lo que hace una subida o una intro) no deja chasquidos: con una nota grave de entrada no puede
// aparecer nada en lo mas agudo, ni al cruzar los 20 kHz, donde la banda se enciende y se apaga.
TEST(eq_corte_de_agudos_se_mueve_sin_chasquidos) {
    auto fx = createFxProcessor(FxType::Eq, kSr);
    fx->reset();
    FxParams p = fxDefaults(FxType::Eq);
    Sig s = sineSig(300, 0.5f, 96000);
    const float cuts[] = {20000, 900, 19900, 9000, 2600, 20000, 5000, 20000};
    for (size_t d = 0; d < s.L.size(); d += 64) {
        p[EqLpf] = cuts[(d / 12000) % 8];
        fx->process(s.L.data() + d, s.R.data() + d, 64, p, FxContext{});
    }
    // La cuarta diferencia multiplica por 7 lo que haya en 15 kHz y borra la nota.
    double worst = 0;
    for (size_t i = 4; i < s.L.size(); ++i)
        worst = std::max(worst, std::fabs(double(s.L[i]) - 4.0 * s.L[i - 1] + 6.0 * s.L[i - 2] - 4.0 * s.L[i - 3] + s.L[i - 4]));
    std::printf("  lo mas agudo al mover el corte: %.1f dB\n", 20 * std::log10(worst / 7.6 / 0.5));
    CHECK(20 * std::log10(worst / 7.6 / 0.5) < -66);
}

TEST(eq_ganancia_de_salida) {
    FxParams p = fxDefaults(FxType::Eq);
    p[EqOut] = -6;
    Sig o = run(FxType::Eq, p, sineSig(1000, 0.5f, 9600));
    CHECK_NEAR(peakDb(o.L, 4800, 9600), 20 * std::log10(0.5) - 6.0, 0.05);
}

// ---------------------------------------------------------------------------
// Dinamica
// ---------------------------------------------------------------------------

TEST(compresor_reduce_segun_ratio) {
    FxParams p = fxDefaults(FxType::Compressor);
    p[CompThr] = -20;
    p[CompRatio] = 4;
    p[CompKnee] = 0;
    p[CompAtk] = 5;
    p[CompRel] = 100;
    const float amp = std::pow(10.0f, -10.0f / 20.0f);
    FxProcessor* proc = nullptr;
    Sig o = run(FxType::Compressor, p, sineSig(1000, amp, 96000), 0, &proc);
    // -10 dBFS de pico, umbral -20, 4:1 -> -20 + 10/4 = -17,5 dBFS.
    CHECK_NEAR(peakDb(o.L, 72000, 96000), -17.5, 0.7);
    CHECK(proc->takeGainReductionDb() < -6.0f);
    // Por debajo del umbral no toca la senal.
    Sig q = run(FxType::Compressor, p, sineSig(1000, 0.01f, 48000));
    CHECK_NEAR(peakDb(q.L, 24000, 48000), -40.0, 0.05);
}

TEST(compresor_ganancia_de_salida_y_mezcla) {
    FxParams p = fxDefaults(FxType::Compressor);
    p[CompThr] = 0;
    p[CompMakeup] = 6;
    Sig o = run(FxType::Compressor, p, sineSig(1000, 0.1f, 9600));
    CHECK_NEAR(peakDb(o.L, 4800, 9600), -20.0 + 6.0, 0.05);
    p[CompMix] = 0;
    Sig d = run(FxType::Compressor, p, sineSig(1000, 0.1f, 9600));
    CHECK_NEAR(peakDb(d.L, 4800, 9600), -20.0, 0.01);
}

TEST(deesser_reduce_agudos_y_respeta_graves) {
    FxParams p = fxDefaults(FxType::DeEsser);
    p[DsFreq] = 6000;
    p[DsThr] = -30;
    p[DsRange] = 8;
    const float amp = 0.5f;  // -6 dBFS
    // Muy por encima de la frecuencia: casi toda la reduccion (estanteria de agudos).
    Sig s = run(FxType::DeEsser, p, sineSig(14000, amp, 48000));
    CHECK_NEAR(peakDb(s.L, 24000, 48000), -6.02 - 8.0, 1.0);
    // Senal completa: la reduccion es exacta en toda la banda.
    p[DsMode] = 1;
    Sig w = run(FxType::DeEsser, p, sineSig(7500, amp, 48000));
    CHECK_NEAR(peakDb(w.L, 24000, 48000), -6.02 - 8.0, 0.3);
    p[DsMode] = 0;
    Sig lo = run(FxType::DeEsser, p, sineSig(200, amp, 48000));
    CHECK_NEAR(peakDb(lo.L, 24000, 48000), -6.02, 0.05);
    // Modo "escuchar": solo sale la banda detectada (los graves casi desaparecen).
    p[DsListen] = 1;
    Sig l = run(FxType::DeEsser, p, sineSig(200, amp, 48000));
    CHECK(peakDb(l.L, 24000, 48000) < -40.0f);
}

TEST(puerta_atenua_por_debajo_del_umbral) {
    FxParams p = fxDefaults(FxType::Gate);
    p[GateThr] = -40;
    p[GateRange] = 40;
    p[GateRel] = 20;
    p[GateHold] = 10;
    Sig quiet = run(FxType::Gate, p, sineSig(500, 0.003f, 48000));  // ~ -50 dBFS
    CHECK_NEAR(peakDb(quiet.L, 24000, 48000), 20 * std::log10(0.003) - 40.0, 0.5);
    Sig loud = run(FxType::Gate, p, sineSig(500, 0.1f, 48000));  // -20 dBFS
    CHECK_NEAR(peakDb(loud.L, 24000, 48000), -20.0, 0.05);
}

TEST(limitador_respeta_el_techo_de_pico_de_muestra) {
    FxParams p = fxDefaults(FxType::Limiter);
    p[LimCeil] = -1;
    p[LimGain] = 6;
    FxProcessor* proc = nullptr;
    Sig o = run(FxType::Limiter, p, sineSig(997, 1.0f, 48000), 0, &proc);
    const float ceil = std::pow(10.0f, -1.0f / 20.0f);
    float mx = 0;
    for (size_t i = 0; i < o.L.size(); ++i) mx = std::max({mx, std::fabs(o.L[i]), std::fabs(o.R[i])});
    CHECK(mx <= ceil);
    CHECK(mx > ceil * 0.999f);
    CHECK(proc->takeGainReductionDb() < -6.0f);
    // Una senal por debajo del techo sale intacta (tras la ganancia de entrada).
    p[LimGain] = 0;
    Sig q = run(FxType::Limiter, p, sineSig(997, 0.5f, 9600));
    CHECK_NEAR(peakDb(q.L, 0, 9600), 20 * std::log10(0.5), 0.01);
}

// ---------------------------------------------------------------------------
// Tiempo
// ---------------------------------------------------------------------------

TEST(delay_ecos_en_su_sitio) {
    FxParams p = fxDefaults(FxType::Delay);
    p[DlySync] = 0;
    p[DlyTime] = 500;
    p[DlyFb] = 50;
    p[DlyLowCut] = 20;     // apagado
    p[DlyHighCut] = 20000; // apagado
    p[DlyMix] = 100;
    Sig in(60000);
    in.L[0] = in.R[0] = 1.0f;
    Sig o = run(FxType::Delay, p, in);
    CHECK_NEAR(o.L[24000], 1.0, 1e-6);
    CHECK_NEAR(o.L[48000], 0.5, 1e-6);
    CHECK_NEAR(o.L[100], 0.0, 1e-9);
    CHECK_NEAR(o.L[0], 0.0, 1e-9);  // mezcla 100 %: sin senal directa
}

TEST(delay_sincronizado_al_tempo) {
    FxParams p = fxDefaults(FxType::Delay);
    p[DlySync] = 6;  // negra
    p[DlyLowCut] = 20;
    p[DlyHighCut] = 20000;
    p[DlyMix] = 100;
    Sig in(40000);
    in.L[0] = in.R[0] = 1.0f;
    auto proc = createFxProcessor(FxType::Delay, kSr);
    FxContext ctx;
    ctx.bpm = 90.0;  // negra = 0,6667 s = 32000 muestras
    proc->process(in.L.data(), in.R.data(), int(in.L.size()), p, ctx);
    CHECK_NEAR(in.L[32000], 1.0, 1e-4);
}

TEST(delay_ping_pong_alterna_canales) {
    FxParams p = fxDefaults(FxType::Delay);
    p[DlySync] = 0;
    p[DlyTime] = 100;  // 4800 muestras
    p[DlyFb] = 50;
    p[DlyPing] = 1;
    p[DlyLowCut] = 20;
    p[DlyHighCut] = 20000;
    p[DlyMix] = 100;
    Sig in(20000);
    in.L[0] = 1.0f;
    Sig o = run(FxType::Delay, p, in);
    CHECK(std::fabs(o.L[4800]) > 0.4f && std::fabs(o.R[4800]) < 1e-6f);
    CHECK(std::fabs(o.R[9600]) > 0.2f && std::fabs(o.L[9600]) < 1e-6f);
}

TEST(reverb_cola_que_decae_y_mezcla_cero_transparente) {
    FxParams p = fxDefaults(FxType::Reverb);
    p[RevMix] = 100;
    p[RevPre] = 0;
    Sig in(4 * kSr);
    in.L[0] = in.R[0] = 1.0f;
    Sig o = run(FxType::Reverb, p, in);
    const float early = rmsDb(o.L, size_t(0.1 * kSr), size_t(0.4 * kSr));
    const float late = rmsDb(o.L, size_t(1.5 * kSr), size_t(1.8 * kSr));
    CHECK(early > -80.0f);
    CHECK(late < early - 10.0f);  // decae
    for (float x : o.L) CHECK(std::isfinite(x));
    // Estereo: los canales no son iguales con anchura 100 %.
    double diff = 0;
    for (size_t i = 0; i < o.L.size(); ++i) diff += std::fabs(o.L[i] - o.R[i]);
    CHECK(diff > 1e-3);
    p[RevMix] = 0;
    Sig d = run(FxType::Reverb, p, sineSig(300, 0.3f, 9600));
    Sig ref = sineSig(300, 0.3f, 9600);
    for (size_t i = 0; i < d.L.size(); ++i) CHECK_NEAR(d.L[i], ref.L[i], 1e-7);
}

TEST(reverb_predelay_retrasa_la_cola) {
    FxParams p = fxDefaults(FxType::Reverb);
    p[RevMix] = 100;
    p[RevPre] = 100;  // 4800 muestras
    p[RevLowCut] = 20;
    p[RevHighCut] = 20000;
    Sig in(20000);
    in.L[0] = in.R[0] = 1.0f;
    Sig o = run(FxType::Reverb, p, in);
    // El primer eco de la red llega tras el pre-retardo + el filtro peine mas corto (1116 a 44,1 kHz).
    size_t first = 0;
    for (size_t i = 0; i < o.L.size(); ++i)
        if (std::fabs(o.L[i]) > 1e-9f) {
            first = i;
            break;
        }
    CHECK(first >= 4800 + 1116);
}

// ---------------------------------------------------------------------------
// Saturacion
// ---------------------------------------------------------------------------

TEST(saturacion_suave_casi_lineal_con_poca_senal) {
    FxParams p = fxDefaults(FxType::Saturation);
    p[SatDrive] = 0;
    Sig in = sineSig(440, 0.01f, 4800);
    // Con cualquier sobremuestreo: misma senal, retrasada la latencia fija del efecto.
    const size_t lat = size_t(fxLatency(FxType::Saturation, 48000));
    for (int os = 0; os < 3; ++os) {
        p[SatOs] = float(os);
        Sig o = run(FxType::Saturation, p, in);
        for (size_t i = 0; i + lat < in.L.size(); ++i) CHECK_NEAR(o.L[i + lat], in.L[i], 1e-5);
    }
}

TEST(saturacion_dura_recorta_y_crea_armonicos) {
    FxParams p = fxDefaults(FxType::Saturation);
    p[SatType] = 3;
    p[SatDrive] = 12;
    p[SatOs] = 0;  // sin sobremuestreo el recorte es exacto (con filtros, el pico pasa un poco de 0 dB)
    Sig o = run(FxType::Saturation, p, sineSig(1000, 1.0f, 48000));
    CHECK_NEAR(peakDb(o.L, 0, 48000), 0.0, 1e-4);
    // Tercer armonico claramente presente.
    CHECK(toneDb(o.L, 3000, 0, 48000) > -20.0f);
    // Valvula: armonicos pares y sin continua.
    p[SatType] = 2;
    Sig v = run(FxType::Saturation, p, sineSig(1000, 0.5f, 96000));
    CHECK(toneDb(v.L, 2000, 48000, 96000) > -40.0f);
    double mean = 0;
    for (size_t i = 48000; i < 96000; ++i) mean += v.L[i];
    CHECK(std::fabs(mean / 48000.0) < 1e-3);
}

// ---------------------------------------------------------------------------
// Robustez
// ---------------------------------------------------------------------------

TEST(fx_mismo_resultado_con_cualquier_tamano_de_bloque) {
    for (int t = 0; t < int(FxType::Count); ++t) {
        FxParams p = fxDefaults(FxType(t));
        Sig in = sineSig(330, 0.7f, 30000);
        for (size_t i = 0; i < in.L.size(); ++i) in.R[i] = 0.5f * in.L[i] * float(i % 7 == 0);
        Sig a = run(FxType(t), p, in, 0);
        Sig b = run(FxType(t), p, in, 7);
        Sig c = run(FxType(t), p, in, 1000);
        bool same = true;
        for (size_t i = 0; i < in.L.size(); ++i)
            same = same && a.L[i] == b.L[i] && a.L[i] == c.L[i] && a.R[i] == b.R[i] && a.R[i] == c.R[i];
        if (!same) std::printf("  tipo %s depende del bloque\n", fxInfo(FxType(t)).key);
        CHECK(same);
    }
}

TEST(fx_cambio_de_parametro_suavizado) {
    // Saltar la ganancia de salida del EQ de 0 a -18 dB no produce un escalon.
    auto proc = createFxProcessor(FxType::Eq, kSr);
    FxParams p = fxDefaults(FxType::Eq);
    Sig s(4800);
    std::fill(s.L.begin(), s.L.end(), 0.5f);
    std::fill(s.R.begin(), s.R.end(), 0.5f);
    proc->process(s.L.data(), s.R.data(), 2400, p, FxContext{});
    p[EqOut] = -18;
    proc->process(s.L.data() + 2400, s.R.data() + 2400, 2400, p, FxContext{});
    float maxStep = 0;
    for (size_t i = 2400; i < 4800; ++i) maxStep = std::max(maxStep, std::fabs(s.L[i] - s.L[i - 1]));
    CHECK(maxStep < 0.05f);
    CHECK(s.L[4799] < 0.5f * 0.2f);  // llega al objetivo (-18 dB = 0,126)
}

TEST(fx_reset_vacia_colas) {
    auto proc = createFxProcessor(FxType::Reverb, kSr);
    FxParams p = fxDefaults(FxType::Reverb);
    p[RevMix] = 100;
    Sig s(4800);
    s.L[0] = s.R[0] = 1.0f;
    proc->process(s.L.data(), s.R.data(), 4800, p, FxContext{});
    proc->reset();
    Sig z(4800);
    proc->process(z.L.data(), z.R.data(), 4800, p, FxContext{});
    for (float x : z.L) CHECK(x == 0.0f);
}

// ---------------------------------------------------------------------------
// Integracion con el renderizador
// ---------------------------------------------------------------------------

namespace {

struct Mix {
    Project p;
    MediaPool pool;
    TrackSlots slots;
    FxRegistry reg;
    Mix() { p.sampleRate = kSr; }
    std::string track(std::shared_ptr<AudioBuffer> b, const std::string& name = "t") {
        auto m = mediaFrom(b, name + ".wav");
        pool.add(m);
        Track& t = edit::addTrack(p, name, TrackRole::Other);
        std::string id = t.id;
        edit::addClip(p, id, *m, 0);
        return id;
    }
    Sig render(int frames, int block = 2048, FxRegistry* r = nullptr) {
        auto g = buildRenderGraph(p, pool, slots, r);
        auto ren = std::make_unique<Renderer>();
        ren->setSampleRate(kSr);
        ren->reset();
        Sig o{size_t(frames)};
        for (int d = 0; d < frames; d += block) {
            const int n = std::min(block, frames - d);
            ren->render(*g, d, n, o.L.data() + d, o.R.data() + d, nullptr);
        }
        return o;
    }
};

}  // namespace

TEST(mezcla_insercion_en_pista_cambia_la_salida) {
    Mix m;
    std::string tid = m.track(sine(1, kSr, kSr, 1000, 0.5f));
    Sig dry = m.render(kSr);
    Track* t = m.p.findTrack(tid);
    std::string eid = edit::addEffect(t->inserts, FxType::Eq);
    t->inserts.back().params[EqOut] = -6;
    Sig wet = m.render(kSr);
    CHECK_NEAR(peakDb(wet.L, 24000, 48000), peakDb(dry.L, 24000, 48000) - 6.0f, 0.05);
    // Puenteado: igual que sin efecto (misma ley de panorama mono).
    t->inserts.back().enabled = false;
    Sig byp = m.render(kSr);
    for (size_t i = 0; i < byp.L.size(); i += 97) CHECK_NEAR(byp.L[i], dry.L[i], 1e-6);
}

TEST(mezcla_envio_a_bus_con_reverb) {
    Mix m;
    auto imp = std::make_shared<AudioBuffer>();
    imp->allocate(1, kSr, kSr);
    imp->channels[0][0] = 1.0f;
    std::string tid = m.track(imp);
    std::string bus = edit::addBus(m.p, "Reverb");
    Bus* b = m.p.findBus(bus);
    edit::addEffect(b->inserts, FxType::Reverb);
    b->inserts.back().params[RevMix] = 100;
    CHECK(edit::setSend(m.p, tid, bus, 0.0f, false));
    Sig o = m.render(kSr);
    CHECK(rmsDb(o.L, size_t(0.2 * kSr), size_t(0.5 * kSr)) > -90.0f);  // la cola del bus suena
    // Bus silenciado: solo queda la senal directa (impulso en 0).
    m.p.findBus(bus)->mute = true;
    Sig mu = m.render(kSr);
    float tail = 0;
    for (size_t i = 10; i < mu.L.size(); ++i) tail = std::max(tail, std::fabs(mu.L[i]));
    CHECK(tail == 0.0f);
    // Quitar el bus quita el envio.
    CHECK(edit::removeBus(m.p, bus));
    CHECK(m.p.findTrack(tid)->sends.empty());
}

TEST(mezcla_salida_a_bus_y_envio_previo_al_fader) {
    Mix m;
    std::string tid = m.track(constant(2, 9600, kSr, 0.25f));
    std::string bus = edit::addBus(m.p, "Voces");
    CHECK(edit::setTrackOutput(m.p, tid, bus));
    m.p.findBus(bus)->volumeDb = -6.0206f;  // x0,5
    Sig o = m.render(9600);
    CHECK_NEAR(o.L[5000], 0.125f, 1e-4);
    // Envio previo al fader: el fader de la pista a -inf no le afecta.
    std::string fx = edit::addBus(m.p, "FX");
    edit::setTrackOutput(m.p, tid, "");
    m.p.findTrack(tid)->volumeDb = -120.0f;
    CHECK(edit::setSend(m.p, tid, fx, 0.0f, true));
    Sig s = m.render(9600);
    CHECK_NEAR(s.L[5000], 0.25f, 1e-4);
    // Pero la pista silenciada tampoco envia.
    m.p.findTrack(tid)->mute = true;
    Sig z = m.render(9600);
    CHECK_NEAR(z.L[5000], 0.0f, 1e-6);
}

TEST(mezcla_limitador_en_el_master) {
    Mix m;
    m.track(sine(2, kSr, kSr, 500, 1.0f));
    m.track(sine(2, kSr, kSr, 500, 1.0f), "b");
    edit::addEffect(m.p.masterInserts, FxType::Limiter);
    Sig o = m.render(kSr);
    const float ceil = std::pow(10.0f, -1.0f / 20.0f);
    float mx = 0;
    for (size_t i = 0; i < o.L.size(); ++i) mx = std::max({mx, std::fabs(o.L[i]), std::fabs(o.R[i])});
    CHECK(mx <= ceil);
}

TEST(mezcla_con_efectos_independiente_del_bloque) {
    Mix m;
    std::string tid = m.track(sine(1, kSr, kSr, 220, 0.6f));
    std::string bus = edit::addBus(m.p, "FX");
    edit::addEffect(m.p.findBus(bus)->inserts, FxType::Delay);
    edit::setSend(m.p, tid, bus, -6.0f, false);
    edit::addVocalChain(m.p.findTrack(tid)->inserts);
    edit::addEffect(m.p.masterInserts, FxType::Limiter);
    Sig a = m.render(kSr, 2048);
    Sig b = m.render(kSr, 333);
    bool same = true;
    for (size_t i = 0; i < a.L.size(); ++i) same = same && a.L[i] == b.L[i] && a.R[i] == b.R[i];
    CHECK(same);
}

TEST(registro_conserva_el_estado_entre_grafos) {
    Mix m;
    std::string tid = m.track(sine(1, 4800, kSr, 220, 0.6f));
    edit::addEffect(m.p.findTrack(tid)->inserts, FxType::Reverb);
    const std::string eid = m.p.findTrack(tid)->inserts.back().id;
    auto g1 = buildRenderGraph(m.p, m.pool, m.slots, &m.reg);
    FxProcessor* p1 = m.reg.find(eid);
    m.p.findTrack(tid)->inserts.back().params[RevMix] = 50;  // cambiar un parametro
    auto g2 = buildRenderGraph(m.p, m.pool, m.slots, &m.reg);
    CHECK(p1 != nullptr && m.reg.find(eid) == p1);  // mismo procesador: la cola sigue
    CHECK(g2->tracks[0].fx[0].proc == p1);
    // Quitar el efecto lo suelta del registro, pero el grafo antiguo lo mantiene vivo.
    edit::removeEffect(m.p, eid);
    auto g3 = buildRenderGraph(m.p, m.pool, m.slots, &m.reg);
    CHECK(m.reg.find(eid) == nullptr);
    CHECK(g2->keepAliveFx.size() == 1 && g2->keepAliveFx[0].get() == p1);
    CHECK(g3->tracks[0].fx.empty());
    // Cola de exportacion: la reverb anade segundos al final.
    CHECK(g2->tailFrames > kSr / 2);
    CHECK(g3->tailFrames == 0);
}

// ---------------------------------------------------------------------------
// Proyecto
// ---------------------------------------------------------------------------

TEST(edicion_de_cadenas) {
    Project p;
    Track& t = edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    const std::string tid = t.id;
    std::string a = edit::addEffect(t.inserts, FxType::Eq);
    std::string b = edit::addEffect(t.inserts, FxType::Compressor);
    CHECK(edit::moveEffect(p, b, -1));
    CHECK(p.findTrack(tid)->inserts[0].id == b);
    CHECK(!edit::moveEffect(p, b, -1));
    for (int i = 0; i < kMaxInserts; ++i) edit::addEffect(p.findTrack(tid)->inserts, FxType::Gate);
    CHECK(int(p.findTrack(tid)->inserts.size()) == kMaxInserts);
    CHECK(edit::removeEffect(p, a));
    CHECK(p.findEffect(a) == nullptr);
    // Duplicar la pista da efectos con ids nuevos.
    std::string dup = edit::duplicateTrack(p, tid);
    CHECK(p.findTrack(dup)->inserts.size() == p.findTrack(tid)->inserts.size());
    CHECK(p.findTrack(dup)->inserts[0].id != p.findTrack(tid)->inserts[0].id);
    // Envios: uno por bus, limitados.
    std::string bus = edit::addBus(p, "");
    CHECK(p.findBus(bus)->name == "Bus 1");
    CHECK(edit::setSend(p, tid, bus, -3, false));
    CHECK(edit::setSend(p, tid, bus, -9, true));
    CHECK(p.findTrack(tid)->sends.size() == 1 && p.findTrack(tid)->sends[0].preFader);
    CHECK(!edit::setSend(p, tid, "no-existe", 0, false));
    CHECK(edit::removeSend(p, tid, bus));
}

TEST(proyecto_guarda_efectos_envios_y_buses) {
    Project p;
    p.sampleRate = kSr;
    Track& t = edit::addTrack(p, "Voz", TrackRole::LeadVocal);
    const std::string tid = t.id;
    edit::addVocalChain(t.inserts);
    t.inserts[1].enabled = false;
    std::string bus = edit::addBus(p, "Reverb");
    edit::addEffect(p.findBus(bus)->inserts, FxType::Reverb);
    p.findBus(bus)->volumeDb = -3;
    p.findBus(bus)->mute = true;
    edit::setSend(p, tid, bus, -7.5f, true);
    std::string grp = edit::addBus(p, "Grupo");
    edit::setTrackOutput(p, tid, grp);
    edit::addEffect(p.masterInserts, FxType::Limiter);
    p.masterInserts[0].params[LimCeil] = -0.5f;

    MediaPool pool;
    std::string text = serializeProject(p, pool, fs::temp_directory_path());
    CHECK(text.find("\"version\": 2") != std::string::npos);
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(text, fs::temp_directory_path(), q, media, err));
    const Track* qt = q.findTrack(tid);
    CHECK(qt && qt->inserts.size() == 4);
    CHECK(qt->inserts[0].type == FxType::Eq && qt->inserts[0].params[EqHpf] == 90.0f);
    CHECK(!qt->inserts[1].enabled && qt->inserts[1].type == FxType::DeEsser);
    CHECK(qt->inserts[2].id == p.findTrack(tid)->inserts[2].id);
    CHECK(qt->sends.size() == 1 && qt->sends[0].busId == bus && qt->sends[0].levelDb == -7.5f && qt->sends[0].preFader);
    CHECK(qt->outputBus == grp);
    CHECK(q.buses.size() == 2 && q.buses[0].name == "Reverb" && q.buses[0].mute && q.buses[0].volumeDb == -3.0f);
    CHECK(q.buses[0].inserts.size() == 1 && q.buses[0].inserts[0].type == FxType::Reverb);
    CHECK(q.masterInserts.size() == 1 && q.masterInserts[0].params[LimCeil] == -0.5f);

    // Un proyecto sin efectos se sigue guardando en el formato 1 (compatible con 0.3).
    Project plain;
    edit::addTrack(plain, "x", TrackRole::Other);
    CHECK(serializeProject(plain, pool, fs::temp_directory_path()).find("\"version\": 1") != std::string::npos);
}

TEST(proyecto_tolera_efectos_desconocidos_y_valores_raros) {
    const std::string text = R"({"format":"surge-project","version":2,"sampleRate":48000,
      "tracks":[{"id":"t1","name":"a","clips":[],
        "inserts":[{"id":"e1","type":"vocoder-futuro","params":{}},
                   {"id":"e2","type":"compressor","params":{"ratio":9999,"threshold":"x","attack":0.5}}],
        "sends":[{"bus":"nada","levelDb":0}],"output":"tampoco"}],
      "masterInserts":[{"type":"limiter"}]})";
    Project q;
    std::vector<MediaRef> media;
    std::string err;
    CHECK(deserializeProject(text, fs::temp_directory_path(), q, media, err));
    const Track* t = q.findTrack("t1");
    CHECK(t && t->inserts.size() == 1);
    CHECK(t->inserts[0].params[CompRatio] == 20.0f);
    CHECK(t->inserts[0].params[CompThr] == fxDefaults(FxType::Compressor)[CompThr]);
    CHECK(t->inserts[0].params[CompAtk] == 0.5f);
    CHECK(t->sends.empty() && t->outputBus.empty());
    CHECK(q.masterInserts.size() == 1 && !q.masterInserts[0].id.empty());
}
