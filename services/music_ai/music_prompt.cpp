#include "services/music_ai/music_prompt.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <vector>

#include "services/beat/beat_internal.h"

namespace surge::musicai {

using beat::BeatPlan;
using beat::Genre;
using beat::Mood;
using beat::Part;
using beat::PartPlan;
using beat::SectionKind;
using beat::Sound;

namespace {

struct Style {
    const char *what, *drums, *low, *mix;
};
// Orden de Genre.
constexpr std::array<Style, size_t(Genre::Count)> kStyles = {{
    {"modern trap instrumental", "hard trap drums, fast rolling hi-hats with triplet rolls, snappy clap and snare on the third beat, punchy kick",
     "deep booming 808 bass with glides", "loud and punchy professional hip hop production"},
    {"classic reggaeton instrumental", "classic dembow drum pattern, punchy kick, snappy reggaeton snares, latin percussion", "deep round sub bass",
     "clean warm latin urban production, radio ready"},
    {"modern perreo reggaeton instrumental", "hard-hitting dembow drums, tight club kick, cracking snares, crisp percussion", "heavy sub bass",
     "modern latin urban club production, loud and clean"},
    {"dominican dembow instrumental", "fast raw dembow drum loop, relentless kick and snare, energetic percussion", "heavy bouncing bass", "loud street party production"},
    {"UK drill instrumental", "syncopated drill hi-hats with triplets, hard snares, punchy kick", "sliding distorted 808 bass", "dark modern drill production, wide and punchy"},
    {"90s boom bap hip hop instrumental", "dusty swinging drum break, thick kick, cracking snare, loose hi-hats", "warm round bass line", "gritty vinyl sampled sound, warm analog mix"},
    {"modern R&B instrumental", "laid-back drums, soft snaps and rimshots, delicate hi-hats", "smooth warm bass", "polished intimate studio production, lush and wide"},
    {"afrobeats instrumental", "syncopated afrobeats drums, shakers, congas and rim clicks, bouncy groove", "warm melodic bass", "bright clean modern production"},
    {"corrido tumbado instrumental", "", "upright tololoche bass, plucked and woody", "close and natural recording of real acoustic instruments, regional mexican studio sound"},
    {"house instrumental", "four on the floor kick, offbeat open hi-hats, tight claps, shuffled percussion", "deep groovy bass line", "club ready mix with sidechain pump, wide and clean"},
    {"modern pop instrumental", "tight pop drums, big snare, crisp hi-hats", "solid bass", "glossy radio ready pop production"},
    {"lo-fi hip hop instrumental", "soft dusty drums, lazy swing, muted kick and snare", "mellow round bass", "warm tape saturation, vinyl crackle, cozy lo-fi mix"},
    {"emotional ballad instrumental", "gentle drums, soft brushes, slow build", "soft warm bass", "intimate cinematic production with natural reverb"},
}};

const char* moodWord(Mood m) {
    switch (m) {
        case Mood::Dark: return "dark and moody";
        case Mood::Sad: return "melancholic and emotional";
        case Mood::Romantic: return "romantic and warm";
        case Mood::Happy: return "uplifting and bright";
        case Mood::Aggressive: return "aggressive and hard-hitting";
        case Mood::Chill: return "relaxed and smooth";
        case Mood::Epic: return "epic and cinematic";
        case Mood::Party: return "energetic, party vibe";
        case Mood::Dreamy: return "dreamy and atmospheric";
        default: return "";
    }
}

struct Named {
    const char *start, *name;
};
// El preajuste dice el instrumento y su caracter. Primero los mas largos: "piano_electrico" es tambien "piano...".
constexpr Named kTimbres[] = {
    {"campana_oscura", "dark bell"}, {"campana_hielo", "icy bell"}, {"campana", "glass bell"}, {"caja_musica", "music box"}, {"celesta", "celesta"},
    {"piano_electrico_lofi", "lo-fi electric piano"}, {"piano_electrico", "electric piano"}, {"piano_oscuro", "dark felt piano"}, {"piano_pop", "bright pop piano"},
    {"piano", "grand piano"}, {"organo", "soft organ"}, {"marimba", "marimba"}, {"kalimba", "kalimba"}, {"vibrafono", "vibraphone"}, {"steel_drum", "steel drum"},
    {"guitarra_acero", "acoustic steel string guitar"}, {"guitarra_romantica", "romantic nylon guitar"}, {"guitarra", "nylon spanish guitar"}, {"requinto", "requinto guitar"},
    {"docerola", "twelve string guitar"}, {"bajo_sexto", "bajo sexto guitar"}, {"electrica_oscura", "dark electric guitar"}, {"electrica", "clean electric guitar"}, {"arpa", "harp"},
    {"cuerdas_oscuras", "dark string section"}, {"cuerdas", "string section"}, {"pizzicato", "pizzicato strings"}, {"coro_oscuro", "dark choir pad"}, {"coro", "choir pad"},
    {"voces", "airy vocal pad"}, {"pad_oscuro", "dark synth pad"}, {"pad_ancho", "wide synth pad"}, {"pad", "warm synth pad"}, {"flauta_pan", "pan flute"}, {"flauta_oscura", "dark flute"},
    {"flauta", "flute"}, {"silbido", "whistle"}, {"trompeta", "trumpet"}, {"trombon", "trombone"}, {"charcheta", "charchetas alto horns"}, {"tuba", "tuba"}, {"acordeon", "accordion"},
    {"lead_flauta", "synth flute lead"}, {"lead_seno", "pure sine synth lead"}, {"lead", "synth lead"}, {"pluck_tropical", "tropical synth pluck"}, {"pluck_oscuro", "dark synth pluck"},
    {"pluck", "synth pluck"}, {"stab", "house piano stab"}, {"supersierra", "supersaw synth"}, {"808_roto", "heavily distorted 808 bass"}, {"808_saturado", "saturated 808 bass"},
    {"808_drill", "sliding 808 bass"}, {"808", "deep 808 bass"}, {"sub", "deep sub bass"}, {"log_drum", "log drum bass"}, {"reese", "dark reese bass"}, {"bajo_electrico", "electric bass guitar"},
    {"bajo", "synth bass"}, {"contrabajo", "upright double bass"}, {"tololoche", "upright tololoche bass"},
};

std::string timbre(const std::string& preset) {
    const char* best = "";
    size_t most = 0;
    for (const Named& n : kTimbres) {
        const size_t len = std::strlen(n.start);
        if (len > most && preset.compare(0, len, n.start) == 0) best = n.name, most = len;
    }
    return best;
}

bool plays(const PartPlan& p) {
    return std::any_of(p.notes.begin(), p.notes.end(), [](const std::vector<beat::Note>& n) { return !n.empty(); });
}
const PartPlan* playing(const BeatPlan& p, Part part) {
    const PartPlan* const x = p.find(part);
    return x && plays(*x) ? x : nullptr;
}

// Las frases que de verdad se piden, separadas por comas. Sin repetir ninguna.
struct Words {
    std::vector<std::string> all;
    void add(const std::string& s) {
        if (!s.empty() && std::find(all.begin(), all.end(), s) == all.end()) all.push_back(s);
    }
    std::string text() const {
        std::string out;
        for (const std::string& s : all) out += (out.empty() ? "" : ", ") + s;
        if (!out.empty() && out[0] >= 'a' && out[0] <= 'z') out[0] = char(out[0] - 'a' + 'A');
        return out;
    }
};

const char* wanted(Sound s) {
    switch (s) {
        case Sound::Congas: return "congas";
        case Sound::Bongos: return "bongos";
        case Sound::Timbales: return "timbales";
        case Sound::Guira: return "guira scraper";
        case Sound::Shaker: return "shaker";
        case Sound::Tambourine: return "tambourine";
        case Sound::Cowbell: return "cowbell";
        case Sound::Claps: return "hand claps";
        case Sound::Snaps: return "finger snaps";
        case Sound::Rim: return "rimshots";
        case Sound::Toms: return "toms";
        case Sound::OpenHats: return "open hi-hats";
        case Sound::AirHorn: return "air horn";
        case Sound::Siren: return "siren effects";
        case Sound::Vinyl: return "vinyl crackle";
        case Sound::Rain: return "rain ambience";
        case Sound::Risers: return "risers and transitions";
        default: return "";
    }
}

}  // namespace

const char* stemKey(Stem s) {
    constexpr const char* k[] = {"todo", "bateria", "bajo", "musica"};
    return k[std::clamp(int(s), 0, int(Stem::Count) - 1)];
}
const char* stemName(Stem s) {
    constexpr const char* k[] = {"Todo", "Batería", "Bajo", "Melodía y acordes"};
    return k[std::clamp(int(s), 0, int(Stem::Count) - 1)];
}

bool inStem(Part p, Stem s) {
    switch (s) {
        case Stem::All: return true;
        case Stem::Drums: return p == Part::Kick || p == Part::Snare || p == Part::Hats || p == Part::Perc;
        case Stem::Bass: return p == Part::Bass;
        default: return p == Part::Chords || p == Part::Pad || p == Part::Arp || p == Part::Lead || p == Part::Counter;
    }
}
bool hasStem(const BeatPlan& p, Stem s) {
    return std::any_of(p.parts.begin(), p.parts.end(), [&](const PartPlan& x) { return inStem(x.part, s) && plays(x); });
}

std::string caption(const BeatPlan& p, Stem s) {
    const Style& style = kStyles[size_t(p.request.genre)];
    const beat::BeatRequest& r = p.request;
    const bool drums = hasStem(p, Stem::Drums) && s != Stem::Bass && s != Stem::Music, bass = playing(p, Part::Bass) && s != Stem::Drums && s != Stem::Music,
               music = s != Stem::Drums && s != Stem::Bass;
    const bool alone = r.only && s == Stem::All && !drums;   // "solo a piano": sin el sonido de estudio del género
    Words w;
    std::string first = moodWord(r.mood);
    if (*moodWord(r.mood2) && r.mood2 != r.mood) first += std::string(first.empty() ? "" : ", ") + moodWord(r.mood2);
    if (s == Stem::Drums) first += std::string(first.empty() ? "" : " ") + "drum track only, isolated drums for a " + style.what;
    else if (s == Stem::Bass) first += std::string(first.empty() ? "" : " ") + "solo bass track, isolated bass for a " + style.what;
    else if (s == Stem::Music) first += std::string(first.empty() ? "" : " ") + "melodic loop without drums for a " + style.what;
    else if (alone) {
        std::vector<std::string> who;
        for (Part x : {Part::Lead, Part::Chords, Part::Arp, Part::Counter, Part::Pad, Part::Bass})
            if (const PartPlan* const q = playing(p, x))
                if (const std::string t = timbre(q->preset); !t.empty() && std::find(who.begin(), who.end(), t) == who.end()) who.push_back(t);
        std::string names;
        for (size_t k = 0; k < who.size(); ++k) names += (k == 0 ? who.size() == 1 ? "solo " : "" : k + 1 == who.size() ? " and " : ", ") + who[k];
        first += std::string(first.empty() ? "" : " ") + names + (who.size() > 1 ? " only" : "") + ", stripped-down " + style.what;
    }
    else first += std::string(first.empty() ? "" : " ") + style.what;
    if (r.year >= 1960) first += ", " + std::to_string(r.year / 10 * 10) + "s style";
    w.add(first);

    // Lo que suena, por orden de importancia: la red hace mas caso a lo primero.
    if (music) {
        const auto say = [&](Part part, const char* role) {
            const PartPlan* const x = playing(p, part);
            const std::string t = x ? timbre(x->preset) : "";
            if (!t.empty()) w.add(t + role);
        };
        say(Part::Lead, " melody");
        say(Part::Chords, " chords");
        say(Part::Arp, " arpeggio");
        say(Part::Counter, " countermelody");
        say(Part::Pad, "");
    }
    if (bass) {
        const std::string t = timbre(playing(p, Part::Bass)->preset);
        w.add(t.empty() ? style.low : r.bass > 0 ? "huge " + t : t);
        if (r.glide || r.genre == Genre::Drill) w.add("808 glides");
    }
    if (drums) w.add(style.drums);
    for (const Sound x : r.want)
        if (const char* const n = wanted(x); *n && (s == Stem::All || (s == Stem::Drums && x < Sound::AirHorn))) w.add(n);
    if (s == Stem::All && !drums) w.add("no drums");
    if (alone) w.add(bass ? "only these instruments" : "no bass, no synths, only these instruments");

    if (r.energy >= 1) w.add(r.energy > 1 ? "maximum energy" : "high energy");
    if (r.energy <= -1) w.add("calm and restrained");
    if (r.density <= -1) w.add("minimal, lots of space");
    if (r.density >= 1) w.add("busy and detailed arrangement");
    if (r.bright >= 1) w.add("bright crisp highs");
    if (r.bright <= -1) w.add("warm dark tone");
    w.add(alone ? "intimate close-mic recording, natural dynamics, warm room" : style.mix);
    w.add("instrumental, no vocals");
    return w.text();
}

std::string tags(const BeatPlan& p) {
    std::array<int, size_t(SectionKind::Count)> total{}, seen{};
    for (const beat::SectionPlan& x : p.sections) ++total[size_t(x.kind)];
    constexpr const char* k[] = {"Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "Outro"};
    std::string out;
    for (const beat::SectionPlan& x : p.sections) {
        const size_t i = size_t(x.kind);
        const int n = ++seen[i];
        out += std::string(out.empty() ? "" : "\n\n") + "[" + k[i] + (x.kind == SectionKind::Verse && total[i] > 1 ? " " + std::to_string(n) : "") + "]\n[Instrumental]";
    }
    return out.empty() ? "[Instrumental]" : out;
}

std::string keyName(const BeatPlan& p) {
    constexpr const char* k[] = {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"};
    return std::string(k[size_t((p.key % 12 + 12) % 12)]) + (compose::isMinorScale(p.scale) ? " minor" : " major");
}

std::string meter(const BeatPlan& p) { return p.den == 8 ? "6" : std::to_string(p.num); }

}  // namespace surge::musicai
