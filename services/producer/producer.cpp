#include "services/producer/producer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>
#include <tuple>

#include "dsp/effects/fx_params.h"

namespace surge {

bool findInstrument(const std::string& words, InstrumentType& type, const InstrumentPreset*& sound) {
    const auto split = [](std::string t) {
        std::vector<std::string> v;
        for (char& c : t)
            if (c == '_' || c == '-' || c == ',' || c == '.' || c == ':' || c == ';') c = ' ';
        std::istringstream in(t);
        for (std::string w; in >> w;)
            if (w != "de" && w != "del" && w != "la" && w != "el" && w != "un" && w != "una" && w != "con" && w != "y" && w != "surge") v.push_back(w);
        return v;
    };
    // "campanas" y "campana", "electricas" y "electrica": la s del plural no cuenta.
    const auto same = [](std::string a, std::string b) {
        if (a.size() > 3 && a.back() == 's') a.pop_back();
        if (b.size() > 3 && b.back() == 's') b.pop_back();
        return a == b || (a.size() >= 4 && b.rfind(a, 0) == 0);
    };
    // Los nombres de todos los días que aquí se llaman de otra manera.
    static const std::map<std::string, const char*> also = {{"bateria", "drums"}, {"caja de ritmos", "drums"}, {"sintetizador", "synth"}, {"sinte", "synth"}, {"teclado", "piano"}, {"teclas", "piano"}, {"bajo", "bajo electrico"}, {"rhodes", "piano electrico"},
                                                                {"guitarra espanola", "guitarra de nailon"}, {"guitarra clasica", "guitarra de nailon"}, {"violin", "cuerdas"}, {"violines", "cuerdas"}};
    const std::string plain = producerNormalize(words);
    const std::vector<std::string> asked = split(also.count(plain) ? also.at(plain) : plain);
    if (asked.empty()) return false;
    double best = 0;
    const auto offer = [&](const std::string& name, InstrumentType t, const InstrumentPreset* s, double extra) {
        const std::vector<std::string> has = split(producerNormalize(name));
        double score = has.size() == asked.size() ? 5 + extra : 0;  // el nombre entero gana a un trozo de otro más largo
        for (size_t i = 0; i < asked.size(); ++i) {
            const auto it = std::find_if(has.begin(), has.end(), [&](const std::string& h) { return same(asked[i], h); });
            if (it == has.end()) return;
            score += 10 + (size_t(it - has.begin()) == i ? 3 : 0) + (*it == asked[i] ? 1 : 0);
        }
        score -= double(has.size()) * 0.5;  // de dos que responden, el más corto: "piano" antes que "piano eléctrico"
        if (score > best) best = score, type = t, sound = s;
    };
    for (int k = 0; k < int(InstrumentType::Count); ++k) {
        const InstrumentInfo& in = instrumentInfo(InstrumentType(k));
        const std::vector<InstrumentPreset>& all = instrumentPresets(in.type);
        const InstrumentPreset* first = all.empty() ? nullptr : &all.front();
        offer(in.name, in.type, first, 1);  // el instrumento por su nombre: su primer sonido
        offer(in.key, in.type, first, 1);
        for (const InstrumentPreset& q : all) offer(q.name, in.type, &q, 0.5), offer(q.key, in.type, &q, 0);
    }
    return best > 0;
}

std::string producerNormalize(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    auto put = [&](char c) {
        if (c == ' ' && (out.empty() || out.back() == ' ')) return;
        out.push_back(c);
    };
    for (size_t i = 0; i < text.size(); ++i) {
        const unsigned char c = (unsigned char)text[i];
        if (c < 0x80) {
            if (std::isalnum(c))
                put(char(std::tolower(c)));
            else if (c == '-' || c == ',' || c == '.' || c == ':' || c == '#' || c == ';')
                put(char(c));
            else
                put(' ');
            continue;
        }
        if (c == 0xC3 && i + 1 < text.size()) {
            const unsigned char d = (unsigned char)text[i + 1];
            ++i;
            switch (d) {
                case 0xA1: case 0x81: case 0xA0: case 0x80: put('a'); break;
                case 0xA9: case 0x89: case 0xA8: case 0x88: put('e'); break;
                case 0xAD: case 0x8D: case 0xAC: case 0x8C: put('i'); break;
                case 0xB3: case 0x93: case 0xB2: case 0x92: put('o'); break;
                case 0xBA: case 0x9A: case 0xBC: case 0x9C: case 0xB9: case 0x99: put('u'); break;
                case 0xB1: case 0x91: put('n'); break;
                default: put(' ');
            }
            continue;
        }
        // Otro carácter UTF-8 (signos de apertura, comillas tipográficas, emojis...): separador.
        if (c >= 0xC0) {
            size_t n = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : 1;
            i += n;
        }
        put(' ');
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    return out;
}

// ---- Mezcla automática ----

TrackRole guessRoleFromName(const std::string& name) {
    const std::string n = " " + producerNormalize(name) + " ";
    auto has = [&](const char* w) { return n.find(w) != std::string::npos; };
    if (has("adlib") || has("ad lib")) return TrackRole::Adlibs;
    if (has("doble") || has("dbl") || has("double")) return TrackRole::Doubles;
    if (has("coro") || has("armon") || has("harm") || has("backing") || has("bvs")) return TrackRole::Harmonies;
    if (has("segunda voz") || has("2a voz")) return TrackRole::SecondVocal;
    if (has(" voz") || has("vocal") || has(" vox") || has("voice") || has("acapella") || has("lead")) return TrackRole::LeadVocal;
    if (has("bateria") || has("drum") || has(" kick") || has("bombo") || has("snare") || has(" hat")) return TrackRole::Drums;
    if (has(" bajo") || has(" bass") || has(" 808")) return TrackRole::Bass;
    if (has("beat") || has("instrumental") || has(" inst ") || has("pista ") || has(" base") || has("karaoke"))
        return TrackRole::Instrumental;
    if (has("ambiente") || has(" fx ") || has(" sfx")) return TrackRole::Ambience;
    return TrackRole::Other;
}

double autoMixTargetLufs(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return -19.0;
        case TrackRole::Instrumental: return -20.0;
        case TrackRole::SecondVocal: return -23.0;
        case TrackRole::Doubles: return -25.0;
        case TrackRole::Harmonies: return -26.0;
        case TrackRole::Adlibs: return -24.0;
        case TrackRole::Drums: return -22.0;
        case TrackRole::Bass: return -23.0;
        case TrackRole::Ambience: return -30.0;
        default: return -23.0;
    }
}

namespace {
const std::string kBeat = "@instrumental", kSung = "@voces";
const std::string kZones[] = {"1k:", "4k:"};   // donde van las palabras: las vocales y las consonantes

template <class T>
bool holds(const std::vector<T>& v, const T& x) { return std::find(v.begin(), v.end(), x) != v.end(); }

std::vector<std::string> together(const Project& p, const std::string& what) {
    std::vector<std::string> ids;
    if (what == kBeat) {
        for (const auto& [part, id] : p.beat.tracks)
            if (p.findTrack(id)) ids.push_back(id);
        if (const Track* t = p.findTrack(p.song.melodyId); t && t->isInstrument() && !ids.empty()) ids.push_back(t->id);   // la melodía de guía, hasta que alguien la cante
    } else if (what == kSung) {
        for (const auto& [part, id] : p.song.tracks)
            if (p.findTrack(id)) ids.push_back(id);
    } else {
        ids.push_back(what);
    }
    return ids;
}

bool sounds(const Track& t) {
    return !t.mute && std::any_of(t.clips.begin(), t.clips.end(), [](const Clip& c) { return !c.muted; });
}

float sendLevelFor(TrackRole r) {
    switch (r) {
        case TrackRole::LeadVocal: return -16.0f;
        case TrackRole::SecondVocal: return -16.0f;
        case TrackRole::Doubles: return -18.0f;
        case TrackRole::Harmonies: return -13.0f;
        case TrackRole::Adlibs: return -14.0f;
        default: return -18.0f;
    }
}
}  // namespace

AutoMixPrep prepareAutoMix(const Project& p) {
    AutoMixPrep prep;
    prep.planned = prep.before = p;
    Project& P = prep.planned;
    bool any = false;
    for (const Track& t : P.tracks) any = any || (!t.clips.empty() && !t.mute);
    if (!any) {
        prep.error = "No hay nada que mezclar: las pistas están vacías o en silencio.";
        return prep;
    }
    // 0) Pistas sin papel: se deduce del nombre (se puede cambiar después en el Inspector).
    for (Track& t : P.tracks) {
        if (t.role != TrackRole::Other || t.clips.empty()) continue;
        const TrackRole g = guessRoleFromName(t.name);
        if (g == TrackRole::Other) continue;
        t.role = g;
        prep.notes.push_back("«" + t.name + "»: por su nombre, es de " + trackRoleName(g) + ".");
    }
    const std::vector<std::string> beat = together(P, kBeat), sung = together(P, kSung);
    // 1) Cadena de voz en las voces de audio sin ningún efecto (si ya tienen, se respeta lo que hay).
    int chains = 0;
    for (Track& t : P.tracks) {
        if (t.clips.empty() || t.isInstrument() || !isVocalRole(t.role)) continue;
        if (!t.inserts.empty()) {
            if (!holds(sung, t.id)) prep.notes.push_back("«" + t.name + "» ya tenía efectos: los dejo como están.");
            continue;
        }
        if (edit::addVocalChain(t.inserts)) ++chains;
    }
    prep.dressed = chains > 0;
    if (chains) prep.notes.push_back("Cadena de voz en " + std::to_string(chains) + (chains == 1 ? " pista" : " pistas") + ": sin graves de más, eses suaves, compresor y algo de brillo.");
    // 2) Bus de reverb: se reutiliza uno con una reverb dentro; si no, se crea.
    std::vector<Track*> needSend;
    for (Track& t : P.tracks)
        if (!t.clips.empty() && isVocalRole(t.role) && !t.isInstrument() && t.sends.empty()) needSend.push_back(&t);
    if (!needSend.empty()) {
        std::string busId;
        for (const Bus& b : P.buses)
            for (const Effect& e : b.inserts)
                if (e.type == FxType::Reverb && busId.empty()) busId = b.id;
        if (busId.empty()) {
            busId = edit::addBus(P, "Reverb");
            if (Bus* b = P.findBus(busId)) {
                edit::addEffect(b->inserts, FxType::Reverb);
                b->inserts.back().params[fxp::RevMix] = 100;
                b->color = 0x2EC4B6;
                prep.notes.push_back("Una reverb común para las voces, en su propio canal.");
            } else {
                busId.clear();
                prep.notes.push_back("No caben más buses: las voces se quedan sin reverb.");
            }
        }
        if (!busId.empty()) {
            int n = 0;
            for (Track* t : needSend)
                if (edit::setSend(P, t->id, busId, sendLevelFor(t->role), false)) ++n;
            if (n) prep.notes.push_back("Un poco de reverb en " + std::to_string(n) + (n == 1 ? " voz." : " voces."));
        }
    }
    // 3) Dobles y armonías: si hay varias y están en el centro, se abren a los lados.
    for (TrackRole role : {TrackRole::Doubles, TrackRole::Harmonies}) {
        std::vector<Track*> same;
        for (Track& t : P.tracks)
            if (t.role == role && !t.clips.empty() && std::fabs(t.pan) < 1e-4f) same.push_back(&t);
        if (same.size() < 2) continue;
        const float width = role == TrackRole::Doubles ? 0.3f : 0.45f;
        for (size_t i = 0; i < same.size(); ++i) same[i]->pan = (i % 2 == 0 ? -width : width);
        prep.notes.push_back(std::string(trackRoleName(role)) + ", a izquierda y derecha.");
    }
    // 4) Lo que hay que medir. Los grupos, enteros; lo demás, pista a pista.
    const auto unit = [&](const std::string& key, TrackRole role, bool voice, std::vector<std::string> tracks) {
        if (std::any_of(tracks.begin(), tracks.end(), [&](const std::string& id) { return sounds(*P.findTrack(id)); })) prep.units.push_back({key, role, voice, std::move(tracks)});
    };
    unit(kBeat, TrackRole::Instrumental, false, beat);
    unit(kSung, TrackRole::LeadVocal, true, sung);
    for (const Track& t : P.tracks)
        if (!holds(beat, t.id) && !holds(sung, t.id)) unit(t.id, t.role, isVocalRole(t.role) && !t.isInstrument(), {t.id});
    const auto some = [&](bool voice) { return std::any_of(prep.units.begin(), prep.units.end(), [&](const AutoMixUnit& u) { return u.voice == voice; }); };
    for (const AutoMixUnit& u : prep.units) {
        prep.measure.push_back(u.key);
        if (some(true) && some(false))
            for (const std::string& z : kZones) prep.measure.push_back(z + u.key);
    }
    prep.ok = true;
    return prep;
}

Project autoMixSoloProject(const Project& planned, const std::string& what) {
    const bool vowels = what.rfind(kZones[0], 0) == 0, consonants = what.rfind(kZones[1], 0) == 0;
    const std::string key = vowels || consonants ? what.substr(kZones[0].size()) : what;
    const std::vector<std::string> ids = together(planned, key);
    const bool group = key == kBeat || key == kSung;
    Project s = planned;
    s.masterInserts.clear();
    s.masterVolumeDb = 0.0f;
    s.mastering = MasteringInfo{};
    for (Track& t : s.tracks) {
        const bool in = holds(ids, t.id);
        t.solo = false;
        t.mute = !in || (group && t.mute);
        if (group && in) continue;
        t.volumeDb = in ? 0.0f : t.volumeDb;
        if (in) t.volumeAuto.clear();
        t.sends.clear();
        t.outputBus.clear();
    }
    // Lo que no suena también cuesta calcularlo: se quita, salvo lo que mueve un compresor de lo que sí suena.
    std::vector<std::string> buses, keep = ids;
    for (size_t i = 0; i < keep.size(); ++i) {
        const Track* t = s.findTrack(keep[i]);
        if (!t) continue;
        std::vector<const std::vector<Effect>*> chains{&t->inserts};
        std::vector<std::string> out{t->outputBus};
        for (const Send& x : t->sends) out.push_back(x.busId);
        for (size_t k = 0; k < out.size(); ++k)
            if (const Bus* b = s.findBus(out[k]); b && !holds(buses, b->id)) buses.push_back(b->id), chains.push_back(&b->inserts), out.push_back(b->outputBus);
        for (const auto* chain : chains)
            for (const Effect& e : *chain)
                if (!e.sidechain.empty() && !holds(keep, e.sidechain)) keep.push_back(e.sidechain);
    }
    for (Track& t : s.tracks)
        if (!holds(keep, t.id)) t.clips.clear(), t.inserts.clear();
    std::erase_if(s.buses, [&](const Bus& b) { return !holds(buses, b.id); });
    if (vowels || consonants) {   // solo esa zona: de 0,7 a 2,8 kHz, o de 2,8 a 11
        using namespace fxp;
        edit::addEffect(s.masterInserts, FxType::Eq);
        FxParams& e = s.masterInserts.back().params;
        e[EqHpf] = vowels ? 707.0f : 1000.0f;
        e[EqLpf] = vowels ? 2828.0f : 11300.0f;
        if (consonants) e[EqP1F] = 1250, e[EqP1G] = -18, e[EqP1Q] = 0.7f, e[EqP2F] = 2000, e[EqP2G] = -18, e[EqP2Q] = 1, e[EqHsF] = 3000, e[EqHsG] = 18;
    }
    return s;
}

// Los mismos mandos: efectos, volumen, panorama y envíos.
static bool sameMix(const Track& a, const Track& b) {
    return a.role == b.role && a.volumeDb == b.volumeDb && a.pan == b.pan &&
           std::equal(a.inserts.begin(), a.inserts.end(), b.inserts.begin(), b.inserts.end(),
                      [](const Effect& x, const Effect& y) { return x.id == y.id && x.type == y.type && x.enabled == y.enabled && x.params == y.params && x.sidechain == y.sidechain; }) &&
           std::equal(a.sends.begin(), a.sends.end(), b.sends.begin(), b.sends.end(), [](const Send& x, const Send& y) { return x.busId == y.busId && x.levelDb == y.levelDb && x.preFader == y.preFader; });
}
static bool touched(const AutoMixPrep& prep, const Track& now) {
    const Track* was = prep.before.findTrack(now.id);
    return was && !sameMix(*was, now);
}

// Lo que se entiende la voz (0 a 1, como en ear.h) sabiendo cuánto va por delante de toda la música junta en cada zona, en dB. Sacado de canciones de
// verdad: se aparta como mucho 6 centésimas de lo que dice la escucha, y no hace falta tener las dos cosas sonando a la vez para saberlo.
double understood(double vowels, double consonants) {
    const auto heard = [](double ahead) { return std::clamp((ahead + 15) / 30, 0.0, 1.0); };
    return 0.13 + 0.76 * (0.8 * heard(vowels) + 0.2 * heard(consonants));
}
constexpr double kMuddy = 0.555, kClear = 0.60;   // por debajo de una se sube la voz hasta la otra: con el margen, los 0,54 que da por buenos la escucha
constexpr double kBuried = -2, kLevel = 0.5;      // lo mismo en LUFS respecto a la música: aunque se entienda, no puede ir por detrás (como en song::planVoices)
constexpr double kApart = 0.86, kClose = 0.80;    // y por encima suena separada de la música (los mismos que la escucha)
constexpr double kNormal = 6;                     // dB que una pista suelta se puede apartar de lo habitual en su papel sin que esté mal: cada canción es distinta
constexpr double kHot = -18;                      // sin un máster que ponga el tope, la mezcla no pasa de aquí (LUFS)

void finishAutoMix(AutoMixPrep& prep, const std::map<std::string, double>& lufs, const Project* now) {
    struct Part {
        const AutoMixUnit* u;
        double loud, zone[2];   // LUFS con los volúmenes de ahora: de todo, y de cada zona de las palabras
        double gain = 0;        // lo que hay que moverla
        bool group() const { return u->key == kBeat || u->key == kSung; }
    };
    Project& P = prep.planned;
    const auto heard = [&](const std::string& key) {
        const auto it = lufs.find(key);
        return it == lufs.end() ? -200.0 : it->second;
    };
    std::vector<Part> music, voices;
    for (const AutoMixUnit& u : prep.units) {
        Part x{&u, heard(u.key), {heard(kZones[0] + u.key), heard(kZones[1] + u.key)}};
        if (x.loud < -70.0) {
            if (!x.group()) prep.notes.push_back("«" + P.findTrack(u.key)->name + "» casi no suena: no le toco el volumen.");
            continue;
        }
        if (!x.group()) {   // se ha medido con su fader a 0 dB y sin sus buses
            const Track& t = *P.findTrack(u.key);
            double fader = double(t.volumeDb);
            int hops = 0;
            for (const Bus* b = P.findBus(t.outputBus); b && ++hops < kMaxBuses; b = P.findBus(b->outputBus)) fader += double(b->volumeDb);
            x.loud += fader, x.zone[0] += fader, x.zone[1] += fader;
        }
        (u.voice ? voices : music).push_back(x);
    }
    const auto total = [](const std::vector<Part>& v, int zone = -1) {
        double e = 0;
        for (const Part& x : v) e += std::pow(10.0, ((zone < 0 ? x.loud : x.zone[zone]) + x.gain) / 10);
        return e > 0 ? 10 * std::log10(e) : -200.0;
    };

    // ---- La música suelta: se compara con lo habitual en cada papel, y solo se mueve la que se sale. Unas pistas que ya venían mezcladas se quedan igual.
    std::vector<double> off;
    for (const Part& x : music) {
        const auto same = std::count_if(music.begin(), music.end(), [&](const Part& y) { return !y.group() && y.u->role == x.u->role; });
        double usual = autoMixTargetLufs(x.u->role);
        if (!x.group() && same > 1) usual -= 10 * std::log10(double(same));   // cuatro teclados juntos no suenan cuatro veces más
        if (x.u->role == TrackRole::Drums && !x.group()) {   // un charles suelto no va tan fuerte como el bombo
            static const char* const light[] = {" hat", "hihat", "charl", "plato", "shaker", "maraca", "perc"};
            const std::string name = " " + producerNormalize(P.findTrack(x.u->key)->name);
            if (std::any_of(std::begin(light), std::end(light), [&](const char* w) { return name.find(w) != std::string::npos; })) usual -= 8;
        }
        off.push_back(x.loud - usual);
    }
    if (!music.empty()) {
        const auto lead = std::find_if(music.begin(), music.end(), [](const Part& x) { return x.group() || x.u->role == TrackRole::Instrumental; });
        std::vector<double> sorted = off;
        std::sort(sorted.begin(), sorted.end());
        const double right = lead != music.end() ? off[size_t(lead - music.begin())] : sorted[sorted.size() / 2];
        for (size_t i = 0; i < music.size(); ++i)
            if (!music[i].group() && std::fabs(off[i] - right) > kNormal) music[i].gain = right - off[i];
    }

    // ---- Las demás voces, detrás de la principal.
    size_t front = 0;
    if (!voices.empty()) {
        const auto rank = [](const Part& x) { return std::tuple(x.group(), x.u->role == TrackRole::LeadVocal, x.loud); };
        const auto lead = std::max_element(voices.begin(), voices.end(), [&](const Part& a, const Part& b) { return rank(a) < rank(b); });
        front = size_t(lead - voices.begin());
        for (Part& x : voices) {
            if (&x == &*lead || x.group()) continue;
            const double behind = x.loud - lead->loud - (autoMixTargetLufs(x.u->role) - autoMixTargetLufs(TrackRole::LeadVocal));
            if (behind > 2 || behind < -6) x.gain = -behind;
        }
    }

    // ---- Y la voz, respecto a la suma de la música: que se entienda.
    double moved = 0;
    if (!voices.empty() && !music.empty()) {
        const double vowels = total(voices, 0) - total(music, 0), consonants = total(voices, 1) - total(music, 1), ahead = voices[front].loud - total(music);
        const auto reach = [&](double clear) {   // lo que hay que moverla para que se entienda así
            double low = -14, high = 14;
            for (int i = 0; i < 12; ++i) (understood(vowels + (low + high) / 2, consonants + (low + high) / 2) < clear ? low : high) = (low + high) / 2;
            return std::max(high, kLevel - ahead);
        };
        if (understood(vowels, consonants) < kMuddy || ahead < kBuried) moved = std::max(0.0, reach(kClear));
        else if (understood(vowels, consonants) > kApart) moved = std::min(0.0, reach(kClose));
        for (Part& x : voices) x.gain += moved;
    }

    // ---- Los límites: ningún fader pasa de +6 dB, y sin máster la suma no puede salir rota. Si hace falta, baja todo lo mismo.
    bool changed = prep.dressed;
    double shift = 0;
    for (std::vector<Part>* v : {&music, &voices})
        for (Part& x : *v) {
            if (std::fabs(x.gain) < 0.25) x.gain = 0;
            changed = changed || x.gain != 0;
            for (const std::string& id : x.u->tracks) shift = std::min(shift, 6.0 - double(P.findTrack(id)->volumeDb) - x.gain);
        }
    const bool limited = std::any_of(P.masterInserts.begin(), P.masterInserts.end(), [](const Effect& e) { return e.enabled && (e.type == FxType::Limiter || e.type == FxType::TpLimiter); });
    if (changed && !limited) {
        std::vector<Part> all = music;
        all.insert(all.end(), voices.begin(), voices.end());
        shift = std::min(shift, kHot - total(all) - double(P.masterVolumeDb));
    }
    std::string levels;
    const auto say = [](double v) {
        char b[32];
        std::snprintf(b, sizeof b, "%+.1f dB", v);
        std::string t = b;
        std::replace(t.begin(), t.end(), '.', ',');
        return t;
    };
    for (const std::vector<Part>* v : {&music, &voices})
        for (const Part& x : *v) {
            // La automatización de volumen se respeta: el fader solo desplaza toda la curva.
            const float by = float(std::round((x.gain + shift) * 10.0) / 10.0);
            if (by == 0.0f) continue;
            bool told = false;
            for (const std::string& id : x.u->tracks) {
                Track& t = *P.findTrack(id);
                t.volumeDb = std::clamp(t.volumeDb + by, -60.0f, 6.0f);
                const Track* n = now ? now->findTrack(id) : nullptr;
                told = told || !n || !touched(prep, *n);
            }
            if (told) levels += (levels.empty() ? "Volumen: " : " · ") + (x.u->key == kBeat ? "la instrumental" : x.u->key == kSung ? "las voces cantadas" : P.findTrack(x.u->key)->name) + " " + say(double(by));
        }
    if (moved > 0.25) prep.notes.push_back("La música tapaba la voz: ahora va por delante.");
    else if (moved < -0.25) prep.notes.push_back("La voz iba muy por delante, como puesta encima: la he acercado a la música.");
    else if (!voices.empty() && !music.empty()) prep.notes.push_back("La voz ya se entendía: sigue a la misma distancia de la música.");
    if (shift < -0.25) prep.notes.push_back("Todo junto iba demasiado fuerte y podía salir roto: baja todo lo mismo. El volumen final lo pone el máster.");
    prep.notes.push_back(levels.empty() ? "Los volúmenes ya estaban equilibrados: no los he tocado." : levels + ".");
}

std::vector<std::string> applyAutoMix(Project& dst, const AutoMixPrep& prep) {
    const Project& planned = prep.planned;
    std::vector<std::string> kept;
    for (const Bus& b : planned.buses)
        if (!dst.findBus(b.id) && !prep.before.findBus(b.id)) dst.buses.push_back(b);   // el que se ha borrado mientras tanto no vuelve
    for (Track& t : dst.tracks) {
        const Track* src = planned.findTrack(t.id);
        if (!src) continue;
        if (touched(prep, t)) {
            kept.push_back("«" + t.name + "» la has cambiado mientras medía: la dejo como está.");
            continue;
        }
        t.inserts = src->inserts;
        t.role = src->role;
        t.volumeDb = src->volumeDb;
        t.pan = src->pan;
        t.sends.clear();
        for (const Send& s : src->sends)
            if (dst.findBus(s.busId)) t.sends.push_back(s);
    }
    if (dst.masterVolumeDb == prep.before.masterVolumeDb) dst.masterVolumeDb = planned.masterVolumeDb;
    return kept;
}

}  // namespace surge
