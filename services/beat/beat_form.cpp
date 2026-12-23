// Forma de la cancion: que partes tiene y cuantos compases dura cada una para llegar a la duracion pedida.
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <numbers>

#include "services/beat/beat_internal.h"

namespace surge::beat {

namespace {

struct Slot {
    SectionKind kind;
    int bars;
};

// "I8 C16 V16": inicial de la parte y compases. I intro, V verso, P pre, C estribillo, B puente, F final.
std::vector<Slot> parseForm(const char* s) {
    std::vector<Slot> out;
    while (*s) {
        if (*s == ' ') {
            ++s;
            continue;
        }
        Slot x{SectionKind::Verse, 0};
        switch (*s++) {
            case 'I': x.kind = SectionKind::Intro; break;
            case 'V': x.kind = SectionKind::Verse; break;
            case 'P': x.kind = SectionKind::PreChorus; break;
            case 'C': x.kind = SectionKind::Chorus; break;
            case 'B': x.kind = SectionKind::Bridge; break;
            default: x.kind = SectionKind::Outro; break;
        }
        while (*s >= '0' && *s <= '9') x.bars = x.bars * 10 + (*s++ - '0');
        out.push_back(x);
    }
    return out;
}

// De corta a larga. Las de un mismo largo aproximado son alternativas (las elige la semilla de forma).
const std::vector<const char*>& formsOf(Genre g) {
    static const std::vector<const char*> trap = {
        "I4 C8 F4", "I4 C16 F4", "I4 C8 V16 C8 F4", "I8 C16 V16 C16 F8", "I8 C16 V24 C16 F8", "I8 C16 V16 C16 V16 C8 F8",
        "I8 V16 C16 V16 C16 F8", "I8 C16 V16 C16 B8 C16 F8", "I8 C16 V24 C16 V16 B8 C16 F8", "I8 V24 C16 V24 C16 B8 C16 F8",
        "I8 C16 V32 C16 V24 B16 C24 F8"};
    static const std::vector<const char*> latin = {
        "I4 C8 F2", "I4 V8 C8 F4", "I4 V8 P4 C8 V8 C8 F4", "I4 C8 V8 P4 C8 V8 C8 F4", "I4 V8 P4 C8 V8 P4 C8 B4 C8 F4",
        "I4 C8 V16 P4 C8 V8 P4 C8 F4", "I8 V16 P4 C8 V8 P4 C16 B8 C8 F4", "I8 V16 P8 C16 V16 P8 C16 B8 C16 F8"};
    static const std::vector<const char*> dembow = {
        "I4 C8 F4", "I4 C8 V8 C8 F4", "I4 C8 V16 C8 F4", "I4 C8 V16 C8 V8 C8 F4", "I4 C8 V16 C8 B4 V8 C16 F4",
        "I4 C16 V16 C8 V16 B4 C16 F4", "I8 C16 V16 C16 V16 B8 C16 F4"};
    static const std::vector<const char*> hiphop = {
        "I4 V8 F2", "I4 V8 C8 F4", "I4 V16 C8 F4", "I4 V16 C8 V8 C8 F4", "I4 V16 C8 V16 C8 F4", "I4 C8 V16 C8 V16 C8 F4",
        "I4 V16 C8 V16 C8 B8 C8 F8", "I8 V16 C8 V16 C8 V16 C16 F8"};
    static const std::vector<const char*> song = {
        "I4 C8 F2", "I4 V8 C8 F4", "I4 V8 P4 C8 F4", "I4 V8 C8 V8 C8 F4", "I4 V8 P4 C8 V8 C8 F4", "I4 V8 P4 C8 V8 P4 C8 B4 C8 F4",
        "I4 V16 P4 C8 V8 P4 C8 B8 C8 F4", "I4 V16 P8 C8 V8 P8 C8 B8 C16 F4", "I8 V16 P8 C16 V16 P8 C16 B8 C16 F8"};
    static const std::vector<const char*> corrido = {
        "I8 V8 F4", "I8 V16 C16 F8", "I8 V16 C16 B8 C16 F8", "I16 V16 C16 B16 V16 C16 F8", "I16 V32 C16 B16 V16 C16 F8",
        "I16 V32 C16 B16 V32 C16 F8", "I16 V32 C16 B16 V32 C16 B16 C16 F8"};
    static const std::vector<const char*> house = {
        "I8 C16 F8", "I8 P8 C16 F8", "I16 P8 C16 B8 C16 F8", "I16 V16 P8 C16 F8", "I16 V16 P8 C16 B8 P8 C16 F8",
        "I16 V16 P8 C16 V16 B8 P8 C16 F16", "I16 V16 P8 C32 V16 B16 P8 C32 F16"};
    switch (g) {
        case Genre::Trap:
        case Genre::Drill: return trap;
        case Genre::Reggaeton:
        case Genre::Perreo:
        case Genre::Afrobeat: return latin;
        case Genre::Dembow: return dembow;
        case Genre::BoomBap:
        case Genre::LoFi: return hiphop;
        case Genre::Corrido: return corrido;
        case Genre::House: return house;
        default: return song;
    }
}

// Largos que admite cada parte (compases). La intro y el final son los que cuadran los picos.
const std::vector<int>& lengthsOf(SectionKind k) {
    static const std::vector<int> edge = {2, 4, 6, 8, 12, 16}, verse = {8, 12, 16, 24, 32}, pre = {4, 8}, chorus = {8, 12, 16, 24, 32},
                                  bridge = {4, 8, 12, 16};
    switch (k) {
        case SectionKind::Intro:
        case SectionKind::Outro: return edge;
        case SectionKind::Verse: return verse;
        case SectionKind::PreChorus: return pre;
        case SectionKind::Chorus: return chorus;
        default: return bridge;
    }
}

// Lo que cuesta deformar una parte: el doble o la mitad se nota, y mas en el estribillo que en la intro.
double stretchCost(const Slot& s, int bars, bool wide) {
    const double r = std::fabs(std::log2(double(bars) / s.bars));
    double weight = 1.6, extra = 0;
    switch (s.kind) {
        case SectionKind::Intro:
        case SectionKind::Outro:
            weight = 1.0;
            if (bars > 8 && bars > s.bars) extra = 1.5;  // nadie quiere una intro de medio minuto que no pidio
            break;
        case SectionKind::Chorus: weight = 2.0; break;
        case SectionKind::Bridge: weight = 1.2; break;
        case SectionKind::Verse:
            // Fuera del trap, el drill y el corrido (que cuentan a doble tempo) un verso no pasa de 16.
            if (bars > 16 && bars > s.bars) extra = wide ? 0.3 : 1.2;
            break;
        default: break;
    }
    if (bars != s.bars && (bars == 6 || bars == 12 || bars == 24)) extra += 0.12;  // las frases van de cuatro en cuatro y de ocho en ocho
    return weight * r * r + extra;
}

// Ajusta los compases de cada parte para sumar 'target' (o lo mas cerca posible) repartiendo la deformacion entre
// todas: como el coste crece con el cuadrado, salen dos versos de 16 y no uno de 32 y otro de 8.
double fit(std::vector<Slot>& f, int target, bool wide) {
    struct Cell {
        double cost = 1e9;
        int bars = 0;
    };
    const int top = std::max(target * 2, 32) + 64;
    std::vector<std::vector<Cell>> t(f.size() + 1, std::vector<Cell>(size_t(top) + 1));
    t[0][0].cost = 0;
    for (size_t i = 0; i < f.size(); ++i) {
        std::vector<int> options = lengthsOf(f[i].kind);
        if (std::find(options.begin(), options.end(), f[i].bars) == options.end()) options.push_back(f[i].bars);
        for (int sum = 0; sum <= top; ++sum) {
            if (t[i][size_t(sum)].cost > 1e8) continue;
            for (int l : options) {
                if (sum + l > top) continue;
                Cell& to = t[i + 1][size_t(sum + l)];
                const double cost = t[i][size_t(sum)].cost + stretchCost(f[i], l, wide);
                if (cost < to.cost - 1e-9) to = {cost, l};
            }
        }
    }
    int best = -1;
    double low = 1e9;
    for (int sum = 1; sum <= top; ++sum) {
        const double cost = t[f.size()][size_t(sum)].cost + std::fabs(double(sum - target)) * 0.5;
        if (cost < low - 1e-9) {
            low = cost;
            best = sum;
        }
    }
    for (size_t i = f.size(); i-- > 0 && best >= 0;) {
        f[i].bars = t[i + 1][size_t(best)].bars;
        best -= f[i].bars;
    }
    return low;
}

int levelOf(SectionKind k) {
    switch (k) {
        case SectionKind::Intro: return 0;
        case SectionKind::Verse: return 2;
        case SectionKind::PreChorus: return 2;
        case SectionKind::Chorus: return 3;
        case SectionKind::Bridge: return 1;
        default: return 1;
    }
}

int usualBars(SectionKind k, Genre g) {
    const bool wide = g == Genre::Trap || g == Genre::Drill || g == Genre::House || g == Genre::Corrido;
    switch (k) {
        case SectionKind::Intro: return wide ? 8 : 4;
        case SectionKind::Verse: return 16;
        case SectionKind::PreChorus: return wide ? 8 : 4;
        case SectionKind::Chorus: return wide ? 16 : 8;
        case SectionKind::Bridge: return wide ? 8 : 4;
        default: return wide ? 8 : 4;
    }
}

bool wants(const std::vector<SectionKind>& v, SectionKind k) { return std::find(v.begin(), v.end(), k) != v.end(); }

// Quita y pone partes sueltas ("sin intro", "con puente", "que empiece con el estribillo").
void editForm(std::vector<Slot>& f, const BeatRequest& r) {
    std::erase_if(f, [&](const Slot& s) { return wants(r.dropSections, s.kind); });
    for (SectionKind k : r.addSections) {
        if (std::any_of(f.begin(), f.end(), [&](const Slot& s) { return s.kind == k; })) continue;
        const Slot x{k, usualBars(k, r.genre)};
        auto lastChorus = f.end();
        for (auto it = f.begin(); it != f.end(); ++it)
            if (it->kind == SectionKind::Chorus) lastChorus = it;
        switch (k) {
            case SectionKind::Intro: f.insert(f.begin(), x); break;
            case SectionKind::Outro: f.push_back(x); break;
            default: f.insert(lastChorus, x); break;  // el puente, el pre o el verso van antes del ultimo estribillo
        }
    }
    if (r.startWithChorus) {
        // Se toma al pie de la letra: sin intro delante, salvo que tambien la haya pedido.
        if (!wants(r.addSections, SectionKind::Intro)) std::erase_if(f, [](const Slot& s) { return s.kind == SectionKind::Intro; });
        const size_t at = !f.empty() && f[0].kind == SectionKind::Intro ? 1 : 0;
        if (at < f.size() && f[at].kind != SectionKind::Chorus)
            f.insert(f.begin() + long(at), Slot{SectionKind::Chorus, usualBars(SectionKind::Chorus, r.genre)});
    }
    if (f.empty()) f.push_back({SectionKind::Chorus, usualBars(SectionKind::Chorus, r.genre)});
}

// Para las largas: otra vuelta de verso y estribillo despues del ultimo.
bool addRound(std::vector<Slot>& f) {
    std::vector<Slot> round;
    for (SectionKind k : {SectionKind::Verse, SectionKind::PreChorus, SectionKind::Chorus})
        for (const Slot& s : f)
            if (s.kind == k) {
                round.push_back(s);
                break;
            }
    if (round.empty()) return false;
    size_t at = 0;
    for (size_t i = 0; i < f.size(); ++i)
        if (f[i].kind == round.back().kind) at = i + 1;
    f.insert(f.begin() + long(at), round.begin(), round.end());
    return true;
}

}  // namespace

std::vector<SectionPlan> planForm(const BeatRequest& r, const GenreDef& g, double bpm) {
    const double barSec = 60.0 / bpm * 4.0 * g.num / g.den;
    const double want = r.seconds > 0 ? r.seconds : double(g.seconds);
    const int target = r.bars > 0 ? std::clamp(r.bars, 2, 400) : std::max(4, int(want / barSec / 2.0 + 0.5) * 2);
    const bool wide = g.genre == Genre::Trap || g.genre == Genre::Drill || g.genre == Genre::Corrido;
    std::vector<Slot> form;
    if (!r.sections.empty()) {
        const bool given = r.sectionBars.size() == r.sections.size();   // los compases que pide una letra
        for (size_t i = 0; i < r.sections.size(); ++i) form.push_back({r.sections[i], given ? std::clamp(r.sectionBars[i], 1, 64) : usualBars(r.sections[i], g.genre)});
        // Con las partes puestas a mano y sin duracion pedida, cada una dura lo suyo.
        if (!given && (r.seconds > 0 || r.bars > 0)) fit(form, target, wide);
        if (given && r.heldForm) editForm(form, r);   // "con puente", "sin intro": sobre las que hay
    } else {
        // Las dos o tres formas que mas se acercan; entre ellas elige la semilla.
        struct Cand {
            std::vector<Slot> f;
            double cost;
        };
        std::vector<Cand> c;
        for (const char* s : formsOf(g.genre)) {
            std::vector<Slot> f = parseForm(s);
            editForm(f, r);
            // Alargar cada parte tiene un tope: a partir de ahi hacen falta mas partes.
            for (int extra = 0; extra < 8; ++extra) {
                Cand x{f, 0};
                x.cost = fit(x.f, target, wide) + 0.4 * extra;
                c.push_back(std::move(x));
                if (target <= 128 || !addRound(f)) break;
            }
        }
        std::stable_sort(c.begin(), c.end(), [](const Cand& a, const Cand& b) { return a.cost < b.cost; });
        size_t n = 1;
        while (n < c.size() && n < 3 && c[n].cost < c[0].cost + 1.2) ++n;
        Rng rng(mixSeed(r.seeds.form, 0xF02A));
        form = c[size_t(rng.below(int(n)))].f;
    }
    // En ocho compases no cabe una cancion con su intro y su final: sale lo mejor de ella, con todo dentro. El bucle es
    // eso mismo, dure lo que dure (ocho compases si no se dice).
    const bool asked = r.seconds > 0 || r.bars > 0;
    if (r.loop || (asked && target <= 8 && r.sections.empty() && r.addSections.empty())) form.assign(1, Slot{SectionKind::Chorus, asked ? target : 8});
    std::vector<SectionPlan> out;
    std::array<int, size_t(SectionKind::Count)> total{}, seen{};
    for (const Slot& s : form) ++total[size_t(s.kind)];
    int bar = 0;
    for (const Slot& s : form) {
        SectionPlan p;
        p.kind = s.kind;
        p.firstBar = bar;
        p.bars = s.bars;
        p.level = levelOf(s.kind);
        p.nth = seen[size_t(s.kind)]++;
        p.name = sectionName(s.kind);
        if (total[size_t(s.kind)] > 1) p.name += " " + std::to_string(p.nth + 1);
        if (r.loop) p.name = "Bucle";
        bar += s.bars;
        out.push_back(std::move(p));
    }
    return out;
}

// Al cambiar el tempo, las partes se volverían a repartir para durar lo mismo: otro orden y otros compases. Aquí se quedan las que había.
void keepForm(const BeatRequest& before, BeatRequest& after, bool anyGenre) {
    const bool genre = after.genre != before.genre;
    const bool asked = after.seconds != before.seconds || after.bars != before.bars || after.loop != before.loop || after.sections != before.sections || (genre && !anyGenre) ||
                       after.seeds.form != before.seeds.form || after.seeds.idea != before.seeds.idea;
    if (asked) {   // se pide otra forma: la de antes ya no manda
        if (after.heldForm && after.sections == before.sections) after.sections.clear();
        after.sectionBars.clear();
        after.heldForm = false;
        return;
    }
    if (after.heldForm || (!before.sectionBars.empty() && before.sectionBars.size() == before.sections.size())) return;
    const BeatPlan was = compose(before);
    if (!genre && compose(after).bpm == was.bpm) return;
    if (after.loop) {
        after.bars = was.bars();
        after.seconds = 0;
        return;
    }
    after.sections.clear();
    for (const SectionPlan& s : was.sections) after.sections.push_back(s.kind), after.sectionBars.push_back(s.bars);
    after.heldForm = true;
}

BeatRequest atTempo(const BeatRequest& r, double bpm) {
    BeatRequest n = r;
    n.bpm = bpm;
    keepForm(r, n);
    return n;
}

// Una entrada corta, lo que dura la voz y un final. Lo de dentro se reparte como en las canciones de ese género.
int formForVoice(BeatRequest& r, int bars, int entry) {
    const GenreDef& g = genreDef(r.genre);
    const double barSec = 60.0 / (r.bpm > 0 ? r.bpm : double(g.bpmMid)) * 4.0 * g.num / g.den;
    const int body = std::max(4, (bars + 3) / 4 * 4), edge = 4 * barSec <= 11.5 ? 4 : 2;
    const bool wide = g.genre == Genre::Trap || g.genre == Genre::Drill || g.genre == Genre::Corrido;
    std::vector<Slot> best;
    double low = 1e9;
    for (const char* s : formsOf(g.genre)) {
        std::vector<Slot> f = parseForm(s);
        editForm(f, r);
        std::erase_if(f, [](const Slot& x) { return x.kind == SectionKind::Intro || x.kind == SectionKind::Outro; });
        for (int extra = 0; extra < 8 && !f.empty(); ++extra) {
            std::vector<Slot> x = f;
            const double cost = fit(x, body, wide) + 0.4 * extra;
            int sum = 0;
            for (const Slot& y : x) sum += y.bars;
            if (sum == body && cost < low) low = cost, best = std::move(x);
            if (body <= 128 || !addRound(f)) break;
        }
    }
    if (best.empty()) best = {{SectionKind::Chorus, body}};
    const int intro = entry > 0 ? entry : wants(r.dropSections, SectionKind::Intro) || r.startWithChorus ? 0 : edge;
    if (intro) best.insert(best.begin(), {SectionKind::Intro, intro});
    if (!wants(r.dropSections, SectionKind::Outro)) best.push_back({SectionKind::Outro, 4});
    r.sections.clear();
    r.sectionBars.clear();
    for (const Slot& x : best) r.sections.push_back(x.kind), r.sectionBars.push_back(x.bars);
    r.heldForm = true;
    r.addSections.clear();
    r.dropSections.clear();
    r.startWithChorus = false;
    r.seconds = 0;
    r.bars = 0;
    return intro;
}

VoicePace voicePace(const analysis::TempoResult& whole, const analysis::TempoResult& firstHalf, const analysis::TempoResult& secondHalf) {
    const auto same = [](const analysis::TempoResult& a, const analysis::TempoResult& b, double within) {
        if (!a.ok || !b.ok || a.bpmRaw <= 0 || b.bpmRaw <= 0) return false;
        const double octaves = std::log2(a.bpmRaw / b.bpmRaw);
        return std::fabs(octaves - std::round(octaves)) < std::log2(1 + within);
    };
    VoicePace p;
    p.sure = same(whole, firstHalf, 0.006) && same(whole, secondHalf, 0.006);
    if (p.sure) {
        p.bpm = whole.bpm;
        p.beatAt = whole.firstDownbeat;
        return p;
    }
    std::vector<const analysis::TempoResult*> heard{&whole, &firstHalf, &secondHalf}, apart;
    std::stable_sort(heard.begin(), heard.end(), [](const auto* a, const auto* b) { return a->confidence > b->confidence; });
    for (const auto* t : heard)
        if (t->ok && t->confidence >= 0.1f && std::none_of(apart.begin(), apart.end(), [&](const auto* o) { return same(*t, *o, 0.03); })) apart.push_back(t), p.maybe.push_back(std::round(t->bpm));
    return p;
}

// ---- Dónde se apoya una voz ----
// Las sílabas que se notan: cuando sube la voz, en la zona de las vocales.
std::vector<VoiceHit> voiceHits(const float* x, int64_t n, int sr) {
    // Paso alto a 250 Hz y paso bajo a 3500: ni golpes de boca ni eses.
    struct Filter {
        double b0, b1, b2, a1, a2, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        Filter(double hz, int rate, bool high) {
            const double w = 2 * std::numbers::pi * hz / rate, c = std::cos(w), alpha = std::sin(w) * 0.70710678, a0 = 1 + alpha;
            b1 = (high ? -(1 + c) : 1 - c) / a0, b0 = b2 = (high ? 1 + c : 1 - c) / 2 / a0, a1 = -2 * c / a0, a2 = (1 - alpha) / a0;
        }
        double operator()(double v) {
            double y = b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2;
            if (std::fabs(y) < 1e-25) y = 0;   // en el silencio, los números tan pequeños van muy lentos
            x2 = x1, x1 = v, y2 = y1, y1 = y;
            return y;
        }
    };
    constexpr int kPerSecond = 200, kSide = 6, kNear = 12;   // medidas de 5 ms: sube de 30 ms antes a 30 después, y no hay dos sílabas a menos de 60
    const int64_t hop = std::max(1, sr / kPerSecond), count = n / hop;
    std::vector<VoiceHit> out;
    if (!x || sr <= 0 || count < kPerSecond) return out;
    Filter high(250, sr, true), low(std::min(3500.0, sr * 0.45), sr, false);
    std::vector<double> power(size_t(count), 0.0), level(size_t(count), 0.0);
    for (int64_t k = 0; k < count; ++k) {
        for (int64_t i = 0; i < hop; ++i) {
            const double v = low(high(double(x[k * hop + i])));
            power[size_t(k)] += v * v;
        }
        power[size_t(k)] /= double(hop);
    }
    double peak = -200;
    for (int64_t k = 0; k < count; ++k) {
        static constexpr double shape[] = {1.0, 0.75, 0.25};
        double sum = 0, all = 0;
        for (int d = -2; d <= 2; ++d)
            if (k + d >= 0 && k + d < count) sum += shape[std::abs(d)] * power[size_t(k + d)], all += shape[std::abs(d)];
        level[size_t(k)] = 10 * std::log10(sum / all + 1e-12);
        peak = std::max(peak, level[size_t(k)]);
    }
    std::vector<double> heard;
    for (double v : level)
        if (v > peak - 45) heard.push_back(v);
    if (peak < -80 || heard.empty()) return out;
    std::nth_element(heard.begin(), heard.begin() + long(heard.size() * 95 / 100), heard.end());
    const double top = heard[heard.size() * 95 / 100];
    for (double& v : level) v = std::max(v, top - 35);
    const auto rise = [&](int64_t k) { return k < kSide || k + kSide >= count ? 0.0 : std::max(0.0, level[size_t(k + kSide)] - level[size_t(k - kSide)]); };
    std::vector<int64_t> at;
    for (int64_t k = kSide; k + kSide < count; ++k) {
        const double v = rise(k);
        if (v < 3) continue;
        bool best = true;
        for (int64_t j = std::max<int64_t>(0, k - kNear); j <= std::min(count - 1, k + kNear) && best; ++j) best = rise(j) < v || (rise(j) == v && j >= k);
        if (best) at.push_back(k), k += kNear;
    }
    double quiet = -1;   // hasta cuándo sonó la de antes
    for (size_t i = 0; i < at.size(); ++i) {
        const int64_t end = i + 1 < at.size() ? at[i + 1] : count;
        double loud = -200;
        for (int64_t k = at[i] + 4; k < std::min(count, at[i] + 16); ++k) loud = std::max(loud, level[size_t(k)]);
        int64_t k = at[i] + 4;
        while (k < end && level[size_t(k)] > std::max(top - 22, loud - 14)) ++k;
        VoiceHit h;
        h.at = double(at[i]) * double(hop) / sr;
        h.length = double(k - at[i]) * double(hop) / sr;
        h.weight = std::pow(std::min(h.length, 1.5), 1.5) * std::pow(10.0, (loud - top) / 40);   // lo que se sostiene pesa más que lo que solo golpea
        h.phrase = quiet < 0 || h.at - quiet > 0.35;
        quiet = h.at + h.length;
        out.push_back(h);
    }
    return out;
}

VoiceBeat voiceBeat(const std::vector<VoiceHit>& hits, double bpm, int beatsPerBar) {
    VoiceBeat v;
    if (hits.size() < 8 || bpm <= 0) return v;
    const double beat = 60 / bpm, step = beat / 4;
    // La rejilla de semicorcheas en la que caen las sílabas; y de sus cuatro sitios, el que más se apoya es el tiempo.
    double x = 0, y = 0, all = 0;
    for (const VoiceHit& h : hits) {
        const double a = 2 * std::numbers::pi * h.at / step;
        x += h.weight * std::cos(a), y += h.weight * std::sin(a), all += h.weight;
    }
    if (all <= 0 || std::hypot(x, y) < 0.2 * all) return v;   // no va a ese tempo, o habla
    double grid = std::atan2(y, x) / (2 * std::numbers::pi) * step;
    if (grid < 0) grid += step;
    double lean[4] = {};
    for (const VoiceHit& h : hits) lean[size_t(((std::llround((h.at - grid) / step) % 4) + 4) % 4)] += h.weight;
    int best = 0, next = -1;
    for (int k = 1; k < 4; ++k)
        if (lean[k] > lean[best]) best = k;
    for (int k = 0; k < 4; ++k)
        if (k != best && (next < 0 || lean[k] > lean[next])) next = k;
    v.ok = true;
    v.at = std::fmod(grid + best * step, beat);
    v.other = std::fmod(grid + next * step, beat);
    v.sure = lean[next] < 0.75 * lean[best];
    // El uno: las frases empiezan cerca de él, y se canta más apoyado en el uno y el tres.
    const int bar = std::clamp(beatsPerBar, 2, 8);
    std::vector<double> on(size_t(bar), 0.0), starts(size_t(bar), 0.0);
    double phrases = 0, held = 0;
    for (const VoiceHit& h : hits) {
        const double b = (h.at - v.at) / beat;
        const int64_t k = std::llround(b);
        if (std::fabs(b - double(k)) < 0.13) on[size_t(((k % bar) + bar) % bar)] += h.weight, held += h.weight;
        if (!h.phrase) continue;
        phrases += 1;
        for (int j = 0; j < bar; ++j) starts[size_t(j)] += std::max(0.0, 1 - std::fabs(std::remainder(b - j, double(bar))));
    }
    int one = 0;
    double most = -1;
    for (int j = 0; j < bar; ++j) {
        const double pair = bar == 4 ? on[size_t((j + 2) % 4)] : 0;
        const double s = 2 * (on[size_t(j)] + pair) / std::max(1e-9, held) + starts[size_t(j)] / std::max(1.0, phrases);
        if (s > most) most = s, one = j;
    }
    // Ese uno, el más cercano a la primera sílaba.
    const double length = bar * beat, first = hits.front().at;
    v.barAt = v.at + one * beat;
    v.barAt += std::floor((first - v.barAt) / length + 0.499) * length;
    return v;
}

double paceFor(double bpm, Genre g) {
    const GenreDef& d = genreDef(g);
    const auto usual = [&](double v) { return v >= d.bpmLo * 0.9 && v <= d.bpmHi * 1.1; };
    for (double v : {bpm, bpm / 2, bpm * 2})
        if (usual(v)) return v;
    return bpm;
}

}  // namespace surge::beat
