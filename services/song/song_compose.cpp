// La canción entera: tonalidad para esa voz, qué líneas comparten melodía, ritmo y notas de cada una, respiraciones y
// adornos.
//
// Cada parte tiene unas pocas melodías («a?b.a?c.»: la primera y la tercera línea cantan lo mismo y acaban distinto).
// De cada melodía se escriben muchas versiones y se queda la que mejor suena; las líneas que la comparten la imitan
// adaptándola a sus sílabas y a sus acordes. El estribillo que vuelve se copia nota por nota.
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>

#include "services/song/song_internal.h"

namespace surge::song {

int midiOf(double hz) { return hz > 0 ? int(std::lround(pitch::hzToMidi(hz))) : 0; }

int SungLine::start() const {
    for (const auto& v : notes)
        if (!v.empty()) return v.front().start;
    return from;
}
int SungLine::end() const {
    for (size_t i = notes.size(); i-- > 0;)
        if (!notes[i].empty()) return notes[i].back().end();
    return from;
}

namespace {
const VoicePart* partOf(const Song& s, const std::string& id) {
    for (const VoicePart& p : s.parts)
        if (p.id == id) return &p;
    return nullptr;
}
}  // namespace

const SungLine* Song::find(const std::string& lineId, const std::string& part) const {
    if (const VoicePart* p = partOf(*this, part))
        for (const SungLine& l : p->lines)
            if (l.id == lineId) return &l;
    return nullptr;
}
SungLine* Song::find(const std::string& lineId, const std::string& part) { return const_cast<SungLine*>(static_cast<const Song*>(this)->find(lineId, part)); }

int Song::sectionAt(int tick) const {
    const int bar = tick / std::max(1, barTicks());
    for (size_t i = 0; i < sections.size(); ++i)
        if (bar >= sections[i].firstBar && bar < sections[i].firstBar + sections[i].bars) return int(i);
    return -1;
}

const compose::Chord& Song::chordAt(int tick) const {
    static const compose::Chord none{};
    if (chords.empty()) return none;
    const int sec = sectionAt(tick);
    int loop = 0;
    for (int t : chordTicks) loop += t;
    int t = tick - (sec >= 0 ? sections[size_t(sec)].firstBar * barTicks() : 0);
    t = loop > 0 ? ((t % loop) + loop) % loop : 0;
    for (size_t i = 0; i < chords.size(); ++i) {
        if (t < chordTicks[i]) return chords[i];
        t -= chordTicks[i];
    }
    return chords[0];
}

bool Song::operator==(const Song& o) const {
    if (chords.size() != o.chords.size()) return false;
    for (size_t i = 0; i < chords.size(); ++i)
        if (chords[i].root != o.chords[i].root || chords[i].quality != o.chords[i].quality || chords[i].bass != o.chords[i].bass) return false;
    return ok == o.ok && error == o.error && request == o.request && beat == o.beat && title == o.title && bpm == o.bpm && num == o.num && den == o.den && key == o.key && scale == o.scale &&
           chordTicks == o.chordTicks && low == o.low && high == o.high && sections == o.sections && parts == o.parts && style == o.style && sungBy == o.sungBy && sungOwn == o.sungOwn && notices == o.notices &&
           gone == o.gone && kept == o.kept && cuts == o.cuts;
}

Stage::Stage(const Song& song)
    : s(song), own(song.request.ownFlow ? ownFlow(song.request.singer.flow, song.bpm, song.num) : OwnFlow{}), f(leaning(flowFor(song.request), own, song.barTicks())), bar(song.barTicks()) {
    h.chords = song.chords;
    h.ticks = song.chordTicks;
    h.key = song.key;
    h.major = song.scale == pitch::Scale::Major;
    h.mask = pitch::scaleMask(song.scale, song.key);
}

int Stage::swung(int tick) const {
    const float swing = s.num == 3 ? 0.0f : beat::genreDef(s.beat.genre).swing;
    if (swing <= 0) return tick;
    const int step = beat::kTicksPerBeat / 4, st = tick / step, inside = tick % step;
    const float late = swing * float(step) / 3.0f;
    return tick + (st % 2 == 1 ? int(late * float(step - inside) / float(step)) : int(late * float(inside) / float(step)));
}

float Stage::strongAt(int section, int tick, bool triplet) const {
    int t = tick - sectionStart(section);
    t = ((t % bar) + bar) % bar;
    if (triplet) {
        static const float k[12] = {1.0f, 0.10f, 0.34f, 0.80f, 0.10f, 0.34f, 0.95f, 0.10f, 0.34f, 0.80f, 0.10f, 0.38f};
        return k[(t + 160) / 320 % 12];
    }
    const int steps = bar / 240;
    return f.strong[size_t((t + 120) / 240 % steps)];
}

namespace {

// ---- La voz ----
struct Register {
    int lo = 48, hi = 62;            // lo que se usa
    float verse = 53, chorus = 57, spoken = 52;
};

Register registerFor(const SongRequest& r, const FlowDef& f) {
    voice::VoiceRange v = r.voice;
    if (!v.known()) v = {131, 185, 294};   // ni grave ni aguda
    int lo = midiOf(v.low) + 1, hi = midiOf(v.high) + 2;
    const int mid = midiOf(v.mid);
    // Una voz entrenada hablando se queda corta para cantar: se estira un poco hacia arriba, que es donde da de sí.
    if (hi - lo < 13) hi = lo + 13;
    lo = std::max(lo, mid - 9);
    hi = std::min(hi, std::max(mid + 12, lo + 13));
    const int t = std::clamp(r.transpose, -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
    Register g;
    g.lo = lo + t;
    g.hi = hi + t;
    const float w = float(g.hi - g.lo);
    const bool gentle = f.genre == Genre::LoFi || f.genre == Genre::RnB || f.genre == Genre::House;
    g.verse = float(g.lo) + w * 0.40f;
    g.chorus = float(g.lo) + w * (gentle ? 0.60f : 0.66f);
    g.spoken = float(g.lo) + w * 0.34f;
    // Si se le ha oído cantar no hay que suponer nada: el verso va donde pasa más tiempo, el estribillo por encima, y no pasa de la nota más aguda en la
    // que se ha quedado de verdad.
    if (const voice::SingerHabits& s = r.singer; s.sungSeconds >= 8 && s.high > s.low) {
        // Pesa lo que se le ha oído cantar, y qué parte es de todo lo suyo: cuatro estribillos de quien siempre rapea no son su registro.
        const float know = float(s.sungSeconds / (s.sungSeconds + 20.0) * std::min(1.0, (1.0 - s.spoken) / 0.2)), up = float(t);
        double top = std::max(s.top, s.high), floor = std::min(std::max(s.bottom, s.low - 2.0), s.from - 1.0);
        top = std::max(top, floor + 10.0);
        const double chorus = std::min(s.to + (gentle ? -0.5 : 0.5), top - 4.0), verse = std::min(std::max(s.from + 0.35 * (s.to - s.from), floor + 3.0), chorus - 1.5);
        const auto near = [&](float rule, double own) { return rule + know * (float(own) + up - rule); };
        g.lo = int(std::lround(near(float(g.lo), floor)));
        g.hi = std::max(g.lo + 9, int(std::lround(near(float(g.hi), top))));
        g.verse = near(g.verse, verse);
        g.chorus = near(g.chorus, chorus);
        g.spoken = near(g.spoken, s.talk > 0 ? s.talk : verse - 2.0);
        // Y sin alejarse de lo que ha practicado su voz: más allá, en vez de parecerse a la persona, se estropea (fitTo, con el que se avisa después).
        if (r.voice.known()) {
            g.lo = std::max(g.lo, midiOf(r.voice.low) - 3 + t);
            g.hi = std::max(g.lo + 9, std::min(g.hi, midiOf(r.voice.high) + 10 + t));
            g.verse = std::clamp(g.verse, float(g.lo) + 2, float(g.hi) - 3);
            g.chorus = std::clamp(g.chorus, float(g.lo) + 3, float(g.hi) - 2);
        }
    } else if (r.singer.talk > 0) g.spoken = 0.5f * (g.spoken + float(r.singer.talk) + float(t));
    return g;
}

// La tonalidad en la que esa voz canta cómoda, entre las que le van a los instrumentos del género.
int keyForVoice(const SongRequest& r, const Register& g, const beat::BeatPlan& plan) {
    const beat::GenreDef& d = beat::genreDef(r.beat.genre);
    bool strings = r.beat.genre == Genre::Corrido;
    if (plan.request.palette >= 0 && size_t(plan.request.palette) < d.palettes.size()) {
        const beat::Palette& p = d.palettes[size_t(plan.request.palette)];
        for (const char* x : {p.chords, p.arp})
            strings = strings || (x && (std::strstr(x, "guitarra") || std::strstr(x, "requinto") || std::strstr(x, "docerola")));
    }
    // Las mismas listas que usa la instrumental: con cuerdas al aire, o donde el 808 tiene cuerpo.
    static const std::vector<int> open = {4, 9, 2, 11, 7, 0}, deep = {5, 6, 7, 3, 1, 8, 0, 2, 10};
    // La tónica, algo por debajo del centro del verso: así el estribillo sube hasta la quinta y la octava.
    const double want = double(g.lo) + 0.27 * double(g.hi - g.lo);
    int best = plan.key;
    double low = 1e9;
    for (int k : strings ? open : deep) {
        double off = std::fmod(double(k) - want + 120.0, 12.0);
        off = std::min(off, 12.0 - off);
        const double cost = off + 1.6 * double(mixSeed(r.seeds.melody, 0x4B00u + uint32_t(k)) % 1000u) / 1000.0;
        if (cost < low) low = cost, best = k;
    }
    return best;
}

// ---- Qué línea canta qué melodía ----
struct Role {
    std::string tune;                // nombre de la melodía: "v0a", "c0b"
    Cadence cadence = Cadence::Closed;
};

const char* familyOf(SectionKind k) {
    switch (k) {
        case SectionKind::Verse: return "v";
        case SectionKind::PreChorus: return "p";
        case SectionKind::Chorus: return "c";
        case SectionKind::Bridge: return "u";
        case SectionKind::Intro: return "i";
        default: return "f";
    }
}

std::vector<Role> assignTunes(const LyricSection& s, const FlowDef& f, SectionKind kind, Delivery d, uint32_t seed) {
    const size_t n = s.lines.size();
    const bool chorus = kind == SectionKind::Chorus || kind == SectionKind::Outro;
    const std::array<const char*, 4>& options = chorus ? f.chorusTunes : f.verseTunes;
    std::vector<std::string> plain;
    for (const Line& l : s.lines) plain.push_back(plainText(l.text));
    const auto letterAt = [](const char* p, size_t i) { return p[(i % 4) * 2]; };
    const char* pick = options[0];
    double best = -1e9;
    for (size_t o = 0; o < options.size(); ++o) {
        double v = 1.4 * double(mixSeed(seed, 0x7000u + uint32_t(o)) % 1000u) / 1000.0;
        for (size_t i = 0; i < n; ++i)
            for (size_t j = i + 1; j < n && j / 4 == i / 4; ++j) {
                const bool same = letterAt(options[o], i) == letterAt(options[o], j), text = plain[i] == plain[j];
                const int diff = std::abs(int(s.lines[i].syllables.size()) - int(s.lines[j].syllables.size()));
                if (text) v += same ? 3.0 : -3.0;
                else if (same) v += (diff <= 1 ? 0.6 : diff >= 3 ? -0.4 * (diff - 2) : 0.0) + (s.lines[i].scheme != '-' && s.lines[i].scheme == s.lines[j].scheme ? 0.4 : 0.0);
            }
        if (v > best) best = v, pick = options[o];
    }
    const bool rap = d != Delivery::Sung;
    std::vector<Role> out(n);
    for (size_t i = 0; i < n; ++i) {
        // Los versos rapeados cambian de flow cada cuatro líneas y vuelven al primero; los cantados mantienen el suyo.
        const size_t block = i / 4;
        const int set = chorus || !rap ? 0 : (block % 2 == 0 ? 0 : int(block / 2) % 2 + 1);
        Role& r = out[i];
        r.tune = std::string(familyOf(kind)) + std::to_string(set) + letterAt(pick, i);
        r.cadence = pick[(i % 4) * 2 + 1] == '?' ? Cadence::Open : Cadence::Closed;
        if (kind == SectionKind::PreChorus && i + 1 == n) r.cadence = Cadence::Open;   // deja con ganas del estribillo
        else if (kind == SectionKind::Bridge && i + 1 == n) r.cadence = Cadence::Open;
        else if (i + 1 == n) r.cadence = Cadence::Closed;
        for (size_t j = 0; j < i; ++j)
            if (plain[j] == plain[i]) {
                r.tune = out[j].tune;   // la misma frase, la misma melodía
                break;
            }
    }
    return out;
}

// ---- Una línea ----
struct Tune {
    int id = -1;
    Groove groove;
    Shape shape;
    std::vector<int> at, pitch;      // de cada sílaba: pulsos desde el principio del hueco, y nota
    int stressAt = -1000000;
    int width = 0;                   // pulsos del hueco
    std::vector<float> lean;         // con el ritmo de la persona: en qué sílabas se apoya (2) y en cuáles no (1)
    std::vector<int> spare;          // los sitios de su frase que a esta línea le han sobrado: a otra con más sílabas le valen
    std::vector<int> phrases;        // de cuáles de sus frases sale
    bool empty() const { return at.empty(); }
};
// Una frase de la persona en el hueco de un verso, en pasos de su rejilla.
struct Idea {
    PhraseSteps her;
    int step = 240;                  // pulsos de un paso (320: tresillos)
    std::vector<int> phrases;        // cuál es, o cuáles si son varias seguidas
    double good = 0;
};

struct LineJob {
    SungLine* line = nullptr;
    SectionKind kind = SectionKind::Verse;
    int free = 0;                    // desde qué pulso puede sonar (lo anterior ya ha acabado y se ha respirado)
    int reserve = 0;                 // pulsos del final que ocupa la anacrusa de la siguiente
    int lead = 1 << 30;              // cuánto puede adelantarse a su hueco (su propia anacrusa)
    Cadence cadence = Cadence::Closed;
    const Tune* model = nullptr;
    double grip = 1;                 // cuánto se agarra a su ritmo
    bool other = false;              // el modelo es de otras palabras: primero, que los acentos caigan bien
    bool exact = false;              // o de las mismas sobre otros acordes: el ritmo no se toca, solo las notas
    uint32_t seed = 1;
    int tries = 24;
    const std::vector<Idea>* ideas = nullptr;   // con qué frases suyas se puede decir, si ya se ha pensado
    const std::vector<int>* used = nullptr;     // cuántas melodías de esta canción han salido ya de cada una
};

const std::vector<std::array<float, 5>>& contoursFor(SectionKind k, bool spoken) {
    static const std::vector<std::array<float, 5>> verse = {{-0.3f, 0.4f, 0.7f, 0.2f, -0.6f}, {0.5f, 0.6f, 0.1f, -0.2f, -0.7f}, {-0.6f, 0.1f, 0.3f, 0.5f, 0.0f}, {0.1f, 0.7f, 0.0f, 0.4f, -0.5f},
                                                            {-0.2f, 0.2f, -0.4f, 0.5f, -0.3f}};
    static const std::vector<std::array<float, 5>> chorus = {{-0.2f, 0.8f, 0.9f, 0.3f, -0.4f}, {0.9f, 0.7f, 0.2f, 0.4f, -0.5f}, {-0.6f, 0.2f, 0.9f, 0.7f, 0.0f}, {0.3f, 0.9f, 0.0f, 0.7f, -0.3f},
                                                             {0.0f, 1.0f, 0.3f, -0.2f, -0.6f}};
    static const std::vector<std::array<float, 5>> climb = {{-0.7f, -0.3f, 0.1f, 0.5f, 0.8f}, {-0.5f, 0.1f, -0.2f, 0.5f, 0.6f}, {-0.8f, -0.4f, 0.2f, 0.4f, 0.4f}};
    static const std::vector<std::array<float, 5>> bridge = {{0.6f, 0.2f, -0.2f, 0.2f, 0.5f}, {0.8f, 0.8f, 0.4f, 0.0f, 0.3f}, {-0.4f, 0.4f, 0.8f, 0.6f, 0.5f}};
    static const std::vector<std::array<float, 5>> talk = {{0.3f, 0.5f, 0.3f, 0.2f, -0.6f}, {0.0f, 0.5f, 0.2f, 0.5f, -0.4f}, {0.5f, 0.3f, 0.0f, 0.3f, -0.7f}};
    if (spoken) return talk;
    if (k == SectionKind::PreChorus) return climb;
    if (k == SectionKind::Bridge) return bridge;
    return k == SectionKind::Chorus || k == SectionKind::Outro ? chorus : verse;
}

// Segundos que se queda la última sílaba.
double tailSeconds(Delivery d, SectionKind k, double beat) {
    const bool chorus = k == SectionKind::Chorus || k == SectionKind::Bridge || k == SectionKind::Outro;
    if (d == Delivery::Spoken) return 0.26;
    if (d == Delivery::Melodic) return chorus ? 0.75 : 0.45;
    return chorus ? std::max(1.35, 1.8 * beat) : std::max(0.85, 1.3 * beat);   // en lo lento se sostiene más
}
constexpr int kOver = beat::kTicksPerBeat * 3 / 2;   // lo que puede pasarse una línea de su hueco si la siguiente entra tarde
double breathSeconds(Delivery d) { return d == Delivery::Spoken ? 0.24 : d == Delivery::Melodic ? 0.30 : 0.40; }

// Lo que hay que dejar entre la última sílaba de una línea y la primera de la siguiente: su cola y el aire. Apurando, menos.
double closing(Delivery d, bool tight) { return (breathSeconds(d) + (d == Delivery::Spoken ? 0.22 : 0.34)) * (tight ? 0.6 : 1.0); }

class Writer {
  public:
    Writer(const Stage& st, const Register& g) : st_(st), g_(g) {}

    // Escribe la línea. Si no imita a nadie, prueba 't.tries' versiones y se queda con la mejor. Devuelve lo que hace
    // falta para que otra la imite.
    Tune write(const LineJob& t) const {
        SungLine& l = *t.line;
        Tune best;
        double top = -1e18;
        if (t.model && t.exact) best = attempt(t, t.seed, top);
        if (t.model && (t.other || t.exact) && best.empty()) {
            top = -1e18;
            // Cuanto más se parezca a lo que había, mejor, mientras los acentos caigan en su sitio. Si no caen, se prueba a
            // entrar en otro momento.
            for (int g = 0; g < 8; ++g)
                for (double grip : {1.0, 0.7, 0.45, 0.25, 0.1}) {
                    Tune like = *t.model;
                    if (g > 0) {
                        const bool triplet = like.groove.triplet;
                        like.groove = grooveFor(t, mixSeed(t.seed, 0xA00u + uint32_t(g)), triplet ? 320 : 240);
                        like.groove.triplet = triplet;
                    }
                    LineJob k = t;
                    k.model = &like;
                    k.grip = grip;
                    k.exact = false;
                    double score = 0;
                    Tune x = attempt(k, t.seed, score);
                    if (x.empty()) continue;
                    double good = 0, all = 0;
                    for (size_t i = 0; i < x.at.size(); ++i)
                        if (const Syllable& s = l.line.syllables[i]; s.stress) {
                            all += 1;
                            good += st_.strongAt(l.section, l.from + x.at[i], x.groove.triplet) >= kStrong ? 1 : 0;
                        }
                    const double value = (all > 0 ? good / all : 1.0) + 0.06 * grip + 0.01 * score - (g > 0 ? 0.05 : 0.0);
                    if (value > top + 1e-9) top = value, best = std::move(x);
                }
        }
        const int tries = t.model ? (best.empty() ? 1 : 0) : std::max(1, t.tries);
        // Una melodía nueva para alguien cuyo ritmo se sabe sale de una frase suya: con ella se prueban las mismas veces. Si no se puede decir, con la siguiente.
        if (!t.model && st_.own.known())
            for (const Idea& idea : t.ideas ? *t.ideas : ideasFor(t))
                for (int k = 0; k < tries && (k == 0 || !best.empty()) && (best.empty() || best.phrases == idea.phrases); ++k) {
                    double score = -1e18;
                    Tune x = attempt(t, mixSeed(t.seed, 0x900u + uint32_t(k)), score, &idea);
                    if (!x.empty() && score > top) top = score, best = std::move(x);
                }
        for (int k = 0; k < tries && (t.model || best.empty() || !st_.own.known()); ++k) {
            double score = -1e18;
            Tune x = attempt(t, mixSeed(t.seed, 0x900u + uint32_t(k)), score);
            if (!x.empty() && score > top) top = score, best = std::move(x);
        }
        l.notes.assign(l.line.syllables.size(), {});
        if (best.empty()) return best;
        l.triplet = best.groove.triplet;
        for (size_t i = 0; i < best.at.size(); ++i) {
            SungNote n;
            n.start = l.from + best.at[i];
            n.length = i + 1 < best.at.size() ? best.at[i + 1] - best.at[i] : st_.ticksOf(0.2);
            n.pitch = best.pitch[i];
            n.velocity = 96;
            l.notes[i].push_back(n);
        }
        return best;
    }

    // La melodía de una línea ya escrita, para que otra con otras palabras la siga.
    Tune follow(const SungLine& o, const LineJob& t, int shift = 0) const {
        Tune x;
        const int stressed = lastStress(o.line);
        for (size_t i = 0; i < o.notes.size(); ++i) {
            if (o.notes[i].empty()) continue;
            // En una sílaba adornada cuenta la nota que se queda.
            const SungNote& stay = *std::max_element(o.notes[i].begin(), o.notes[i].end(), [](const SungNote& a, const SungNote& b) { return a.length < b.length; });
            x.at.push_back(o.notes[i][0].start - o.from);
            x.pitch.push_back(stay.pitch + shift);
            x.lean.push_back(o.line.syllables[i].stress ? 2.0f : 1.0f);
            if (int(i) == stressed) x.stressAt = x.at.back();
        }
        if (x.empty()) return x;
        x.width = o.to - o.from;
        x.shape = shapeFor(t, t.seed);
        x.groove = grooveFor(t, t.seed, o.triplet ? 320 : 240);
        x.groove.start = int(std::lround(double(x.at[0]) / (o.triplet ? 320 : 240)));
        x.groove.pace = 1;
        x.groove.echo = false;
        x.groove.triplet = o.triplet;
        return x;
    }

  private:
    const Stage& st_;
    const Register& g_;

    Groove grooveFor(const LineJob& t, uint32_t seed, int step) const {
        const SungLine& l = *t.line;
        Rng rng(mixSeed(seed, 0x11));
        Groove g;
        g.seed = mixSeed(seed, 0x12);
        const int beat = beat::kTicksPerBeat;
        const bool sung = l.delivery == Delivery::Sung;
        // Dónde entra: en el uno, justo después, o antes con una anacrusa.
        static const int whereSung[] = {0, 0, 0, 2, -2, 4, 2, -4}, whereRap[] = {0, 0, 2, 0, -2, 4, 1, 2};
        g.start = (sung ? whereSung : whereRap)[rng.below(8)] * (beat / 4) / step;
        // Una primera sílaba átona va antes del pulso.
        if (!l.line.syllables.empty() && !l.line.syllables[0].stress && g.start == 0 && rng.below(2)) g.start = -(beat / 2) / step;
        g.pace = 0.86f + 0.06f * float(rng.below(6));
        g.echo = rng.below(3) == 0;
        g.drag = 0.6f + 0.25f * float(rng.below(5));
        // De quien se sabe cómo entra, por donde entra: antes del uno, en él o después.
        if (st_.own.known() && double(mixSeed(seed, 0x13) % 1000u) < 1000.0 * st_.own.weight) {
            std::vector<int> hers;
            for (const OwnPhrase& p : st_.own.lines)
                if (p.one && std::abs(int(p.say) - int(l.delivery)) < 2) hers.push_back(p.at[0]);
            if (!hers.empty()) g.start = int(std::lround(double(hers[mixSeed(seed, 0x14) % hers.size()]) / step));
        }
        return g;
    }

    // Entre qué pasos se puede cantar esta línea, la fuerza de cada uno y la velocidad que pide el género.
    RhythmIn frameFor(const LineJob& t, int step, bool triplet, bool tight, const Groove& groove, std::vector<float>& strong, bool hers = false) const {
        const SungLine& l = *t.line;
        const bool spoken = l.delivery == Delivery::Spoken;
        RhythmIn in;
        in.line = &l.line;
        in.perBeat = beat::kTicksPerBeat / step;
        in.perBar = st_.bar / step;
        const int closest = int(std::ceil(double(t.free - l.from) / step - 1e-9));
        in.earliest = std::max({closest, (hers ? -3 : -1) * beat::kTicksPerBeat / step, -(l.from / step), -(std::min(t.lead, 1 << 20) / step)});
        const double end = hers ? closing(l.delivery, false) * (tight ? 0.5 : 0.7) : closing(l.delivery, tight);   // ella no deja más aire del que necesita
        in.latest = int(std::floor(double(l.to - l.from - t.reserve - st_.ticksOf(end)) / step));
        strong.resize(size_t(in.perBar));
        for (int i = 0; i < in.perBar; ++i) strong[size_t(i)] = step == 120 ? (i % 2 ? 0.0f : st_.f.strong[size_t(i / 2)]) : st_.strongAt(l.section, st_.sectionStart(l.section) + i * step, triplet);
        in.strong = strong.data();
        in.groove = groove;
        in.groove.triplet = triplet;
        // Velocidad: la del género, sin dejar el hueco medio vacío ni apretarlo.
        const double stepSec = st_.secondsOf(step), room = double(in.latest - std::max(0, in.groove.start));
        double pace = 1.0 / (rateOf(st_.s.request, st_.f, t.kind, l.delivery) * stepSec);
        if (triplet) pace = std::min(pace, 1.25);
        const double weight = std::max(1.0, lineWeight(l.line) - 1.0);
        pace = std::min(pace * (spoken ? 1.1 : 1.3), std::max(pace, 0.80 * room / weight));
        in.pace = std::clamp(pace, 1.0, std::max(1.0, 0.97 * room / weight));
        in.steady = l.delivery == Delivery::Sung ? 2.6 : l.delivery == Delivery::Melodic ? 1.7 : 1.25;
        in.hold = !spoken && (t.kind == SectionKind::Chorus || t.kind == SectionKind::Bridge) ? 0.45 : 0.0;
        if (st_.own.known()) in.least = std::max(1, int(std::ceil(kShortest / stepSec - 1e-6))), in.together = (l.delivery == Delivery::Sung ? 0.8 : 0.6) / stepSec;
        return in;
    }

    Tune attempt(const LineJob& t, uint32_t seed, double& score, const Idea* idea = nullptr) const {
        const SungLine& l = *t.line;
        const Line& text = l.line;
        const int n = int(text.syllables.size());
        const bool spoken = l.delivery == Delivery::Spoken;
        const int width = l.to - l.from;
        Tune x;
        x.width = width;
        // Tresillos: lo decide la melodía, no la línea.
        bool triplet = t.model ? t.model->groove.triplet : l.triplet;
        std::vector<int> at;
        double flow = 0;
        int step = 0, perBeat = 4;
        // Encima de una frase de la persona, o de la primera línea que cantó esta melodía con ella.
        const PhraseSteps her = idea ? idea->her : t.model && !t.exact && !t.other && !t.model->lean.empty() && st_.own.known() ? stepsOf(*t.model) : PhraseSteps{};
        if (!her.at.empty()) {
            step = idea ? idea->step : triplet ? 320 : 240;
            triplet = step == 320;
            perBeat = beat::kTicksPerBeat / step;
            std::vector<float> strong;
            for (int pass = 0; pass < 2 && at.empty(); ++pass) {
                const RhythmIn in = frameFor(t, step, triplet, pass > 0, t.model ? t.model->groove : grooveFor(t, seed, step), strong, true);
                at = followPhrase(in, her, &flow);
                x.groove = in.groove;
            }
            if (at.empty() && idea) return {};
            if (!at.empty()) x.groove.start = at[0];
        }
        // Primero en la rejilla que toca; si no cabe, en una más fina.
        for (int pass = 0; pass < 3 && at.empty(); ++pass) {
            if (pass > 0) triplet = false;
            step = triplet ? 320 : pass == 2 ? 120 : 240;
            perBeat = beat::kTicksPerBeat / step;
            std::vector<float> strong;
            RhythmIn in = frameFor(t, step, triplet, pass > 0, t.model ? t.model->groove : grooveFor(t, seed, step), strong);
            std::vector<int> model;
            if (t.model && t.model->width == width) {
                for (int m : t.model->at) model.push_back(int(std::lround(double(m) / step)));
                in.model = &model;
                in.grip = t.grip;
                in.modelStress = int(std::lround(double(t.model->stressAt) / step));
            }
            if (t.exact) {
                // Las sílabas donde estaban. Lo que el balanceo las movió no cuenta.
                bool good = int(model.size()) == n;
                for (size_t i = 0; good && i < model.size(); ++i) good = std::abs(t.model->at[i] - model[i] * step) <= 90 && (i == 0 || model[i] > model[i - 1]);
                if (good) at = std::move(model);
            } else {
                at = placeSyllables(in, &flow);
            }
            x.groove = in.groove;
        }
        if (at.empty() && t.exact) return {};
        if (at.empty()) {
            // Imposible con pausas: repartidas por igual, que al menos se entienda.
            const int from = std::max(0, t.free - l.from), to = std::max(from + n * 60, width - t.reserve - st_.ticksOf(0.15));
            step = 1;
            for (int i = 0; i < n; ++i) at.push_back(from + (to - from) * i / std::max(1, n));
            x.groove = t.model ? t.model->groove : grooveFor(t, seed, 240);
            x.groove.triplet = false;
        }
        const int base = l.from - st_.sectionStart(l.section);
        std::vector<Slot> slots(size_t(n), Slot{});
        const int stressed = lastStress(text);
        for (int i = 0; i < n; ++i) {
            const Syllable& s = text.syllables[size_t(i)];
            Slot& q = slots[size_t(i)];
            q.start = base + at[size_t(i)] * step;
            q.length = i + 1 < n ? (at[size_t(i + 1)] - at[size_t(i)]) * step : st_.ticksOf(tailSeconds(l.delivery, t.kind, st_.secondsOf(beat::kTicksPerBeat)));
            q.weight = s.weight;
            q.stress = s.stress;
            q.wordEnd = s.wordEnd;
            q.breath = i > 0 && (text.syllables[size_t(i - 1)].pause || at[size_t(i)] - at[size_t(i - 1)] >= perBeat * 3 / 2);
            q.lastStress = i == stressed;
            q.strong = st_.strongAt(l.section, st_.sectionStart(l.section) + q.start, x.groove.triplet);
            x.at.push_back(at[size_t(i)] * step);
            if (i == stressed) x.stressAt = x.at.back();
            if (!st_.own.known()) continue;
            const auto here = std::find(her.at.begin(), her.at.end(), at[size_t(i)]);
            const bool lean = here != her.at.end() && her.lean[size_t(here - her.at.begin())] >= 2;
            x.lean.push_back(lean || s.stress ? 2.0f : 1.0f);
            if (lean) q.strong = std::max(q.strong, st_.own.lean);   // para la melodía, ese sitio es tan fuerte como un pulso
        }
        for (size_t k = 0; k < her.at.size(); ++k)
            if (std::find(at.begin(), at.end(), her.at[k]) == at.end()) x.spare.push_back(her.at[k] * step);
        if (idea) x.phrases = idea->phrases;
        x.shape = shapeFor(t, seed);
        x.shape.keep = t.exact ? 0.6f : 1.0f;
        std::vector<int> model;
        if (t.model && !t.model->empty()) {
            // Lo que canta la otra en ese momento.
            for (int i = 0; i < n; ++i) {
                size_t k = 0;
                while (k + 1 < t.model->at.size() && t.model->at[k + 1] <= x.at[size_t(i)] + step / 2) ++k;
                model.push_back(t.model->pitch[k]);
            }
            // El final es libre cuando una pregunta y la otra responde.
            if (t.model->shape.cadence != t.cadence)
                for (int i = std::max(0, stressed); i < n; ++i) model[size_t(i)] = -1;
        }
        double tune = 0;
        x.pitch = drawMelody(slots, st_.h, x.shape, model, &tune);
        if (x.pitch.size() != size_t(n)) return {};
        const bool chorus = t.kind == SectionKind::Chorus || t.kind == SectionKind::Outro;
        score = tune + 0.55 * flow + 1.1 * hookScore(slots, x.pitch, chorus, spoken);
        return x;
    }

    // El ritmo de una línea ya puesta, para que otra con otras palabras lo siga: los mismos sitios y, si le faltan, los que a ella le sobraban.
    PhraseSteps stepsOf(const Tune& t) const {
        const int step = t.groove.triplet ? 320 : 240;
        std::vector<std::pair<int, float>> v;
        for (size_t i = 0; i < t.at.size(); ++i) v.push_back({int(std::lround(double(t.at[i]) / step)), t.lean[i]});
        for (const int at : t.spare) v.push_back({int(std::lround(double(at) / step)), 0.5f});
        std::sort(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first != b.first ? a.first < b.first : a.second > b.second; });
        v.erase(std::unique(v.begin(), v.end(), [](const auto& a, const auto& b) { return a.first == b.first; }), v.end());
        PhraseSteps p;
        p.strong = st_.own.lean;
        for (const auto& [at, lean] : v) p.at.push_back(at), p.lean.push_back(lean);
        return p;
    }

  public:
    // Las frases de la persona con las que mejor se dice esta línea: parecido número de sílabas, los acentos de las palabras donde ella se apoya, la misma manera de
    // decir y a su velocidad. Cambian con la semilla y procuran no repetir una que ya haya salido en la canción. Vacío: que salga del estilo, inclinado hacia ella.
    std::vector<Idea> ideasFor(const LineJob& t, size_t count = 2) const {
        const SungLine& l = *t.line;
        const int n = int(l.line.syllables.size()), width = l.to - l.from;
        const auto chance = [&](uint32_t salt) { return double(mixSeed(t.seed, salt) % 1000u) / 1000.0; };
        const std::vector<OwnPhrase>& all = st_.own.lines;
        if (n < 3 || chance(0x31) >= st_.own.weight) return {};
        const bool three = chance(0x32) < st_.own.triplet[l.delivery == Delivery::Sung ? 0 : l.delivery == Delivery::Melodic ? 1 : 2];
        const auto away = [&](const OwnPhrase& p) { return std::abs(int(p.say) - int(l.delivery)); };
        const bool any = std::any_of(all.begin(), all.end(), [&](const OwnPhrase& p) { return (p.step == 320) == three && away(p) < 2; });
        struct Try {
            Idea idea;
            double cost = 0, rough = 0;
        };
        std::vector<Try> tries;
        for (size_t i = 0; i < all.size(); ++i) {
            const OwnPhrase& p = all[i];
            if (any && ((p.step == 320) != three || away(p) > 1)) continue;
            const double taste = double(mixSeed(t.seed, 0x4000u + uint32_t(i)) % 1000u) / 1000.0;
            const double cost = 0.35 * away(p) + (p.haste > 0 ? 1.4 : 0.8) * p.haste * p.haste + (t.used ? 0.4 * (*t.used)[i] : 0.0) - 0.5 * taste;
            for (int move = p.one ? 0 : -1; move <= (p.one ? 0 : 2); ++move) {
                const int by = move * p.beat;
                if (!p.one && 2 * (p.at[0] + by) < -3 * p.beat) continue;
                const auto offer = [&](const std::vector<int>& at, const std::vector<float>& lean, std::vector<int> phrases, int takes) {
                    Try x;
                    x.idea.step = p.step, x.idea.phrases = std::move(phrases), x.idea.her.strong = st_.own.lean;
                    for (size_t k = 0; k < at.size(); ++k)
                        if (at[k] + by < width) x.idea.her.at.push_back((at[k] + by) / p.step), x.idea.her.lean.push_back(lean[k]);
                    const int m = int(x.idea.her.at.size());
                    if (m < 3) return;
                    x.cost = cost + 0.05 * std::abs(move) + 0.5 * std::fabs(std::log2(double(takes) / width));   // que llene el hueco como llenaría el suyo
                    x.rough = x.cost + (m < n ? 0.16 * (n - m) : 0.05 * (m - n));
                    tries.push_back(std::move(x));
                };
                offer(p.at, p.lean, {int(i)}, p.takes);
                // Si se queda corta, con otra detrás: como quien dice el verso en dos veces.
                if (int(p.at.size()) + 2 > n) continue;
                for (uint32_t c = 0; c < 2; ++c) {
                    const size_t j = mixSeed(t.seed, 0x5000u + uint32_t(i) * 8u + c) % all.size();
                    const OwnPhrase& q = all[j];
                    if (q.step != p.step || q.beat != p.beat || q.one != p.one || away(q) > 1) continue;
                    const int unit = q.one ? q.bar : q.beat, least = p.at.back() + std::max(p.beat, p.end - p.at.back());
                    int at0 = q.one && p.next > 0 ? p.next : 0;
                    while (at0 + q.at[0] < least) at0 += unit;
                    std::vector<int> at = p.at;
                    std::vector<float> lean = p.lean;
                    for (const int a : q.at) at.push_back(a + at0);
                    lean.insert(lean.end(), q.lean.begin(), q.lean.end());
                    offer(at, lean, {int(i), int(j)}, at0 + q.takes);
                }
            }
        }
        std::stable_sort(tries.begin(), tries.end(), [](const Try& a, const Try& b) { return a.rough < b.rough; });
        if (tries.size() > 28) tries.resize(28);
        std::vector<float> strong;
        for (Try& x : tries) {
            double good = 0;
            LineJob like = t;   // como si la de detrás entrara igual: quien entra tarde acaba tarde
            like.reserve = std::max(-kOver, -x.idea.her.at[0] * x.idea.step);
            const RhythmIn in = frameFor(like, x.idea.step, x.idea.step == 320, false, Groove{t.seed}, strong, true);
            x.idea.good = followPhrase(in, x.idea.her, &good).empty() ? -1e9 : good - x.cost;
        }
        std::stable_sort(tries.begin(), tries.end(), [](const Try& a, const Try& b) { return a.idea.good > b.idea.good; });
        std::vector<Idea> out;
        for (Try& x : tries)
            if (out.size() < count && x.idea.good > 0.2 && std::none_of(out.begin(), out.end(), [&](const Idea& o) { return o.phrases[0] == x.idea.phrases[0] || o.step != x.idea.step; })) out.push_back(std::move(x.idea));
        return out;
    }

  private:
    Shape shapeFor(const LineJob& t, uint32_t seed) const {
        Shape s;
        if (t.model) {
            s = t.model->shape;
            s.cadence = t.cadence;
            return s;
        }
        const SungLine& l = *t.line;
        const bool spoken = l.delivery == Delivery::Spoken;
        Rng rng(mixSeed(seed, 0x21));
        const auto& c = contoursFor(t.kind, spoken);
        s.seed = mixSeed(seed, 0x22);
        s.contour = c[size_t(rng.below(int(c.size())))];
        // De cada dos melodías, una sube y baja por donde suelen ir sus frases (el dibujo a grandes rasgos: cinco alturas, ninguna melodía suya).
        if (const auto& own = st_.s.request.singer.shapes; !spoken && !own.empty() && mixSeed(seed, 0x23) % 2u == 0) {
            float pick = float(mixSeed(seed, 0x24) % 1000u) / 1000.0f, all = 0;
            for (const auto& x : own) all += x[5];
            const auto* use = &own.back();
            for (const auto& x : own)
                if ((pick -= x[5] / std::max(0.01f, all)) <= 0) {
                    use = &x;
                    break;
                }
            float wide = 1.0f;
            for (size_t i = 0; i < 5; ++i) wide = std::max(wide, std::fabs((*use)[i]));
            for (size_t i = 0; i < 5; ++i) s.contour[i] = (*use)[i] / wide;
        }
        for (float& v : s.contour) v += 0.15f * float(rng.below(5) - 2) / 2.0f;
        if (l.line.question) s.contour[4] = 0.7f;   // las preguntas suben
        const bool chorus = t.kind == SectionKind::Chorus || t.kind == SectionKind::Outro;
        s.center = spoken ? g_.spoken : chorus ? g_.chorus : t.kind == SectionKind::PreChorus ? 0.5f * (g_.verse + g_.chorus) : t.kind == SectionKind::Bridge ? g_.chorus - 1.0f : g_.verse;
        const beat::BeatRequest& b = st_.s.beat;
        if (beat::moodIs(b, beat::Mood::Sad) || beat::moodIs(b, beat::Mood::Dark)) s.center -= 0.7f;
        if (beat::moodIs(b, beat::Mood::Party) || beat::moodIs(b, beat::Mood::Happy) || beat::moodIs(b, beat::Mood::Epic)) s.center += 0.7f;
        s.span = spoken ? 1.8f : l.delivery == Delivery::Melodic ? (chorus ? 3.6f : 2.9f) : (chorus ? 4.4f : 3.6f);
        s.lo = g_.lo;
        s.hi = chorus || t.kind == SectionKind::Bridge ? g_.hi : g_.hi - 2;   // lo más agudo se guarda para el estribillo
        if (spoken) {
            s.lo = int(s.center) - 4;
            s.hi = int(s.center) + 5;
            // Quien rapea más grave (o más agudo) de lo que canta lo hace donde habla. Si no se le ha oído, sin salirse de su registro.
            if (st_.s.request.singer.talk <= 0) s.lo = std::max(g_.lo, s.lo), s.hi = std::min(g_.hi, s.hi);
        }
        if (s.hi - s.lo < 5) s.hi = std::max(g_.lo + 5, s.hi), s.lo = s.hi - 5;   // con menos no hay melodía, y el verso se quedaba sin notas
        s.cadence = t.cadence;
        const bool sung = l.delivery == Delivery::Sung;
        // Un estribillo de una sola nota no se queda en la cabeza.
        s.repeat = std::clamp((st_.f.repeat + (spoken ? 0.2f : 0.0f)) * (chorus && !spoken ? (sung ? 0.5f : 0.7f) : sung ? 0.85f : 1.0f), 0.0f, 1.0f);
        s.leap = st_.f.leap + (chorus ? 0.12f : 0.0f);
        s.penta = st_.f.penta;
        s.tick = float(st_.secondsOf(1));
        s.spoken = spoken;
        return s;
    }
};

// ¿Va en tresillos una melodía nueva? Los del género, o los de quien la canta en la medida en que se le conozcan.
bool threes(const Stage& st, Delivery d, uint32_t seed) {
    const float usual = d != Delivery::Sung ? st.f.triplet : 0.0f, w = float(st.own.weight), hers = float(st.own.triplet[d == Delivery::Sung ? 0 : d == Delivery::Melodic ? 1 : 2]);
    return float(seed % 1000u) < (st.own.known() ? usual + w * (hers - usual) : usual) * 1000.0f;
}

// ---- Lo que dura cada nota ----
// Con todas las líneas puestas: finales, respiraciones, comas, cambios de acorde y fuerza.
void finishLine(const Stage& st, SungLine& l, SectionKind kind, int nextStart) {
    const int n = int(l.notes.size());
    if (n == 0) return;
    const int breath = st.ticksOf(breathSeconds(l.delivery)), tiny = st.ticksOf(kShortest);
    for (int i = 0; i < n; ++i) {
        std::vector<SungNote>& v = l.notes[size_t(i)];
        if (v.empty()) continue;
        const Syllable& s = l.line.syllables[size_t(i)];
        v.resize(1);
        SungNote& q = v[0];
        int end;
        if (i + 1 < n && !l.notes[size_t(i + 1)].empty()) {
            const int next = l.notes[size_t(i + 1)][0].start, gap = next - q.start;
            end = next;
            // La coma se oye: la nota se corta y queda aire.
            if (s.pause) end = next - std::clamp(gap * 2 / 5, 0, std::max(0, std::min(st.ticksOf(0.35), gap - tiny)));
            // Un hueco largo entre palabras no se rellena con la vocal.
            const int longest = st.ticksOf(l.delivery == Delivery::Sung ? 1.4 : 0.8);
            if (s.wordEnd && end - q.start > longest) end = q.start + longest;
        } else {
            double tail = tailSeconds(l.delivery, kind, st.secondsOf(beat::kTicksPerBeat)) * (s.stretch ? 1.8 : 1.0);
            // Rap: la última sílaba átona es corta; cantando, se queda.
            if (l.delivery == Delivery::Spoken && !s.stress) tail = 0.18;
            end = std::min(q.start + st.ticksOf(tail), std::max(q.start + tiny, nextStart - breath));
        }
        // Si el acorde cambia debajo y la nota ya no casa, se suelta en el cambio.
        const int sec = l.section, from = st.sectionStart(sec);
        for (int t = q.start; t < end;) {
            const int index = st.h.indexAt(t - from);
            int stop = t + 1;
            {
                int inside = (t - from) % st.h.loop();
                if (inside < 0) inside += st.h.loop();
                int acc = 0;
                for (int k = 0; k <= index; ++k) acc += st.h.ticks[size_t(k)];
                stop = t + (acc - inside);
            }
            if (stop >= end) break;
            const Chord& next = st.h.chords[size_t(st.h.indexAt(stop - from))];
            if (fitOf(next, q.pitch, st.h.major) < 0.1f && stop - q.start >= std::max(tiny * 2, beat::kTicksPerBeat / 2)) {
                end = stop;
                break;
            }
            t = stop;
        }
        q.length = std::max(std::min(tiny, i + 1 < n ? std::max(30, end - q.start) : tiny), end - q.start);
        const float strong = st.strongAt(sec, q.start, l.triplet);
        q.velocity = std::clamp(int(70.0f + 26.0f * s.weight + 10.0f * strong + (kind == SectionKind::Chorus ? 6.0f : 0.0f)), 40, 124);
    }
}

// Adornos: solo en notas con sitio, sobre todo al acabar las frases. Los de cada melodía salen de su semilla, para que el
// estribillo los repita igual.
void ornament(const Stage& st, SungLine& l, SectionKind kind, uint32_t seed) {
    if (l.delivery == Delivery::Spoken) return;
    const int n = int(l.notes.size()), stressed = lastStress(l.line);
    const bool chorus = kind == SectionKind::Chorus || kind == SectionKind::Bridge || kind == SectionKind::Outro;
    const int unit = st.ticksOf(0.13);
    for (int i = 0; i < n; ++i) {
        std::vector<SungNote>& v = l.notes[size_t(i)];
        if (v.size() != 1) continue;
        const Syllable& s = l.line.syllables[size_t(i)];
        const SungNote q = v[0];
        const double sec = st.secondsOf(q.length);
        const bool closing = i == n - 1 || i == stressed;
        float chance = closing ? st.f.melisma * (chorus ? 1.3f : 0.9f) : st.f.melisma * 0.22f;
        if (s.stretch) chance = 1.0f;
        if (sec < (closing ? 0.52 : 0.46) || (!s.stress && !closing)) continue;
        Rng rng(mixSeed(seed, 0x3000u + uint32_t(i)));
        if (float(rng.below(1000)) >= chance * 1000.0f) continue;
        const int from = st.sectionStart(l.section);
        const uint32_t mask = st.h.maskOver(st.h.indexAt(q.start - from));
        const auto step = [&](int pitch, int steps) { return beat::maskStep(mask, pitch, steps); };
        const Chord& c = st.chordAt(l.section, q.end() - 1);
        std::vector<SungNote> out;
        const auto put = [&](int length, int pitch, int soft) {
            SungNote x = q;
            x.start = out.empty() ? q.start : out.back().end();
            x.length = length;
            x.pitch = pitch;
            x.velocity = std::max(40, q.velocity - soft);
            out.push_back(x);
        };
        const int kinds = sec > 0.95 && st.f.melisma >= 0.3f ? 4 : 3;
        switch (rng.below(kinds)) {
            case 0: {   // cae por grados hasta otra nota del acorde
                int to = step(q.pitch, -1), other = step(to, -1);
                if (!beat::chordHas(c, to) && beat::chordHas(c, other) && sec > 0.6) {
                    put(q.length - 2 * unit, q.pitch, 0);
                    put(unit, to, 8);
                    put(unit, other, 6);
                } else if (beat::chordHas(c, to)) {
                    put(q.length * 55 / 100, q.pitch, 0);
                    put(q.length - q.length * 55 / 100, to, 6);
                }
                break;
            }
            case 1: {   // sube desde la vecina de abajo
                put(unit, step(q.pitch, -1), 10);
                put(q.length - unit, q.pitch, 0);
                break;
            }
            case 2: {   // vuelta: nota, vecina de arriba, nota
                if (sec < 0.6) break;
                const int hold = q.length - 2 * unit;
                put(hold * 45 / 100, q.pitch, 0);
                put(unit, step(q.pitch, 1), 6);
                put(q.length - hold * 45 / 100 - unit, q.pitch, 3);
                break;
            }
            default: {  // bajada larga del R&B: cuatro notas y se queda
                int p = q.pitch;
                const int hold = q.length * 45 / 100;
                put(hold, p, 0);
                for (int k = 0; k < 2; ++k) put(unit, p = step(p, -1), 8);
                p = step(p, -1);
                if (!beat::chordHas(c, p)) p = step(p, 1);
                put(q.length - hold - 2 * unit, p, 4);
                break;
            }
        }
        const bool fine = !out.empty() && std::all_of(out.begin(), out.end(), [&](const SungNote& x) { return x.length >= st.ticksOf(0.09) && x.pitch >= st.s.low && x.pitch <= st.s.high; });
        if (fine) v = std::move(out);
    }
}

void swingLine(const Stage& st, SungLine& l) {
    if (l.triplet) return;
    for (auto& v : l.notes)
        for (SungNote& q : v) {
            const int a = st.swung(q.start), b = st.swung(q.end());
            q.start = a;
            q.length = std::max(30, b - a);
        }
    if (!st.own.known()) return;
    // El balanceo se come parte de las cortas: con el ritmo de quien va seguido, que a ninguna le falte para decirse, si hasta la siguiente hay sitio.
    int next = INT_MAX;
    for (size_t i = l.notes.size(); i-- > 0;) {
        if (l.notes[i].empty()) continue;
        SungNote& q = l.notes[i].back();
        q.length = std::max(q.length, std::min(l.notes[i][0].start + st.ticksOf(kShortest), next) - q.start);
        next = l.notes[i][0].start;
    }
}

std::string titleOf(const Lyrics& l, const Song& s) {
    if (!l.title.empty()) return l.title;
    const Line* pick = nullptr;
    for (const SongSection& x : s.sections)
        if (x.kind == SectionKind::Chorus && x.lyric >= 0 && !l.sections[size_t(x.lyric)].lines.empty() && !pick) pick = &l.sections[size_t(x.lyric)].lines[0];
    if (!pick)
        for (const LyricSection& x : l.sections)
            if (!x.lines.empty() && !pick) pick = &x.lines[0];
    if (!pick) return "Canción";
    // La frase entera si es corta; si no, hasta la última coma o hasta donde no se quede colgando («Vuelve, que la casa no me»).
    static const std::set<Text> hanging = {U"a",  U"al", U"con", U"de", U"del", U"e",  U"el", U"en", U"es",   U"la",   U"las", U"le", U"lo", U"los", U"me", U"mi", U"mis", U"ni", U"no",
                                           U"o",  U"para", U"pero", U"por", U"que", U"qué", U"se", U"si", U"sin", U"su", U"sus", U"te", U"tu", U"tus", U"un", U"una", U"y", U"ya", U"como", U"cuando"};
    std::vector<Text> words(1);
    for (char32_t c : toText32(pick->text))
        if (c == U' ') words.emplace_back();
        else words.back() += c;
    std::erase_if(words, [](const Text& w) { return w.empty(); });
    if (words.size() > 6) {
        words.resize(6);
        size_t comma = 0;
        for (size_t i = 0; i < words.size(); ++i)
            if (!isLetter(words[i].back()) && !isDigit(words[i].back())) comma = i + 1;
        if (comma) words.resize(comma);
        while (words.size() > 1 && hanging.count(lowered(words.back()))) words.pop_back();
    }
    Text o;
    for (const Text& w : words) o += (o.empty() ? U"" : U" ") + w;
    while (!o.empty() && !isLetter(o.back()) && !isDigit(o.back())) o.pop_back();
    while (!o.empty() && !isLetter(o[0]) && !isDigit(o[0])) o.erase(0, 1);   // sin «¿» suelto
    if (!o.empty()) o[0] = upperOf(o[0]);
    return toUtf8(o);
}

const char* idPrefix(SectionKind k) {
    switch (k) {
        case SectionKind::Intro: return "i";
        case SectionKind::Verse: return "v";
        case SectionKind::PreChorus: return "p";
        case SectionKind::Chorus: return "c";
        case SectionKind::Bridge: return "u";
        default: return "f";
    }
}

SingStyle styleFor(const SongRequest& r, const FlowDef& f) {
    SingStyle s = f.style;
    if (r.tune >= 0) s.tune = std::clamp(r.tune, 0.0f, 1.0f);
    const auto is = [&](beat::Mood m) { return beat::moodIs(r.beat, m); };
    const auto add = [](float& v, float d) { v = std::clamp(v + d, 0.0f, 1.0f); };
    add(s.energy, 0.08f * float(r.beat.energy));
    if (is(beat::Mood::Sad) || is(beat::Mood::Chill) || is(beat::Mood::Dreamy)) add(s.energy, -0.12f), add(s.breath, 0.12f);
    if (is(beat::Mood::Romantic)) add(s.vibrato, 0.08f), add(s.breath, 0.08f);
    if (is(beat::Mood::Aggressive) || is(beat::Mood::Epic) || is(beat::Mood::Party)) add(s.energy, 0.12f), add(s.breath, -0.08f);
    return s;
}

Register registerOf(const Song& s) { return registerFor(s.request, flowFor(s.request)); }

// ---- Al cambiar algo ----
// ¿Es la misma canción con cambios? Con otro género, otra semilla o las palabras más apretadas ya es otra. El tempo puede
// moverse mientras lo que se cantaba siga cabiendo.
bool samePlan(const SongRequest& r, const beat::BeatPlan& plan, const Song& was) {
    const SongRequest& o = was.request;
    return r.beat.genre == o.beat.genre && r.seeds.rhythm == o.seeds.rhythm && r.seeds.melody == o.seeds.melody && r.pace == o.pace && plan.num == was.num && plan.den == was.den &&
           plan.bpm > was.bpm * 0.66 && plan.bpm < was.bpm * 1.6;
}
int mod12(int v) { return ((v % 12) + 12) % 12; }
// Semitonos que se mueve la melodía de 'was' al pasar a 's': de los que casan con la tonalidad, los que la dejan donde esta voz
// canta a gusto. Con la misma voz y el mismo tono, ninguno.
int heightShift(const Song& s, const Song& was) {
    const int d = mod12(s.key - was.key);
    double mean = 0, all = 0;
    for (const SungLine& l : was.parts[0].lines)
        for (const auto& v : l.notes)
            for (const SungNote& q : v) mean += double(q.pitch) * q.length, all += q.length;
    if (all <= 0) return d > 6 ? d - 12 : d;
    mean /= all;
    const double goal = s.low + (mean - was.low) * double(s.high - s.low) / std::max(1, was.high - was.low);
    int best = 0;
    double low = 1e18;
    for (int c = d - 36; c <= d + 24; c += 12) {
        double out = 0;
        for (const SungLine& l : was.parts[0].lines)
            for (const auto& v : l.notes)
                for (const SungNote& q : v) out += double(q.length) * std::max({0, q.pitch + c - s.high, s.low - q.pitch - c});
        const double cost = 4.0 * out / all + std::abs(mean + c - goal);
        if (cost < low - 1e-9) low = cost, best = c;
    }
    return best;
}
// ¿Suenan los mismos acordes debajo de esas dos líneas, contando con que haya cambiado el tono?
bool sameHarmony(const Stage& a, const SungLine& x, const Stage& b, const SungLine& y) {
    if (a.s.scale != b.s.scale) return false;
    const int d = mod12(a.s.key - b.s.key);
    for (int t = std::min(0, (y.start() - y.from) / 240 * 240); t < y.to - y.from; t += 240) {
        const Chord &p = a.chordAt(x.section, x.from + t), &q = b.chordAt(y.section, y.from + t);
        if (p.quality != q.quality || p.root != mod12(q.root + d) || p.bass != (q.bass < 0 ? q.bass : mod12(q.bass + d))) return false;
    }
    return true;
}
// ¿Se entiende a esta velocidad? Al acelerar, la sílaba más corta no puede quedarse en nada.
bool sayable(const Stage& st, const SungLine& l) {
    const int least = st.ticksOf(l.delivery == Delivery::Sung ? 0.095 : 0.085);
    return std::all_of(l.notes.begin(), l.notes.end(), [&](const std::vector<SungNote>& v) {
        int n = 0;
        for (const SungNote& q : v) n += q.length;
        return v.empty() || n >= least;
    });
}
// Dos vueltas del mismo verso, ¿cantaban lo mismo?
bool sameTune(const SungLine& a, const SungLine& b) {
    if (a.notes.size() != b.notes.size()) return false;
    for (size_t i = 0; i < a.notes.size(); ++i) {
        if (a.notes[i].size() != b.notes[i].size()) return false;
        for (size_t k = 0; k < a.notes[i].size(); ++k)
            if (a.notes[i][k].pitch != b.notes[i][k].pitch || a.notes[i][k].start - a.from != b.notes[i][k].start - b.from) return false;
    }
    return true;
}
// ¿Se puede decir una con las notas de la otra? Mismas sílabas, con los acentos y las pausas en el mismo sitio.
bool sameMetre(const Line& a, const Line& b) {
    if (a.syllables.size() != b.syllables.size() || a.question != b.question) return false;
    for (size_t i = 0; i < a.syllables.size(); ++i) {
        const Syllable &x = a.syllables[i], &y = b.syllables[i];
        if (x.stress != y.stress || x.pause != y.pause || x.stretch != y.stretch) return false;
    }
    return true;
}

// La melodía que tenía ese verso cuando se quitó, si ha vuelto con las mismas palabras al mismo sitio de su estrofa y sobre los mismos acordes. Se saca de lo
// guardado.
bool backWithTune(const Stage& st, Song& s, SungLine& l) {
    const SectionKind kind = s.sections[size_t(l.section)].kind;
    const std::string words = plainText(l.line.text);
    for (size_t v = 0; v < s.gone.size(); ++v) {
        GoneVerse& g = s.gone[v];
        const int d = mod12(s.key - g.key), at = st.sectionStart(l.section);
        if (g.kind != kind || g.scale != s.scale || g.chordTicks != s.chordTicks || g.chords.size() != s.chords.size()) continue;
        bool chords = true;
        for (size_t i = 0; i < g.chords.size(); ++i) {
            const Chord &a = g.chords[i], &b = s.chords[i];
            chords = chords && a.quality == b.quality && mod12(a.root + d) == b.root && (a.bass < 0 ? a.bass : mod12(a.bass + d)) == b.bass;
        }
        if (!chords) continue;
        for (size_t k = 0; k < g.lines.size(); ++k) {
            const SungLine& o = g.lines[k];
            if (o.delivery != l.delivery || o.from + at != l.from || o.to + at != l.to || o.notes.size() != l.line.syllables.size() || o.start() + at < 0 || plainText(o.line.text) != words || !sayable(st, o)) continue;
            int shift = d, best = INT_MAX;
            for (int c = d - 36; c <= d + 24; c += 12) {   // la octava en la que le queda a esta voz
                int cost = std::abs(c);
                for (const auto& n : o.notes)
                    for (const SungNote& q : n) cost += 100 * std::max({0, q.pitch + c - s.high - 1, s.low - 1 - q.pitch - c});
                if (cost < best) best = cost, shift = c;
            }
            l.notes = o.notes;
            for (auto& n : l.notes)
                for (SungNote& q : n) q.start += at, q.pitch = std::clamp(q.pitch + shift, 0, 127);
            l.tune = -1, l.seed = o.seed, l.edited = o.edited, l.triplet = o.triplet, l.take = o.take;
            g.lines.erase(g.lines.begin() + long(k));
            if (g.lines.empty()) s.gone.erase(s.gone.begin() + long(v));
            return true;
        }
    }
    return false;
}

// Antes de la primera sílaba tiene que caber su consonante y la voz guía necesita un poco de silencio delante, también si la
// canción empieza cantando.
constexpr double kLeadIn = 0.30;

}  // namespace

std::string Song::describe() const {
    char tail[96];
    const int sec = int(seconds() + 0.5);
    size_t lines = 0;   // las de la letra: también las que cantan solo los coros
    for (const VoicePart& p : parts)
        if (p.role == VoiceRole::Lead || p.id == "coros") lines += p.lines.size();
    std::snprintf(tail, sizeof tail, " · %d BPM · ", int(bpm + 0.5));
    std::string out = beat::genreName(beat.genre);
    if (beat.mood != beat::Mood::None) {
        // En minúscula y con sus tildes: «romántico».
        std::string m = beat::moodName(beat.mood);
        if (!m.empty() && m[0] >= 'A' && m[0] <= 'Z') m[0] = char(m[0] - 'A' + 'a');
        out += " " + m;
    }
    out += tail + beat::keyText(key, scale);
    std::snprintf(tail, sizeof tail, " · %d:%02d · %zu %s", sec / 60, sec % 60, lines, lines == 1 ? "línea" : "líneas");
    return out + tail;
}

namespace {

// 'was': cómo era antes, si es la misma canción con algún cambio. Las líneas que dicen lo mismo encima de los mismos acordes se
// quedan nota por nota ('kept'), movidas si ha cambiado el tono. Sobre otros acordes conservan el ritmo y se adaptan las notas
// ('adapted'). Y las que han cambiado de palabras siguen la melodía que había en su sitio. 'anew': las melodías se escriben otra vez, sobre la misma música.
Song write(const SongRequest& r, const Song* was, std::set<std::string>& kept, std::set<std::string>& adapted, bool anew = false) {
    Song s;
    s.request = r;
    if (was) s.gone = was->gone;
    const auto fail = [&](const std::string& why) {
        s.ok = false;
        s.error = why;
        return s;
    };
    const Lyrics lyr = readLyrics(r.lyrics, r.accent);
    s.notices = lyr.notices;
    if (!lyr.ok()) return fail(lyr.error);
    const FlowDef f = flowFor(r);
    // Cuántos compases ocupa cada verso lo decide el género; dentro de ellos, las sílabas van a la velocidad de quien canta.
    FlowDef even = f;
    even.rateVerse = flowDef(r.beat.genre).rateVerse, even.rateChorus = flowDef(r.beat.genre).rateChorus, even.rateMax = flowDef(r.beat.genre).rateMax;
    const Register g = registerFor(r, f);
    s.low = g.lo;
    s.high = g.hi;
    s.style = styleFor(r, f);

    // ---- La instrumental que pide esta letra ----
    beat::BeatRequest b = r.beat;
    b.loop = false;   // una canción con letra nunca es un bucle, aunque la frase lo diga
    b.sung.clear();
    {
        const beat::BeatPlan first = beat::compose(b);
        const Song* const old = was;
        if (was && !samePlan(r, first, *was)) was = nullptr;
        // Con la misma voz la tonalidad no se mueve si no lo pide nadie: ni al cambiar la canción ni al pedir otra melodía con la
        // misma música, que si no sería otra. Más alta o más baja es la canción entera, con sus instrumentos.
        if (b.key < 0 && old && (was || r.beat == old->request.beat)) {
            const voice::VoiceRange &x = r.voice, &y = old->request.voice;
            if (x.low == y.low && x.mid == y.mid && x.high == y.high) b.key = mod12(old->key + r.transpose - old->request.transpose);
        }
        const std::vector<FormPart> form = planSong(r, lyr, even, first.bpm, first.num, first.den, was ? heldForm(r, lyr, even, *was, first.bpm) : HeldForm{}, s.notices);
        if (form.size() > 60) return fail("La canción tiene demasiadas partes (más de 60). Quita alguna.");
        b.sections.clear();
        b.sectionBars.clear();
        for (const FormPart& p : form) {
            b.sections.push_back(p.kind);
            b.sectionBars.push_back(p.bars);
        }
        // La forma ya está decidida: lo que pedía sobre las partes se ha tenido en cuenta al hacerla.
        b.addSections.clear();
        b.dropSections.clear();
        b.startWithChorus = false;
        b.seconds = 0;
        b.bars = 0;
        if (b.key < 0) b.key = keyForVoice(r, g, first);
        s.sections.clear();
        int bar = 0;
        std::array<int, size_t(SectionKind::Count)> seen{};
        const beat::BeatPlan plan = beat::compose(b);
        s.beat = plan.request;   // con todo ya decidido, igual que se guarda en el proyecto: así se sabe si la música cambia
        s.bpm = plan.bpm;
        s.num = plan.num;
        s.den = plan.den;
        s.key = plan.key;
        s.scale = plan.scale;
        s.chords = plan.chords;
        s.chordTicks = plan.chordTicks;
        VoicePart lead;
        lead.id = "principal";
        lead.name = "Voz principal";
        lead.role = VoiceRole::Lead;
        VoicePart crowd;   // líneas entre paréntesis: las cantan los coros
        crowd.id = "coros";
        crowd.name = "Coros";
        crowd.role = VoiceRole::Harmony;
        const int barTicks = s.barTicks();
        for (const FormPart& p : form) {
            SongSection x;
            x.kind = p.kind;
            x.name = p.name;
            x.firstBar = bar;
            x.bars = p.bars;
            x.lyric = p.lyric;
            const int nth = ++seen[size_t(p.kind)];
            const int index = int(s.sections.size());
            s.sections.push_back(x);
            if (p.lyric >= 0) {
                const LyricSection& ls = lyr.sections[size_t(p.lyric)];
                for (const LineSlot& q : p.lines) {
                    SungLine l;
                    l.id = std::string(idPrefix(p.kind)) + std::to_string(nth) + "-" + std::to_string(q.line + 1);
                    l.section = index;
                    l.line = ls.lines[size_t(q.line)];
                    l.delivery = deliveryOf(r, f, p.kind, ls.delivery);
                    l.from = (bar + q.bar) * barTicks + (q.half ? barTicks / 2 : 0);
                    l.to = l.from + (q.bars > 0 ? q.bars * barTicks : barTicks / 2);
                    (l.line.background ? crowd : lead).lines.push_back(std::move(l));
                }
            }
            bar += p.bars;
        }
        s.parts.push_back(std::move(lead));
        if (!crowd.lines.empty()) s.parts.push_back(std::move(crowd));
    }
    s.title = titleOf(lyr, s);
    // Lo rapeado llega hasta donde habla.
    if (r.singer.talk > 0 && std::any_of(s.parts.begin(), s.parts.end(), [](const VoicePart& p) { return std::any_of(p.lines.begin(), p.lines.end(), [](const SungLine& l) { return l.delivery == Delivery::Spoken; }); }))
        s.low = std::min(s.low, int(g.spoken) - 5), s.high = std::max(s.high, int(g.spoken) + 6);

    // ---- Las melodías ----
    if (anew) was = nullptr;
    const Stage st(s);
    const Writer w(st, g);
    std::map<std::string, const SungLine*> twins;         // cómo era cada línea
    std::set<std::string> steady;                         // las que dicen lo mismo en el mismo sitio, sobre otros acordes
    int nextTune = 0, shift = 0;
    if (was) {
        const Stage before(*was);
        shift = heightShift(s, *was);
        twins = twinsOf(s, *was);
        for (const VoicePart& p : was->parts)
            for (const SungLine& l : p.lines) nextTune = std::max(nextTune, l.tune + 1);
        for (VoicePart& part : s.parts)
            for (SungLine& l : part.lines) {
                const auto t = twins.find(l.id);
                if ((t == twins.end() || plainText(t->second->line.text) != plainText(l.line.text)) && backWithTune(st, s, l)) {
                    twins.erase(l.id);
                    kept.insert(l.id);
                    continue;
                }
                if (t == twins.end()) continue;
                const SungLine& o = *t->second;
                if (o.delivery != l.delivery) {
                    twins.erase(t);
                    continue;
                }
                const bool place = o.to - o.from == l.to - l.from && l.from - st.sectionStart(l.section) == o.from - was->sections[size_t(o.section)].firstBar * was->barTicks();
                const bool words = l.line.syllables == o.line.syllables || (o.edited && l.line.syllables.size() == o.line.syllables.size());
                if (o.empty() || !place || !(words || sameMetre(l.line, o.line)) || o.start() + l.from - o.from < 0) continue;
                const bool reach = o.edited || std::all_of(o.notes.begin(), o.notes.end(), [&](const std::vector<SungNote>& v) {
                                       return std::all_of(v.begin(), v.end(), [&](const SungNote& q) { return q.pitch + shift >= s.low - 1 && q.pitch + shift <= s.high + 1; });
                                   });
                const bool clear = s.bpm <= was->bpm + 0.01 || sayable(st, o);
                if (!reach || !clear || !sameHarmony(st, l, before, o)) {
                    if (words && clear && !o.edited) steady.insert(l.id);
                    continue;
                }
                l.notes = o.notes;
                for (auto& v : l.notes)
                    for (SungNote& q : v) q.start += l.from - o.from, q.pitch = std::clamp(q.pitch + shift, 0, 127);
                l.tune = o.tune, l.seed = o.seed, l.edited = o.edited, l.triplet = o.triplet;
                kept.insert(l.id);
            }
    }
    std::map<std::string, Tune> tunes;                    // por nombre, tamaño del hueco y manera de decir
    std::map<std::string, std::string> byText;            // la misma frase en otra parte canta lo mismo
    std::map<std::string, std::vector<Idea>> ideas;       // con qué frases de la persona se escribe cada melodía nueva
    std::vector<int> used(st.own.lines.size(), 0);        // y cuántas han salido ya de cada una
    const auto nameOf = [](const Role& x) {
        uint32_t v = 17;
        for (char c : x.tune) v = mixSeed(v, uint32_t((unsigned char)c));
        return v;
    };
    const auto seedOf = [&](uint32_t name) { return mixSeed(mixSeed(r.seeds.melody, name), mixSeed(r.seeds.rhythm, name ^ 0x55u)); };
    const auto keyFor = [](const SungLine& l, const Role& x) { return x.tune + "/" + std::to_string(l.to - l.from) + "/" + deliveryKey(l.delivery); };
    const auto rolesOf = [&](const SungLine& l) {
        const SongSection& sec = s.sections[size_t(l.section)];
        return assignTunes(lyr.sections[size_t(sec.lyric)], f, sec.kind, l.delivery, mixSeed(r.seeds.melody, 0x600u + uint32_t(sec.kind)));
    };
    const auto wordsOf = [](const SungLine& l) { return plainText(l.line.text) + "/" + std::to_string(l.to - l.from); };
    // Se piensa una sola vez, y a veces antes de tiempo: quien entra antes del uno necesita que la línea de delante acabe pronto.
    const auto ideasOf = [&](SungLine& l, const Role& x) -> const std::vector<Idea>& {
        const auto [it, fresh] = ideas.try_emplace(keyFor(l, x));
        if (!fresh) return it->second;
        LineJob job;
        job.line = &l;
        job.kind = s.sections[size_t(l.section)].kind;
        job.free = l.from - 3 * beat::kTicksPerBeat;
        job.seed = seedOf(nameOf(x));
        job.used = &used;
        it->second = w.ideasFor(job);
        if (!it->second.empty())
            for (int k : it->second[0].phrases) ++used[size_t(k)];
        return it->second;
    };
    for (VoicePart& part : s.parts) {
        // Partes ya escritas con esa misma letra: se copian.
        std::map<std::pair<int, int>, size_t> written;    // (letra, línea) -> índice
        std::vector<size_t> origin(part.lines.size());    // de qué línea es copia (ella misma si no lo es)
        const auto keyOf = [&](const SungLine& x) {
            const int lyric = s.sections[size_t(x.section)].lyric, same = lyr.sections[size_t(lyric)].sameAs;
            return std::pair{same >= 0 ? same : lyric, int(lineNumber(x.id))};
        };
        int freeFrom = st.ticksOf(kLeadIn), hardFrom = freeFrom;   // desde dónde se puede cantar con calma, y apurando
        for (size_t i = 0; i < part.lines.size(); ++i) {
            SungLine& l = part.lines[i];
            const SongSection& sec = s.sections[size_t(l.section)];
            const size_t lineNo = lineNumber(l.id);
            origin[i] = i;
            const std::vector<Role> roles = rolesOf(l);
            if (kept.count(l.id)) {
                if (const std::string key = keyFor(l, roles[lineNo]); !tunes.count(key)) {   // para las líneas nuevas que la acompañen
                    LineJob like;
                    like.line = &l;
                    like.kind = sec.kind;
                    like.cadence = roles[lineNo].cadence;
                    Tune t = w.follow(l, like);
                    t.id = l.tune >= 0 ? l.tune : nextTune++;
                    if (!t.empty()) tunes.emplace(key, std::move(t));
                }
                written.emplace(keyOf(l), i);
                freeFrom = l.end() + st.ticksOf(breathSeconds(l.delivery));
                hardFrom = std::max(l.end(), l.notes.back().empty() ? 0 : l.notes.back()[0].start + st.ticksOf(closing(l.delivery, true)));
                continue;
            }
            const auto it = written.find(keyOf(l));
            // Si antes esta vuelta tenía una melodía propia, no se le pone la de la primera.
            const auto own = [&] {
                const auto a = twins.find(l.id), b = twins.find(part.lines[it->second].id);
                return a != twins.end() && b != twins.end() && !sameTune(*a->second, *b->second);
            };
            if (it != written.end() && !own()) {
                const SungLine& o = part.lines[it->second];
                const bool same = o.to - o.from == l.to - l.from && o.from - st.sectionStart(o.section) == l.from - st.sectionStart(l.section) && o.delivery == l.delivery;
                const int later = l.from - o.from;
                if (same && !o.empty() && !o.notes.back().empty() && o.start() + later >= hardFrom) {
                    l.notes = o.notes;
                    for (auto& v : l.notes)
                        for (SungNote& q : v) q.start += later;
                    l.tune = o.tune;
                    l.triplet = o.triplet;
                    if (adapted.count(o.id)) l.seed = o.seed, adapted.insert(l.id);
                    origin[i] = origin[it->second];
                    freeFrom = l.end() + st.ticksOf(breathSeconds(l.delivery));
                    hardFrom = l.notes.back()[0].start + st.ticksOf(closing(l.delivery, true));
                    continue;
                }
            }
            Role role = roles[lineNo];
            const std::string text = wordsOf(l);
            if (const auto t = byText.find(text); t != byText.end()) role.tune = t->second;
            const std::string key = keyFor(l, role);
            Tune* model = nullptr;
            if (const auto t = tunes.find(key); t != tunes.end()) model = &t->second;
            const uint32_t name = nameOf(role);
            LineJob job;
            job.line = &l;
            job.kind = sec.kind;
            job.free = st.own.known() ? hardFrom : freeFrom;   // quien va seguido respira lo justo entre un verso y otro
            job.cadence = role.cadence;
            job.seed = seedOf(name);
            job.tries = sec.kind == SectionKind::Chorus ? 40 : 24;
            // La que ocupa el sitio de otra sigue su melodía; una nueva, la de sus hermanas.
            Tune old;
            if (const auto t = twins.find(l.id); t != twins.end() && t->second->to - t->second->from == l.to - l.from) {
                old = w.follow(*t->second, job, shift);
                old.id = t->second->tune >= 0 ? t->second->tune : nextTune++;
                job.exact = steady.count(l.id) && !old.empty() && l.from + old.at[0] >= hardFrom - 90;
                // Detrás de una línea que no se ha tocado puede entrar donde entraba la otra (60: lo que mueve el balanceo).
                if (i > 0 && kept.count(part.lines[i - 1].id) && !t->second->empty())
                    job.free = std::min(job.free, std::max(part.lines[i - 1].end(), t->second->start() - t->second->from + l.from - 60));
            }
            if (!old.empty()) model = &old, job.other = !job.exact;
            job.model = model;
            if (!model) l.triplet = threes(st, l.delivery, mixSeed(r.seeds.rhythm, name ^ 0x7171u));
            if (!model && st.own.known()) job.ideas = &ideasOf(l, role);
            // La anacrusa de la línea siguiente, si se va a copiar de otra ya escrita.
            if (i + 1 < part.lines.size()) {
                const SungLine& nx = part.lines[i + 1];
                const auto o = written.find(keyOf(nx));
                if (kept.count(nx.id)) job.reserve = std::max(0, l.to - nx.start());
                else if (o != written.end() && nx.from == l.to) job.reserve = std::max(0, part.lines[o->second].from - part.lines[o->second].start());
                else if (st.own.known() && nx.from == l.to) {   // y si es de quien coge carrerilla, la que se sabe que va a coger, mientras esta quepa bien
                    Role after = rolesOf(nx)[lineNumber(nx.id)];
                    if (const auto t = byText.find(wordsOf(nx)); t != byText.end()) after.tune = t->second;
                    int early = 0;   // negativo: entra tarde, y esta puede acabar encima de su compás
                    if (const auto t = twins.find(nx.id); t != twins.end()) early = t->second->from - t->second->start();
                    else if (const auto q = tunes.find(keyFor(nx, after)); q != tunes.end()) early = -q->second.at[0];
                    else if (const auto& x = ideasOf(part.lines[i + 1], after); !x.empty()) early = -x[0].her.at[0] * x[0].step;
                    const double need = double(l.line.syllables.size()) / (1.1 * rateOf(r, f, sec.kind, l.delivery)) + closing(l.delivery, false);
                    job.reserve = std::clamp(early, -kOver, std::max(0, l.to - l.from - st.ticksOf(need)));
                }
            }
            // Y la suya: si esta frase va a volver, no puede quitarle el sitio a la que tenga delante cada vez.
            for (size_t j = i + 1; j < part.lines.size(); ++j) {
                const SungLine& before = part.lines[j - 1];
                if (before.to != part.lines[j].from || keyOf(part.lines[j]) != keyOf(l)) continue;
                const double rate = 1.1 * rateOf(r, f, s.sections[size_t(before.section)].kind, before.delivery);
                const double need = double(before.line.syllables.size()) / rate + closing(before.delivery, false);
                const int until = kept.count(before.id) ? before.end() + st.ticksOf(breathSeconds(l.delivery)) : before.from + st.ticksOf(need);
                job.lead = std::min(job.lead, std::max(0, before.to - until));
            }
            Tune made = w.write(job);
            if (!made.empty() && job.exact) l.seed = twins[l.id]->seed, adapted.insert(l.id);
            if (!made.empty()) {
                if (model) l.tune = model->id;
                else {
                    made.id = l.tune = nextTune++;
                    tunes.emplace(key, std::move(made));
                }
                byText.emplace(text, role.tune);
            }
            written.emplace(keyOf(l), i);
            if (l.empty() || l.notes.back().empty()) continue;
            freeFrom = l.notes.back()[0].start + st.ticksOf((l.delivery == Delivery::Spoken ? 0.2 : 0.3) + breathSeconds(l.delivery));
            hardFrom = l.notes.back()[0].start + st.ticksOf(closing(l.delivery, true));
        }
        for (size_t i = 0; i < part.lines.size(); ++i)
            if (!kept.count(part.lines[i].id)) finishLine(st, part.lines[i], s.sections[size_t(part.lines[i].section)].kind, i + 1 < part.lines.size() ? part.lines[i + 1].start() : s.ticks());
        // El estribillo que vuelve acaba igual aunque lo que venga detrás le deje más sitio.
        std::map<size_t, int> tail;
        for (size_t i = 0; i < part.lines.size(); ++i)
            if (!kept.count(part.lines[i].id) && !part.lines[i].empty() && !part.lines[i].notes.back().empty()) {
                const int have = part.lines[i].notes.back()[0].length;
                const auto [it, fresh] = tail.emplace(origin[i], have);
                if (!fresh) it->second = std::min(it->second, have);
            }
        for (size_t i = 0; i < part.lines.size(); ++i) {
            SungLine& l = part.lines[i];
            if (kept.count(l.id)) continue;
            const SectionKind kind = s.sections[size_t(l.section)].kind;
            if (const auto it = tail.find(origin[i]); it != tail.end() && !l.empty() && !l.notes.back().empty()) l.notes.back()[0].length = it->second;
            ornament(st, l, kind, mixSeed(r.seeds.melody, 0x8000u + uint32_t(std::max(0, l.tune))));
            swingLine(st, l);
        }
    }
    s.ok = true;
    std::map<std::string, const SungLine*> same;
    if (was && r.adlibs == was->request.adlibs && r.accent == was->request.accent)
        for (const SungLine& l : s.parts[0].lines)
            if (const SungLine* o = kept.count(l.id) ? twins[l.id] : nullptr; o && o->line.asides == l.line.asides) same[l.id] = o;
    writeBackings(s, same.empty() ? Adlibs() : holdAdlibs(*was, same, shift));
    return s;
}

// La melodía de esa línea, a las demás vueltas de la misma frase. Sin las voces de apoyo.
int spread(Song& s, const SungLine& l) {
    const std::string text = plainText(l.line.text);
    int n = 0;
    for (SungLine& x : s.parts[0].lines) {
        if (&x == &l || plainText(x.line.text) != text || x.to - x.from != l.to - l.from || x.notes.size() != l.notes.size()) continue;
        x.notes = l.notes;
        for (auto& v : x.notes)
            for (SungNote& q : v) q.start += x.from - l.from;
        x.tune = l.tune, x.seed = l.seed, x.triplet = l.triplet, x.edited = l.edited;
        ++n;
    }
    return n;
}

}  // namespace

Song compose(const SongRequest& r) {
    std::set<std::string> kept, adapted;
    return write(r, nullptr, kept, adapted);
}

// "v1-3" -> 2.
size_t lineNumber(const std::string& id) { return size_t(std::max(1, std::atoi(id.c_str() + id.find('-') + 1))) - 1; }

bool rewriteLine(Song& s, const std::string& lineId, uint32_t seed, bool repeats) {
    SungLine* l = s.find(lineId);
    if (!l) return false;
    const Song was = s;
    VoicePart& lead = s.parts[0];
    const Stage st(s);
    const Register g = registerOf(s);
    const Writer w(st, g);
    const size_t at = size_t(l - lead.lines.data());
    const SectionKind kind = s.sections[size_t(l->section)].kind;
    LineJob job;
    job.line = l;
    job.kind = kind;
    job.free = at > 0 ? lead.lines[at - 1].end() + st.ticksOf(breathSeconds(l->delivery)) : st.ticksOf(kLeadIn);
    const int next = at + 1 < lead.lines.size() ? lead.lines[at + 1].start() : s.ticks();
    job.reserve = std::max(0, l->to - next);
    job.cadence = kind == SectionKind::PreChorus ? Cadence::Open : Cadence::Closed;
    // Si la siguiente línea es de la misma parte y esta no cierra estrofa, puede quedarse en el aire.
    if (at + 1 < lead.lines.size() && lead.lines[at + 1].section == l->section && !l->line.stanzaEnd && mixSeed(seed, 5) % 2) job.cadence = Cadence::Open;
    job.seed = mixSeed(seed ? seed : 1, 0xA1);
    job.tries = 40;
    const std::vector<std::vector<SungNote>> before = l->notes;
    l->triplet = threes(st, l->delivery, mixSeed(seed, 0x7171u));
    if (w.write(job).empty()) {
        l->notes = before;
        return false;
    }
    int tune = 0;
    for (const SungLine& x : lead.lines) tune = std::max(tune, x.tune + 1);
    l->tune = tune;
    l->seed = seed ? seed : 1;
    l->edited = false;
    finishLine(st, *l, kind, next);
    ornament(st, *l, kind, mixSeed(l->seed, 0x8000u));
    swingLine(st, *l);
    if (repeats) spread(s, *l);
    refreshBackings(s, was);
    return true;
}

bool anotherTake(Song& s, const std::string& lineId) {
    int next = 0;
    for (const VoicePart& p : s.parts)
        for (const SungLine& l : p.lines)
            if (l.id == lineId && !l.empty()) next = std::max(next, l.take + 1);
    for (VoicePart& p : s.parts)
        for (SungLine& l : p.lines)
            if (l.id == lineId) l.take = next;
    return next > 0;
}

bool setLineNotes(Song& s, const std::string& lineId, const std::vector<std::vector<SungNote>>& notes) {
    SungLine* l = s.find(lineId);
    if (!l || notes.size() != l->line.syllables.size()) return false;
    int last = -1;
    for (const auto& v : notes)
        for (const SungNote& q : v) {
            if (q.length <= 0 || q.start < last || q.pitch < 0 || q.pitch > 127) return false;
            last = q.start;
        }
    if (last < 0) return false;
    const Song was = s;
    l->notes = notes;
    l->edited = true;
    l->tune = -1;
    refreshBackings(s, was);
    return true;
}

int copyToRepeats(Song& s, const std::string& lineId) {
    const SungLine* l = s.find(lineId);
    if (!l || l->empty()) return 0;
    const Song was = s;
    const int n = spread(s, *l);
    if (n > 0) refreshBackings(s, was);
    return n;
}

bool keepMusic(Song& s, const Song& before, const beat::BeatRequest& music) {
    if (s.beat == music) return true;
    beat::BeatRequest a = s.beat, b = music;
    a.sung.clear();
    b.sung.clear();
    if (!(a == b)) return false;
    const beat::BeatPlan plan = beat::compose(music);
    if (countClashes(s, plan).leadOver > countClashes(before, plan).leadOver) return false;
    s.beat = music;
    return true;
}

beat::BeatRequest musicOf(const Song& s) {
    beat::BeatRequest b = s.request.beat;
    if (b.bpm <= 0) b.bpm = s.bpm;
    if (b.key < 0) b.key = s.key;
    if (b.mode == 0) b.mode = s.scale == pitch::Scale::Major ? 1 : 2;
    if (b.palette < 0) b.palette = s.beat.palette;
    return b;
}

SongRequest withMusic(const Song& s, beat::BeatRequest music) {
    SongRequest r = s.request;
    if (!music.sectionBars.empty()) {
        // Viene de la receta del proyecto, con la forma ya hecha: lo que se pidió sobre las partes está en la canción.
        const beat::BeatRequest& old = r.beat;
        const auto keep = [](std::vector<SectionKind>& list, const std::vector<SectionKind>& was, const std::vector<SectionKind>& against) {
            const auto in = [](const std::vector<SectionKind>& v, SectionKind k) { return std::find(v.begin(), v.end(), k) != v.end(); };
            for (SectionKind k : was)
                if (!in(list, k) && !in(against, k)) list.push_back(k);
        };
        const std::vector<SectionKind> added = music.addSections, dropped = music.dropSections;
        keep(music.addSections, old.addSections, dropped);
        keep(music.dropSections, old.dropSections, added);
        music.startWithChorus = music.startWithChorus || old.startWithChorus;
        music.sections.clear();
        music.sectionBars.clear();
    }
    music.sung.clear();
    if (r.beat.key < 0 && !music.fixedKey && music.key == s.key) music.key = -1;
    r.beat = std::move(music);
    return r;
}

Song recompose(const SongRequest& asked, const Song& before) {
    std::set<std::string> kept, adapted;
    bool anew = false;
    const bool known = before.ok && !before.parts.empty();
    SongRequest r = asked;
    // Subir o bajar la canción mueve también el tono que se hubiera pedido.
    if (known && r.beat.key >= 0 && r.beat.key == before.request.beat.key) r.beat.key = mod12(r.beat.key + r.transpose - before.request.transpose);
    // Con la misma voz, la canción sigue con los hábitos con los que se escribió: si se le ha medido (o vuelto a medir) la manera de cantar
    // después, cambia cómo la canta, no las notas. Con otra melodía, sí. Y si la voz es otra, los de la de antes no valen.
    if (known) {
        const voice::VoiceRange &v = r.voice, &w = before.request.voice;
        const bool same = v.low == w.low && v.mid == w.mid && v.high == w.high;
        if (same && r.seeds == before.request.seeds) {
            // Quitarle o ponerle su ritmo sí es escribirla otra vez, si es eso lo que se pide: con lo demás que se le haya medido después, no.
            const voice::SingerHabits::Flow flow = r.singer.flow;
            r.singer.flow = before.request.singer.flow;
            anew = hasFlow(r) != hasFlow(before.request) || (r.ownFlow && flow.known() && !hasFlow(before.request) && r.singer == before.request.singer);
            r.singer = before.request.singer;
            if (anew && r.ownFlow && flow.known()) r.singer.flow = flow;
        } else if (!same && r.singer == before.request.singer) r = forVoice(r, r.voice, {});
        // Con otra melodía o en otro género ya no hay nada que conservar.
        if (!(r.seeds == before.request.seeds) || r.beat.genre != before.request.beat.genre) r.heldVerse = r.heldChorus = Delivery::Auto;
    }
    Song s = write(r, known ? &before : nullptr, kept, adapted, anew);
    if (!s.ok || !known) return s;
    const Song written = s;
    const std::map<std::string, const SungLine*> twins = twinsOf(s, before);
    bool changed = false;
    const int shift = heightShift(s, before);
    const bool grid = s.num == before.num && s.den == before.den;
    for (const auto& [id, twin] : twins) {
        const SungLine& o = *twin;
        if (kept.count(id) || adapted.count(id) || (!o.edited && o.seed == 0)) continue;
        SungLine* l = s.find(id);
        if (!l || plainText(l->line.text) != plainText(o.line.text)) continue;
        if (o.edited && grid && l->to - l->from == o.to - o.from && o.notes.size() == l->line.syllables.size()) {
            l->notes = o.notes;
            for (auto& v : l->notes)
                for (SungNote& q : v) {
                    q.start = std::max(0, q.start + l->from - o.from);
                    q.pitch = std::clamp(q.pitch + shift, 0, 127);
                }
            l->edited = true;
            l->tune = -1;
            l->triplet = o.triplet;
            changed = true;
        } else if (o.seed != 0) {
            rewriteLine(s, id, o.seed);
        }
    }
    // Lo que ya estaba cantado y no ha cambiado no hay que volver a cantarlo.
    for (const VoicePart& p : before.parts)
        for (VoicePart& x : s.parts)
            if (x.id == p.id) x.mix = p.mix;
    if (changed) refreshBackings(s, written);
    for (VoicePart& p : s.parts)
        for (SungLine& l : p.lines)
            if (const auto t = twins.find(l.id); t != twins.end()) l.take = t->second->take, l.sung = p.id == "principal" || p.id == "coros" ? t->second->sung : std::string();
    s.sungBy = before.sungBy;
    s.sungOwn = before.sungOwn;
    keepMusic(s, before, before.beat);
    // Lo que ya no está, por si vuelve.
    for (size_t i = before.sections.size(); i-- > 0;) {
        const SongSection& x = before.sections[i];
        GoneVerse g{x.kind, x.bars, before.key, before.scale, before.chords, before.chordTicks, {}};
        for (const VoicePart& p : before.parts) {
            if (p.id != "principal" && p.id != "coros") continue;
            for (const SungLine& l : p.lines) {
                if (l.section != int(i) || l.empty() || std::any_of(twins.begin(), twins.end(), [&](const auto& t) {
                        const SungLine* const now = t.second == &l ? s.find(t.first, p.id) : nullptr;
                        return now && plainText(now->line.text) == plainText(l.line.text);
                    })) continue;
                SungLine& y = g.lines.emplace_back(l);
                const int at = x.firstBar * before.barTicks();
                y.section = 0, y.from -= at, y.to -= at, y.sung.clear();
                for (auto& n : y.notes)
                    for (SungNote& q : n) q.start -= at;
            }
        }
        if (!g.lines.empty()) s.gone.insert(s.gone.begin(), std::move(g));
    }
    if (s.gone.size() > 12) s.gone.resize(12);
    s.kept = before.kept, s.cuts = before.cuts;
    return s;
}

}  // namespace surge::song
