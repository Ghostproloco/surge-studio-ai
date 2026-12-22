#include "dsp/effects/fx_params.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace surge {

namespace {

const char* const kSyncChoices[] = {"Libre", "1/32", "1/16", "1/8 tresillo", "1/8", "1/8 con puntillo",
                                    "1/4", "1/4 con puntillo", "1/2", "1 compás"};
const char* const kDeEssModes[] = {"Solo agudos", "Señal completa"};
const char* const kSatTypes[] = {"Suave", "Cinta", "Válvula", "Dura"};
const char* const kSatOs[] = {"No", "2x", "4x"};
const char* const kKeys[] = {"Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si"};
const char* const kScales[] = {"Cromática", "Mayor", "Menor", "Menor armónica", "Pentatónica mayor",
                               "Pentatónica menor"};

FxParamInfo P(const char* key, const char* name, const char* unit, float mn, float mx, float def, FxScale sc) {
    FxParamInfo p{};
    p.key = key;
    p.name = name;
    p.unit = unit;
    p.min = mn;
    p.max = mx;
    p.def = def;
    p.scale = sc;
    return p;
}
FxParamInfo Off(FxParamInfo p, float offValue) {
    p.offValue = offValue;
    p.hasOff = true;
    return p;
}
FxParamInfo C(const char* key, const char* name, int count, int def, const char* const* choices) {
    FxParamInfo p = P(key, name, "", 0.0f, float(count - 1), float(def), FxScale::Choice);
    p.choices = choices;
    return p;
}

using S = FxScale;

const FxParamInfo kEq[] = {
    Off(P("hpf", "Corte de graves", "Hz", 20, 1000, 20, S::Log), 20),
    P("ls_freq", "Graves: frecuencia", "Hz", 30, 1000, 120, S::Log),
    P("ls_gain", "Graves: ganancia", "dB", -18, 18, 0, S::Linear),
    P("p1_freq", "Banda 1: frecuencia", "Hz", 40, 18000, 300, S::Log),
    P("p1_gain", "Banda 1: ganancia", "dB", -18, 18, 0, S::Linear),
    P("p1_q", "Banda 1: Q", "", 0.2f, 12, 1, S::Log),
    P("p2_freq", "Banda 2: frecuencia", "Hz", 40, 18000, 1500, S::Log),
    P("p2_gain", "Banda 2: ganancia", "dB", -18, 18, 0, S::Linear),
    P("p2_q", "Banda 2: Q", "", 0.2f, 12, 1, S::Log),
    P("p3_freq", "Banda 3: frecuencia", "Hz", 40, 18000, 5000, S::Log),
    P("p3_gain", "Banda 3: ganancia", "dB", -18, 18, 0, S::Linear),
    P("p3_q", "Banda 3: Q", "", 0.2f, 12, 1, S::Log),
    P("hs_freq", "Agudos: frecuencia", "Hz", 1000, 18000, 8000, S::Log),
    P("hs_gain", "Agudos: ganancia", "dB", -18, 18, 0, S::Linear),
    // Desde 200 Hz: los barridos de filtro (automatizacion) necesitan llegar abajo.
    Off(P("lpf", "Corte de agudos", "Hz", 200, 20000, 20000, S::Log), 20000),
    P("output", "Salida", "dB", -18, 18, 0, S::Linear),
};

const FxParamInfo kComp[] = {
    P("threshold", "Umbral", "dB", -60, 0, -18, S::Linear),
    P("ratio", "Ratio", ":1", 1, 20, 4, S::Log),
    P("attack", "Ataque", "ms", 0.1f, 100, 10, S::Log),
    P("release", "Liberación", "ms", 10, 1000, 120, S::Log),
    P("knee", "Rodilla", "dB", 0, 18, 6, S::Linear),
    P("makeup", "Ganancia de salida", "dB", 0, 24, 0, S::Linear),
    P("mix", "Mezcla", "%", 0, 100, 100, S::Linear),
};

const FxParamInfo kDeEss[] = {
    P("freq", "Frecuencia", "Hz", 2000, 12000, 6000, S::Log),
    P("threshold", "Umbral", "dB", -60, 0, -30, S::Linear),
    P("range", "Reducción máxima", "dB", 0, 24, 8, S::Linear),
    C("mode", "Modo", 2, 0, kDeEssModes),
    P("listen", "Escuchar sibilancia", "", 0, 1, 0, S::Toggle),
};

const FxParamInfo kGate[] = {
    P("threshold", "Umbral", "dB", -80, 0, -45, S::Linear),
    P("range", "Atenuación", "dB", 0, 80, 40, S::Linear),
    P("attack", "Ataque", "ms", 0.05f, 50, 1, S::Log),
    P("hold", "Mantener", "ms", 0, 500, 50, S::Linear),
    P("release", "Liberación", "ms", 5, 2000, 150, S::Log),
    P("hysteresis", "Histéresis", "dB", 0, 12, 4, S::Linear),
};

const FxParamInfo kRev[] = {
    P("size", "Tamaño", "%", 0, 100, 55, S::Linear),
    P("damping", "Amortiguación", "%", 0, 100, 45, S::Linear),
    P("predelay", "Pre-retardo", "ms", 0, 200, 15, S::Linear),
    P("width", "Anchura", "%", 0, 100, 100, S::Linear),
    Off(P("lowcut", "Corte de graves", "Hz", 20, 1000, 150, S::Log), 20),
    Off(P("highcut", "Corte de agudos", "Hz", 1000, 20000, 12000, S::Log), 20000),
    P("mix", "Mezcla", "%", 0, 100, 25, S::Linear),
};

const FxParamInfo kDly[] = {
    P("time", "Tiempo", "ms", 1, 2000, 375, S::Log),
    C("sync", "Sincronia", 10, 6, kSyncChoices),
    P("feedback", "Realimentación", "%", 0, 95, 35, S::Linear),
    P("pingpong", "Ping-pong", "", 0, 1, 0, S::Toggle),
    Off(P("lowcut", "Corte de graves", "Hz", 20, 2000, 200, S::Log), 20),
    Off(P("highcut", "Corte de agudos", "Hz", 1000, 20000, 6000, S::Log), 20000),
    P("mix", "Mezcla", "%", 0, 100, 25, S::Linear),
};

const FxParamInfo kSat[] = {
    P("drive", "Saturación", "dB", 0, 36, 6, S::Linear),
    C("type", "Tipo", 4, 0, kSatTypes),
    P("output", "Salida", "dB", -24, 12, 0, S::Linear),
    P("mix", "Mezcla", "%", 0, 100, 100, S::Linear),
    C("oversample", "Sobremuestreo", 3, 1, kSatOs),
};

const FxParamInfo kLim[] = {
    P("gain", "Ganancia de entrada", "dB", 0, 24, 0, S::Linear),
    P("ceiling", "Techo (pico de muestra)", "dBFS", -12, 0, -1, S::Linear),
    P("release", "Liberación", "ms", 1, 1000, 80, S::Log),
};

const FxParamInfo kTpLim[] = {
    P("gain", "Ganancia de entrada", "dB", -24, 24, 0, S::Linear),
    P("ceiling", "Techo true peak", "dBTP", -6, 0, -1, S::Linear),
    P("release", "Liberación", "ms", 10, 1000, 150, S::Log),
};

const FxParamInfo kTune[] = {
    C("key", "Tonalidad", 12, 9, kKeys),
    C("scale", "Escala", 6, 2, kScales),
    P("speed", "Velocidad de corrección", "ms", 0, 400, 10, S::Linear),
    P("amount", "Cantidad", "%", 0, 100, 100, S::Linear),
    P("mix", "Mezcla", "%", 0, 100, 100, S::Linear),
};

#define N(a) int(sizeof(a) / sizeof((a)[0]))
const FxInfo kInfos[] = {
    {FxType::Eq, "eq", "EQ paramétrico", "EQ", "Filtros de graves y agudos, dos estanterías y tres bandas", N(kEq), kEq,
     false},
    {FxType::Compressor, "compressor", "Compresor", "Comp", "Controla el rango dinámico", N(kComp), kComp, true},
    {FxType::DeEsser, "deesser", "De-esser", "De-ess", "Suaviza las eses y sibilancias", N(kDeEss), kDeEss, true},
    {FxType::Gate, "gate", "Puerta de ruido", "Puerta", "Atenúa el ruido entre frases", N(kGate), kGate, true},
    {FxType::Reverb, "reverb", "Reverb", "Reverb", "Sala artificial (red de filtros peine y pasatodo)", N(kRev),
     kRev, false},
    {FxType::Delay, "delay", "Delay", "Delay", "Ecos estéreo, libres o sincronizados al tempo", N(kDly), kDly, false},
    {FxType::Saturation, "saturation", "Saturación", "Satur", "Distorsión armónica suave a dura", N(kSat), kSat,
     false},
    {FxType::Limiter, "limiter", "Limitador", "Limit", "Techo de pico de muestra sin latencia", N(kLim), kLim, true},
    {FxType::Tune, "tune", "Afinación automática", "Tune", "Lleva la voz a la nota más cercana de la escala", N(kTune),
     kTune, false},
    {FxType::TpLimiter, "tp_limiter", "Limitador true peak", "TP Lim",
     "Techo true peak (sobremuestreo 4x) con 2 ms de anticipación, para mastering", N(kTpLim), kTpLim, true},
};
#undef N

}  // namespace

const FxInfo& fxInfo(FxType t) {
    static const FxInfo kPlugin{FxType::Plugin, "vst3", "Plugin VST3", "VST3", "Efecto de otro fabricante", 0, nullptr,
                                false};
    if (t == FxType::Plugin) return kPlugin;
    int i = std::clamp(int(t), 0, int(FxType::Count) - 1);
    return kInfos[i];
}

bool fxTypeFromKey(const std::string& key, FxType& out) {
    if (key == "vst3") {
        out = FxType::Plugin;
        return true;
    }
    for (const FxInfo& f : kInfos)
        if (key == f.key) {
            out = f.type;
            return true;
        }
    return false;
}

FxParams fxDefaults(FxType t) {
    FxParams p{};
    const FxInfo& f = fxInfo(t);
    for (int i = 0; i < f.numParams; ++i) p[size_t(i)] = f.params[i].def;
    return p;
}

float fxClampParam(FxType t, int index, float v) {
    const FxInfo& f = fxInfo(t);
    if (index < 0 || index >= f.numParams) return 0.0f;
    const FxParamInfo& p = f.params[index];
    if (!std::isfinite(v)) v = p.def;
    v = std::clamp(v, p.min, p.max);
    if (p.scale == FxScale::Choice || p.scale == FxScale::Toggle) v = std::round(v);
    return v;
}

static std::string fmt(const char* f, double v) {
    char b[64];
    std::snprintf(b, sizeof b, f, v);
    std::string s = b;
    for (char& c : s)
        if (c == '.') c = ',';
    return s;
}

std::string fxFormatParam(FxType t, int index, float v) {
    const FxInfo& f = fxInfo(t);
    if (index < 0 || index >= f.numParams) return "";
    const FxParamInfo& p = f.params[index];
    if (p.hasOff && std::fabs(v - p.offValue) < 1e-3f) return "Apagado";
    switch (p.scale) {
        case FxScale::Choice: {
            int i = std::clamp(int(std::lround(v)), 0, int(p.max));
            return p.choices ? p.choices[i] : std::to_string(i);
        }
        case FxScale::Toggle: return v >= 0.5f ? "Si" : "No";
        default: break;
    }
    std::string unit = p.unit;
    if (unit == "Hz") {
        if (v >= 1000.0f) return fmt(v >= 10000.0f ? "%.1f kHz" : "%.2f kHz", v / 1000.0);
        return fmt("%.0f Hz", v);
    }
    if (unit == "ms") return fmt(v < 10.0f ? "%.2f ms" : (v < 100.0f ? "%.1f ms" : "%.0f ms"), v);
    if (unit == "%") return fmt("%.0f %%", v);
    if (unit == ":1") return fmt("%.1f:1", v);
    if (unit == "dB" || unit == "dBFS" || unit == "dBTP") return fmt("%.1f ", v) + unit;
    return fmt("%.2f", v);
}

double delaySyncBeats(int choice) {
    switch (choice) {
        case 1: return 0.125;
        case 2: return 0.25;
        case 3: return 0.5 * 2.0 / 3.0;
        case 4: return 0.5;
        case 5: return 0.75;
        case 6: return 1.0;
        case 7: return 1.5;
        case 8: return 2.0;
        case 9: return 4.0;
        default: return 0.0;
    }
}

double fxTailSeconds(FxType t, const FxParams& p, double bpm) {
    using namespace fxp;
    switch (t) {
        case FxType::Plugin: return 2.0;  // la cola real la conoce el plugin (ver PluginFx)
        case FxType::Reverb: {
            // Tiempo hasta -60 dB del filtro peine mas largo (aproximacion por arriba).
            const double fb = 0.7 + 0.28 * double(std::clamp(p[RevSize], 0.0f, 100.0f)) / 100.0;
            const double loops = -3.0 / std::log10(fb);
            return std::min(30.0, loops * (1617.0 / 44100.0) + double(p[RevPre]) / 1000.0 + 0.05);
        }
        case FxType::Delay: {
            int sync = int(std::lround(p[DlySync]));
            double sec = sync > 0 ? delaySyncBeats(sync) * 60.0 / (bpm > 0 ? bpm : 120.0) : double(p[DlyTime]) / 1000.0;
            const double fb = std::clamp(double(p[DlyFb]) / 100.0, 0.0, 0.95);
            const double repeats = fb > 0.001 ? std::ceil(-3.0 / std::log10(fb)) : 1.0;
            return std::min(30.0, sec * (repeats + 1.0));
        }
        case FxType::Compressor:
        case FxType::Gate:
        case FxType::Limiter:
        case FxType::TpLimiter:
        case FxType::DeEsser: return 0.0;
        default: return 0.0;
    }
}

}  // namespace surge
