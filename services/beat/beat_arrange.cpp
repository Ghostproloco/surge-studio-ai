// Arreglo: quien toca en cada parte de la cancion, los cortes y los rellenos.
//
// La regla de fondo es sitio para la voz: en los versos la melodia se simplifica o descansa y en el estribillo entra
// todo. Cada vuelta anade o quita algo para que dos versos no sean el mismo bucle.
#include <algorithm>
#include <set>

#include "services/beat/beat_internal.h"

namespace surge::beat {

bool asked(const BeatRequest& r, Sound s) { return std::find(r.want.begin(), r.want.end(), s) != r.want.end(); }
bool banned(const BeatRequest& r, Sound s) { return std::find(r.avoid.begin(), r.avoid.end(), s) != r.avoid.end(); }
bool moodIs(const BeatRequest& r, Mood m) { return r.mood == m || r.mood2 == m; }

namespace {

// Decisiones de arreglo de esta cancion (salen de la semilla de forma).
struct Moves {
    int intro;       // 0 melodia sola; 1 colchon y arpegio y despues melodia; 2 entra la bateria a la mitad
    int verseLead;   // 0 melodia sencilla todo el verso; 1 entra a la mitad; 2 calla en el primer verso
    bool breather;   // el segundo verso empieza sin bombo ni bajo
    int bridge;      // 0 colchon y contramelodia; 1 arpegio solo; 2 bateria sola sin bajo
};
Moves movesOf(const Ctx& c) {
    Rng r(mixSeed(c.r.seeds.form, 0xA77A));
    Moves m;
    m.intro = r.below(3);
    m.verseLead = r.below(3);
    m.breather = r.below(3) != 0;
    m.bridge = r.below(3);
    return m;
}

bool rhythmPart(Part p) { return p == Part::Kick || p == Part::Snare || p == Part::Hats || p == Part::Perc || p == Part::Bass; }

bool introPlays(const Ctx& c, Part part, const SectionPlan& s, int bar, const Moves& m) {
    const bool late = bar >= s.bars / 2;
    const Genre g = c.g.genre;
    switch (g) {
        case Genre::House:  // para mezclar: bombo desde el principio y el resto por capas
            if (part == Part::Kick) return true;
            if (part == Part::Hats) return bar >= s.bars / 4;
            if (part == Part::Snare || part == Part::Perc) return late;
            if (part == Part::Chords || part == Part::Arp) return late;
            return part == Part::Fx || part == Part::Ambience || part == Part::Pad;
        case Genre::Dembow:
            if (part == Part::Perc || part == Part::Hats) return true;
            if (part == Part::Kick || part == Part::Snare) return late;
            return part == Part::Lead || part == Part::Fx;
        case Genre::Corrido:
            if (part == Part::Lead) return true;                       // el requinto abre
            if (part == Part::Arp) return true;
            if (part == Part::Bass) return bar >= std::min(4, s.bars / 2);
            return part == Part::Chords ? late : part == Part::Fx;
        case Genre::LoFi:
        case Genre::BoomBap:
            if (rhythmPart(part)) return late && part != Part::Bass;
            return part != Part::Counter;
        case Genre::Ballad:
        case Genre::RnB:
            if (rhythmPart(part)) return false;
            if (part == Part::Lead) return late;
            return part != Part::Counter;
        case Genre::Afrobeat:
            if (part == Part::Perc) return true;
            if (rhythmPart(part)) return late && part == Part::Hats;
            return part == Part::Lead ? late : part != Part::Counter;
        default: break;
    }
    if (rhythmPart(part)) return m.intro == 2 && late && (part == Part::Hats || part == Part::Perc);
    if (part == Part::Lead) return m.intro != 1 || late;
    if (part == Part::Arp) return m.intro == 1 || late;
    return part != Part::Counter;
}

// El corrido no lleva bateria: la forma la hacen quien entra y quien calla. La charcheta espera a la segunda mitad del
// primer verso y del puente, y el segundo verso arranca sin ella ni el bajo.
bool charchetaPlays(const Ctx& c, const SectionPlan& s, int bar, bool breath) {
    if (!hasPart(c.plan, Part::Arp)) return true;  // sin docerola es el unico acompanamiento
    return s.kind == SectionKind::Verse && s.nth > 0 ? !breath : bar >= s.bars / 2;
}

bool versePlays(const Ctx& c, Part part, const SectionPlan& s, int bar, const Moves& m) {
    const Genre g = c.g.genre;
    const bool second = s.nth > 0, late = bar >= s.bars / 2;
    const int rest = s.bars >= 16 ? 4 : 2;   // lo que dura el respiro
    const bool breath = second && m.breather && bar < rest;
    switch (part) {
        case Part::Kick:
        case Part::Bass:
            if (g == Genre::Ballad && !second && part == Part::Kick) return false;
            if (g == Genre::Pop && !second && part == Part::Kick) return late;
            if (g == Genre::House) return part == Part::Kick || late;
            return !breath || g == Genre::Ballad;
        case Part::Snare:
            if (g == Genre::Ballad) return second;
            if (g == Genre::Pop && !second) return late;
            return !breath || g == Genre::Dembow;
        case Part::Hats:
            if (g == Genre::Ballad) return second && late;
            return true;
        case Part::Perc: return second || late || g == Genre::Afrobeat || g == Genre::Dembow || g == Genre::Reggaeton;
        case Part::Pad: return second ? !late || g == Genre::RnB || g == Genre::Ballad : late;
        case Part::Chords: return g != Genre::Corrido || charchetaPlays(c, s, bar, breath);
        case Part::Arp: return second || late || g == Genre::Corrido || !hasPart(c.plan, Part::Chords);
        case Part::Lead:
            if (g == Genre::Corrido) return true;   // el requinto contesta a la voz en los huecos
            if (g == Genre::Ballad || g == Genre::RnB || g == Genre::Pop) return second && late;
            if (m.verseLead == 1) return late || breath;
            if (m.verseLead == 2) return second;
            return true;
        case Part::Counter: return false;
        default: return true;
    }
}

bool prePlays(const Ctx& c, Part part, const SectionPlan& s, int bar) {
    const Genre g = c.g.genre;
    const bool late = bar >= s.bars / 2;
    switch (part) {
        case Part::Kick: return g == Genre::House ? !late : (g == Genre::Pop || g == Genre::Ballad ? true : !late);
        case Part::Bass: return !late || g == Genre::Ballad || g == Genre::RnB;
        case Part::Snare: return true;
        case Part::Lead: return false;
        case Part::Counter: return s.nth > 0;
        default: return true;
    }
}

bool chorusPlays(const Ctx& c, Part part, const SectionPlan& s, int bar) {
    const bool first = s.nth == 0, late = bar >= s.bars / 2;
    if (part == Part::Counter) return !first || late;
    if (part == Part::Pad) return !first || late || c.g.genre == Genre::Pop || c.g.genre == Genre::Ballad || c.g.genre == Genre::RnB;
    return true;
}

bool bridgePlays(const Ctx& c, Part part, const SectionPlan& s, int bar, const Moves& m) {
    const Genre g = c.g.genre;
    const bool late = bar >= s.bars / 2;
    if (g == Genre::Corrido) {  // el solo de requinto: primero con la docerola y el bajo, y a la mitad vuelve el grupo
        if (part == Part::Chords) return charchetaPlays(c, s, bar, false);
        return late || (part != Part::Perc && part != Part::Counter);
    }
    if (g == Genre::Dembow) return part == Part::Perc || part == Part::Snare || (part == Part::Kick && late) || part == Part::Fx;
    switch (part) {
        case Part::Kick: return m.bridge == 2;
        case Part::Bass: return false;
        case Part::Snare: return m.bridge == 2 && late;
        case Part::Hats: return m.bridge == 2 || late;
        case Part::Perc: return late;
        case Part::Counter: return m.bridge != 1;
        case Part::Lead: return m.bridge == 2;
        case Part::Pad: return true;
        case Part::Arp: return m.bridge != 0 || late;
        default: return true;
    }
}

bool outroPlays(const Ctx& c, Part part, const SectionPlan& s, int bar, const Moves& m) {
    const Genre g = c.g.genre;
    const bool late = bar >= s.bars / 2;
    if (g == Genre::House) {  // como la intro, al reves: se quedan bombo y platos para mezclar la siguiente
        if (part == Part::Kick || part == Part::Hats) return true;
        if (part == Part::Bass || part == Part::Lead || part == Part::Counter) return false;
        return !late;
    }
    if (g == Genre::Corrido) return part != Part::Perc && part != Part::Counter;
    if (part == Part::Kick || part == Part::Bass || part == Part::Snare) return !late;
    if (part == Part::Hats || part == Part::Perc) return !late;
    if (part == Part::Counter) return false;
    if (part == Part::Lead) return m.intro != 1 || !late;
    return true;
}

}  // namespace

bool plays(const Ctx& c, Part part, size_t section, int bar) {
    const SectionPlan& s = c.plan.sections[section];
    if (part == Part::Fx || part == Part::Ambience) return true;
    if (!c.r.spots.empty())   // «solo piano en la intro»: ahí suena de principio a fin
        if (const PartPlan* const x = c.plan.find(part); x && std::any_of(c.r.spots.begin(), c.r.spots.end(), [&](const BeatSpot& r) { return r.who != BeatSpot::Quiet && spotHere(r, c.plan.sections, section) && spotNames(r, *x); })) return true;
    const Moves m = movesOf(c);
    // Sin bateria o sin melodia, lo que queda no puede callar tanto: no habria nada sonando.
    const bool thin = (c.r.noDrums && c.g.genre != Genre::Corrido) || c.r.noMelody;
    bool on = false;
    switch (s.kind) {
        case SectionKind::Intro: on = introPlays(c, part, s, bar, m); break;
        case SectionKind::Verse: on = versePlays(c, part, s, bar, m); break;
        case SectionKind::PreChorus: on = prePlays(c, part, s, bar); break;
        case SectionKind::Chorus: on = chorusPlays(c, part, s, bar); break;
        case SectionKind::Bridge: on = bridgePlays(c, part, s, bar, m); break;
        default: on = outroPlays(c, part, s, bar, m); break;
    }
    if (thin && c.r.noMelody && rhythmPart(part)) {
        // Solo ritmo: la forma se hace quitando y poniendo piezas, no callando.
        if (s.kind == SectionKind::Intro) return part != Part::Bass || bar >= s.bars / 2;
        if (s.kind == SectionKind::Outro) return part == Part::Bass ? bar < s.bars / 2 : (part != Part::Kick || bar < s.bars * 3 / 4);
        if (s.kind == SectionKind::Bridge) return part == Part::Kick || part == Part::Perc || part == Part::Hats;
        return true;
    }
    if (thin && c.r.noDrums && (part == Part::Pad || part == Part::Arp || part == Part::Chords)) return true;
    return on;
}

// Si en ese compas suena algo que aguante un corte de bateria y bajo.
bool musicAt(const Ctx& c, size_t section, int bar) {
    if (c.r.noMelody) return false;
    return (c.pal.chords && plays(c, Part::Chords, section, bar)) || (c.pal.pad && plays(c, Part::Pad, section, bar)) || (c.pal.arp && plays(c, Part::Arp, section, bar));
}

// Cortes y rellenos entre partes.
void planMoves(Ctx& c) {
    std::vector<SectionPlan>& v = c.plan.sections;
    Rng r(mixSeed(c.r.seeds.form, 0xC07));
    const Genre g = c.g.genre;
    const int beat = kTicksPerBeat;
    for (size_t i = 0; i < v.size(); ++i) {
        const bool last = i + 1 >= v.size();
        const int k = r.below(4);
        if (last || (c.r.noDrums && g != Genre::Corrido)) continue;
        const SectionKind next = v[i + 1].kind;
        v[i].fill = next == SectionKind::Chorus || (next == SectionKind::Verse && v[i].kind != SectionKind::Intro) || next == SectionKind::Bridge;
        if (g == Genre::Corrido) {
            // El remate: el grupo da el uno y calla dos tiempos, el requinto se queda solo y entra el estribillo. Sin nadie
            // que cante encima, un tiempo basta: dos de silencio parecerian un fallo.
            const bool sings = c.pal.lead && !c.r.noMelody;
            v[i].fill = false;
            v[i].cut = next == SectionKind::Chorus && k < 3 ? (sings ? 2 : 1) * beat : 0;
            continue;
        }
        if (next != SectionKind::Chorus) continue;
        // Los generos de fiesta cortan en seco; los tranquilos apenas.
        switch (g) {
            case Genre::Trap:
            case Genre::Drill: v[i].cut = k == 0 ? beat : (k == 1 ? 2 * beat : (k == 2 ? 4 * beat : 0)); break;
            case Genre::Dembow:
            case Genre::Perreo: v[i].cut = k == 0 ? 4 * beat : 2 * beat; break;
            case Genre::Reggaeton: v[i].cut = k < 2 ? beat : 2 * beat; break;
            case Genre::House: v[i].cut = k < 3 ? 2 * beat : 4 * beat; break;
            case Genre::Pop: v[i].cut = k < 2 ? beat : 2 * beat; break;
            case Genre::Afrobeat:
            case Genre::BoomBap: v[i].cut = k < 2 ? beat : 0; break;
            case Genre::RnB: v[i].cut = k < 2 ? beat : 0; break;
            default: v[i].cut = 0; break;
        }
        // Un compas entero de corte solo si queda algo sonando por encima: si no, parece un fallo.
        if (v[i].cut > 2 * beat && !musicAt(c, i, v[i].bars - 1)) v[i].cut = 2 * beat;
        if (v[i].cut >= v[i].bars * c.bar / 2) v[i].cut = 0;
    }
}

// La melodia lleva de la mano al estribillo: corcheas por grados que suben hasta su primera nota (o bajan, si no hay
// sitio). Si la frase ya se movia en ese hueco, se queda la frase; una nota sola no basta, que en una guitarra se apaga y
// el hueco pareceria un fallo.
void leadIn(const Ctx& c, PartPlan& lead, size_t i, int stop, int end) {
    std::vector<Note>& v = lead.notes[i];
    std::set<int> moving;
    for (const Note& n : v)
        if (n.start >= stop) moving.insert(n.start);
    if (moving.size() > 1) return;
    const Note* first = nullptr;
    for (const Note& n : lead.notes[i + 1])
        if (!first || n.start < first->start || (n.start == first->start && n.pitch > first->pitch)) first = &n;
    if (!first) return;
    const int eighth = 2 * c.step, count = (end - stop) / eighth - 1;  // la primera corchea, para lo que venia sonando
    std::erase_if(v, [&](const Note& n) { return n.start >= stop + eighth; });
    for (Note& n : v) n.length = std::min(n.length, stop + eighth - n.start);
    const int dir = scaleStep(c, first->pitch, -count) >= rangeOf(lead.preset).lo ? -1 : 1;
    for (int k = count; k > 0; --k) addNote(v, end - k * eighth, eighth, scaleStep(c, first->pitch, dir * k), 98 - 5 * k);
}

// En el remate del corrido calla todo el acompanamiento y no solo el bajo: lo que sonaba se corta con la mano.
void stopTime(Ctx& c) {
    if (c.g.genre != Genre::Corrido) return;
    for (size_t i = 0; i + 1 < c.plan.sections.size(); ++i) {
        const SectionPlan& s = c.plan.sections[i];
        if (s.cut == 0) continue;
        const int stop = s.bars * c.bar - s.cut;
        for (PartPlan& x : c.plan.parts) {
            if (x.part == Part::Lead) {
                leadIn(c, x, i, stop, s.bars * c.bar);
                leaveRoom(c, x.notes[i], i);   // si ahi se canta, la voz se queda sola: es quien lleva al estribillo
            }
            if (x.part == Part::Lead || x.part == Part::Fx || x.part == Part::Ambience) continue;
            std::erase_if(x.notes[i], [&](const Note& n) { return n.start >= stop; });
            for (Note& n : x.notes[i]) n.length = std::min(n.length, stop - n.start);
        }
    }
}

// ---- El final ----
// Un tema no se para a mitad de vuelta: el ultimo compas cae en la tonica, con un ultimo golpe, y se deja sonar.
void composeEnding(Ctx& c) {
    BeatPlan& p = c.plan;
    const size_t si = p.sections.size() - 1;
    if (p.sections.empty() || p.sections[si].kind != SectionKind::Outro || p.sections[si].bars < 3) return;
    const int ring = (p.sections[si].bars - 1) * c.bar;
    const Genre g = c.g.genre;
    const bool warm = g == Genre::RnB || g == Genre::LoFi || g == Genre::BoomBap;  // acaban en acorde de septima
    const bool punch = !warm && g != Genre::Ballad;
    Chord home{p.key, p.scale == pitch::Scale::Major ? compose::Quality::Major : compose::Quality::Minor, -1};
    if (warm) home.quality = p.scale == pitch::Scale::Major ? compose::Quality::Maj7 : compose::Quality::Min7;
    for (PartPlan& x : p.parts) {
        std::vector<Note>& v = x.notes[si];
        // Lo que sonaba en los dos compases de antes: de ahi sale la disposicion del ultimo acorde.
        std::vector<int> before;
        for (const Note& n : v)
            if (n.start < ring && n.start + n.length > ring - 2 * c.bar && !n.chromatic) before.push_back(n.pitch);
        if (x.part == Part::Fx || x.part == Part::Ambience) continue;
        std::erase_if(v, [&](const Note& n) { return n.start >= ring; });
        for (Note& n : v) n.length = std::min(n.length, ring - n.start);
        const SoundRange& rg = rangeOf(x.preset);
        const int hold = c.bar - c.step / 2;
        switch (x.part) {
            case Part::Kick:
                if (punch) addNote(v, ring, c.step, 36, 100);
                break;
            case Part::Perc:
                if (punch && g != Genre::Corrido) addNote(v, ring, c.bar, 49, 72);
                break;
            case Part::Bass: {
                // La fundamental, cerca de donde ha estado el bajo todo el tema.
                long sum = 0, n = 0;
                for (const auto& s : x.notes)
                    for (const Note& q : s) sum += q.pitch, ++n;
                const int usual = n ? int(sum / n) : (rg.lo + rg.hi) / 2;
                int root = rg.lo;
                while (root % 12 != p.key % 12) ++root;
                while (root + 12 <= rg.hi && std::abs(root + 12 - usual) < std::abs(root - usual)) root += 12;
                addNote(v, ring, hold, root, punch ? 100 : 80);
                break;
            }
            case Part::Lead:
                if (!before.empty()) addNote(v, ring, hold, nearestChordTone(home, before.back(), rg.lo, rg.hi), 84);
                break;
            case Part::Chords:
            case Part::Pad:
            case Part::Arp: {
                std::vector<int> chord;
                for (int q : before) chord.push_back(nearestChordTone(home, q, rg.lo, rg.hi));
                std::sort(chord.begin(), chord.end());
                chord.erase(std::unique(chord.begin(), chord.end()), chord.end());
                if (chord.size() > 6) chord.resize(6);
                // El colchon entra a la vez; lo pulsado se abre de abajo arriba, como quien acaba con calma.
                const int roll = x.part == Part::Pad ? 0 : msTicks(c, x.part == Part::Arp ? 90 : 22);
                for (size_t k = 0; k < chord.size(); ++k) addNote(v, ring + int(k) * roll, hold - int(k) * roll, chord[k], 82 - int(k) * 2);
                break;
            }
            default: break;
        }
    }
}

}  // namespace surge::beat
