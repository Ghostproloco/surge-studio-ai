// Bateria: bombo, caja, charles y percusion de cada genero, con variaciones, redobles, rellenos y cortes.
//
// Los patrones van escritos a semicorcheas ('1'..'9' = fuerza, '.' = nada). Cada genero tiene varios y la semilla de
// bateria elige; encima se anaden adornos cada cuatro u ocho compases para que no suene a bucle.
#include <algorithm>
#include <cstring>

#include "services/beat/beat_internal.h"

namespace surge::beat {

namespace {

// Las piezas del kit que usan los patrones (el mapa entero, en kitNoteName).
constexpr int kKick = 36, kKick2 = 35, kSnare = 38, kSnare2 = 40, kClap = 39, kRim = 37, kSnap = 26;
constexpr int kHat = 42, kOpen = 46, kCrash = 49, kCrash2 = 57, kRide = 51;
constexpr int kTomLow = 45, kTomMid = 47, kTomHi = 50, kFloor = 41, kTamb = 54, kCow = 56;
constexpr int kBongoHi = 60, kBongoLo = 61, kCongaMute = 62, kCongaHi = 63, kCongaLo = 64, kTimHi = 65, kTimLo = 66;
constexpr int kMaracas = 70, kGuira = 73, kGuiraLong = 74, kClaves = 75, kWoodHi = 76, kWoodLo = 77, kShaker = 82, kCabasa = 69;
constexpr int kTriMute = 80;

struct Hits {
    std::vector<Note>& v;
    int step;
    // Escribe 'pat' desde 'at'. 'scale' multiplica la fuerza.
    void put(const char* pat, int at, int pitch, float scale = 1.0f, int from = 0, int to = 1000) const {
        int k = 0;
        for (const char* s = pat; *s; ++s) {
            if (*s == '|') continue;
            if (*s >= '1' && *s <= '9' && k >= from && k < to)
                addNote(v, at + k * step, step, pitch, int(float(velOf(*s)) * scale + 0.5f));
            ++k;
        }
    }
};

const char* pick(const std::vector<const char*>& v, Rng& r) { return v[size_t(r.below(int(v.size())))]; }

// Redoble: 'n' golpes iguales en 'len' pulsos, con la fuerza de v0 a v1.
void roll(std::vector<Note>& v, int at, int len, int n, int pitch, int v0, int v1) {
    for (int k = 0; k < n; ++k) {
        const int a = at + len * k / n, b = at + len * (k + 1) / n;
        const int vel = n > 1 ? v0 + (v1 - v0) * k / (n - 1) : v0;
        addNote(v, a, std::max(20, b - a), pitch, vel);
    }
}

// ---- Caja, palmas, chasquidos y aro ----
struct SnareSet {
    std::vector<const char*> bars;   // dos compases, golpe principal
    std::vector<const char*> ghosts; // dos compases, golpes suaves (caja 2)
    int main, extra;                 // extra: lo que se suma en el estribillo (0 = nada)
};
SnareSet snareSet(Genre g) {
    switch (g) {
        case Genre::Trap: return {{"........9.......|........9......."}, {"...............3|...........3...3", "................|......3.......3."}, kSnare, kClap};
        case Genre::Drill: return {{"........9.......|............9..."}, {"..............3.|......3.........", "...3............|.......3......3."}, kSnare, kClap};
        case Genre::Reggaeton: return {{"...8..8....8..8.|...8..8....8..8."}, {"................|...............4", "................|.............3.4"}, kSnare, kClap};
        case Genre::Perreo: return {{"...8..8....8..8.|...8..8....8..8."}, {"................|................", "...............3|..............33"}, kSnare, kClap};
        case Genre::Dembow: return {{"...9..9....9..9.|...9..9....9..9.", "...9..9....9..9.|...9..9....9.99."}, {".......4.......4|.......4.....4.4", "................|.........4.....4"}, kSnare, kClap};
        case Genre::BoomBap: return {{"....9.......9...|....9.......9..."}, {".......3.3......|.......3......3.", "..............3.|.......3.3......"}, kSnare, 0};
        case Genre::RnB: return {{"....8.......8...|....8.......8..."}, {"................|.............3.3", ".......2........|...............3"}, kSnap, kClap};
        case Genre::Afrobeat: return {{"...7..7...7.8...|...7..7...7.8...", "...7..7....7..8.|...7..7...7.8..."}, {"................|...............4"}, kRim, kSnap};
        case Genre::House: return {{"....9.......9...|....9.......9..."}, {"................|...............4", "................|.......3......3."}, kClap, kSnare};
        case Genre::Pop: return {{"....9.......9...|....9.......9..."}, {"................|.......2......3.", "................|................"}, kSnare, kClap};
        case Genre::LoFi: return {{"....8.......8...|....8.......8..."}, {".......2........|.........2....2.", "................|..............2."}, kSnare, 0};
        case Genre::Ballad: return {{"....8.......8...|....8.......8..."}, {"................|................"}, kSnare, 0};
        default: return {{"............|............"}, {"............|............"}, kRim, 0};
    }
}

void snareBars(Ctx& c, Rng& rng, std::vector<Note>& v, const SectionPlan& s, size_t si) {
    const SnareSet set = snareSet(c.g.genre);
    const Hits h{v, c.step};
    const bool chorus = s.kind == SectionKind::Chorus;
    const BeatRequest& r = c.r;
    int main = set.main;
    // Lo que se pide manda: "con palmas", "con chasquidos", "con aro".
    if (asked(r, Sound::Snaps)) main = kSnap;
    if (asked(r, Sound::Rim)) main = kRim;
    if (asked(r, Sound::Claps) && c.g.genre != Genre::Afrobeat) main = kClap;
    if (c.g.genre == Genre::Ballad && !chorus) main = kRim;
    if (c.g.genre == Genre::RnB && (moodIs(r, Mood::Aggressive) || r.energy > 0)) main = kSnare;
    if (banned(r, Sound::Claps) && main == kClap) main = kSnare;
    const char* base = pick(set.bars, rng);
    const char* ghost = pick(set.ghosts, rng);
    const bool ghosts = r.density >= 0 && s.level >= 2;
    for (int b = 0; b < s.bars; b += 2) {
        for (int k = 0; k < 2 && b + k < s.bars; ++k) {
            if (!plays(c, Part::Snare, si, b + k)) continue;
            const int at = (b + k) * c.bar, from = k * c.steps, to = from + c.steps;
            const float lift = chorus ? 1.0f : 0.92f;
            h.put(base, at - from * c.step, main, lift, from, to);
            if (chorus && set.extra && set.extra != main && !banned(r, set.extra == kClap ? Sound::Claps : Sound::Rim))
                h.put(base, at - from * c.step, set.extra, 0.80f, from, to);
            if (ghosts && (b / 2) % 2 == 1) h.put(ghost, at - from * c.step, kSnare2, 1.0f, from, to);
        }
    }
}

// ---- Charles ----
struct HatSet {
    std::vector<const char*> verse, chorus;  // un compas
    std::vector<const char*> open;           // un compas: charles abierto
};
HatSet hatSet(Genre g) {
    switch (g) {
        case Genre::Trap:
            return {{"8.5.7.5.8.5.7.5.", "8.5.7.578.5.7.5.", "8..7..7.8..7..7.", "8.577.5.8.577.5."},
                    {"8.5.7.578.577.5.", "8575857585758575", "8.577.5.8.5.7.57"},
                    {"..............6.", "......6.........", "................"}};
        case Genre::Drill:
            return {{"8..7..7.8..7..7.", "8..7..7.8..7..7."}, {"8..7..758..7..7.", "8..7..7.8..75.7."}, {"......6.........", "..............6.", "................"}};
        case Genre::Reggaeton:
            return {{"7...6...7...6...", "7.5.6.5.7.5.6.5."}, {"7.5.6.5.7.5.6.5.", "7.557.557.557.55"}, {"..............5.", "................"}};
        case Genre::Perreo:
            return {{"..6...6...6...6.", "................"}, {"..7...7...7...7.", "7.5.7.5.7.5.7.55"}, {"..............5.", "................"}};
        case Genre::Dembow:
            return {{"8.5.8.5.8.5.8.5.", "8.558.558.558.55"}, {"8.558.558.558.55", "8575857585758575"}, {"..6...6...6...6.", "..............6."}};
        case Genre::BoomBap:
            return {{"8.6.8.6.8.6.8.6.", "8.6.8.6.8.678.6."}, {"8.6.8.6.8.6.8.6.", "8.6.8.678.6.8.6."}, {"..............6.", "......6.........", "................"}};
        case Genre::RnB:
            return {{"7.5.7.5.7.5.7.5.", "7.557.557.557.55"}, {"7355735573557355", "7.557.557.557.55"}, {"..............5.", "................"}};
        case Genre::Afrobeat:
            return {{"..6...6...6...6.", "................"}, {"..7...7...7...7.", "5.7.5.7.5.7.5.7."}, {"..............5.", "......5........."}};
        case Genre::House:
            return {{"5.5.5.5.5.5.5.5.", "................"}, {"6.556.556.556.55", "5555555555555555"}, {"..8...8...8...8."}};
        case Genre::Pop:
            return {{"8.6.8.6.8.6.8.6.", "8...7...8...7..."}, {"8.6.8.6.8.6.8.6.", "8565856585658565"}, {"..............6.", "................"}};
        case Genre::LoFi:
            return {{"6.4.6.4.6.4.6.4.", "6.4.6.446.4.6.4."}, {"6.4.6.4.6.4.6.4."}, {"..............4.", "................"}};
        case Genre::Ballad:
            return {{"6.4.6.4.6.4.6.4.", "6...6...6...6..."}, {"7.5.7.5.7.5.7.5."}, {"................"}};
        default: return {{"............"}, {"............"}, {"............"}};
    }
}

// Redobles de trap: tresillos, fusas y rafagas que aceleran. Caen al final de una frase o en su mitad.
void trapRolls(Ctx& c, Rng& rng, std::vector<Note>& v, int at, int bars) {
    const int beat = kTicksPerBeat;
    for (int b = 0; b < bars; ++b) {
        const bool phraseEnd = b % 4 == 3, half = b % 4 == 1;
        if (!phraseEnd && !half) {
            if (rng.below(100) > 22 + c.r.density * 8) continue;
        } else if (half && rng.below(100) > 62 + c.r.density * 12) {
            continue;
        }
        const int where = phraseEnd ? 3 : (rng.below(2) ? 1 : 3);   // en que negra
        const int len = phraseEnd && rng.below(3) == 0 ? beat : beat / 2;
        const int a = at + b * c.bar + where * beat + (len == beat / 2 ? rng.below(2) * beat / 2 : 0);
        std::erase_if(v, [&](const Note& n) { return n.start >= a && n.start < a + len && (n.pitch == kHat || n.pitch == kOpen); });
        const int k = rng.below(4);
        if (k == 0) roll(v, a, len, len == beat ? 6 : 3, kHat, 96, 78);            // tresillo
        else if (k == 1) roll(v, a, len, len == beat ? 8 : 4, kHat, 70, 108);      // fusas creciendo
        else if (k == 2) roll(v, a, len, len == beat ? 12 : 6, kHat, 104, 58);     // tresillo de fusas cayendo
        else {                                                                      // acelera
            roll(v, a, len / 2, len == beat ? 3 : 2, kHat, 92, 84);
            roll(v, a + len / 2, len - len / 2, len == beat ? 6 : 4, kHat, 78, 106);
        }
    }
}

void hatBars(Ctx& c, Rng& rng, std::vector<Note>& v, const SectionPlan& s, size_t si) {
    const HatSet set = hatSet(c.g.genre);
    const bool chorus = s.kind == SectionKind::Chorus;
    const auto& pool = chorus && s.level >= 3 ? set.chorus : set.verse;
    const char* a = pick(pool, rng);
    const char* b2 = rng.below(3) == 0 ? pick(pool, rng) : a;
    const char* open = pick(set.open, rng);
    if (asked(c.r, Sound::OpenHats) && !std::strpbrk(open, "123456789")) open = "..7...7...7...7.";
    const bool noOpen = banned(c.r, Sound::OpenHats);
    // En el ultimo estribillo el plato ride empuja (house, pop, balada).
    const Genre g = c.g.genre;
    const bool ride = chorus && s.nth > 0 && (g == Genre::House || g == Genre::Pop || g == Genre::Ballad || g == Genre::BoomBap);
    std::vector<Note> own;
    const Hits o{own, c.step};
    for (int b = 0; b < s.bars; ++b) {
        if (!plays(c, Part::Hats, si, b)) continue;
        const int at = b * c.bar;
        const char* p = b % 4 == 3 ? b2 : a;
        o.put(p, at, ride && g != Genre::House ? kRide : kHat, g == Genre::Trap && !chorus ? 0.94f : 1.0f);
        if (ride && g == Genre::House) o.put("..7...7...7...7.", at, kRide, 0.8f);
        const bool everyBar = g == Genre::House || g == Genre::Dembow;
        if (!noOpen && (everyBar ? s.level >= 2 : b % 2 == 1)) o.put(open, at, kOpen, chorus ? 1.0f : 0.9f);
        // Micro-variacion cada cuatro compases: una semicorchea de mas o de menos.
        if (b % 4 == 2 && c.r.density >= 0 && !own.empty()) {
            const int st = 1 + 2 * rng.below(c.steps / 2);
            addNote(own, at + st * c.step, c.step, kHat, 52 + rng.below(14));
        }
    }
    // El abierto corta al cerrado que caiga en el mismo sitio.
    std::erase_if(own, [&](const Note& n) {
        return n.pitch == kHat && std::any_of(own.begin(), own.end(), [&](const Note& m) { return m.pitch == kOpen && m.start == n.start; });
    });
    if ((g == Genre::Trap || g == Genre::Drill) && c.r.density > -2) {
        std::vector<Note> rolled = own;
        trapRolls(c, rng, rolled, 0, s.bars);
        std::erase_if(rolled, [&](const Note& n) { return !plays(c, Part::Hats, si, n.start / c.bar); });
        own = std::move(rolled);
    }
    if (g == Genre::RnB && c.r.density >= 0) {
        for (int b = 3; b < s.bars; b += 4)
            if (plays(c, Part::Hats, si, b)) {
                const int a0 = b * c.bar + 11 * c.step;
                std::erase_if(own, [&](const Note& n) { return n.start >= a0 && n.start < a0 + c.step * 2 && n.pitch == kHat; });
                roll(own, a0, c.step * 2, rng.below(2) ? 6 : 4, kHat, 48, 80);
            }
    }
    v.insert(v.end(), own.begin(), own.end());
}

// ---- Percusion ----
struct PercLine {
    int pitch;
    const char* bars;   // dos compases
    int fromLevel;      // desde que intensidad suena
};
using PercSet = std::vector<PercLine>;
const std::vector<PercSet>& percSets(Genre g) {
    static const std::vector<PercSet> trap = {
        {{kWoodHi, "................|...........5..5.", 2}, {kTamb, "....4.......4...|....4.......4...", 3}},
        {{kRim, "......4.........|...4.......4....", 2}, {kShaker, "..3...3...3...3.|..3...3...3...3.", 3}},
        {{kBongoHi, "...........4....|......4......3..", 2}, {kBongoLo, ".............4..|.............4..", 2}, {kTamb, "............4...|............4...", 3}},
        {{kClaves, "..........5.....|................", 2}, {kSnap, "........5.......|........5.......", 3}}};
    static const std::vector<PercSet> drill = {
        {{kRim, "...4......4.....|...4......4.....", 2}, {kWoodLo, "................|......4.........", 3}},
        {{kWoodHi, "......4......4..|...4............", 2}, {kShaker, "..3...3...3...3.|..3...3...3...3.", 3}},
        {{kCongaMute, "...4..4....4....|......4...4...4.", 2}, {kTamb, "........4.......|............4...", 3}}};
    static const std::vector<PercSet> reggaeton = {
        {{kGuira, "6.446.446.446.44|6.446.446.446.44", 2}, {kCongaHi, "......5.......5.|......5....5..5.", 2}, {kCongaLo, ".......5.......5|.......5........", 3}},
        {{kShaker, "5355535553555355|5355535553555355", 2}, {kTimHi, "................|..........5.5.5.", 3}, {kBongoHi, "..4..4....4..4..|..4..4....4..4..", 3}},
        {{kMaracas, "5.445.445.445.44|5.445.445.445.44", 2}, {kCow, "4...4...4...4...|4...4...4...4...", 3}, {kCongaHi, "..........5...5.|..........5.5.5.", 2}}};
    static const std::vector<PercSet> perreo = {
        {{kRim, "......4.......4.|......4....4..4.", 2}, {kShaker, "..4...4...4...4.|..4...4...4...4.", 3}},
        {{kWoodLo, "..........4.....|..........4..4..", 2}, {kGuira, "5.335.335.335.33|5.335.335.335.33", 3}},
        {{kCongaMute, "..4..4....4..4..|..4..4....4..4..", 3}, {kSnap, "............4...|............4...", 2}}};
    static const std::vector<PercSet> dembow = {
        {{kTomLow, "..7..7....7..7..|..7..7....7..77.", 2}, {kGuira, "6.446.446.446.44|6.446.446.446.44", 2}, {kCow, "5..5..5.5..5..5.|5..5..5.5..5..5.", 3}},
        {{kCongaHi, "..6.6.....6.6...|..6.6.....6.6.6.", 2}, {kCongaLo, ".....6.6.....6.6|.....6.6.....6..", 2}, {kShaker, "5355535553555355|5355535553555355", 3}},
        {{kTimHi, "..6..6....6..6..|..6..6....6.6.6.", 2}, {kTimLo, ".......6.......6|.......6........", 2}, {kGuira, "6.446.446.446.44|6.446.446.446.44", 3}}};
    static const std::vector<PercSet> boombap = {
        {{kShaker, "..3...3...3...3.|..3...3...3...3.", 3}},
        {{kTamb, "....4.......4...|....4.......4...", 3}},
        {{kCongaHi, "..........4..4..|......3...4.....", 3}, {kCongaLo, "...........4....|...........4....", 3}}};
    static const std::vector<PercSet> rnb = {
        {{kShaker, "4.334.334.334.33|4.334.334.334.33", 3}, {kWoodHi, "..........4.....|.......3..4.....", 2}},
        {{kRim, "......4.........|......4....4....", 2}, {kTriMute, "4...3...4...3...|4...3...4...3...", 3}},
        {{kBongoHi, "...4......4.....|...4......4..4..", 2}, {kBongoLo, "......4.........|......4.........", 2}}};
    static const std::vector<PercSet> afro = {
        {{kShaker, "7355735573557355|7355735573557355", 1}, {kCongaHi, "....6.......6.6.|....6...6...6.6.", 2}, {kCongaLo, "..............56|......5........6", 2}, {kWoodHi, "..5...5.....5...|..5...5.....5...", 3}},
        {{kShaker, "7355735573557355|7355735573557355", 1}, {kBongoHi, "..5..5....5..5..|..5..5....5..55.", 2}, {kBongoLo, ".......5.......5|.......5........", 2}, {kCow, "4...4.4...4.4...|4...4.4...4.4...", 3}},
        {{kCabasa, "6.456.456.456.45|6.456.456.456.45", 1}, {kCongaMute, "6..5....6..5....|6..5....6..5..5.", 2}, {kCongaHi, "......6.......6.|......6....6..6.", 2}, {kClaves, "6..6..6...6.6...|6..6..6...6.6...", 3}}};
    static const std::vector<PercSet> house = {
        {{kShaker, "5355535553555355|5355535553555355", 2}, {kTamb, "....5.......5...|....5.......5...", 3}},
        {{kCongaHi, "..5..5....5..5..|..5..5....5..5.5", 2}, {kCongaLo, ".......5........|.......5......5.", 2}, {kShaker, "..4...4...4...4.|..4...4...4...4.", 3}},
        {{kCow, "..4..4....4..4..|..4..4....4..4..", 3}, {kMaracas, "4.334.334.334.33|4.334.334.334.33", 2}}};
    static const std::vector<PercSet> pop = {
        {{kTamb, "..5...5...5...5.|..5...5...5...5.", 3}, {kShaker, "4.334.334.334.33|4.334.334.334.33", 2}},
        {{kShaker, "5345534553455345|5345534553455345", 3}, {kSnap, "....5.......5...|....5.......5...", 1}},
        {{kCongaHi, "......4.......4.|......4...4...4.", 2}, {kTamb, "5.335.335.335.33|5.335.335.335.33", 3}}};
    static const std::vector<PercSet> lofi = {
        {{kShaker, "..2...2...2...2.|..2...2...2...2.", 3}}, {{kRim, "..........3.....|................", 2}}, {{kTriMute, "3.......3.......|3.......3.......", 3}}};
    static const std::vector<PercSet> ballad = {{{kShaker, "4.334.334.334.33|4.334.334.334.33", 3}}, {{kTamb, "....4.......4...|....4.......4...", 3}}};
    static const std::vector<PercSet> corrido = {{{kShaker, "5.3.4.3.4.3.|5.3.4.3.4.3.", 2}, {kCow, "5...........|5...........", 3}},
                                                 {{kTamb, "....5...5...|....5...5...", 2}}};
    switch (g) {
        case Genre::Trap: return trap;
        case Genre::Drill: return drill;
        case Genre::Reggaeton: return reggaeton;
        case Genre::Perreo: return perreo;
        case Genre::Dembow: return dembow;
        case Genre::BoomBap: return boombap;
        case Genre::RnB: return rnb;
        case Genre::Afrobeat: return afro;
        case Genre::House: return house;
        case Genre::Pop: return pop;
        case Genre::LoFi: return lofi;
        case Genre::Ballad: return ballad;
        default: return corrido;
    }
}

// Lineas de lo que se pide expresamente ("con congas y guira").
const char* askedLine(Sound s, bool three) {
    switch (s) {
        case Sound::Congas: return three ? "....6...5.5.|....6...5.5." : "..5.5..6....5.6.|..5.5..6..5.5.6.";
        case Sound::Bongos: return three ? "5.4.5.4.5.4.|5.4.5.4.5.4." : "6.4.5.456.4.5.4.|6.4.5.456.4.5.44";
        case Sound::Timbales: return three ? "........6.6.|......6.6.6." : "......6.....6...|......6...6.6.6.";
        case Sound::Guira: return three ? "6.446.446.44|6.446.446.44" : "6.446.446.446.44|6.446.446.446.44";
        case Sound::Shaker: return three ? "535553555355|535553555355" : "6355635563556355|6355635563556355";
        case Sound::Tambourine: return three ? "....6...6...|....6...6..." : "....6.......6...|....6.......6.4.";
        case Sound::Cowbell: return three ? "6...5...5...|6...5...5..." : "6..5..5.6..5..5.|6..5..5.6..5..5.";
        case Sound::Toms: return three ? "............|......6.6.6." : "................|........6.6.6.6.";
        default: return nullptr;
    }
}
int askedPitch(Sound s) {
    switch (s) {
        case Sound::Congas: return kCongaHi;
        case Sound::Bongos: return kBongoHi;
        case Sound::Timbales: return kTimHi;
        case Sound::Guira: return kGuira;
        case Sound::Shaker: return kShaker;
        case Sound::Tambourine: return kTamb;
        case Sound::Cowbell: return kCow;
        default: return kTomMid;
    }
}
Sound soundOfPitch(int p) {
    if (p == kCongaHi || p == kCongaLo || p == kCongaMute) return Sound::Congas;
    if (p == kBongoHi || p == kBongoLo) return Sound::Bongos;
    if (p == kTimHi || p == kTimLo) return Sound::Timbales;
    if (p == kGuira || p == kGuiraLong) return Sound::Guira;
    if (p == kShaker || p == kMaracas || p == kCabasa) return Sound::Shaker;
    if (p == kTamb) return Sound::Tambourine;
    if (p == kCow) return Sound::Cowbell;
    if (p == kTomLow || p == kTomMid || p == kTomHi || p == kFloor) return Sound::Toms;
    if (p == kRim) return Sound::Rim;
    if (p == kSnap) return Sound::Snaps;
    return Sound::Count;
}

void percBars(Ctx& c, Rng& rng, std::vector<Note>& v, const SectionPlan& s, size_t si, const PercSet& set) {
    const Hits h{v, c.step};
    const int level = std::min(3, s.level + (s.kind == SectionKind::Chorus && s.nth > 0 ? 1 : 0) + (c.r.density > 0 ? 1 : 0) - (c.r.density < 0 ? 1 : 0));
    for (int b = 0; b < s.bars; ++b) {
        if (!plays(c, Part::Perc, si, b)) continue;
        const int k = b % 2, at = b * c.bar - k * c.bar;
        for (const PercLine& l : set) {
            if (level < l.fromLevel) continue;
            const Sound sd = soundOfPitch(l.pitch);
            if (sd != Sound::Count && banned(c.r, sd)) continue;
            h.put(l.bars, at, l.pitch, 1.0f, k * c.steps, (k + 1) * c.steps);
        }
        for (int q = int(Sound::Congas); q <= int(Sound::Toms); ++q) {
            const Sound sd = Sound(q);
            const char* line = asked(c.r, sd) ? askedLine(sd, c.steps == 12) : nullptr;
            if (!line) continue;
            const int pitch = askedPitch(sd);
            if (std::any_of(set.begin(), set.end(), [&](const PercLine& l) { return soundOfPitch(l.pitch) == sd && level >= l.fromLevel; })) continue;
            h.put(line, at, pitch, 1.05f, k * c.steps, (k + 1) * c.steps);
            if (sd == Sound::Congas) h.put(c.steps == 12 ? "..........4.|..........4." : "......4........5|......4.........", at, kCongaLo, 1.0f, k * c.steps, (k + 1) * c.steps);
        }
        // El corrido no lleva caja ni charles: si se piden palmas o aro, van aqui.
        if (c.g.genre == Genre::Corrido) {
            const struct {
                Sound s;
                int pitch;
                const char* line;
            } extra[] = {{Sound::Claps, kClap, "....6...6..."}, {Sound::Snaps, kSnap, "....6...6..."}, {Sound::Rim, kRim, "....5...6..."}, {Sound::OpenHats, kOpen, "..5...5...5."}};
            for (const auto& x : extra)
                if (asked(c.r, x.s)) h.put(x.line, at + k * c.bar, x.pitch, 1.0f);
        }
        if (b % 8 == 5 && rng.below(3) == 0 && !set.empty() && level >= 2)
            addNote(v, b * c.bar + (c.steps - 2) * c.step, c.step, set[0].pitch, 58 + rng.below(20));
    }
}

// ---- Rellenos ----
void fillFor(Ctx& c, Rng& rng, const SectionPlan& s, size_t si) {
    if (!s.fill) return;
    BeatPlan& p = c.plan;
    const int end = s.bars * c.bar - s.cut, beat = kTicksPerBeat;
    std::vector<Note>& sn = partOf(p, Part::Snare).notes[si];
    std::vector<Note>& pc = partOf(p, Part::Perc).notes[si];
    const Genre g = c.g.genre;
    auto clear = [&](std::vector<Note>& v, int from) { std::erase_if(v, [&](const Note& n) { return n.start >= from; }); };
    switch (g) {
        case Genre::Trap:
        case Genre::Drill: {
            const int k = rng.below(3);
            if (k == 0) roll(sn, end - beat, beat, 6, kSnare2, 58, 112);
            else if (k == 1) {
                roll(sn, end - beat, beat / 2, 2, kSnare2, 70, 84);
                roll(sn, end - beat / 2, beat / 2, 4, kSnare2, 84, 114);
            } else roll(sn, end - beat / 2, beat / 2, 3, kSnare, 88, 112);
            break;
        }
        case Genre::Reggaeton:
        case Genre::Dembow:
        case Genre::Perreo: {
            // Repique de timbal: la firma del genero.
            clear(sn, end - beat);
            const char* const fills[] = {"66.77.88", "7.77.788", "6.67.789", "..667788"};
            const char* f = fills[rng.below(4)];
            for (int k = 0; k < 8; ++k)
                if (f[k] != '.') addNote(g == Genre::Perreo ? sn : pc, end - beat * 2 + k * c.step, c.step, g == Genre::Perreo ? kSnare2 : (k % 3 == 2 ? kTimLo : kTimHi), velOf(f[k]));
            break;
        }
        case Genre::Afrobeat: {
            const int seq[] = {kCongaHi, kCongaHi, kCongaLo, kCongaHi, kCongaLo, kCongaLo};
            for (int k = 0; k < 6; ++k) addNote(pc, end - beat * 3 / 2 + k * c.step, c.step, seq[k], 74 + k * 7);
            break;
        }
        case Genre::House: roll(sn, end - beat * 2, beat * 2, 8, kSnare, 48, 108); break;
        case Genre::Pop:
        case Genre::Ballad: {
            clear(sn, end - beat);
            const int seq[] = {kSnare, kTomHi, kTomMid, kTomLow};
            for (int k = 0; k < 4; ++k) addNote(k == 0 ? sn : pc, end - beat + k * c.step, c.step, seq[k], 84 + k * 8);
            if (rng.below(2)) addNote(sn, end - beat - c.step * 2, c.step, kSnare, 80);
            break;
        }
        case Genre::BoomBap:
        case Genre::LoFi: {
            const int k0 = rng.below(2);
            addNote(sn, end - beat / 2, c.step, kSnare, 88);
            addNote(sn, end - beat / 4, c.step, k0 ? kSnare : kSnare2, 104);
            break;
        }
        case Genre::RnB: roll(sn, end - beat / 2, beat / 2, 3, kSnare2, 60, 92); break;
        default: break;
    }
}

void crashes(Ctx& c) {
    // Un plato al entrar en los estribillos y donde vuelve la bateria.
    const Genre g = c.g.genre;
    if (g == Genre::Corrido || g == Genre::LoFi || !hasPart(c.plan, Part::Perc)) return;
    PartPlan& pc = partOf(c.plan, Part::Perc);
    for (size_t i = 0; i < c.plan.sections.size(); ++i) {
        const SectionPlan& s = c.plan.sections[i];
        if (s.kind != SectionKind::Chorus && !(s.kind == SectionKind::Verse && s.level >= 3)) continue;
        if (!plays(c, Part::Perc, i, 0) && !plays(c, Part::Snare, i, 0)) continue;
        const int vel = g == Genre::RnB || g == Genre::BoomBap ? 66 : 88;
        addNote(pc.notes[i], 0, c.bar, kCrash, vel);
        if (s.bars >= 16 && g != Genre::RnB) addNote(pc.notes[i], 8 * c.bar, c.bar, kCrash2, vel - 18);
    }
}

}  // namespace

const std::vector<GrooveDef>& groovesOf(Genre g) {
    static const std::vector<GrooveDef> trap = {
        {"9.....7...8.....|9..7......8...6.", {"x-----x---x-----|x--x------x---b-", "x---------x-----|x--x------x--g--", "x-----x---x---g-|r--x------x---f-"}},
        {"9......7..8.....|9.........8..7..", {"x------x--x-----|x---------x--g--", "x------x--x--h-r|x---------x--x--", "x---------x-----|x---------x--b--"}},
        {"9..7..8....7....|9.....7...8.....", {"x--x--x----x----|x-----x---x---g-", "x--x-------x----|x-----x---x-h-r-", "x-----x----x----|x-----x---x---b-"}},
        {"9.........8.....|9...7......8..7.", {"x---------x-----|x---x------x--f-", "x---------x--g--|x---x------x--b-", "x---------x-----|x----------x--g-"}},
        {"9.....8.....7...|9....7....8.....", {"x-----x-----x---|x----x----x--g-r", "x-----x-----f---|x----x----x-----", "x-----x---------|x---------x--b--"}},
        {"9.7.......8.....|9......7...8..6.", {"x-x-------x-----|x------x---x--b-", "x---------x---g-|x------x---x----", "x-x-------x--h--|x------x---x--f-"}},
        {"9.............7.|9.....7...8.....", {"x-------------x-|x-----x---x--g--", "x-------------f-|x-----x---x-----", "x---------------|x-----x---x---b-"}},
        {"9..8......8..7..|9..8......8.....", {"x--x------x--x--|x--x------x--h-r", "x--x------x-----|x--x------x---g-", "x--x------x--f--|x--x------x--b--"}}};
    static const std::vector<GrooveDef> drill = {
        {"9.....7....8....|9..8......7.....", {"x-----x----x----|x--x------x--g--", "x-----x----x--h-|x--x------x---r-", "x----------x----|x--x------x-g-h-"}},
        {"9..7.......8....|..9...7...8.....", {"x--x-------x----|--x---x---x--g-r", "x--x-------x--g-|--x---x---x-----", "x----------x----|--x---x---x--b--"}},
        {"9......7..8.....|9.....8........7", {"x------x--x--g--|x-----x-----h--x", "x------x--x-----|x-----x---g---r-", "x---------x--h--|x-----x------b--"}},
        {"9..8..7.........|9..7...8......7.", {"x--x--x-------g-|x--x---x------b-", "x--x--x---h---r-|x--x---x------f-", "x-----x---------|x------x---g--x-"}},
        {"9.....7...7.....|9..7..8.........", {"x-----x---x--g-h|x--x--x---------", "x-----x---x-----|x--x--x----g----", "x-----x---x-h---|x-----x----b----"}}};
    static const std::vector<GrooveDef> reggaeton = {
        {"9...8...9...8...|9...8...9...8...", {"x--x--x-x--x--x-|x--x--x-x--x--b-", "x-----x-x-----x-|x-----x-x--x--f-", "x--f--o-x--f--x-|x--f--o-x--x--b-"}},
        {"9...8...9...8...|9...8...9...8..6", {"x--x--..x--x--..|x--x--..x--x--o.", "x.....x.x.....f.|x.....x.x..f..o.", "x--x--x-........|x--x--x-x--x--b-"}},
        {"9...7...9...7...|9...7...9...7...", {"x-------x--x--x-|x-------x--x--b-", "x-----f-x-------|x-----f-x--x--f-", "x--x--f-o--f--x-|x--x--f-x--x--b-"}}};
    static const std::vector<GrooveDef> perreo = {
        {"9...8...9...8...|9...8...9...8...", {"x--x----x--x----|x--x----x--x--f-", "x------.x--x----|x------.x--x--b-", "x-----x-..x-----|x-----x-..x---b-"}},
        {"9...7...9...7...|9...7...9...7..5", {"x-------..x---x-|x-------..x-----", "x-----x-........|x-----x-..x---o-", "x---------------|x-----x-x--x----"}},
        {"9...8...9..7....|9...8...9..7..7.", {"x-------x--x----|x-------x--x--f-", "x---x---x--x----|x---x---x--x----", "x-------x-----b-|x-------x--x----"}}};
    static const std::vector<GrooveDef> dembow = {
        {"9...9...9...9...|9...9...9...9...", {"x..x..x.x..x..x.|x..x..x.x..x..x.", "x...x...x..x..x.|x...x...x..x..f.", "x..x..x.o..o..x.|x..x..x.o..x..x."}},
        {"9..79...9..79...|9..79...9..79.7.", {"x..xx...x..xx...|x..xx...x..xx.x.", "x..x....x..x....|x..x....x..x..f.", "x..xx...f..xx...|x..xx...o..xx.x."}},
        {"9...9..79...9...|9...9..79.7.9...", {"x...x..xx...x...|x...x..xx.x.x...", "x......xx.......|x......xx.x.....", "x...x..xf...f...|x...x..xo.f.x..."}}};
    static const std::vector<GrooveDef> boombap = {
        {"9......6..9.....|9..5......9..6..", {"x------x--x---f-|x--x------x--b--", "x---------x-----|x---------x--f-b", "x-----..o-x---t-|x-----..x-----b-"}},
        {"9.7.......9.....|9.....7..79.....", {"x-x-------x-----|x-----x---x---b-", "x---------x--f--|x-----x---x--t-b", "x-x---....o-x---|x-----x---f---b-"}},
        {"9.....7.9.......|9......59..7....", {"x-----x-x-------|x-------x--x--b-", "x-----x-x---f---|x-------f--x----", "x---f---x-----t-|x-------x--f--b-"}},
        {"9......79.......|9.7....79....6..", {"x------xx-------|x-------x----b--", "x---..--x---f-t-|x-x-----x----x--", "x-------o---f---|x-------x-t-f-b-"}}};
    static const std::vector<GrooveDef> rnb = {
        {"9......7..8.....|9......7..8..6..", {"x------x--x-----|x------x--x--f--", "x---------x---b-|x---------x-----", "x------o--x-----|x------x--f--b--"}},
        {"9..7......8.....|9..7...7..8.....", {"x--x------x-----|x--x------x---b-", "x---------x-----|x---------f-----", "x--x------o-----|x--x------x--f--"}},
        {"9.........8.....|9.........8...7.", {"x---------x---f-|x---------x---b-", "x---------------|x---------x-----", "x---------f-----|x---------o---x-"}}};
    static const std::vector<GrooveDef> afro = {
        {"9.......8.....7.|9.......8.7.....", {"x-....x-..x-x---|x-....x-..o-x-b-", "..x...x-..x-x---|..x...x-..x-f---", "x---..x-....x-x-|x---..x-..f-x---"}},
        {"9......7..8.....|9......7..8..7..", {"x---...x..x-....|x---...x..x-.f..", "x-..x-.x..x---x-|x-..x-.x..o-f---", "x------x..x-....|x------x..f-.x-."}},
        {"9....7..8....7..|9....7..8.......", {"x-...x--..x--x--|x-...x--..o-x---", "x----x--x----x--|x----x--x---f---", "x-...x-.x-...f-.|x-...x-.x-..x-b-"}}};
    static const std::vector<GrooveDef> house = {
        {"9...9...9...9...|9...9...9...9...", {"..x...x...x...x.|..x...x...x..xf.", "..x-..x-..x-..x-|..x-..x-..x-..o-", "x..x..x...x..x..|x..x..x...x..x.b"}},
        {"9...9...9...9...|9...9...9...9..5", {".xx..xx..xx..xx.|.xx..xx..xx..xo.", "..xx..xx..xx..xx|..xx..xx..xx..of", "x..x..x..x..x.x.|x..x..x..x..f.x."}}};
    static const std::vector<GrooveDef> pop = {
        {"9.......8.7.....|9.......8.7...6.", {"x-x-x-x-x-x-x-x-|x-x-x-x-x-x-x-b-", "x-------x-x-----|x-------x-x---b-", "x-----x-x-x-----|x-----x-x-f-----"}},
        {"9.....7.8.......|9.....7.8....7..", {"x-----x-x-------|x-----x-x---b---", "x-x-x-x-x-x-x-x-|x-x-x-x-x-x-f-b-", "x-----x-x-----f-|x-----x-x----x--"}},
        {"9...8...9...8...|9...8...9...8...", {"x-x-x-x-x-x-x-x-|x-x-x-x-x-x-x-b-", "x---x---x---x---|x---x---x---f---", "x--x--x-x--x--x-|x--x--x-x--x--b-"}}};
    static const std::vector<GrooveDef> lofi = {
        {"9......7..8.....|9.........8.....", {"x---------x---f-|x---------x-----", "x------x--x-----|x---------x--b--", "x---------f-----|x---------x---b-"}},
        {"9.........8..5..|9..5......8.....", {"x---------x-----|x---------x--t--", "x---------x--f--|x---------x---b-", "x-----f---x-----|x---------f-----"}}};
    static const std::vector<GrooveDef> ballad = {
        {"9.......8.......|9.......8.7.....", {"x---------------|x-------f---b---", "x-------x-------|x-------x-----b-", "x-------f-------|x-------x---b---"}},
        {"9.....6.8.......|9.....6.8.....5.", {"x-----x-x-------|x-----x-x-----b-", "x-------x-------|x-------f-------", "x---------------|x-----------b---"}}};
    static const std::vector<GrooveDef> corrido = {
        {"............|............", {"x-------x---|f-------f---", "x-------x-f-|x-------b---", "x-----x-x---|f-----f-b---"}},
        {"............|............", {"x---x---x---|f---f---b---", "x-------f---|x-------f-b-", "x---....x---|f---....f---"}}};
    switch (g) {
        case Genre::Trap: return trap;
        case Genre::Drill: return drill;
        case Genre::Reggaeton: return reggaeton;
        case Genre::Perreo: return perreo;
        case Genre::Dembow: return dembow;
        case Genre::BoomBap: return boombap;
        case Genre::RnB: return rnb;
        case Genre::Afrobeat: return afro;
        case Genre::House: return house;
        case Genre::Pop: return pop;
        case Genre::LoFi: return lofi;
        case Genre::Ballad: return ballad;
        default: return corrido;
    }
}

Sound pieceSound(int pitch) { return pitch == kClap ? Sound::Claps : pitch == kOpen ? Sound::OpenHats : soundOfPitch(pitch); }

const GrooveDef& pickGroove(const Ctx& c) {
    const auto& v = groovesOf(c.g.genre);
    Rng rng(mixSeed(c.r.seeds.idea, 0x6400));
    return v[size_t(rng.below(int(v.size())))];
}

// «Solo guitarra y palmas»: de la batería, las piezas que se han pedido y ninguna más.
bool somePieces(const BeatRequest& r) {
    return r.only && r.noDrums && std::any_of(r.want.begin(), r.want.end(), [](Sound s) { return s >= Sound::Congas && s <= Sound::OpenHats; });
}

void composeDrums(Ctx& c) {
    BeatPlan& p = c.plan;
    const bool some = somePieces(c.r);
    if (c.r.noDrums && !some) return;
    const bool corrido = c.g.genre == Genre::Corrido;
    const GrooveDef& gr = pickGroove(c);
    const uint32_t seed = c.r.seeds.drums;
    const auto& sets = percSets(c.g.genre);
    Rng choice(mixSeed(seed, 0x9E1));
    const PercSet& perc = sets[size_t(choice.below(int(sets.size())))];
    for (size_t i = 0; i < p.sections.size(); ++i) {
        const SectionPlan& s = p.sections[i];
        // Las partes repetidas (los dos versos, los tres estribillos) comparten patron base.
        const uint32_t same = mixSeed(seed, uint32_t(s.kind) * 131u + 7u);
        if (!corrido) {
            std::vector<Note>& k = partOf(p, Part::Kick).notes[i];
            const Hits h{k, c.step};
            Rng deco(mixSeed(same, 0x11 + uint32_t(s.nth)));
            for (int b = 0; b < s.bars; ++b) {
                if (!plays(c, Part::Kick, i, b)) continue;
                const int half = b % 2;
                h.put(gr.kick, (b - half) * c.bar, kKick, 1.0f, half * c.steps, (half + 1) * c.steps);
                // Adorno al final de frase: un bombo suave de anticipo.
                if (b % 4 == 3 && c.r.density >= 0 && deco.below(3) == 0 && c.g.genre != Genre::House && c.g.genre != Genre::Ballad)
                    addNote(k, b * c.bar + (c.steps - 1) * c.step, c.step, kKick2, 62 + deco.below(12));
            }
            Rng a(mixSeed(same, 0x21)), b(mixSeed(same, 0x31));
            snareBars(c, a, partOf(p, Part::Snare).notes[i], s, i);
            hatBars(c, b, partOf(p, Part::Hats).notes[i], s, i);
        }
        Rng d(mixSeed(same, 0x41));
        if (hasPart(p, Part::Perc)) percBars(c, d, partOf(p, Part::Perc).notes[i], s, i, perc);
        Rng f(mixSeed(seed, 0x51 + uint32_t(i)));
        if (!corrido) fillFor(c, f, s, i);
    }
    crashes(c);
    // El corte antes de lo que viene: ahi no suena ningun golpe.
    for (PartPlan& x : p.parts) {
        if (x.part != Part::Kick && x.part != Part::Snare && x.part != Part::Hats && x.part != Part::Perc) continue;
        for (size_t i = 0; i < p.sections.size(); ++i) {
            const int end = p.sections[i].bars * c.bar - p.sections[i].cut;
            std::erase_if(x.notes[i], [&](const Note& n) { return n.start >= end || (some && !asked(c.r, pieceSound(n.pitch))); });
        }
    }
}

// Los patrones son dibujos escritos a mano: uno con una casilla de mas descuadra todo lo que viene detras sin dar error.
std::string patternProblem() {
    for (int k = 0; k < int(Genre::Count); ++k) {
        const Genre g = Genre(k);
        const int bar = genreDef(g).num * 16 / genreDef(g).den;
        auto wrong = [&](const char* s, int bars, const char* allowed) {
            int n = 0;
            for (const char* q = s; *q; ++q) {
                if (*q == '|') continue;
                if (!std::strchr(allowed, *q)) return true;
                ++n;
            }
            return n != bars * bar;
        };
        const char* const hit = ".123456789";
        std::vector<std::pair<const char*, int>> all;
        const SnareSet sn = snareSet(g);
        const HatSet h = hatSet(g);
        for (const auto* v : {&sn.bars, &sn.ghosts})
            for (const char* s : *v) all.emplace_back(s, 2);
        for (const auto* v : {&h.verse, &h.chorus, &h.open})
            for (const char* s : *v) all.emplace_back(s, 1);
        for (const PercSet& set : percSets(g))
            for (const PercLine& l : set) all.emplace_back(l.bars, 2);
        for (const GrooveDef& d : groovesOf(g)) {
            all.emplace_back(d.kick, 2);
            for (const char* s : d.bass)
                if (wrong(s, 2, ".-xfotbghr")) return std::string(genreKey(g)) + ": bajo \"" + s + "\"";
        }
        for (const auto& [s, bars] : all)
            if (wrong(s, bars, hit)) return std::string(genreKey(g)) + ": \"" + s + "\"";
    }
    return {};
}

}  // namespace surge::beat
