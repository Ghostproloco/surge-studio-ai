#include "services/producer/mix_moves.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "dsp/pitch/pitch.h"
#include "engine/timeline/clip_grid.h"
#include "engine/timeline/edit_time.h"
#include "services/compose/compose.h"
#include "services/producer/language_internal.h"
#include "services/smartedit/smart_edit.h"

namespace surge::moves {

namespace {

using lang::clock, lang::decibels, lang::inQuotes, lang::spoken, lang::Strs;

const Result kNoTrack{false, "Esa pista ya no está."}, kFull{false, "No caben más efectos en esa pista."};

bool isFx(const Effect& e, const std::string& fx) { return fx == "todos" || fx == fxInfo(e.type).key || (fx == "limiter" && e.type == FxType::TpLimiter); }
bool fxBus(const Project& p, const std::string& busId, const std::string& fx) {
    const Bus* b = p.findBus(busId);
    return b && std::any_of(b->inserts.begin(), b->inserts.end(), [&](const Effect& e) { return (e.type == FxType::Reverb || e.type == FxType::Delay) && isFx(e, fx); });
}

// ---- Ecualizador ----

struct Band {
    int freq, gain, q;  // sus parámetros; q < 0: estantería
};
constexpr Band kLow{fxp::EqLsF, fxp::EqLsG, -1}, kHigh{fxp::EqHsF, fxp::EqHsG, -1};
constexpr Band kPeaks[] = {{fxp::EqP1F, fxp::EqP1G, fxp::EqP1Q}, {fxp::EqP2F, fxp::EqP2G, fxp::EqP2Q}, {fxp::EqP3F, fxp::EqP3G, fxp::EqP3Q}};

// Dónde está cada cualidad del sonido. 'side': -1 estantería de graves, +1 de agudos, 0 campana.
struct Zone {
    const char *quality, *name;
    int side;
    float hz, q;
    double part = 1;  // qué parte de los dB le toca
};
constexpr Zone kZones[] = {{"brillo", "brillo", 1, 9000, 0},      {"agudos", "agudos", 1, 6000, 0},         {"graves", "graves", -1, 100, 0},       {"cuerpo", "cuerpo", 0, 200, 0.9f},
                           {"barro", "barro", 0, 320, 1},         {"caja", "sonido a caja", 0, 650, 1.2f},  {"medios", "medios", 0, 1000, 0.7f},    {"presencia", "presencia", 0, 3000, 0.9f},
                           {"dureza", "dureza", 0, 3800, 1.4f},   {"pegada", "pegada", -1, 70, 0},          {"pegada", "pegada", 0, 4000, 1, 0.6}};
constexpr float kMaxBand = 12;

bool filtered(const Effect& e) { return e.type == FxType::Eq && e.params[fxp::EqLpf] <= 4000; }  // un teléfono o debajo del agua
bool idle(const Effect& e, const Band& b) { return std::fabs(e.params[size_t(b.gain)]) < 0.05f; }
bool near(const Effect& e, const Band& b, const Zone& z, double octaves) { return std::fabs(std::log2(e.params[size_t(b.freq)] / z.hz)) <= octaves; }

std::vector<Band> bandsFor(const Zone& z) {
    if (z.side) return {z.side < 0 ? kLow : kHigh};
    return {std::begin(kPeaks), std::end(kPeaks)};
}

// ---- Automatización ----

using Curve = std::vector<std::pair<double, double>>;  // (0..1, dB)

double curveAt(const Curve& c, double x) {
    for (size_t i = 1; i < c.size(); ++i)
        if (x <= c[i].first) {
            const double w = c[i].first - c[i - 1].first;
            return w > 0 ? c[i - 1].second + (c[i].second - c[i - 1].second) * (x - c[i - 1].first) / w : c[i].second;
        }
    return c.back().second;
}

// Suma 'curve' al volumen de la pista entre 'from' y 'to'. Fuera no cambia nada: a cada lado hay una rampa de 5 ms. 'end': lo que siga se queda como acabe.
void offset(Track& t, int sampleRate, const Span& s, const Curve& curve, bool end = false) {
    const std::vector<AutoPoint> was = t.volumeAuto;
    const int64_t edge = std::max<int64_t>(1, int64_t(edit::kAutoStepSec * sampleRate));
    std::set<int64_t> inside = {s.from, std::max(s.from, end ? s.to : s.to - edge)};
    for (const AutoPoint& a : was)
        if (a.pos >= s.from && a.pos < s.to) inside.insert(a.pos);
    for (const auto& [x, db] : curve)
        if (x > 0 && x < 1) inside.insert(s.from + int64_t(x * double(s.to - s.from)));
    std::vector<AutoPoint> v;
    for (const AutoPoint& a : was)
        if (a.pos < s.from - edge) v.push_back(a);
    if (s.from > 0) v.push_back({std::max<int64_t>(0, s.from - edge), automationDbAt(was, std::max<int64_t>(0, s.from - edge))});
    for (const int64_t at : inside) {
        const double more = curveAt(curve, double(at - s.from) / double(std::max<int64_t>(1, s.to - s.from)));
        v.push_back({at, more <= -40 ? kAutoMinDb : std::clamp(float(automationDbAt(was, at) + more), kAutoMinDb, kAutoMaxDb)});
    }
    if (!end) {
        v.push_back({s.to, automationDbAt(was, s.to)});
        for (const AutoPoint& a : was)
            if (a.pos > s.to) v.push_back(a);
    }
    t.volumeAuto = std::move(v);
}
bool sounds(const Track& t, const Span& s) {
    return std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return !c.muted && c.start < s.to && c.end() > s.from; });
}

}  // namespace

std::string fxName(const std::string& fx) {
    static const std::map<std::string, const char*> k = {{"reverb", "reverb"}, {"delay", "eco"}, {"compressor", "compresor"}, {"eq", "ecualizador"}, {"deesser", "de-esser"}, {"gate", "puerta de ruido"}, {"saturation", "saturación"}, {"limiter", "limitador"}, {"tune", "autotune"}, {"todos", "efectos"}, {"vst3", "plugin"}};
    return k.count(fx) ? k.at(fx) : fx;
}
std::string qualityName(const std::string& quality) {
    for (const Zone& z : kZones)
        if (quality == z.quality) return z.name;
    return quality;
}

// ----------------------------------------------------------------------------------------------------------------- Efectos

std::vector<std::string> fxOf(const Project& p, const Track& t) {
    Strs v;
    const auto add = [&](const std::string& key) {
        if (std::find(v.begin(), v.end(), key) == v.end()) v.push_back(key);
    };
    for (const Effect& e : t.inserts) add(e.type == FxType::TpLimiter ? "limiter" : fxInfo(e.type).key);
    for (const Send& s : t.sends)
        for (const char* fx : {"reverb", "delay"})
            if (s.levelDb > kAutoMinDb && fxBus(p, s.busId, fx)) add(fx);
    return v;
}

Result removeFx(Project& p, const std::string& trackId, const std::string& fx) {
    Track* t = p.findTrack(trackId);
    if (!t) return kNoTrack;
    Strs ids;
    for (const Effect& e : t->inserts)
        if (isFx(e, fx)) ids.push_back(e.id);
    const size_t sent = std::erase_if(t->sends, [&](const Send& s) { return fxBus(p, s.busId, fx); });
    for (const std::string& id : ids) edit::removeEffect(p, id);
    if (ids.empty() && !sent) return {false, inQuotes(t->name) + (fx == "todos" ? " no tiene ningún efecto." : " no tiene " + fxName(fx) + ".")};
    return {true, inQuotes(t->name) + (fx == "todos" ? " se queda sin efectos." : " ya no tiene " + fxName(fx) + ".")};
}

Result bypassFx(Project& p, const std::string& trackId, const std::string& fx, bool off) {
    Track* t = p.findTrack(trackId);
    if (!t) return kNoTrack;
    int found = 0, changed = 0;
    for (Effect& e : t->inserts)
        if (isFx(e, fx)) ++found, changed += e.enabled == off, e.enabled = !off;
    if (changed) return {true, inQuotes(t->name) + ": " + fxName(fx) + (off ? " apagado" : " encendido") + (found > 1 ? "s." : ".")};
    if (found) return {false, inQuotes(t->name) + (off ? " ya lo tiene apagado." : " ya lo tiene encendido.")};
    if (std::any_of(t->sends.begin(), t->sends.end(), [&](const Send& s) { return fxBus(p, s.busId, fx); })) return {false, "A " + inQuotes(t->name) + " le llega desde un bus: pídeme que la quite o que baje."};
    return {false, inQuotes(t->name) + " no tiene " + (fx == "todos" ? "ningún efecto." : fxName(fx) + ".")};
}

bool tuneToSong(const Project& p, Effect& e) {
    int key = 0;
    pitch::Scale scale = pitch::Scale::Minor;
    const bool known = pitch::parseKey(p.key, key, scale);
    if (known) e.params[fxp::TuneKey] = float(key);
    e.params[fxp::TuneScale] = float(int(known ? scale : pitch::Scale::Chromatic));
    return known;
}

Result nudgeFx(Project& p, const std::string& trackId, const std::string& fx, double steps) {
    using namespace fxp;
    struct Knob {
        FxType type;
        int param;
        double step;
    };
    static const Knob knobs[] = {{FxType::Reverb, RevMix, 8}, {FxType::Delay, DlyMix, 8}, {FxType::Compressor, CompThr, -3}, {FxType::DeEsser, DsRange, 3}, {FxType::Gate, GateThr, 3}, {FxType::Saturation, SatDrive, 3}, {FxType::Limiter, LimGain, 2}, {FxType::Tune, TuneAmount, 20}, {FxType::Tune, TuneSpeed, -15}};
    Track* t = p.findTrack(trackId);
    if (!t) return kNoTrack;
    Effect* e = nullptr;
    for (Effect& x : t->inserts)
        if (isFx(x, fx) && x.type != FxType::Plugin && x.type != FxType::TpLimiter) e = &x;
    std::string what;
    bool stuck = false;
    const auto moved = [&](const std::string& name, const std::string& value, bool changed) {
        if (changed) what += (what.empty() ? "" : ", ") + name + " " + value;
        else stuck = true;
    };
    if (e && e->type == FxType::Eq)
        for (const Band& b : {kLow, kPeaks[0], kPeaks[1], kPeaks[2], kHigh}) {
            float& g = e->params[size_t(b.gain)];
            const float now = std::clamp(float(g * (1 + 0.25 * steps)), -kMaxBand, kMaxBand);
            if (!idle(*e, b)) moved("banda de " + fxFormatParam(e->type, b.freq, e->params[size_t(b.freq)]), decibels(now), now != g), g = now;
        }
    else if (e)
        for (const Knob& k : knobs)
            if (k.type == e->type) {
                float& v = e->params[size_t(k.param)];
                const float now = fxClampParam(e->type, k.param, float(v + k.step * steps));
                moved(fxInfo(e->type).params[k.param].name, fxFormatParam(e->type, k.param, now), now != v), v = now;
                e->enabled = true;
            }
    for (Send& s : t->sends)
        if (fx != "todos" && fxBus(p, s.busId, fx)) {
            const float now = std::clamp(float(s.levelDb + 4 * steps), -40.0f, kAutoMaxDb);
            moved("envío", decibels(now), now != s.levelDb), s.levelDb = now;
        }
    if (what.empty()) return {false, inQuotes(t->name) + (stuck ? (steps > 0 ? " ya tiene todo el " : " ya tiene el mínimo de ") + fxName(fx) + (steps > 0 ? " posible." : ".") : " no tiene " + fxName(fx) + ".")};
    return {true, inQuotes(t->name) + ", " + fxName(fx) + ": " + what + "."};
}

Result setFx(Project& p, const std::string& trackId, const std::string& fx, const std::string& param, float value) {
    Track* t = p.findTrack(trackId);
    if (!t) return kNoTrack;
    for (auto e = t->inserts.rbegin(); e != t->inserts.rend(); ++e) {
        if (!isFx(*e, fx) || e->type == FxType::Plugin) continue;
        const FxInfo& in = fxInfo(e->type);
        for (int i = 0; i < in.numParams; ++i)
            if (param == in.params[i].key) {
                e->params[size_t(i)] = fxClampParam(e->type, i, value);
                return {true, inQuotes(t->name) + ", " + fxName(fx) + ": " + in.params[i].name + " " + fxFormatParam(e->type, i, e->params[size_t(i)]) + "."};
            }
        return {false, "Ese ajuste no existe en " + fxName(fx) + ": " + param};
    }
    return {false, inQuotes(t->name) + " no tiene " + fxName(fx) + "."};
}

Result copyFx(Project& p, const std::string& fromId, const std::string& toId) {
    const Track* from = p.findTrack(fromId);
    Track* to = p.findTrack(toId);
    if (!from || !to) return kNoTrack;
    if (from == to) return {false, "Es la misma pista."};
    if (from->inserts.empty() && from->sends.empty()) return {false, inQuotes(from->name) + " no tiene efectos que copiar."};
    std::vector<Effect> chain = edit::cloneChain(from->inserts);
    for (Effect& e : chain) e.sidechain.clear();   // a quién escucha un compresor es cosa de cada pista
    Strs old;
    for (const Effect& e : to->inserts) old.push_back(e.id);
    for (const std::string& id : old) edit::removeEffect(p, id);
    to->inserts = std::move(chain);
    to->sends = from->sends;
    return {true, inQuotes(to->name) + " lleva ahora los mismos efectos que " + inQuotes(from->name) + "."};
}

// ------------------------------------------------------------------------------------------------------------ Instrumentos

std::string nameWithSound(const std::string& name, const std::string& sound) {
    const auto known = [](const std::string& x) {   // un sonido de los del programa, o "SURGE Synth 3"
        for (int k = 0; k < int(InstrumentType::Count); ++k) {
            const InstrumentInfo& in = instrumentInfo(InstrumentType(k));
            const std::string bare = in.name;
            if (x.rfind(bare, 0) == 0 && x.find_first_not_of(" 0123456789", bare.size()) == std::string::npos) return true;
            for (const InstrumentPreset& q : instrumentPresets(in.type))
                if (x == q.name) return true;
        }
        return false;
    };
    static const std::string dot = " · ";
    if (known(name)) return sound;
    for (const char* piece : {"Bombo", "Caja y palmas", "Charles", "Percusión", "Transiciones", "Ambiente"})   // con un kit no lo dicen: ya se sabe qué son
        if (name == piece) {
            for (InstrumentType kit : {InstrumentType::Kit, InstrumentType::Drums, InstrumentType::Fx})
                if (sound == instrumentInfo(kit).name || std::any_of(instrumentPresets(kit).begin(), instrumentPresets(kit).end(), [&](const InstrumentPreset& q) { return sound == q.name; })) return name;
            return name + dot + sound;
        }
    if (const size_t at = name.rfind(dot); at != std::string::npos) return known(name.substr(at + dot.size())) ? name.substr(0, at + dot.size()) + sound : name;
    for (int k = 0; k < int(compose::PartKind::Count); ++k)
        if (name == compose::partKindName(compose::PartKind(k))) return name + dot + sound;
    return name;
}

Result setInstrument(Project& p, const std::string& trackId, const std::string& words) {
    Track* t = p.findTrack(trackId);
    if (!t) return kNoTrack;
    if (!t->isInstrument()) return {false, inQuotes(t->name) + " es audio grabado: no se le puede cambiar el instrumento."};
    InstrumentType type = InstrumentType::Synth;
    const InstrumentPreset* sound = nullptr;
    if (!findInstrument(words, type, sound)) return {false, "No hay un instrumento que se llame " + inQuotes(words) + "."};
    const std::string now = sound ? sound->name : instrumentInfo(type).name, was = t->name;
    t->instrument.type = type;
    t->instrument.params = sound ? sound->params : instrumentDefaults(type);
    t->name = nameWithSound(was, now);
    return {true, inQuotes(was) + " suena ahora con " + now + (t->name == was ? "." : ", y se llama " + inQuotes(t->name) + ".")};
}

// ------------------------------------------------------------------------------------------------------------------- Color

Result shape(Project& p, const std::string& trackId, const std::string& quality, double db) {
    Track* t = p.findTrack(trackId);
    if (!t && !trackId.empty()) return kNoTrack;
    const std::string who = t ? inQuotes(t->name) : "La mezcla";
    std::vector<Effect> chain = t ? t->inserts : p.masterInserts;
    // Un ecualizador nuevo va al final; en la mezcla, antes de lo que puso el mastering.
    const auto fresh = [&]() -> Effect* {
        const std::string id = edit::addEffect(chain, FxType::Eq);
        if (id.empty()) return nullptr;
        size_t at = chain.size() - 1;
        if (!t)
            for (size_t i = 0; i < at; ++i)
                if (std::find(p.mastering.fxIds.begin(), p.mastering.fxIds.end(), chain[i].id) != p.mastering.fxIds.end()) at = i;
        std::rotate(chain.begin() + long(at), chain.end() - 1, chain.end());
        return &chain[at];
    };
    const auto keep = [&](const std::string& text) {
        (t ? t->inserts : p.masterInserts) = chain;
        return Result{true, text};
    };
    const auto filter = std::find_if(chain.begin(), chain.end(), filtered);
    if (quality == "normal") {
        if (filter == chain.end()) return {false, who + " ya suena sin filtros."};
        chain.erase(filter);
        return keep(who + " vuelve a sonar normal.");
    }
    if (quality == "telefono" || quality == "agua") {
        Effect* e = filter != chain.end() ? &*filter : fresh();
        if (!e) return kFull;
        const bool phone = quality == "telefono";
        e->params = fxDefaults(FxType::Eq);
        e->params[fxp::EqHpf] = phone ? 350.0f : 20.0f, e->params[fxp::EqLpf] = phone ? 3400.0f : 500.0f;
        if (phone) e->params[fxp::EqP2F] = 1500, e->params[fxp::EqP2G] = 5, e->params[fxp::EqP2Q] = 0.8f;
        return keep(who + (phone ? " suena como por teléfono." : " suena como debajo del agua."));
    }
    std::string name;
    bool stuck = false, changed = false;
    float now = 0;
    for (const Zone& z : kZones) {
        if (quality != z.quality) continue;
        name = z.name;
        // Primero la banda que ya está en esa zona; si no, una sin usar; si no, otro ecualizador.
        Effect* eq = nullptr;
        Band band = bandsFor(z)[0];
        for (const bool busy : {true, false})
            for (Effect& e : chain)
                for (const Band& b : bandsFor(z))
                    if (!eq && e.type == FxType::Eq && e.enabled && !filtered(e) && (t || std::find(p.mastering.fxIds.begin(), p.mastering.fxIds.end(), e.id) == p.mastering.fxIds.end()) && idle(e, b) != busy && (!busy || near(e, b, z, z.side ? 1.0 : 0.35)))
                        eq = &e, band = b;
        if (!eq) eq = fresh();
        if (!eq) return kFull;
        if (idle(*eq, band)) {
            eq->params[size_t(band.freq)] = z.hz;
            if (band.q >= 0) eq->params[size_t(band.q)] = z.q;
        }
        float& g = eq->params[size_t(band.gain)];
        const float next = std::clamp(float(g + db * z.part), -kMaxBand, kMaxBand);
        if (next == g) stuck = true;
        else changed = true;
        g = next;
        if (z.part == 1) now = next;
    }
    if (name.empty()) return {false, "No sé qué es «" + quality + "» en el sonido."};
    if (!changed && stuck) return {false, who + (db > 0 ? " ya tiene todo el " : " ya tiene quitado todo el ") + name + " que se puede."};
    return keep(who + ": " + name + " " + decibels(now) + ".");
}

Result duck(Project& p, const std::string& trackId, const std::string& sourceId) {
    Track* t = p.findTrack(trackId);
    const Track* source = p.findTrack(sourceId);
    if (!t || !source) return kNoTrack;
    if (t == source) return {false, "Una pista no se puede apartar de sí misma."};
    for (const Effect& e : t->inserts)
        if (e.enabled && e.sidechain == sourceId) return {false, inQuotes(t->name) + " ya se aparta cuando suena " + inQuotes(source->name) + "."};
    const std::vector<Effect> before = t->inserts;
    const std::string id = edit::addEffect(t->inserts, FxType::Compressor);
    if (id.empty()) return kFull;
    if (!edit::setSidechain(p, id, sourceId)) {
        t->inserts = before;
        return {false, "No se puede: " + inQuotes(source->name) + " ya depende de " + inQuotes(t->name) + "."};
    }
    FxParams& v = t->inserts.back().params;
    v[fxp::CompThr] = -28, v[fxp::CompRatio] = 5, v[fxp::CompAtk] = 1, v[fxp::CompRel] = 120, v[fxp::CompKnee] = 4;
    return {true, inQuotes(t->name) + " baja un momento cada vez que suena " + inQuotes(source->name) + "."};
}

// ------------------------------------------------------------------------------------------------------- Partes de la canción

Result gain(Project& p, const std::string& trackId, const std::vector<Span>& where, double db) {
    int tracks = 0;
    for (Track& t : p.tracks) {
        if (!trackId.empty() && t.id != trackId) continue;
        bool any = false;
        for (const Span& s : where)
            if (s.to > s.from && sounds(t, s)) offset(t, p.sampleRate, s, {{0, db}, {1, db}}), any = true;
        tracks += any;
    }
    if (tracks) return {true, db <= -40 ? "En silencio en ese trozo." : decibels(db) + " en ese trozo."};
    return {false, trackId.empty() ? "Ahí no suena nada." : "Esa pista no suena en esa parte."};
}

Result restore(Project& p, const std::string& trackId, const std::vector<Span>& where) {
    int back = 0, tracks = 0;
    for (Track& t : p.tracks) {
        if (!trackId.empty() && t.id != trackId) continue;
        ++tracks;
        for (const Span& s : where) {
            if (s.to <= s.from || t.volumeAuto.empty()) continue;
            // Callado es callado de punta a punta: un fundido o un corte de un compás no se tocan.
            float most = kAutoMinDb;
            for (int k = 0; k <= 16; ++k) most = std::max(most, automationDbAt(t.volumeAuto, s.from + int64_t(double(s.to - s.from - 1) * (0.02 + 0.96 * k / 16))));
            if (most > -40) continue;
            const float was = s.from > 0 ? automationDbAt(t.volumeAuto, std::max<int64_t>(0, s.from - int64_t(edit::kAutoStepSec * p.sampleRate))) : 0.0f;
            offset(t, p.sampleRate, s, {{0, (was > -40 ? was : 0.0f) - most}, {1, (was > -40 ? was : 0.0f) - most}});
            ++back;
        }
    }
    return back ? Result{true, "Vuelve a sonar."} : Result{false, tracks ? "Ahí no estaba en silencio." : "No encuentro esa pista."};
}

Result ramp(Project& p, const std::string& trackId, const Span& s, double fromDb, double toDb) {
    int tracks = 0;
    for (Track& t : p.tracks)
        if ((trackId.empty() || t.id == trackId) && s.to > s.from && sounds(t, s)) offset(t, p.sampleRate, s, {{0, fromDb}, {1, toDb}}), ++tracks;
    return tracks ? Result{true, "De " + decibels(fromDb) + " a " + decibels(toDb) + "."} : Result{false, "Ahí no suena nada."};
}

namespace {
// La sonoridad baja como un fundido de verdad: despacio al principio y deprisa al final.
const Curve kAway = {{0, 0}, {0.25, -2.5}, {0.5, -6}, {0.75, -12}, {0.9, -20}, {1, -60}};
}  // namespace

Result fadeOut(Project& p, double seconds) {
    const int64_t end = p.contentEnd();
    if (end <= 0) return {false, "La canción está vacía."};
    const Span s{std::max<int64_t>(0, end - int64_t(seconds * p.sampleRate)), end};
    for (Track& t : p.tracks)
        if (sounds(t, s)) offset(t, p.sampleRate, s, kAway, true);
    return {true, "La canción se apaga en los últimos " + spoken(seconds) + " segundos."};
}

Result fadeIn(Project& p, double seconds) {
    const int64_t end = p.contentEnd();
    if (end <= 0) return {false, "La canción está vacía."};
    Curve in;
    for (auto it = kAway.rbegin(); it != kAway.rend(); ++it) in.push_back({1 - it->first, it->second});
    const Span s{0, std::min(end, int64_t(seconds * p.sampleRate))};
    for (Track& t : p.tracks)
        if (sounds(t, s)) offset(t, p.sampleRate, s, in);
    return {true, "La canción entra poco a poco en " + spoken(seconds) + " segundos."};
}

Span audible(const Project& p, const MediaPool& pool) {
    Span all{INT64_MAX, 0};
    for (const Track& t : p.tracks) {
        if (t.mute) continue;
        for (const Clip& c : t.clips) {
            if (c.muted) continue;
            Span s{INT64_MAX, 0};
            if (c.midi) {
                for (const MidiNote& n : c.notes)
                    if (const int64_t at = c.start - c.offset + n.start; at >= c.start && at < c.end()) s.from = std::min(s.from, at), s.to = std::max(s.to, std::min(c.end(), at + n.length));
            } else if (const auto m = pool.get(c.mediaId); m && m->buffer) {
                const std::vector<float> x = smartedit::monoOf(*m->buffer, c.offset, c.length);
                const auto r = smartedit::soundRegions(x.data(), int64_t(x.size()), m->buffer->sampleRate, {});
                if (!r.empty()) s = {c.start + r.front().start, c.start + r.back().end};
            } else {
                s = {c.start, c.end()};  // sin su audio no se puede saber
            }
            if (s.to > s.from) all = {std::min(all.from, s.from), std::max(all.to, s.to)};
        }
    }
    return all.to > all.from ? all : Span{};
}

int64_t headRoom(const Project& p, int64_t firstSound) {
    const double bar = p.samplesPerBar(), slack = 0.06 * p.sampleRate;
    const int64_t grid = int64_t(std::llround(std::floor((double(firstSound) + slack) / bar) * bar));
    // Va por compases si tiene notas o algo empieza justo en uno: quitando compases enteros, la cuadrícula sigue valiendo.
    const auto onBar = [&](int64_t at) { return at > 0 && std::fabs(double(at) - std::round(double(at) / bar) * bar) < slack; };
    const bool barred = onBar(firstSound) || std::any_of(p.tracks.begin(), p.tracks.end(), [&](const Track& t) {
        return (t.isInstrument() && !t.clips.empty()) || std::any_of(t.clips.begin(), t.clips.end(), [&](const Clip& c) { return !c.muted && onBar(c.start); });
    });
    const int64_t cut = barred ? grid : firstSound;
    return double(cut) < slack ? 0 : cut;
}

Result trimStart(Project& p, const MediaPool& pool) {
    const Span s = audible(p, pool);
    if (s.to <= s.from) return {false, "En la canción no suena nada."};
    const int64_t cut = headRoom(p, s.from);
    if (cut <= 0) return {false, double(s.from) < 0.5 * p.sampleRate ? "La canción ya empieza sin silencio." : "El silencio del principio no llega a un compás: si lo quito, la música se sale de sus compases."};
    if (!edit::deleteTime(p, 0, cut)) return {false, "No se ha podido quitar."};
    return {true, "Quitados " + spoken(double(cut) / p.sampleRate) + " segundos de silencio del principio."};
}

Result trimEnd(Project& p, const MediaPool& pool) {
    const Span s = audible(p, pool);
    if (s.to <= s.from) return {false, "En la canción no suena nada."};
    const int64_t before = p.contentEnd();
    Strs cut, gone;
    for (const Track& t : p.tracks)
        for (const Clip& c : t.clips)
            if (c.end() > s.to) (c.start >= s.to ? gone : cut).push_back(c.id);
    for (const std::string& id : cut) edit::trimClipEnd(p, id, s.to, INT64_MAX / 4);
    for (const std::string& id : gone) edit::removeClip(p, id);
    const double less = double(before - p.contentEnd()) / p.sampleRate;
    if (less < 0.05) {
        for (const Track& t : p.tracks)
            for (const Clip& c : t.clips)
                if (const auto m = c.midi || c.end() < p.contentEnd() ? nullptr : pool.get(c.mediaId); m && !m->buffer) return {false, "Lo último es «" + c.name + "», y no se encuentra su audio: búscalo o quítalo."};
        return {false, "La canción ya acaba sin silencio."};
    }
    return {true, "Quitados " + spoken(less) + " segundos de silencio del final: acaba en " + clock(double(p.contentEnd()) / p.sampleRate) + "."};
}

Result endWith(Project& p, const std::vector<std::string>& voices, int64_t to) {
    const double bar = p.samplesPerBar();
    const int64_t end = int64_t(std::llround(std::ceil(double(to) / bar - 0.05) * bar)), soft = std::min<int64_t>(int64_t(bar), 2 * p.sampleRate);
    Strs cut, gone;
    int64_t last = 0;
    for (const Track& t : p.tracks) {
        if (std::find(voices.begin(), voices.end(), t.id) != voices.end()) continue;
        for (const Clip& c : t.clips) {
            last = std::max(last, c.end());
            if (c.end() > end + soft) (c.start >= end ? gone : cut).push_back(c.id);
        }
    }
    if (last == 0) return {false, "No hay ninguna base debajo de la voz."};
    if (cut.empty() && gone.empty()) return {false, last < to - int64_t(bar) ? "La base acaba antes que la voz. Si es un bucle, elige su pista y pídeme que la repita hasta el final." : "La base ya dura lo que la voz."};
    for (const std::string& id : cut) {   // se apaga en el compás de después
        edit::trimClipEnd(p, id, end + soft, INT64_MAX / 4);
        if (Clip* c = p.findClip(id); c && !c->midi) c->fadeOut = std::min(soft, c->length);
    }
    for (const std::string& id : gone) edit::removeClip(p, id);
    return {true, "La base acaba ahora con la voz, en " + clock(double(p.contentEnd()) / p.sampleRate) + "."};
}

Result fill(Project& p, const std::string& trackId) {
    const Track* t = p.findTrack(trackId);
    if (!t) return {false, "No está esa pista"};
    const std::string name = inQuotes(t->name);
    std::vector<std::string> ids;
    int64_t from = INT64_MAX, to = 0, end = 0;
    for (const Track& x : p.tracks)
        for (const Clip& c : x.clips)
            if (x.id != trackId) end = std::max(end, c.end());
            else ids.push_back(c.id), from = std::min(from, c.start), to = std::max(to, c.end());
    if (ids.empty()) return {false, name + " está vacía"};
    if (to >= end) return {false, name + " ya llega hasta el final"};
    const int64_t period = edit::repeatPeriod(to - from, p.samplesPerBeat(), p.samplesPerBar(), 0);
    for (const std::string& id : edit::repeatClips(p, ids, int((end - to + period - 1) / period) + 1, period)) {
        const Clip* c = p.findClip(id);
        if (c->start >= end) {
            edit::removeClip(p, id);
        } else if (c->end() > end) {
            edit::trimClipEnd(p, id, end, c->offset + c->length);
            p.findClip(id)->fadeOut = std::max<int64_t>(p.findClip(id)->fadeOut, std::min<int64_t>(p.sampleRate / 100, end - c->start));
        }
    }
    return {true, name + " llega ahora hasta el final"};
}

}  // namespace surge::moves
