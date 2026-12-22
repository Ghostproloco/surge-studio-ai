#include "dsp/instruments/inst_dsp.h"

#include "dsp/instruments/inst_engine.h"

namespace surge::inst {

const WaveBank& WaveBank::get() {
    static const WaveBank b;
    return b;
}

WaveBank::WaveBank() {
    // Un seno exacto de kSize puntos: el armonico h en el punto n es el punto (h*n) de la tabla.
    std::vector<float> s(kSize);
    for (int n = 0; n < kSize; ++n) s[size_t(n)] = float(std::sin(6.283185307179586 * n / kSize));
    for (int lv = 0; lv < kLevels; ++lv) {
        const int top = std::max(1, int(std::floor(kTopHarm / std::exp2(lv * 0.5) + 1e-6)));
        for (int w = 0; w < Count; ++w) {
            std::vector<double> acc(kSize, 0.0);
            for (int h = 1; h <= top; ++h) {
                double a = 0.0;
                switch (w) {
                    case Saw: a = 2.0 / (3.141592653589793 * h); break;
                    case Square: a = h % 2 ? 4.0 / (3.141592653589793 * h) : 0.0; break;
                    case Tri: a = h % 2 ? 8.0 / (9.869604401089358 * h * h) * (h % 4 == 1 ? 1.0 : -1.0) : 0.0; break;
                    default: a = 0.55 / std::pow(double(h), 1.6); break;
                }
                if (a == 0.0) continue;
                for (int n = 0; n < kSize; ++n) acc[size_t(n)] += a * s[size_t((h * n) & (kSize - 1))];
            }
            auto& t = t_[w][lv];
            t.resize(kSize + 1);
            for (int n = 0; n < kSize; ++n) t[size_t(n)] = float(acc[size_t(n)]);
            t[kSize] = t[0];
        }
    }
}

FxParamInfo par(const char* key, const char* name, const char* unit, float mn, float mx, float def, FxScale sc) {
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

FxParamInfo choice(const char* key, const char* name, const char* const* names, int count, int def) {
    FxParamInfo p = par(key, name, "", 0, float(count - 1), float(def), FxScale::Choice);
    p.choices = names;
    return p;
}

InstrumentPreset preset(const InstrumentInfo& info, const char* key, const char* name,
                        std::initializer_list<std::pair<const char*, float>> v) {
    InstrumentPreset out{info.type, key, name, {}};
    for (int i = 0; i < info.numParams; ++i) out.params[size_t(i)] = info.params[i].def;
    for (const auto& [k, x] : v)
        for (int i = 0; i < info.numParams; ++i)
            if (std::string(info.params[i].key) == k) out.params[size_t(i)] = std::clamp(x, info.params[i].min, info.params[i].max);
    return out;
}

}  // namespace surge::inst
