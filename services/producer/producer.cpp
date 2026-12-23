#include "services/producer/producer.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>
#include <sstream>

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
    // 1) Cadena de voz en las voces de audio sin ningún efecto (si ya tienen, se respeta lo que hay).
    int chains = 0;
    for (Track& t : P.tracks) {
        if (t.clips.empty() || t.isInstrument() || !isVocalRole(t.role)) continue;
        if (!t.inserts.empty()) {
            prep.notes.push_back("«" + t.name + "» ya tenía efectos: los dejo como están.");
            continue;
        }
        if (edit::addVocalChain(t.inserts)) ++chains;
    }
    if (chains) prep.notes.push_back("Cadena de voz en " + std::to_string(chains) + (chains == 1 ? " pista" : " pistas") + ": sin graves de más, eses suaves, compresor y algo de brillo.");
    // 2) Bus de reverb: se reutiliza uno con una reverb dentro; si no, se crea.
    std::vector<Track*> needSend;
    for (Track& t : P.tracks)
        if (!t.clips.empty() && isVocalRole(t.role) && t.sends.empty()) needSend.push_back(&t);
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
    for (const Track& t : P.tracks)
        if (!t.clips.empty() && !t.mute) prep.measure.push_back(t.id);
    prep.ok = true;
    return prep;
}

Project autoMixSoloProject(const Project& planned, const std::string& trackId) {
    Project s = planned;
    s.masterInserts.clear();
    s.masterVolumeDb = 0.0f;
    s.mastering = MasteringInfo{};
    for (Track& t : s.tracks) {
        t.solo = false;
        t.mute = t.id != trackId;
        if (t.id == trackId) {
            t.volumeDb = 0.0f;
            t.volumeAuto.clear();
            t.sends.clear();
            t.outputBus.clear();
        }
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

void finishAutoMix(AutoMixPrep& prep, const std::map<std::string, double>& lufs, const Project* now) {
    // Ganancia que necesita cada pista para llegar a su objetivo.
    std::map<std::string, double> gain;
    for (Track& t : prep.planned.tracks) {
        auto it = lufs.find(t.id);
        if (it == lufs.end()) continue;
        if (it->second < -70.0) {
            prep.notes.push_back("«" + t.name + "» casi no suena: no le toco el volumen.");
            continue;
        }
        gain[t.id] = autoMixTargetLufs(t.role) - it->second;
    }
    // Lo que importa es el equilibrio entre pistas: si alguna necesita subir más de lo que deja el
    // fader, todas bajan lo mismo (el mastering, o el volumen master, pone después la sonoridad final).
    double maxG = -1e9;
    for (const auto& [id, g] : gain) maxG = std::max(maxG, g);
    const double shift = maxG > 0.0 ? -maxG : 0.0;
    std::string levels;
    for (Track& t : prep.planned.tracks) {
        auto it = gain.find(t.id);
        if (it == gain.end()) continue;
        // La automatización de volumen se respeta: el fader solo desplaza toda la curva.
        t.volumeDb = float(std::round(std::clamp(it->second + shift, -40.0, 6.0) * 10.0) / 10.0);
        if (const Track* n = now ? now->findTrack(t.id) : nullptr; n && touched(prep, *n)) continue;
        char b[32];
        std::snprintf(b, sizeof b, " %+.1f dB", double(t.volumeDb));
        for (char& c : b)
            if (c == '.') c = ',';
        levels += (levels.empty() ? "Volumen: " : " · ") + t.name + b;
    }
    if (!levels.empty()) prep.notes.push_back(levels);
    prep.planned.masterVolumeDb = 0.0f;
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
