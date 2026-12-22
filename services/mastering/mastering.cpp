#include "services/mastering/mastering.h"

#include <algorithm>
#include <cmath>
#include <cctype>
#include <complex>
#include <cstdio>

#include "dsp/analysis/loudness.h"
#include "dsp/effects/fx_processor.h"
#include "dsp/restore/restore.h"
#include "services/jobs/job_manager.h"

namespace surge {

const double kMasterBandHz[kMasterBands] = {63, 125, 250, 500, 1000, 2000, 4000, 8000, 16000};

namespace {

constexpr double kTargetSlope = -3.0;  // dB por octava (referencia aproximada propia)
constexpr double kSlopeTolerance = 1.0;
constexpr double kMaxShelfDb = 2.0;

// Coma decimal solo entre cifras (el punto final de la frase se queda).
std::string decimalComma(std::string s) {
    for (size_t i = 1; i + 1 < s.size(); ++i)
        if (s[i] == '.' && std::isdigit((unsigned char)s[i - 1]) && std::isdigit((unsigned char)s[i + 1])) s[i] = ',';
    return s;
}

std::string fmt1(const char* f, double v) {
    char b[160];
    std::snprintf(b, sizeof b, f, v);
    std::string s = b;
    return decimalComma(s);
}
std::string fmt2(const char* f, double a, double b) {
    char t[200];
    std::snprintf(t, sizeof t, f, a, b);
    std::string s = t;
    return decimalComma(s);
}

double meanSquareStereo(const AudioBuffer& b, int64_t from, int64_t to) {
    double s = 0;
    const int nc = b.numChannels();
    for (int c = 0; c < nc; ++c) {
        const float* x = b.channel(c);
        for (int64_t i = from; i < to; ++i) s += double(x[i]) * x[i];
    }
    const int64_t n = (to - from) * nc;
    return n > 0 ? s / double(n) : 0.0;
}

}  // namespace

const std::vector<MasterPreset>& masterPresets() {
    static const std::vector<MasterPreset> k = {
        {"streaming", "Streaming (Spotify, YouTube, Tidal)", -14.0, -1.0,
         "Las plataformas bajan lo que pase de -14 LUFS: más fuerte no suena más alto allí."},
        {"apple", "Apple Music", -16.0, -1.0, "Apple Music normaliza a -16 LUFS."},
        {"loud", "Fuerte (club, CD)", -9.0, -1.0, "Mucho más fuerte: el limitador trabaja más y se pierde pegada."},
        {"podcast", "Voz y podcast", -16.0, -1.0, "Nivel habitual para voz hablada."},
    };
    return k;
}

const MasterPreset* findMasterPreset(const std::string& key) {
    for (const MasterPreset& p : masterPresets())
        if (key == p.key) return &p;
    return nullptr;
}

MasterAnalysis analyzeMaster(const AudioBuffer& mix) {
    MasterAnalysis a;
    if (mix.frames <= 0 || mix.numChannels() == 0) return a;
    const LevelReport lv = measureLevels(mix);
    a.silent = lv.silent || lv.integratedLufs < -70.0;
    a.lufs = lv.integratedLufs;
    a.truePeakDb = lv.truePeakDb;
    a.samplePeakDb = lv.samplePeakDb;
    if (a.silent) return a;

    // Partes fuertes: percentil 90 de los bloques de 400 ms que no son silencio.
    const int64_t blk = std::max<int64_t>(1, int64_t(0.4 * mix.sampleRate));
    std::vector<double> levels;
    for (int64_t s = 0; s + blk <= mix.frames; s += blk) {
        const double ms = meanSquareStereo(mix, s, s + blk);
        const double db = ms > 1e-12 ? 10.0 * std::log10(ms) : -200.0;
        if (db > -60.0) levels.push_back(db);
    }
    if (levels.empty()) levels.push_back(10.0 * std::log10(std::max(1e-12, meanSquareStereo(mix, 0, mix.frames))));
    std::sort(levels.begin(), levels.end());
    a.loudBlockDb = levels[size_t(std::min<double>(double(levels.size() - 1), std::floor(0.9 * double(levels.size()))))];

    // Espectro medio (mono) en tramos de 4096 con ventana de Hann; solo tramos con senal.
    constexpr int kN = 4096;
    std::vector<std::complex<float>> buf(kN);
    std::vector<double> power(kN / 2 + 1, 0.0);
    std::vector<float> win(kN);
    const double pi = 3.14159265358979323846;
    for (int i = 0; i < kN; ++i) win[size_t(i)] = float(0.5 - 0.5 * std::cos(2 * pi * i / kN));
    const int nc = mix.numChannels();
    int used = 0;
    for (int64_t s = 0; s + kN <= mix.frames; s += kN) {
        double ms = 0;
        for (int i = 0; i < kN; ++i) {
            float v = 0;
            for (int c = 0; c < nc; ++c) v += mix.channel(c)[s + i];
            v /= float(nc);
            ms += double(v) * v;
            buf[size_t(i)] = std::complex<float>(v * win[size_t(i)], 0.0f);
        }
        if (ms / kN < 1e-6) continue;  // por debajo de -60 dBFS: no cuenta
        restore::fft(buf.data(), kN, false);
        for (int k = 0; k <= kN / 2; ++k) power[size_t(k)] += double(std::norm(buf[size_t(k)]));
        ++used;
    }
    if (used == 0) return a;
    double band[kMasterBands] = {};
    const double binHz = double(mix.sampleRate) / kN;
    for (int b = 0; b < kMasterBands; ++b) {
        const double lo = kMasterBandHz[b] / std::sqrt(2.0), hi = kMasterBandHz[b] * std::sqrt(2.0);
        double e = 0;
        for (int k = 1; k <= kN / 2; ++k) {
            const double f = k * binHz;
            if (f >= lo && f < hi) e += power[size_t(k)];
        }
        band[b] = 10.0 * std::log10(std::max(e, 1e-20));
    }
    for (int b = 0; b < kMasterBands; ++b) a.bandDb[b] = band[b] - band[4];
    // Pendiente por minimos cuadrados entre 125 Hz y 8 kHz (bandas 1..7).
    double sx = 0, sy = 0, sxx = 0, sxy = 0;
    int n = 0;
    for (int b = 1; b <= 7; ++b) {
        const double x = std::log2(kMasterBandHz[b] / 1000.0), y = a.bandDb[b];
        sx += x;
        sy += y;
        sxx += x * x;
        sxy += x * y;
        ++n;
    }
    a.slope = (n * sxy - sx * sy) / (n * sxx - sx * sx);
    return a;
}

std::shared_ptr<AudioBuffer> applyChain(const AudioBuffer& in, const std::vector<Effect>& chain, double bpm,
                                        float* maxGrDb, const std::atomic<bool>* cancel) {
    auto out = std::make_shared<AudioBuffer>();
    out->allocate(2, in.frames, in.sampleRate);
    std::vector<std::unique_ptr<FxProcessor>> procs;
    int lat = 0;
    for (const Effect& e : chain) {
        auto p = createFxProcessor(e.type, in.sampleRate);
        if (!p) continue;
        p->reset();
        lat += p->latency();
        procs.push_back(std::move(p));
    }
    std::vector<const FxParams*> params;
    for (const Effect& e : chain)
        if (e.type < FxType::Count) params.push_back(&e.params);
    FxContext ctx{bpm};
    constexpr int kBlk = 2048;
    std::vector<float> L(kBlk), R(kBlk);
    const int64_t total = in.frames + lat;
    float gr = 0.0f;
    const float* srcL = in.channel(0);
    const float* srcR = in.numChannels() > 1 ? in.channel(1) : in.channel(0);
    for (int64_t pos = 0; pos < total; pos += kBlk) {
        if (cancel && cancel->load()) return nullptr;
        pulse();
        const int n = int(std::min<int64_t>(kBlk, total - pos));
        for (int i = 0; i < n; ++i) {
            const int64_t s = pos + i;
            L[size_t(i)] = s < in.frames ? srcL[s] : 0.0f;
            R[size_t(i)] = s < in.frames ? srcR[s] : 0.0f;
        }
        for (size_t k = 0; k < procs.size(); ++k) procs[k]->process(L.data(), R.data(), n, *params[k], ctx);
        if (!procs.empty()) gr = std::min(gr, procs.back()->takeGainReductionDb());
        for (int i = 0; i < n; ++i) {
            const int64_t d = pos + i - lat;  // se descarta la latencia: salida alineada
            if (d < 0 || d >= in.frames) continue;
            out->channels[0][size_t(d)] = L[size_t(i)];
            out->channels[1][size_t(d)] = R[size_t(i)];
        }
    }
    if (maxGrDb) *maxGrDb = gr;
    return out;
}

MasterPlan planMaster(const AudioBuffer& mix, const MasterSettings& s, double bpm, const std::atomic<bool>* cancel,
                      std::atomic<double>* progress) {
    MasterPlan plan;
    auto prog = [&](double f) {
        if (progress) progress->store(f);
    };
    prog(0.02);
    plan.before = analyzeMaster(mix);
    if (plan.before.silent) {
        plan.error = "La mezcla está en silencio (o casi): no hay nada que masterizar.";
        return plan;
    }
    prog(0.15);

    // 1. EQ: subgraves fuera y correccion tonal suave.
    Effect eq;
    eq.type = FxType::Eq;
    eq.params = fxDefaults(FxType::Eq);
    eq.params[fxp::EqHpf] = 25.0f;
    eq.params[fxp::EqLsF] = 150.0f;
    eq.params[fxp::EqHsF] = 5000.0f;
    if (s.tonal) {
        const double diff = plan.before.slope - kTargetSlope;  // > 0: mas brillante que la referencia
        if (std::fabs(diff) > kSlopeTolerance) {
            const double corr = -(diff - std::copysign(kSlopeTolerance, diff)) * 0.5;  // dB/oct a corregir
            plan.highShelfDb = std::clamp(2.5 * corr, -kMaxShelfDb, kMaxShelfDb);
            plan.lowShelfDb = std::clamp(-2.5 * corr, -kMaxShelfDb, kMaxShelfDb);
            plan.highShelfDb = std::round(plan.highShelfDb * 10.0) / 10.0;
            plan.lowShelfDb = std::round(plan.lowShelfDb * 10.0) / 10.0;
        }
    }
    eq.params[fxp::EqLsG] = float(plan.lowShelfDb);
    eq.params[fxp::EqHsG] = float(plan.highShelfDb);
    plan.chain.push_back(eq);

    // 2. Compresor de pegamento.
    if (s.glue) {
        Effect c;
        c.type = FxType::Compressor;
        c.params = fxDefaults(FxType::Compressor);
        plan.compThresholdDb = std::clamp(std::round(plan.before.loudBlockDb - 2.0), -60.0, 0.0);
        c.params[fxp::CompThr] = float(plan.compThresholdDb);
        c.params[fxp::CompRatio] = 1.5f;
        c.params[fxp::CompAtk] = 30.0f;
        c.params[fxp::CompRel] = 250.0f;
        c.params[fxp::CompKnee] = 6.0f;
        c.params[fxp::CompMakeup] = 0.0f;
        c.params[fxp::CompMix] = 100.0f;
        plan.chain.push_back(c);
    }

    // Lo de antes del limitador se calcula una vez.
    auto pre = applyChain(mix, plan.chain, bpm, nullptr, cancel);
    if (!pre) {
        plan.error = "Cancelado";
        return plan;
    }
    prog(0.3);
    const double preLufs = integratedLoudness(*pre);

    // 3. Limitador true peak: ganancia por el metodo de la secante sobre la sonoridad medida.
    Effect lim;
    lim.type = FxType::TpLimiter;
    lim.params = fxDefaults(FxType::TpLimiter);
    lim.params[fxp::TpCeil] = float(std::clamp(s.ceilingDb, -6.0, 0.0));
    const double target = std::clamp(s.targetLufs, -30.0, -5.0);
    std::shared_ptr<AudioBuffer> best;
    double bestG = 0, bestL = -200, bestErr = 1e9;
    float bestGr = 0;
    auto eval = [&](double g, double& lufs, float& gr) -> std::shared_ptr<AudioBuffer> {
        lim.params[fxp::TpGain] = float(std::clamp(g, -24.0, 24.0));
        auto out = applyChain(*pre, {lim}, bpm, &gr, cancel);
        if (!out) return nullptr;
        lufs = integratedLoudness(*out);
        return out;
    };
    double g0 = std::clamp(target - preLufs, -24.0, 24.0), l0 = 0;
    float gr0 = 0;
    double g1 = 0;
    for (int it = 0; it < 8; ++it) {
        double g = it == 0 ? g0 : g1;
        double l = 0;
        float gr = 0;
        auto out = eval(g, l, gr);
        if (!out) {
            plan.error = "Cancelado";
            return plan;
        }
        prog(0.3 + 0.08 * (it + 1));
        const double err = std::fabs(l - target);
        if (err < bestErr) {
            bestErr = err;
            best = out;
            bestG = std::clamp(g, -24.0, 24.0);
            bestL = l;
            bestGr = gr;
        }
        if (err < 0.1) break;
        if (it == 0) {
            l0 = l;
            gr0 = gr;
            g1 = std::clamp(g0 + (target - l0), -24.0, 24.0);
            if (g1 == g0) break;  // en el tope
        } else {
            // Secante entre (g0,l0) y (g,l).
            const double slope = (l - l0) / (g - g0);
            double gn = std::fabs(slope) > 1e-3 ? g + (target - l) / slope : g + (target - l);
            gn = std::clamp(gn, -24.0, 24.0);
            g0 = g;
            l0 = l;
            if (std::fabs(gn - g) < 1e-3) break;
            g1 = gn;
        }
    }
    (void)gr0;
    lim.params[fxp::TpGain] = float(bestG);
    plan.chain.push_back(lim);
    plan.gainDb = bestG;
    plan.lufsAfter = bestL;
    plan.maxGrDb = bestGr;
    const LevelReport after = measureLevels(*best);
    plan.truePeakAfter = after.truePeakDb;
    plan.samplePeakAfter = after.samplePeakDb;
    prog(1.0);

    // Explicaciones.
    plan.notes.push_back(fmt2("Sonoridad: %.1f LUFS antes, %.1f LUFS después.", plan.before.lufs, plan.lufsAfter));
    plan.notes.push_back(fmt2("True peak: %.1f dBTP antes, %.1f dBTP después.", plan.before.truePeakDb, plan.truePeakAfter));
    plan.notes.push_back("EQ: corte de subgraves por debajo de 25 Hz.");
    if (s.tonal) {
        if (plan.lowShelfDb == 0.0 && plan.highShelfDb == 0.0)
            plan.notes.push_back(fmt1("Equilibrio tonal dentro de lo normal (pendiente %.1f dB/octava): sin corrección.",
                                      plan.before.slope));
        else
            plan.notes.push_back(fmt2("Corrección tonal suave: graves %+.1f dB, agudos %+.1f dB", plan.lowShelfDb,
                                      plan.highShelfDb) +
                                 fmt1(" (la mezcla tenía una pendiente de %.1f dB/octava).", plan.before.slope));
    }
    if (s.glue) plan.notes.push_back(fmt1("Compresor suave 1,5:1 con el umbral en %.0f dB.", plan.compThresholdDb));
    plan.notes.push_back(fmt2("Limitador true peak: %+.1f dB de entrada, techo %.1f dBTP.", plan.gainDb, s.ceilingDb));
    if (plan.maxGrDb < -6.0)
        plan.notes.push_back(fmt1("Aviso: el limitador llega a reducir %.1f dB. A este nivel la mezcla pierde pegada; "
                                  "prueba un objetivo menos fuerte.",
                                  -plan.maxGrDb));
    if (std::fabs(plan.lufsAfter - target) > 0.5)
        plan.notes.push_back(fmt2("Aviso: no se llega al objetivo (%.1f LUFS en vez de %.1f).", plan.lufsAfter, target));
    if (plan.before.truePeakDb > 0.0)
        plan.notes.push_back("La mezcla original pasaba de 0 dBTP: en un WAV de 16/24 bits se recortaba.");
    plan.ok = true;
    return plan;
}

}  // namespace surge
