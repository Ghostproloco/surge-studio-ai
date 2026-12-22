// Bajo: sigue el dibujo que va con el bombo del genero, sobre la fundamental de cada acorde, con quintas, octavas,
// notas de paso y (en el 808) resbalones entre notas.
#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "services/beat/beat_internal.h"

namespace surge::beat {

namespace {

// Simbolos del dibujo de dos compases, sin las barras.
std::string flat(const char* s) {
    std::string out;
    for (; *s; ++s)
        if (*s != '|') out += *s;
    return out;
}

struct BassLine {
    const Ctx& c;
    int lo, hi;       // registro
    bool glides;      // el instrumento resbala cuando las notas se pisan

    int rootOf(const Chord& ch) const {
        const int pc = ch.bass >= 0 ? ch.bass : ch.root;
        int p = lo;
        while (((p % 12) + 12) % 12 != pc) ++p;
        return p;
    }
    int fifthOf(const Chord& ch) const {
        const std::vector<int> iv = compose::chordIntervals(ch.quality);
        const int f = iv.size() > 2 ? iv[2] : 7, r = rootOf(ch);
        return r + f <= hi ? r + f : r + f - 12;
    }
    int thirdOf(const Chord& ch) const {
        const std::vector<int> iv = compose::chordIntervals(ch.quality);
        const int t = iv.size() > 1 ? iv[1] : 7, r = rootOf(ch);
        return r + t <= hi ? r + t : r + t - 12;
    }
    int octaveOf(const Chord& ch) const { return rootOf(ch) + 12 <= hi + 7 ? rootOf(ch) + 12 : rootOf(ch); }
    // Nota de paso hacia el acorde siguiente: un grado por debajo o por encima de su fundamental.
    int approach(const Chord& now, const Chord& next, bool chromatic, bool& off) const {
        off = false;
        const int target = rootOf(next), here = rootOf(now);
        if (target == here) return fifthOf(now);
        const uint32_t m = localMask(c, now);
        int p = target > here ? maskStep(m, target, -1) : maskStep(m, target, 1);
        if (chromatic) {
            const int q = target > here ? target - 1 : target + 1;
            if (!c.allowed(q, now)) off = true;
            p = q;
        }
        if (p < lo - 2) p += 12;
        return p;
    }
};

}  // namespace

void composeBass(Ctx& c) {
    if (c.r.noBass) return;
    BeatPlan& p = c.plan;
    PartPlan& part = partOf(p, Part::Bass);
    const GrooveDef& gr = pickGroove(c);
    const SoundRange& rg = rangeOf(part.preset);
    const bool is808 = part.type == InstrumentType::Bass808 && part.preset != "log_drum";
    BassLine line{c, rg.leadLo, rg.leadHi, is808 || part.preset == "log_drum"};
    Rng pickAlt(mixSeed(c.r.seeds.bass, 0xBA55));
    const int n = int(gr.bass.size());
    const int va = pickAlt.below(n), ca = pickAlt.below(2) ? va : pickAlt.below(n);
    const bool jazzy = c.g.genre == Genre::BoomBap || c.g.genre == Genre::LoFi || c.g.genre == Genre::Corrido;
    // Lo que se separan dos notas seguidas: el 808 no (se cortan solas), un bajo de cuerda respira.
    const int gap = is808 ? 0 : (c.g.genre == Genre::House || c.g.genre == Genre::Pop ? 40 : 24);

    for (size_t si = 0; si < p.sections.size(); ++si) {
        const SectionPlan& s = p.sections[si];
        const bool chorus = s.kind == SectionKind::Chorus;
        std::string pat = flat(gr.bass[size_t(chorus ? ca : va)]);
        // En la balada y el R&B el verso va a notas largas.
        if (c.g.genre == Genre::Ballad && !chorus) pat = "x-------------------------------";
        if (c.g.genre == Genre::Pop && s.kind == SectionKind::Verse) pat = flat("x-------x-x-----|x-------x-----b-");
        Rng rng(mixSeed(c.r.seeds.bass, uint32_t(s.kind) * 977u + uint32_t(s.nth)));
        const int total = s.bars * c.steps, endTick = s.bars * c.bar - s.cut;
        std::vector<Note>& out = part.notes[si];
        int open = -1;                 // nota que esta sonando
        auto close = [&](int tick) {
            if (open >= 0) out[size_t(open)].length = std::max(c.step / 2, tick - out[size_t(open)].start - gap);
            open = -1;
        };
        int chordNow = -1;
        for (int k = 0; k < total; ++k) {
            const int tick = k * c.step, bar = k / c.steps;
            if (tick >= endTick) break;
            if (!plays(c, Part::Bass, si, bar)) {
                close(tick);
                chordNow = -1;
                continue;
            }
            char w = pat[size_t(k) % pat.size()];
            const int ci = c.chordIndexAt(tick);
            const Chord& ch = p.chords[size_t(ci)];
            // Si el acorde cambia con la nota puesta, el bajo cambia con el.
            if (ci != chordNow && w == '-') w = open >= 0 || k == 0 || chordNow < 0 ? 'x' : '-';
            // "que haga glide": mas resbalones en la segunda mitad de los compases pares.
            if (c.r.glide && line.glides && w == 'x' && bar % 2 == 1 && k % c.steps >= 8 && open >= 0 && rng.below(100) < 60)
                w = rng.below(3) ? 'g' : 'h';
            // Al cerrar una frase de ocho compases, un gesto distinto.
            if (is808 && w == 'x' && bar % 8 == 7 && k % c.steps >= 10 && open >= 0 && rng.below(100) < 45) w = 'g';
            if (w == '.') {
                close(tick);
                chordNow = ci;
                continue;
            }
            if (w == '-') continue;
            bool off = false, slide = false;
            int pitch = line.rootOf(ch), vel = 104;
            switch (w) {
                case 'f': pitch = line.fifthOf(ch); vel = 97; break;
                case 'h': pitch = line.fifthOf(ch); vel = 100; slide = true; break;
                case 'o': pitch = line.octaveOf(ch); vel = 98; break;
                case 'g': pitch = line.octaveOf(ch); vel = 102; slide = true; break;
                case 't': pitch = line.thirdOf(ch); vel = 95; break;
                case 'b': pitch = line.approach(ch, p.chords[(size_t(ci) + 1) % p.chords.size()], jazzy && rng.below(3) == 0, off); vel = 94; break;
                case 'r': slide = true; break;
                default: break;
            }
            // Una nota de paso solo tiene sentido si de verdad viene otro acorde; si no, la quinta.
            if (w == 'b' && c.chordIndexAt(tick + 3 * c.step) == ci && c.chordIndexAt(tick + 2 * c.step) == ci) {
                pitch = line.fifthOf(ch);
                off = false;
            }
            if (k % c.steps == 0) vel += 8;
            const bool connect = slide && line.glides && open >= 0 && out[size_t(open)].pitch != pitch;
            if (connect) {
                out[size_t(open)].length = tick - out[size_t(open)].start + c.step / 3;  // se pisan: resbala
                open = -1;
            } else {
                close(tick);
            }
            addNote(out, tick, c.step, pitch, vel + rng.below(5) - 2, off);
            open = int(out.size()) - 1;
            chordNow = ci;
        }
        close(endTick);
    }
}

}  // namespace surge::beat
