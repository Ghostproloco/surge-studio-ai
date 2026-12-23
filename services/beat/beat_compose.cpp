// De la peticion al plan: paleta de sonidos, partes, transiciones y el pulso de cada genero.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "services/beat/beat_internal.h"

namespace surge::beat {

BeatSeeds BeatSeeds::from(uint32_t seed) {
    BeatSeeds s;
    s.idea = mixSeed(seed, 1);
    s.harmony = mixSeed(seed, 2);
    s.melody = mixSeed(seed, 3);
    s.drums = mixSeed(seed, 4);
    s.bass = mixSeed(seed, 5);
    s.form = mixSeed(seed, 6);
    s.sound = mixSeed(seed, 7);
    return s;
}

// ---- Sonidos y paletas ----
// A que instrumento pertenece un preajuste (para "sin piano": hay que saber que piano_fieltro es un piano).
Sound soundOfPreset(const char* preset) {
    if (!preset) return Sound::Count;
    struct X {
        const char* start;
        Sound s;
    };
    static const X fam[] = {{"campana", Sound::Bell}, {"caja_musica", Sound::MusicBox}, {"celesta", Sound::Celesta}, {"piano_electrico", Sound::ElectricPiano},
                            {"piano", Sound::Piano}, {"organo", Sound::Organ}, {"marimba", Sound::Marimba}, {"kalimba", Sound::Kalimba}, {"vibrafono", Sound::Vibes},
                            {"steel_drum", Sound::SteelDrum}, {"guitarra_acero", Sound::SteelGuitar}, {"guitarra", Sound::NylonGuitar}, {"requinto", Sound::Requinto},
                            {"docerola", Sound::TwelveString}, {"bajo_sexto", Sound::BajoSexto}, {"electrica", Sound::ElectricGuitar}, {"arpa", Sound::Harp},
                            {"cuerdas", Sound::Strings}, {"pizzicato", Sound::Pizzicato}, {"coro", Sound::Choir}, {"voces", Sound::Voices}, {"pad", Sound::Pad},
                            {"flauta_pan", Sound::PanFlute}, {"flauta", Sound::Flute}, {"silbido", Sound::Whistle}, {"trompeta", Sound::Trumpet},
                            {"trombon", Sound::Trombone}, {"charcheta", Sound::Charcheta}, {"tuba", Sound::Tuba}, {"acordeon", Sound::Accordion},
                            {"pulsado", Sound::Pluck}, {"pluck", Sound::Pluck}, {"stab", Sound::Pluck}, {"supersierra", Sound::SuperSaw}, {"lead", Sound::SynthLead},
                            {"808", Sound::Bass808}, {"sub", Sound::SubBass}, {"log_drum", Sound::LogDrum}, {"reese", Sound::Reese}, {"bajo_electrico", Sound::ElectricBass},
                            {"bajo", Sound::SynthBass}, {"contrabajo", Sound::DoubleBass}, {"tololoche", Sound::Tololoche}};
    for (const X& x : fam)
        if (std::strncmp(preset, x.start, std::strlen(x.start)) == 0) return x.s;
    return Sound::Count;
}

// "Guitarra" quitada quita todas las guitarras; "bateria" y demas no pasan por aqui.
bool sameFamily(Sound a, Sound b) {
    auto fam = [](Sound s) {
        switch (s) {
            case Sound::NylonGuitar:
            case Sound::SteelGuitar:
            case Sound::ElectricGuitar:
            case Sound::Requinto:
            case Sound::TwelveString:
            case Sound::BajoSexto: return 1;
            case Sound::Flute:
            case Sound::PanFlute: return 2;
            case Sound::Choir:
            case Sound::Voices: return 3;
            case Sound::Bell:
            case Sound::MusicBox:
            case Sound::Celesta: return 4;
            case Sound::SynthLead:
            case Sound::SuperSaw: return 5;
            case Sound::Bass808:
            case Sound::SubBass: return 6;
            default: return 100 + int(s);
        }
    };
    return a != Sound::Count && b != Sound::Count && fam(a) == fam(b);
}

namespace {

bool bannedPreset(const BeatRequest& r, const char* preset) {
    const Sound s = soundOfPreset(preset);
    return std::any_of(r.avoid.begin(), r.avoid.end(), [&](Sound a) { return sameFamily(a, s); });
}

const Palette& pickPalette(const GenreDef& g, const BeatRequest& r) {
    // En un cambio sobre la anterior la idea no se vuelve a sortear.
    if (r.palette >= 0 && r.palette < int(g.palettes.size())) return g.palettes[size_t(r.palette)];
    std::vector<int> score(g.palettes.size(), 0);
    int top = -1000;
    for (size_t i = 0; i < g.palettes.size(); ++i) {
        const Palette& p = g.palettes[i];
        auto fits = [&](Mood m) { return std::find(p.moods.begin(), p.moods.end(), m) != p.moods.end(); };
        int s = 0;
        if (r.mood != Mood::None) s += fits(r.mood) ? (p.moods[0] == r.mood ? 5 : 4) : 0;
        if (r.mood2 != Mood::None) s += fits(r.mood2) ? 3 : 0;
        for (const char* x : {p.lead, p.counter, p.chords, p.pad, p.arp, p.bass}) {
            if (!x) continue;
            for (Sound w : r.want)
                if (sameFamily(w, soundOfPreset(x))) s += 4;
            if (bannedPreset(r, x)) s -= 2;
        }
        // Las epocas: lo de los 2000 en reggaeton suena a disco y a cuerda pulsada.
        if (r.year >= 1998 && r.year < 2012 && g.genre == Genre::Reggaeton && (i == 1 || i == 2)) s += 2;
        if (r.year >= 1980 && r.year < 1990 && g.genre == Genre::Pop && i == 2) s += 5;
        if (r.year >= 1990 && r.year < 2000 && g.genre == Genre::House && i == 3) s += 3;
        score[i] = s;
        top = std::max(top, s);
    }
    // Entre las que casi empatan, decide la semilla.
    std::vector<size_t> pool;
    for (size_t i = 0; i < score.size(); ++i)
        if (score[i] >= top - (r.want.empty() ? 1 : 0)) pool.push_back(i);
    Rng rng(mixSeed(r.seeds.idea, 0x9A1E));
    return g.palettes[pool[size_t(rng.below(int(pool.size())))]];
}

// Pone los sonidos pedidos en la paleta y quita los que no se quieren.
struct Slots {
    std::array<std::string, size_t(Part::Count)> preset;
    std::array<bool, size_t(Part::Count)> fixed{};   // lo ha pedido la persona: no se cambia
};

const char* paletteSound(const Palette& x, Part p) {
    switch (p) {
        case Part::Lead: return x.lead;
        case Part::Counter: return x.counter;
        case Part::Chords: return x.chords;
        case Part::Pad: return x.pad;
        case Part::Arp: return x.arp;
        default: return x.bass;
    }
}

template <class Taken>
const char* spare(const GenreDef& g, Part p, const BeatRequest& r, const Taken& taken) {
    // Recambio cuando el de la paleta no se quiere o se repite: primero lo que ese genero lleva en ese papel (en un
    // corrido, otra guitarra o un metal, no una campana) y, si no queda nada, uno neutro.
    for (const Palette& x : g.palettes) {
        const char* y = paletteSound(x, p);
        if (y && !bannedPreset(r, y) && !taken(y)) return y;
    }
    static const std::vector<const char*> lead = {"campana_cristal", "piano_oscuro", "lead_trap", "flauta", "electrica_limpia", "marimba", "vibrafono", "cuerdas_cortas"},
                                          counter = {"voces_suaves", "flauta", "campana_hielo", "cuerdas", "vibrafono"},
                                          chords = {"piano_electrico", "piano_cola", "guitarra_nailon", "organo_suave", "pad_calido"},
                                          pad = {"pad_calido", "cuerdas", "coro", "organo_suave"},
                                          arp = {"pluck_oscuro", "electrica_limpia", "arpa", "marimba", "piano_electrico"},
                                          bass = {"808_limpio", "bajo_sinte", "bajo_electrico", "contrabajo"};
    const std::vector<const char*>* v = p == Part::Lead ? &lead : p == Part::Counter ? &counter : p == Part::Chords ? &chords : p == Part::Pad ? &pad : p == Part::Arp ? &arp : &bass;
    for (const char* x : *v)
        if (!bannedPreset(r, x) && !taken(x)) return x;
    return nullptr;
}

Slots fillSlots(const GenreDef& g, const Palette& pal, const BeatRequest& r, std::vector<Sound>& missing) {
    Slots s;
    auto put = [&](Part p, const char* x) { s.preset[size_t(p)] = x ? x : ""; };
    put(Part::Lead, pal.lead);
    put(Part::Counter, pal.counter);
    put(Part::Chords, pal.chords);
    put(Part::Pad, pal.pad);
    put(Part::Arp, pal.arp);
    put(Part::Bass, pal.bass);
    const Part melodic[] = {Part::Lead, Part::Arp, Part::Chords, Part::Counter, Part::Pad, Part::Bass};
    // Primero lo que no se quiere.
    for (Part p : melodic) {
        std::string& x = s.preset[size_t(p)];
        if (!x.empty() && bannedPreset(r, x.c_str())) {
            const char* y = spare(g, p, r, [](const char*) { return false; });
            x = y ? y : "";
        }
    }
    // Lo pedido que ya esta en la paleta se queda; lo que falta entra en su sitio natural. Si estaba de
    // acompanamiento pasa a primer plano: quien dice "con campanas" quiere oir campanas.
    std::vector<Sound> todo;
    for (Sound w : r.want) {
        if (soundDef(w).presets[0] == nullptr) continue;  // percusion y efectos: van por otro lado
        bool done = false;
        for (Part p : melodic) {
            if (s.fixed[size_t(p)] || soundOfPreset(s.preset[size_t(p)].c_str()) != w) continue;
            if ((p == Part::Counter || p == Part::Arp) && soundDef(w).parts[0] == Part::Lead && !s.fixed[size_t(Part::Lead)]) {
                std::swap(s.preset[size_t(Part::Lead)], s.preset[size_t(p)]);
                p = Part::Lead;
            }
            s.fixed[size_t(p)] = done = true;
            break;
        }
        if (!done) todo.push_back(w);
    }
    for (Sound w : todo) {
        const SoundDef& d = soundDef(w);
        bool done = false;
        for (Part p : d.parts) {
            if (s.fixed[size_t(p)]) continue;
            // El corrido no tiene colchon ni el dembow acordes: si se pide, se abre el hueco.
            s.preset[size_t(p)] = soundPreset(w, r);
            s.fixed[size_t(p)] = done = true;
            break;
        }
        if (!done)
            for (Part p : melodic) {
                if (s.fixed[size_t(p)] || (p == Part::Bass) != (d.parts[0] == Part::Bass)) continue;
                s.preset[size_t(p)] = soundPreset(w, r);
                s.fixed[size_t(p)] = done = true;
                break;
            }
        if (!done) missing.push_back(w);
    }
    // «Solo a piano»: los que no se han pedido no tocan, y entre los pedidos se reparten los acordes y la melodía. Con uno basta.
    std::vector<Sound> alone;
    for (Sound w : r.want)
        if (r.only && soundDef(w).presets[0] && soundDef(w).parts[0] != Part::Bass) alone.push_back(w);
    if (!alone.empty()) {
        const auto empty = [&](Part p) { return s.preset[size_t(p)].empty(); };
        for (Part p : {Part::Lead, Part::Counter, Part::Chords, Part::Pad, Part::Arp})
            if (!s.fixed[size_t(p)]) s.preset[size_t(p)].clear();
        const auto give = [&](std::initializer_list<Part> places) {
            for (Part p : places)
                for (Sound w : alone)
                    if (const auto& can = soundDef(w).parts; std::find(can.begin(), can.end(), p) != can.end()) {
                        std::string same;   // el que ya toca otra cosa, con su mismo sonido: es un solo piano
                        for (const std::string& x : s.preset)
                            if (soundOfPreset(x.c_str()) == w) same = x;
                        s.preset[size_t(p)] = same.empty() ? soundPreset(w, r) : same;
                        s.fixed[size_t(p)] = true;
                        return;
                    }
        };
        if (empty(Part::Chords) && empty(Part::Pad) && empty(Part::Arp)) give({Part::Chords, Part::Pad, Part::Arp});
        if (empty(Part::Lead)) give({Part::Lead, Part::Counter});
    }
    // Lo pedido puede repetir un sonido que ya tenia la paleta en otro papel: ese papel cambia de instrumento, para
    // que cada linea se distinga de las demas.
    const Part order[] = {Part::Counter, Part::Pad, Part::Arp, Part::Lead};
    for (Part p : order) {
        std::string& x = s.preset[size_t(p)];
        if (x.empty() || s.fixed[size_t(p)]) continue;
        // En el corrido requinto, docerola y bajo sexto son tres instrumentos distintos aunque todos sean guitarras.
        auto alike = [&](Sound a, Sound b) { return g.genre == Genre::Corrido ? a == b && a != Sound::Count : sameFamily(a, b); };
        auto taken = [&](const char* y) {
            for (Part q : {Part::Lead, Part::Counter, Part::Chords, Part::Pad, Part::Arp})
                if (q != p && alike(soundOfPreset(s.preset[size_t(q)].c_str()), soundOfPreset(y))) return true;
            return false;
        };
        bool asPalette = true;  // si nadie ha tocado la paleta, lo que repite es a proposito
        for (Part q : {Part::Lead, Part::Counter, Part::Chords, Part::Pad, Part::Arp})
            if (s.fixed[size_t(q)] && q != p) asPalette = false;
        if (asPalette || !taken(x.c_str())) continue;
        if (const char* y = spare(g, p, r, taken)) x = y;
    }
    if (r.noMelody)
        for (Part p : {Part::Lead, Part::Counter, Part::Chords, Part::Pad, Part::Arp}) s.preset[size_t(p)].clear();
    if (r.noBass) s.preset[size_t(Part::Bass)].clear();
    return s;
}

// Como toca un instrumento cuando ocupa un papel que la paleta no preveia.
ChordStyle styleFor(const std::string& preset, ChordStyle planned, Part part, const GenreDef& g) {
    const Sound s = soundOfPreset(preset.c_str());
    const bool guitar = s == Sound::NylonGuitar || s == Sound::SteelGuitar || s == Sound::TwelveString || s == Sound::BajoSexto;
    if (planned == ChordStyle::Fingerpick || planned == ChordStyle::Strum) {
        if (guitar || s == Sound::ElectricGuitar) return planned;
        return ChordStyle::Broken8;
    }
    if (planned == ChordStyle::Ballad && s != Sound::Piano && s != Sound::ElectricPiano) return guitar ? ChordStyle::Fingerpick : ChordStyle::Sustain;
    if (guitar && (planned == ChordStyle::None || planned == ChordStyle::Broken8 || planned == ChordStyle::Broken16 || planned == ChordStyle::Pulse8)) return ChordStyle::Fingerpick;
    if (planned != ChordStyle::None) return planned;
    if (part == Part::Arp) return g.genre == Genre::Reggaeton || g.genre == Genre::Perreo || g.genre == Genre::Dembow ? ChordStyle::Dembow : ChordStyle::Broken8;
    if (rangeOf(preset).holds) return ChordStyle::Sustain;
    return g.genre == Genre::Afrobeat ? ChordStyle::Chop : (g.genre == Genre::Reggaeton || g.genre == Genre::Perreo || g.genre == Genre::Dembow ? ChordStyle::Dembow : ChordStyle::Lazy);
}

// Sonido del preajuste con un poco de variacion y lo que pida el ambiente.
void setSound(PartPlan& part, const std::string& preset, const BeatRequest& r, uint32_t salt) {
    part.preset = preset;
    const InstrumentPreset* p = findInstrumentPreset(preset);
    if (!p) return;
    part.type = p->type;
    part.params = p->params;
    const InstrumentInfo& info = instrumentInfo(p->type);
    Rng rng(mixSeed(r.seeds.sound, salt));
    auto nudge = [&](const char* key, float factor) {
        for (int i = 0; i < info.numParams; ++i)
            if (std::strcmp(info.params[i].key, key) == 0) part.params[size_t(i)] = std::clamp(part.params[size_t(i)] * factor, info.params[i].min, info.params[i].max);
    };
    // Dos canciones con el mismo instrumento no llevan exactamente el mismo sonido.
    const float a = 0.94f + 0.12f * rng.unit(), b = 0.94f + 0.12f * rng.unit();
    nudge("bright", a * (1.0f + 0.12f * float(r.bright)));
    nudge("cutoff", b * (1.0f + 0.15f * float(r.bright)));
    nudge("decay", b);
}

const char* const kPartNames[] = {"Bombo", "Bajo", "Caja y palmas", "Charles", "Percusión", "Acordes", "Colchón", "Arpegio",
                                  "Melodía", "Contramelodía", "Transiciones", "Ambiente"};

void addParts(Ctx& c, const Slots& s) {
    BeatPlan& p = c.plan;
    const BeatRequest& r = c.r;
    auto melodic = [&](Part part) {
        const std::string& x = s.preset[size_t(part)];
        if (x.empty() || !findInstrumentPreset(x)) return;
        PartPlan& q = partOf(p, part);
        setSound(q, x, r, 0x5000u + uint32_t(part));
        q.name = std::string(kPartNames[size_t(part)]) + " · " + findInstrumentPreset(x)->name;
    };
    auto kit = [&](Part part) {
        PartPlan& q = partOf(p, part);
        setSound(q, c.g.kit, r, 0x6000u);  // las cuatro pistas de bateria comparten el mismo kit
        q.name = kPartNames[size_t(part)];
        q.inDrumBus = true;
    };
    const bool drums = !r.noDrums || somePieces(r);
    if (drums && c.g.genre != Genre::Corrido) kit(Part::Kick);
    if (!r.noBass) melodic(Part::Bass);
    if (drums && c.g.genre != Genre::Corrido) {
        kit(Part::Snare);
        kit(Part::Hats);
    }
    // El corrido tradicional no lleva percusion: solo si se pide.
    const bool percAsked = std::any_of(r.want.begin(), r.want.end(), [](Sound w) { return w >= Sound::Congas && w <= Sound::OpenHats; });
    if (drums && (c.g.genre != Genre::Corrido || percAsked || r.energy > 1)) kit(Part::Perc);
    for (Part part : {Part::Chords, Part::Pad, Part::Arp, Part::Lead, Part::Counter}) melodic(part);
}

// «Sin piano, con guitarra»: se escribe todo como si siguiera el piano y, al final, la guitarra coge sus notas una por una, en la octava que le va.
void takeSeats(Ctx& c) {
    for (const BeatSeat& x : c.r.seats) {
        PartPlan* p = nullptr;
        for (PartPlan& q : c.plan.parts)
            if (q.part == x.part) p = &q;
        const char* preset = soundPreset(x.sound, c.r);
        if (!p || !preset || !findInstrumentPreset(preset)) continue;
        setSound(*p, preset, c.r, 0x5000u + uint32_t(x.part));
        p->name = std::string(kPartNames[size_t(x.part)]) + " · " + findInstrumentPreset(preset)->name;
        const SoundRange rg = rangeOf(preset);
        int shift = 0;
        long least = -1;
        for (int k : {0, -12, 12, -24, 24}) {
            long out = 0;
            for (const auto& v : p->notes)
                for (const Note& n : v) out += std::max(0, rg.lo - n.pitch - k) + std::max(0, n.pitch + k - rg.hi);
            if (least < 0 || out < least) least = out, shift = k;
        }
        for (auto& v : p->notes)
            for (Note& n : v) {
                n.pitch += shift;
                while (n.pitch < rg.lo) n.pitch += 12;
                while (n.pitch > rg.hi && n.pitch - 12 >= rg.lo) n.pitch -= 12;
            }
    }
}

}  // namespace

// ---- Transiciones y ambiente ----
void composeTransitions(Ctx& c) {
    BeatPlan& p = c.plan;
    const Genre g = c.g.genre;
    const BeatRequest& r = c.r;
    const bool soft = g == Genre::Ballad || g == Genre::LoFi || g == Genre::RnB || g == Genre::BoomBap || moodIs(r, Mood::Chill);
    const bool quiet = g == Genre::Corrido || g == Genre::LoFi || g == Genre::BoomBap;
    const int beat = kTicksPerBeat;
    Rng rng(mixSeed(r.seeds.form, 0xF5F5));
    std::vector<std::vector<Note>> fx(p.sections.size());
    const bool hard = r.energy > 0 || g == Genre::Dembow || g == Genre::House || moodIs(r, Mood::Epic) || moodIs(r, Mood::Aggressive);
    bool hornDone = false;
    for (size_t i = 0; i < p.sections.size() && !r.loop && !r.only; ++i) {  // en un bucle no hay de donde venir: el golpe se repetiria
        const SectionPlan& s = p.sections[i];
        const int len = s.bars * c.bar;
        if (s.kind == SectionKind::Chorus && !(quiet && !asked(r, Sound::Risers))) {
            addNote(fx[i], 0, c.bar, 36, soft ? 62 : 96);
            if (!soft && (g == Genre::Trap || g == Genre::Drill || g == Genre::Perreo) && s.nth == 0) addNote(fx[i], 0, beat * 3, 38, 74);
        }
        if (s.kind == SectionKind::Bridge && !quiet) addNote(fx[i], 0, 2 * c.bar, 43, 70);
        if (s.kind == SectionKind::Verse && i > 0 && p.sections[i - 1].kind == SectionKind::Chorus && !quiet) addNote(fx[i], 0, c.bar + c.bar / 2, 43, soft ? 52 : 68);
        const bool last = i + 1 >= p.sections.size();
        if (last) continue;
        const SectionKind next = p.sections[i + 1].kind;
        if (next == SectionKind::Chorus && !quiet) {
            // La subida acaba donde empieza el corte: el silencio es lo que hace grande el estribillo.
            const int end = len - s.cut, bars = std::min(s.bars / 2, c.plan.bpm >= 118 ? 4 : 2);
            if (bars > 0) addNote(fx[i], std::max(0, end - bars * c.bar), std::min(bars * c.bar, end), hard ? (rng.below(2) ? 41 : 40) : 40, soft ? 46 : 70);
            if (rng.below(2) || soft) addNote(fx[i], len - 2 * beat, 2 * beat, 45, soft ? 60 : 78);
        } else if (next == SectionKind::Verse && !quiet) {
            addNote(fx[i], len - 2 * beat, 2 * beat, 45, soft ? 54 : 70);
        } else if (next == SectionKind::Outro && !quiet) {
            addNote(fx[i], len - beat, beat, 47, 54);
        }
    }
    // Bocina y sirena: solo si se piden o, la bocina, una vez en un dembow de fiesta.
    for (size_t i = 0; i < p.sections.size(); ++i) {
        const SectionPlan& s = p.sections[i];
        const bool horn = asked(r, Sound::AirHorn) || (g == Genre::Dembow && !r.only && !banned(r, Sound::AirHorn) && s.nth == 1 && (r.mood == Mood::Party || r.mood == Mood::None));
        if (horn && s.kind == SectionKind::Chorus && (!hornDone || asked(r, Sound::AirHorn))) {
            addNote(fx[i], 0, beat * 2, 52, 78);
            hornDone = true;
        }
        if (asked(r, Sound::Siren) && (s.kind == SectionKind::Intro || s.kind == SectionKind::Bridge)) addNote(fx[i], 0, 2 * c.bar, 53, 60);
    }
    if (banned(r, Sound::Risers)) fx.assign(p.sections.size(), {});
    if (std::any_of(fx.begin(), fx.end(), [](const auto& v) { return !v.empty(); })) {
        PartPlan& q = partOf(p, Part::Fx);
        setSound(q, soft ? "transiciones_suaves" : (hard ? "transiciones_duras" : "transiciones"), r, 0x7000u);
        q.name = kPartNames[size_t(Part::Fx)];
        q.notes = fx;
    }
    const bool vinyl = (asked(r, Sound::Vinyl) || (!r.only && (g == Genre::LoFi || (g == Genre::BoomBap && r.year != 2020)))) && !banned(r, Sound::Vinyl);
    const bool rain = asked(r, Sound::Rain);
    if (vinyl || rain) {
        PartPlan& q = partOf(p, Part::Ambience);
        setSound(q, "ambiente_vinilo", r, 0x7100u);
        q.name = std::string(kPartNames[size_t(Part::Ambience)]) + (rain ? (vinyl ? " · Vinilo y lluvia" : " · Lluvia") : " · Vinilo");
        for (size_t i = 0; i < p.sections.size(); ++i) {
            const int len = p.sections[i].bars * c.bar;
            if (vinyl) addNote(q.notes[i], 0, len, 48, 84);
            if (rain) addNote(q.notes[i], 0, len, 50, 80);
        }
    }
}

// ---- El pulso ----
namespace {

// Lo que se separa un golpe de la rejilla: depende del instante y no de la nota, asi un acorde entero o el bombo y su
// bajo se mueven juntos.
int handOffset(const Ctx& c, uint32_t seed, int tick, float ms) {
    if (ms <= 0) return 0;
    const uint32_t h = mixSeed(seed, uint32_t(tick) + 1u), h2 = mixSeed(h, 77u);
    const float u = float(h >> 8) / 16777216.0f + float(h2 >> 8) / 16777216.0f - 1.0f;  // triangular -1..1
    return int(u * ms * float(c.plan.bpm) * kTicksPerBeat / 60000.0f);
}

// Ordena, quita repetidas y evita que una nota se pise a si misma.
void tidy(std::vector<Note>& v, int end) {
    std::stable_sort(v.begin(), v.end(), [](const Note& a, const Note& b) { return a.start != b.start ? a.start < b.start : a.pitch < b.pitch; });
    std::vector<Note> out;
    std::array<int, 128> last;
    last.fill(-1);
    for (Note n : v) {
        if (n.start >= end) continue;
        n.length = std::clamp(n.length, 20, std::max(20, end - n.start));
        const int k = last[size_t(n.pitch)];
        if (k >= 0) {
            Note& prev = out[size_t(k)];
            if (n.start - prev.start < 12) {          // la misma nota dos veces: se queda la mas fuerte
                prev.velocity = std::max(prev.velocity, n.velocity);
                prev.length = std::max(prev.length, n.length);
                continue;
            }
            if (prev.start + prev.length > n.start) prev.length = std::max(10, n.start - prev.start - 6);
        }
        last[size_t(n.pitch)] = int(out.size());
        out.push_back(n);
    }
    v = std::move(out);
}

}  // namespace

void groove(Ctx& c) {
    BeatPlan& p = c.plan;
    const float swing = c.steps == 12 ? 0.0f : c.g.swing;
    const Genre g = c.g.genre;
    // En los generos perezosos la caja llega un pelo tarde: es lo que hace que "camine".
    const float drag = g == Genre::LoFi ? 14.0f : (g == Genre::BoomBap || g == Genre::RnB ? 9.0f : 0.0f);
    const uint32_t rhythm = mixSeed(c.r.seeds.drums, 0x6A5), hands = mixSeed(c.r.seeds.idea, 0x6A6);
    for (PartPlan& part : p.parts) {
        float ms = c.g.looseMs;
        uint32_t seed = hands;
        switch (part.part) {
            case Part::Kick:
            case Part::Bass: ms *= 0.25f; seed = hands; break;       // bombo y bajo, la misma mano
            case Part::Snare: ms *= 0.35f; seed = rhythm; break;
            case Part::Hats: ms *= 0.45f; seed = rhythm + 1; break;
            case Part::Perc: ms *= 0.80f; seed = rhythm + 2; break;
            case Part::Pad:
            case Part::Fx:
            case Part::Ambience: ms = 0; break;
            case Part::Chords: seed = hands + 3; break;
            case Part::Arp: ms *= 0.7f; seed = hands + 4; break;
            default: seed = hands + 5; break;
        }
        for (size_t i = 0; i < part.notes.size(); ++i) {
            std::vector<Note>& v = part.notes[i];
            const int end = p.sections[i].bars * c.bar;
            for (Note& n : v) {
                const int grid = n.start;
                const int st = grid / c.step, inside = grid % c.step;
                int move = 0;
                // El swing mueve las semicorcheas pares y, en proporcion, lo que cae dentro de ellas.
                if (swing > 0 && part.part != Part::Pad && part.part != Part::Ambience && part.part != Part::Fx) {
                    const float late = swing * float(c.step) / 3.0f;
                    if (st % 2 == 1) move += int(late * float(c.step - inside) / float(c.step));
                    else move += int(late * float(inside) / float(c.step));
                }
                move += handOffset(c, seed, int(i) * 100000 + grid - inside, ms);
                if (part.part == Part::Snare && drag > 0 && n.velocity > 70) move += msTicks(c, drag);
                // El primer golpe de cada parte va clavado: es la referencia del oido (y del cambio de clip).
                if (grid == 0) move = 0;
                n.start = std::clamp(n.start + move, 0, end - 1);
                n.velocity = std::clamp(n.velocity, 1, 127);
            }
            tidy(v, end);
        }
    }
}

namespace {

double roundTempo(double v) { return double(int(v + 0.5)); }

double tempoFor(const BeatRequest& r, const GenreDef& g) {
    if (r.bpm > 0) return std::clamp(r.bpm, 40.0, 240.0);
    Rng rng(mixSeed(r.seeds.idea, 0xB93));
    // Alrededor de lo normal; el ambiente y la energia lo empujan sin salir de lo habitual.
    double v = g.bpmMid + (rng.below(7) - 3) * (g.bpmHi - g.bpmLo) / 34.0;
    auto is = [&](Mood m) { return moodIs(r, m); };
    if (is(Mood::Sad) || is(Mood::Chill) || is(Mood::Romantic)) v -= (g.bpmMid - g.bpmLo) * 0.35;
    if (is(Mood::Party) || is(Mood::Aggressive)) v += (g.bpmHi - g.bpmMid) * 0.25;
    v += r.energy * (g.bpmHi - g.bpmLo) * 0.06;
    return roundTempo(std::clamp(v, double(g.bpmLo), double(g.bpmHi)));
}

// Una paleta lleva a veces el nombre de un instrumento ("Flauta callejera"). Si se han pedido otros y ese ya no suena,
// el nombre mentiria: entonces la idea se llama por lo que se oye.
std::string titleOf(const BeatPlan& p, const Palette& palette) {
    std::vector<const PartPlan*> heard;  // por protagonismo
    for (Part x : {Part::Lead, Part::Arp, Part::Chords, Part::Counter, Part::Pad, Part::Bass})
        if (const PartPlan* q = p.find(x)) heard.push_back(q);
    const std::vector<Sound> named = parseRequest(palette.name, nullptr, 1).request.want;
    const bool all = std::all_of(named.begin(), named.end(), [&](Sound w) {
        return std::any_of(heard.begin(), heard.end(), [&](const PartPlan* q) { return sameFamily(w, soundOfPreset(q->preset.c_str())); });
    });
    if (all) return palette.name;
    if (heard.empty()) return "Solo batería";
    std::string t = findInstrumentPreset(heard[0]->preset)->name;
    std::erase_if(heard, [&, first = heard[0]](const PartPlan* q) { return q != first && q->preset == first->preset; });
    if (heard.size() > 1) {
        std::string next = findInstrumentPreset(heard[1]->preset)->name;
        if (next.size() > 1 && (unsigned char)next[0] == 0xC3) next[1] = char((unsigned char)next[1] | 0x20u);  // "Órgano"
        else next[0] = char(std::tolower((unsigned char)next[0]));
        t += " y " + next;
    }
    return t;
}

// La instrumental entera, con el mismo carácter para todos. 'same': la misma canción (partes, tempo, tono y acordes), que solo va a cambiar de carácter.
BeatPlan composeWhole(const BeatRequest& request, const BeatPlan* same) {
    BeatPlan p;
    p.request = request;
    const GenreDef& g = genreDef(request.genre);
    const Palette& picked = pickPalette(g, request);
    p.num = g.num;
    p.den = g.den;
    p.bpm = tempoFor(request, g);
    p.idea = picked.name;
    const Slots slots = fillSlots(g, picked, request, p.missing);
    // La paleta con los sonidos que de verdad van a sonar.
    Palette pal = picked;
    auto preset = [&](Part x) { return slots.preset[size_t(x)].empty() ? nullptr : slots.preset[size_t(x)].c_str(); };
    pal.lead = preset(Part::Lead);
    pal.counter = preset(Part::Counter);
    pal.chords = preset(Part::Chords);
    pal.pad = preset(Part::Pad);
    pal.arp = preset(Part::Arp);
    pal.bass = preset(Part::Bass);
    if (pal.chords) pal.chordStyle = styleFor(pal.chords, picked.chordStyle, Part::Chords, g);
    if (pal.arp) pal.arpStyle = styleFor(pal.arp, picked.arpStyle, Part::Arp, g);
    if (request.only && !pal.bass) {   // sin nadie debajo, el piano y la guitarra llevan también el bajo
        const auto both = [](const char* x, ChordStyle& style) {
            const Sound s = x ? soundOfPreset(x) : Sound::Count;
            if (s == Sound::Piano || s == Sound::ElectricPiano) style = ChordStyle::Ballad;
            else if (s == Sound::ElectricGuitar || (sameFamily(s, Sound::NylonGuitar) && style != ChordStyle::Strum)) style = ChordStyle::Fingerpick;
            else return false;
            return true;
        };
        if (!both(pal.chords, pal.chordStyle)) both(pal.arp, pal.arpStyle);
    }
    Ctx c{p, g, pal, request, p.barTicks(), kTicksPerBeat / 4, 16, 0xFFF, {}, 72};
    c.steps = c.bar / c.step;
    if (same) {
        p.sections = same->sections, p.scale = same->scale, p.key = same->key, p.chords = same->chords, p.chordTicks = same->chordTicks;
        c.mask = pitch::scaleMask(p.scale, p.key);
        c.voicings = compose::voiceLead(p.chords, 4, 52, 74);
    } else {
        p.sections = planForm(request, g, p.bpm);
        pickHarmony(c);
        planMoves(c);
    }
    addParts(c, slots);
    placeLead(c);
    composeDrums(c);
    composeBass(c);
    composeHarmony(c);
    composeMelody(c);
    composeTransitions(c);
    stopTime(c);
    composeEnding(c);
    groove(c);
    // Una parte que al final no toca nada no merece pista.
    std::erase_if(p.parts, [](const PartPlan& x) { return std::all_of(x.notes.begin(), x.notes.end(), [](const auto& v) { return v.empty(); }); });
    std::stable_sort(p.parts.begin(), p.parts.end(), [](const PartPlan& a, const PartPlan& b) { return int(a.part) < int(b.part); });
    takeSeats(c);
    planMix(c);
    // La peticion queda con lo que se ha decidido, para poder pedir cambios sobre ella.
    p.request.bpm = p.bpm;
    p.request.key = p.key;
    p.request.mode = p.scale == pitch::Scale::Major ? 1 : 2;
    p.request.palette = int(&picked - g.palettes.data());
    p.title = titleOf(p, picked);
    return p;
}

// Más fuerza o menos en una sola parte: lo flojo sube más que lo fuerte, y al revés; la pista entera, un poco; y la batería y el bajo, con más pegada.
void press(PartPlan& x, int energy) {
    if (energy == 0) return;
    const InstrumentInfo& info = instrumentInfo(x.type);
    for (int i = 0; i < info.numParams; ++i)
        if (std::strcmp(info.params[i].key, "punch") == 0 || std::strcmp(info.params[i].key, "drive") == 0)
            x.params[size_t(i)] = std::clamp(x.params[size_t(i)] + (energy > 0 ? 14.0f : 8.0f) * float(energy), info.params[i].min, info.params[i].max);
    const float k = energy > 0 ? 1 - 0.32f * float(energy) : 1 + 0.17f * float(energy);
    for (std::vector<Note>& v : x.notes)
        for (Note& n : v) n.velocity = std::clamp(int(std::lround(energy > 0 ? 127 - float(127 - n.velocity) * k : float(n.velocity) * k)), 1, 127);
    x.targetLufs += 1.2f * float(energy);
}

size_t notesIn(const PartPlan& x) {
    size_t n = 0;
    for (const std::vector<Note>& v : x.notes) n += v.size();
    return n;
}
// «Con menos notas», y al escribirla otra vez salen las mismas: se van las que caen entre tiempo y tiempo, una sí y otra no.
void thin(PartPlan& x) {
    for (std::vector<Note>& v : x.notes) {
        int last = -1;
        bool out = false;
        std::erase_if(v, [&](const Note& n) {
            const int inside = n.start % kTicksPerBeat;
            if (inside < 70 || inside > kTicksPerBeat - 70) return false;
            if (n.start != last) out = !out, last = n.start;   // un acorde se va entero
            return out;
        });
    }
}

}  // namespace

bool spotHere(const BeatSpot& r, const std::vector<SectionPlan>& all, size_t section) {
    const SectionPlan& s = all[section];
    if (s.kind != r.where) return false;
    if (r.nth < 0) return std::none_of(all.begin() + long(section) + 1, all.end(), [&](const SectionPlan& x) { return x.kind == s.kind; });
    return r.nth == 0 || s.nth == r.nth - 1;
}
bool spotNames(const BeatSpot& r, const PartPlan& x) {
    return std::find(r.parts.begin(), r.parts.end(), x.part) != r.parts.end() || std::any_of(r.sounds.begin(), r.sounds.end(), [&](Sound s) {
        if (soundDef(s).presets[0]) return sameFamily(s, soundOfPreset(x.preset.c_str()));
        const bool piece = s >= Sound::Congas && s <= Sound::OpenHats;   // congas, palmas... van en la pista de otros: esa no calla entera
        return x.part == soundDef(s).parts[0] && (!piece || r.who != BeatSpot::Quiet);
    });
}

BeatPlan compose(const BeatRequest& request) {
    if (request.touches.empty() && request.spots.empty()) return composeWhole(request, nullptr);
    BeatRequest bare = request;
    bare.touches.clear();
    bare.spots.clear();
    BeatPlan p = composeWhole(bare, nullptr);
    const BeatPlan base = p;
    const auto partIn = [](BeatPlan& q, Part part) -> PartPlan* {
        const auto it = std::find_if(q.parts.begin(), q.parts.end(), [&](const PartPlan& x) { return x.part == part; });
        return it == q.parts.end() ? nullptr : &*it;
    };
    // La que tiene su propio carácter se escribe otra vez con él, sobre la misma canción. Las demás ni se enteran.
    std::vector<char> done(request.touches.size(), 0);
    for (size_t i = 0; i < request.touches.size(); ++i) {
        if (done[i]) continue;
        const BeatTouch t = request.touches[i];
        BeatRequest own = base.request;
        if (t.mood != Mood::None) own.mood = t.mood, own.mood2 = Mood::None;
        const auto more = [](int& v, int by) { v = std::clamp(v + by, -2, 2); };
        more(own.energy, t.energy), more(own.density, t.density), more(own.bass, t.bass), more(own.bright, t.bright);
        if (t.seed) own.seeds.harmony = mixSeed(t.seed, 1), own.seeds.melody = mixSeed(t.seed, 2), own.seeds.drums = mixSeed(t.seed, 3), own.seeds.bass = mixSeed(t.seed, 4);
        BeatPlan with = composeWhole(own, &base);
        for (size_t k = i; k < request.touches.size(); ++k) {
            BeatTouch u = request.touches[k];
            u.part = t.part;
            if (!(u == t)) continue;
            done[k] = 1;
            PartPlan *mine = partIn(p, request.touches[k].part), *next = partIn(with, request.touches[k].part);
            if (!mine || !next) continue;
            const size_t was = notesIn(*mine);
            *mine = std::move(*next);
            if (t.density < 0 && t.mood == Mood::None && notesIn(*mine) * 10 > was * 9) thin(*mine);
            press(*mine, t.energy);
        }
    }
    // Quién suena en cada sitio. Al que tiene que sonar donde descansaba se le escribe lo suyo.
    const BeatPlan loud = p;
    std::unique_ptr<BeatPlan> awake;
    for (const BeatSpot& r : request.spots) {
        if (r.who == BeatSpot::Only && std::none_of(p.parts.begin(), p.parts.end(), [&](const PartPlan& x) { return spotNames(r, x); })) continue;   // no hay quien se quede
        for (size_t i = 0; i < p.sections.size(); ++i) {
            if (!spotHere(r, p.sections, i)) continue;
            for (PartPlan& x : p.parts) {
                const bool named = spotNames(r, x);
                if (r.who == BeatSpot::Quiet) {
                    if (named) x.notes[i].clear();
                    else if (x.inDrumBus) std::erase_if(x.notes[i], [&](const Note& n) { return std::find(r.sounds.begin(), r.sounds.end(), pieceSound(n.pitch)) != r.sounds.end(); });
                    continue;
                }
                if (!named) {
                    if (r.who == BeatSpot::Only) x.notes[i].clear();
                    continue;
                }
                x.notes[i] = loud.find(x.part)->notes[i];
                if (std::any_of(x.notes[i].begin(), x.notes[i].end(), [&](const Note& n) { return n.start < p.barTicks(); })) continue;
                if (!awake) {
                    BeatRequest q = base.request;
                    q.spots = request.spots;
                    awake = std::make_unique<BeatPlan>(composeWhole(q, &base));
                }
                if (const PartPlan* y = partIn(*awake, x.part)) x.notes[i] = y->notes[i];
            }
        }
    }
    std::erase_if(p.parts, [](const PartPlan& x) { return std::all_of(x.notes.begin(), x.notes.end(), [](const auto& v) { return v.empty(); }); });
    p.request.touches = request.touches;
    p.request.spots = request.spots;
    return p;
}

std::string BeatPlan::describe() const {
    const int sec = int(seconds() + 0.5);
    char tail[64];
    std::snprintf(tail, sizeof tail, " · %d BPM · ", int(bpm + 0.5));
    std::string s = genreName(request.genre);
    if (request.mood != Mood::None) s += std::string(" ") + moodName(request.mood);
    s += tail + keyText();
    std::snprintf(tail, sizeof tail, " · %d:%02d", sec / 60, sec % 60);
    s += tail;
    if (request.loop) s += " · Bucle de " + std::to_string(bars()) + (bars() == 1 ? " compás" : " compases");
    return title.empty() ? s : s + " · " + title;
}

namespace {

// El nombre de una nota tal como se lee en esa tonalidad: en Fa menor, Reb y no Do#.
const char* spelled(int pc, int key, pitch::Scale scale) {
    static const char* const flat[] = {"Do", "Reb", "Re", "Mib", "Mi", "Fa", "Solb", "Sol", "Lab", "La", "Sib", "Si"};
    static const char* const sharp[] = {"Do", "Do#", "Re", "Re#", "Mi", "Fa", "Fa#", "Sol", "Sol#", "La", "La#", "Si"};
    const int tonic = scale == pitch::Scale::Major ? key : (key + 3) % 12;  // la mayor de la armadura
    // Con seis alteraciones valen las dos: se dice Fa# mayor, pero Mib menor.
    const bool flats = tonic == 5 || tonic == 10 || tonic == 3 || tonic == 8 || tonic == 1 || (tonic == 6 && scale != pitch::Scale::Major);
    return (flats ? flat : sharp)[((pc % 12) + 12) % 12];
}

}  // namespace

std::string keyText(int key, pitch::Scale scale) { return std::string(spelled(key, key, scale)) + (scale == pitch::Scale::Major ? " mayor" : " menor"); }
std::string BeatPlan::keyText() const { return beat::keyText(key, scale); }

std::string BeatPlan::chordsText() const {
    std::string out;
    for (const compose::Chord& c : chords) {
        // El sufijo (m, 7, maj7...) sale del nombre del mismo acorde en Do.
        out += (out.empty() ? "" : " ") + std::string(spelled(c.root, key, scale)) + compose::chordNameSpanish({0, c.quality, -1}).substr(2);
        if (c.bass >= 0) out += std::string("/") + spelled(c.bass, key, scale);
    }
    return out;
}

std::vector<BeatRequest> proposals(const BeatRequest& r, int count) {
    std::vector<BeatRequest> out;
    std::vector<BeatPlan> plans;
    for (uint32_t k = 0; int(out.size()) < count && k < 64; ++k) {
        BeatRequest q = r;
        if (k) q.seeds = BeatSeeds::from(mixSeed(r.seeds.idea ^ r.seeds.melody, 0xA0u + k));
        BeatPlan p = compose(q);
        // Una propuesta nueva tiene que cambiar la idea: otra paleta o, al menos, otros acordes, otro bombo y otro tono.
        const bool strict = k < 40;
        const bool same = std::any_of(plans.begin(), plans.end(), [&](const BeatPlan& o) {
            const bool chords = o.chords.size() == p.chords.size() && std::equal(o.chords.begin(), o.chords.end(), p.chords.begin());
            return strict ? o.idea == p.idea || chords : chords && o.idea == p.idea;
        });
        if (same) continue;
        out.push_back(q);
        plans.push_back(std::move(p));
    }
    return out;
}

}  // namespace surge::beat
