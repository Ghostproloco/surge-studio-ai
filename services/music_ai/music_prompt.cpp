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

// ---- Para inventarla desde cero ----
// El mismo plan, contado como estan escritos los textos con los que aprendio la red: un parrafo en ingles con que es, que toca la melodia, el ritmo, el fondo, como
// avanza y como esta mezclada; y las partes, con lo que suena en cada una.
namespace {

struct Telling {
    const char *kind, *groove, *low, *mix;
};
// Orden de Genre.
constexpr std::array<Telling, size_t(Genre::Count)> kTold = {{
    {"modern trap instrumental", "crisp, rapid-fire hi-hats that roll in triplets, a hard, punchy kick and a sharp, snappy clap on the third beat", "a deep, booming 808 bass that slides between notes",
     "loud, bright and punchy, a polished modern hip-hop mix with crisp highs and a heavy, clean low end"},
    {"reggaeton instrumental", "a classic dembow drum machine beat with a punchy kick and sharp, cracking snares, moved along by shakers and Latin percussion", "a deep, round sub-bass line",
     "bright, warm and polished, a loud, radio-ready Latin urban mix with crisp highs and a tight, clean low end"},
    {"modern perreo reggaeton instrumental", "a hard-hitting dembow beat with a tight club kick, cracking snares and crisp percussion", "a heavy, sustained sub-bass",
     "loud, bright and clean, a modern Latin club mix with crisp highs and a powerful low end"},
    {"Dominican dembow instrumental", "a fast, raw dembow drum loop with a relentless kick and snare and busy percussion", "a heavy, bouncing bass", "loud, bright and energetic, a punchy street-party mix"},
    {"UK drill instrumental", "syncopated drill hi-hats with triplet rolls, hard off-beat snares and a punchy kick", "a sliding, distorted 808 bass",
     "dark, wide and punchy, a modern drill mix with crisp highs and a heavy low end"},
    {"90s boom bap hip-hop instrumental", "a dusty, swinging drum break with a thick kick, a cracking snare and loose hi-hats", "a warm, round bass line", "gritty but clear, a classic hip-hop mix with warm analog saturation"},
    {"contemporary R&B instrumental", "a laid-back groove with a soft, deep kick, crisp finger snaps, rimshots and delicate hi-hats", "a warm, round bass line",
     "polished, wide and intimate, a modern radio-ready mix with crisp, airy highs and a deep, clean low end"},
    {"Afrobeats instrumental", "a bouncy, syncopated Afrobeats groove with shakers, congas, rim clicks and a soft, deep kick", "a warm, melodic bass line", "bright, clean and modern, a light, danceable mix with crisp percussion"},
    {"corrido tumbado instrumental", "", "an upright tololoche bass that plucks the downbeats", "close and natural, a clear studio recording of real acoustic instruments with crisp string attack"},
    {"house instrumental", "a driving four-on-the-floor kick, off-beat open hi-hats, tight claps and shuffled percussion", "a deep, groovy bass line", "wide, bright and clean, a club-ready mix with sidechain pump"},
    {"modern pop instrumental", "tight pop drums with a big snare and crisp hi-hats", "a solid, round bass", "glossy, bright and wide, a radio-ready pop mix"},
    {"lo-fi hip-hop instrumental", "soft, dusty drums with a lazy swing, a muted kick and a gentle snare", "a mellow, round bass", "warm and cozy, a lo-fi mix with tape saturation and a touch of vinyl crackle"},
    {"ballad instrumental", "gentle, restrained drums that build slowly", "a soft, warm bass", "intimate and cinematic, with natural reverb and a wide, detailed sound"},
}};
const char* moodTold(Mood m) {
    switch (m) {
        case Mood::Dark: return "dark, moody";
        case Mood::Sad: return "melancholic, emotional";
        case Mood::Romantic: return "romantic, warm";
        case Mood::Happy: return "uplifting, joyful";
        case Mood::Aggressive: return "aggressive, hard-hitting";
        case Mood::Chill: return "smooth, relaxed";
        case Mood::Epic: return "epic, cinematic";
        case Mood::Party: return "energetic, danceable";
        case Mood::Dreamy: return "dreamy, atmospheric";
        default: return "";
    }
}
std::string article(const std::string& s) { return (std::strchr("aeiouAEIOU", s.empty() ? 'x' : s[0]) && s.rfind("UK", 0) != 0 ? "an " : "a ") + s; }
std::string upper(std::string s) {
    if (!s.empty() && s[0] >= 'a' && s[0] <= 'z') s[0] = char(s[0] - 'a' + 'A');
    return s;
}
// Lo que lee como una voz ("choir", "vocal pad") pide voces: en una instrumental para cantar encima se dice con otras palabras.
std::string noVoices(std::string t) {
    for (const auto& [from, to] : {std::pair{"dark choir pad", "dark atmospheric pad"}, {"airy vocal pad", "airy synth pad"}, {"choir pad", "wide atmospheric pad"}})
        if (t == from) return to;
    return t;
}
std::string sounds(const BeatPlan& p, Part part) {
    const PartPlan* const x = playing(p, part);
    return x ? noVoices(timbre(x->preset)) : "";
}
bool playsIn(const BeatPlan& p, Part part, size_t section) {
    const PartPlan* const x = p.find(part);
    return x && section < x->notes.size() && !x->notes[section].empty();
}
std::string list(const std::vector<std::string>& v);
// Los golpes que suenan, si no son una batería: "congas and hand claps". Vacío si hay bombo, caja o platos.
std::string handsOnly(const BeatPlan& p) {
    std::vector<std::string> out;
    for (const Part q : {Part::Kick, Part::Snare, Part::Hats, Part::Perc})
        if (const PartPlan* const x = playing(p, q))
            for (const auto& section : x->notes)
                for (const beat::Note& n : section) {
                    const Sound s = beat::pieceSound(n.pitch);
                    const char* const name = s == Sound::Count ? "" : wanted(s);
                    if (!*name && q != Part::Perc) return "";
                    if (*name && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
                }
    return list(out);
}
std::string list(const std::vector<std::string>& v) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) s += (i == 0 ? "" : i + 1 == v.size() ? " and " : ", ") + v[i];
    return s;
}
const char* plural(const std::string& t) { return t.size() > 1 && t.back() == 's' && t.substr(t.size() - 2) != "ss" ? "" : "s"; }

}  // namespace

std::string story(const BeatPlan& p) {
    const beat::BeatRequest& r = p.request;
    const Telling& g = kTold[size_t(r.genre)];
    const std::string lead = sounds(p, Part::Lead), chords = sounds(p, Part::Chords), arp = sounds(p, Part::Arp), counter = sounds(p, Part::Counter), pad = sounds(p, Part::Pad);
    const bool drums = hasStem(p, Stem::Drums), low = playing(p, Part::Bass);
    std::string mood = moodTold(r.mood), s;
    if (r.mood2 != Mood::None && r.mood2 != r.mood && *moodTold(r.mood2)) mood += std::string(mood.empty() ? "" : ", ") + moodTold(r.mood2);
    // Que es y quien lleva la melodia.
    std::string what = mood + (mood.empty() ? "" : " ") + (r.only && !drums ? "stripped-down " : "") + g.kind;
    if (r.year >= 1960) what += " in the style of the " + std::to_string(r.year / 10 * 10) + "s";
    s = upper(article(what));
    const std::string main = !lead.empty() ? lead : !arp.empty() ? arp : chords;
    const bool tune = !lead.empty() || !arp.empty();
    if (tune) s += " built around a catchy " + main + " melody that repeats as the main hook";
    else if (!chords.empty()) s += " built on " + chords + " chords";
    std::vector<std::string> under;
    if (!chords.empty() && chords != main) under.push_back(chords + " chords");
    if (!arp.empty() && arp != main && arp != chords) under.push_back(article(arp) + " arpeggio");
    if (!under.empty()) s += " over " + list(under);
    s += ". ";
    // El ritmo y el grave.
    const std::string hands = drums ? handsOnly(p) : std::string();
    std::string bass = g.low;
    if (low) {
        const std::string t = timbre(playing(p, Part::Bass)->preset);
        if (!t.empty()) bass = r.bass > 0 ? "a huge " + t : article(t);
        if (t.find("808") != std::string::npos && t.find("sliding") == std::string::npos && (r.glide || r.genre == Genre::Trap || r.genre == Genre::Drill)) bass += " that slides between notes";
        if (t.find("sub bass") != std::string::npos) bass = "a deep, round sub-bass line";
    }
    std::vector<std::string> who;
    for (const std::string& t : {main, chords, arp, counter, pad})
        if (!t.empty() && std::find(who.begin(), who.end(), t) == who.end()) who.push_back(t);
    if (r.only && !drums) {   // "solo a piano": que no traiga a nadie mas
        s += who.empty() ? "Nothing plays but the bass. " : "Nothing else plays: only " + list(who) + ", with no drums" + (low ? ". " : " and no bass. ");
    } else if (r.only && !who.empty()) {   // "solo guitarra y palmas"
        if (low) who.push_back("bass");
        who.push_back(hands.empty() ? "drums" : hands);
        s += "Nothing else plays: only " + list(who) + ". ";
    }
    if (!hands.empty()) s += "The rhythm comes from " + hands + " alone, with no drum kit" + (low ? ", over " + bass : "") + ". ";
    else if (drums) s += upper(*g.groove ? g.groove : "a light, simple drum beat") + (low ? ", locked in with " + bass : "") + ". ";
    else if (low) s += upper(bass) + " holds it together" + (r.only ? "" : ", with no drums") + ". ";
    else if (!r.only) s += "There are no drums and no bass. ";
    std::vector<std::string> extra;
    for (const Sound x : r.want)
        if (const char* const n = wanted(x); *n && hands.find(n) == std::string::npos) extra.push_back(n);
    if (!extra.empty()) s += "Extra detail comes from " + list(extra) + ". ";
    std::vector<std::string> back;
    for (const std::string& t : {pad, counter})
        if (!t.empty() && t != main && t != chords && std::find(back.begin(), back.end(), t) == back.end()) back.push_back(t);
    if (!back.empty()) s += upper(back.size() > 1 || !*plural(back[0]) ? list(back) + " fill the background. " : article(back[0]) + " fills the background. ");
    if (!tune && !(r.only && !drums))   // "sin melodía", "solo batería": que no la ponga ella
        s += !chords.empty() || !pad.empty() ? "There is no lead melody. " : low ? "There is no melody and there are no chords, only the drums and the bass. " : "Nothing else plays: " + std::string(hands.empty() ? "only drums, " : "") + "no melody, no chords and no bass. ";
    // Como avanza.
    const bool intro = !p.sections.empty() && p.sections.front().kind == SectionKind::Intro, hook = std::any_of(p.sections.begin(), p.sections.end(), [](const auto& x) { return x.kind == SectionKind::Chorus; }) && p.sections.size() > 1;
    if (!hands.empty()) s += r.loop || !intro ? "It plays in full from the first second. " : tune ? "The melody opens the track alone before the rhythm comes in. " : "It starts sparse and fills out. ";
    else if (r.loop || !intro) s += (drums ? "The full beat plays from the first second" : "It plays in full from the first second") + std::string(hook ? ", and the hook hits with extra layers and energy. " : ". ");
    else if (drums) {
        const bool early = playsIn(p, Part::Kick, 0) || playsIn(p, Part::Snare, 0);   // la entrada ya lleva ritmo
        s += (tune && !early ? "The melody opens the track alone before the full beat drops in" : early ? "A lighter intro comes first, then the full beat drops in" : "A sparse intro comes first, then the full beat drops in") +
             std::string(hook ? ", and the hook hits with extra layers and energy. " : ". ");
    }
    if (r.density <= -1) s += "The arrangement is minimal, with lots of space. ";
    if (r.density >= 1) s += "The arrangement is busy and detailed. ";
    std::string mix = g.mix;
    if (const size_t i = mix.find(" and a "); !low && i != std::string::npos && mix.find("low end", i) != std::string::npos) mix.resize(i);   // sin bajo no hay graves de los que presumir
    s += "The production is " + (r.only && !drums ? std::string("intimate and natural, a close recording with a warm room sound") : mix) + (r.bright <= -1 ? ", with a warm, dark tone" : "") + ". Purely instrumental.";
    return s;
}

std::string shots(const BeatPlan& p) {
    std::array<int, size_t(SectionKind::Count)> total{}, seen{};
    for (const beat::SectionPlan& x : p.sections) ++total[size_t(x.kind)];
    constexpr const char* k[] = {"Intro", "Verse", "Pre-Chorus", "Chorus", "Bridge", "Outro"};
    std::string out;
    for (size_t i = 0; i < p.sections.size(); ++i) {
        const beat::SectionPlan& x = p.sections[i];
        const size_t kind = size_t(x.kind);
        const int n = ++seen[kind];
        std::string who;
        for (const Part q : {Part::Lead, Part::Arp, Part::Chords, Part::Pad})
            if (who.empty() && playsIn(p, q, i)) who = sounds(p, q);
        std::string about = x.kind == SectionKind::Chorus ? "Instrumental Drop" : x.kind == SectionKind::Verse ? "Instrumental" : who;
        for (size_t j = 0; j < about.size(); ++j)
            if ((j == 0 || about[j - 1] == ' ') && about[j] >= 'a' && about[j] <= 'z') about[j] = char(about[j] - 'a' + 'A');
        out += std::string(out.empty() ? "" : "\n\n") + "[" + k[kind] + (x.kind == SectionKind::Verse && total[kind] > 1 ? " " + std::to_string(n) : "") + (about.empty() ? "" : " - " + about) + "]";
    }
    return out.empty() ? "[Instrumental]" : out;
}

}  // namespace surge::musicai
