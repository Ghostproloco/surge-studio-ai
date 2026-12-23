// Mezcla de cada genero: cadena, envios, panorama y automatizacion de cada parte. Los niveles (faders) los pone
// build() midiendo cada pista; aqui solo se dice a que nivel tiene que quedar.
#include <algorithm>
#include <cmath>

#include "services/beat/beat_internal.h"

namespace surge::beat {

using namespace fxp;

namespace {

using Set = std::vector<std::pair<int, float>>;

FxSpec fx(FxType type, const Set& set, Part key = Part::Count) {
    FxSpec f;
    f.type = type;
    f.params = fxDefaults(type);
    for (const auto& [i, v] : set) f.params[size_t(i)] = fxClampParam(type, i, v);
    f.key = key;
    return f;
}

// Compresor movido por el bombo: baja 'db' decibelios cuando pega. El detector ve picos de unos -4 dBFS; con el umbral
// 18 dB por debajo, la relacion que da esa bajada sale de (18 - 18/r) = db.
FxSpec duck(float db, float releaseMs) {
    const float ratio = 1.0f / std::max(0.05f, 1.0f - db / 18.0f);
    return fx(FxType::Compressor, {{CompThr, -22.0f}, {CompRatio, ratio}, {CompAtk, 1.0f}, {CompRel, releaseMs}, {CompKnee, 3.0f}}, Part::Kick);
}

bool isBassGuitar(const PartPlan& p) { return p.type == InstrumentType::Plucked || p.type == InstrumentType::Wind; }

void chainOf(Ctx& c, PartPlan& p) {
    const GenreDef& g = c.g;
    const Genre id = g.genre;
    const float beatMs = float(60000.0 / c.plan.bpm);
    const float b = float(c.r.bright);
    const bool dusty = id == Genre::LoFi || id == Genre::BoomBap;
    auto space = [&](float rev, float dly, float pan) {
        p.reverbDb = rev;
        p.delayDb = dly;
        p.pan = pan;
    };
    switch (p.part) {
        case Part::Kick:
            p.chain = {fx(FxType::Eq, {{EqHpf, 28}, {EqP1F, 300}, {EqP1G, -2.0f}, {EqP1Q, 1.0f}, {EqP3F, 3800}, {EqP3G, dusty ? -1.0f : 1.0f}})};
            break;
        case Part::Bass: {
            const bool guitar = isBassGuitar(p);
            // Más gordo no es solo más alto: es más cuerpo sobre los 110 Hz y más armónicos, que son lo que se oye de él en un móvil.
            const float fat = float(std::max(0, c.r.bass));
            p.chain = {fx(FxType::Eq, {{EqHpf, guitar ? 34.0f : 26.0f}, {EqP1F, 260}, {EqP1G, guitar ? -1.0f : -1.5f}, {EqP1Q, 0.9f}, {EqP2F, 900}, {EqP2G, guitar ? 1.5f : 0.0f}, {EqP3F, 110}, {EqP3G, 2.0f * fat}, {EqP3Q, 0.7f}})};
            // Un sub limpio no existe en el altavoz de un móvil. Con saturación en paralelo le salen armónicos que sí, y sigue igual de hondo.
            const bool clean = p.preset == "sub_redondo" || p.preset == "808_limpio";
            if (clean || fat > 0) p.chain.push_back(fx(FxType::Saturation, {{SatDrive, clean ? 24.0f : 18.0f}, {SatOut, clean ? -12.0f : -9.0f}, {SatMix, (clean ? 45.0f : 0.0f) + 20.0f * fat}}));
            if (guitar || p.type == InstrumentType::Lead)
                p.chain.push_back(fx(FxType::Compressor, {{CompThr, -24}, {CompRatio, 3.0f}, {CompAtk, 18}, {CompRel, 140}, {CompMakeup, 3.0f}}));
            if (g.mix.duck > 0 && hasPart(c.plan, Part::Kick)) p.chain.push_back(duck(g.mix.duck, std::clamp(beatMs * 0.22f, 70.0f, 170.0f)));
            break;
        }
        case Part::Snare:
            p.chain = {fx(FxType::Eq, {{EqHpf, 110}, {EqP1F, 210}, {EqP1G, 1.0f}, {EqP2F, 520}, {EqP2G, -1.5f}, {EqP2Q, 1.4f}, {EqP3F, 5200}, {EqP3G, dusty ? 0.0f : 1.5f}})};
            space(id == Genre::Ballad ? -10.0f : (id == Genre::RnB ? -12.0f : -16.0f), -60, 0);
            break;
        case Part::Hats:
            p.chain = {fx(FxType::Eq, {{EqHpf, 340}, {EqP3F, 7500}, {EqP3G, -1.0f}, {EqHsF, 11000}, {EqHsG, dusty ? -2.0f : 0.5f}})};
            space(-60, -60, 0.07f);
            break;
        case Part::Perc:
            p.chain = {fx(FxType::Eq, {{EqHpf, id == Genre::Dembow ? 90.0f : 170.0f}, {EqP2F, 900}, {EqP2G, -1.0f}})};
            space(-17, -60, -0.12f);
            break;
        case Part::Chords: {
            const bool low = id == Genre::Ballad || id == Genre::Corrido;   // el piano lleva los graves
            p.chain = {fx(FxType::Eq, {{EqHpf, low ? 55.0f : 130.0f}, {EqP1F, 320}, {EqP1G, -1.5f}, {EqP2F, 2300}, {EqP2G, -1.5f}, {EqP2Q, 0.8f}, {EqHsG, b * 1.0f}})};
            space(id == Genre::Corrido ? -20.0f : -14.0f, -60, id == Genre::Corrido ? 0.25f : 0.0f);
            break;
        }
        case Part::Pad:
            p.chain = {fx(FxType::Eq, {{EqHpf, 170}, {EqP1F, 350}, {EqP1G, -2.0f}, {EqP2F, 2500}, {EqP2G, -1.5f}, {EqP2Q, 0.8f}, {EqHsF, 7000}, {EqHsG, -2.0f + b}})};
            space(-11, -60, 0);
            break;
        case Part::Arp: {
            const bool guitar = id == Genre::Corrido;
            p.chain = {fx(FxType::Eq, {{EqHpf, guitar ? 95.0f : 170.0f}, {EqP1F, 300}, {EqP1G, -1.5f}, {EqP2F, 2300}, {EqP2G, guitar ? 0.0f : -1.5f}, {EqP2Q, 0.8f}, {EqHsF, guitar ? 4800.0f : 8000.0f}, {EqHsG, b * 1.0f + (guitar ? 5.0f : 0.0f)}})};
            space(guitar ? -19.0f : -12.0f, guitar ? -60.0f : -18.0f, guitar ? -0.35f : -0.18f);
            break;
        }
        case Part::Lead:
            // En el corrido no hay platos: el aire lo ponen las puas de las guitarras.
            p.chain = {fx(FxType::Eq, {{EqHpf, id == Genre::Corrido ? 120.0f : 180.0f}, {EqP2F, 2400}, {EqP2G, -1.0f}, {EqP2Q, 0.8f}, {EqHsF, id == Genre::Corrido ? 4800.0f : 8000.0f}, {EqHsG, b * 1.0f + (id == Genre::Corrido ? 5.0f : 0.0f)}})};
            space(id == Genre::Corrido ? -15.0f : -10.0f, id == Genre::Corrido ? -60.0f : -14.0f, id == Genre::Corrido ? 0.12f : 0.0f);
            break;
        case Part::Counter:
            p.chain = {fx(FxType::Eq, {{EqHpf, 210}, {EqP2F, 2400}, {EqP2G, -2.0f}, {EqP2Q, 0.8f}, {EqHsF, 7500}, {EqHsG, -1.5f}})};
            space(-8, -15, 0.24f);
            break;
        case Part::Fx:
            p.chain = {fx(FxType::Eq, {{EqHpf, 30}, {EqHsF, 9000}, {EqHsG, -1.5f}})};
            space(-14, -60, 0);
            break;
        case Part::Ambience: p.chain = {fx(FxType::Eq, {{EqHpf, 220}, {EqHsF, 8000}, {EqHsG, -3.0f}})}; break;
        default: break;
    }
}

// Filtro que se abre o se cierra en la EQ de la pista (efecto 0).
void filterLane(Ctx& c, PartPlan& p) {
    AutoLane lane;
    lane.target = "0/lpf";
    // Abierto del todo, pero sin llegar a 20 kHz: ahi la EQ apaga la banda y encenderla en mitad de una nota chasquea.
    const float open = 19900.0f;
    bool moved = false;
    for (size_t i = 0; i < c.plan.sections.size(); ++i) {
        const SectionPlan& s = c.plan.sections[i];
        const int a = s.firstBar * c.bar, b = a + s.bars * c.bar;
        auto pt = [&](int tick, float hz) { lane.points.emplace_back(tick, hz); };
        switch (s.kind) {
            case SectionKind::Intro:
                // La intro empieza como si sonara detras de una puerta y se va abriendo.
                pt(a, 900);
                pt(a + (b - a) / 2, 2200);
                pt(b - 1, 9000);
                moved = true;
                break;
            case SectionKind::PreChorus:
                pt(a, open);
                pt(a + (b - a) / 2, 6000);
                // Se abre en la ultima semicorchea, no de golpe: tres octavas en un instante suenan a chasquido.
                pt(b - c.bar / 2, 1100);
                pt(b - c.step, 2600);
                pt(b - 1, 9000);
                moved = true;
                break;
            case SectionKind::Bridge:
                pt(a, 9000);
                pt(a + c.step, 2600);
                pt(b - c.bar, 5200);
                pt(b - 1, 9000);
                moved = true;
                break;
            case SectionKind::Outro:
                pt(a, open);
                pt(a + (b - a) / 2, 7000);
                pt(b - 1, 900);
                moved = true;
                break;
            case SectionKind::Verse:
                // El segundo verso lleva la musica un poco por detras de la voz.
                pt(a, p.part == Part::Lead || s.nth == 0 ? open : 9000);
                pt(b - 1, open);
                break;
            default:
                pt(a, open);
                pt(b - 1, open);
                break;
        }
    }
    if (moved) p.automation.push_back(std::move(lane));
}

void volumeLane(Ctx& c, PartPlan& p, float intro, float verse, float chorus, float bridge) {
    AutoLane lane;
    for (const SectionPlan& s : c.plan.sections) {
        const int a = s.firstBar * c.bar, b = a + s.bars * c.bar;
        float v = chorus;
        if (s.kind == SectionKind::Intro || s.kind == SectionKind::Outro) v = intro;
        if (s.kind == SectionKind::Verse) v = verse;
        if (s.kind == SectionKind::Bridge) v = bridge;
        float from = v;
        // El ultimo estribillo es el mas grande; el preestribillo crece.
        if (s.kind == SectionKind::Chorus && s.nth >= 2) from = v = chorus + 0.8f;
        if (s.kind == SectionKind::PreChorus) {
            from = verse;
            v = chorus - 0.5f;
        }
        lane.points.emplace_back(a, from);
        // El ultimo compas se apaga: lo que mantiene la nota no puede acabar de golpe.
        if (s.kind == SectionKind::Outro && &s == &c.plan.sections.back() && p.part != Part::Kick && s.bars > 2) {
            lane.points.emplace_back(b - c.bar, v);
            v -= 12.0f;
        }
        lane.points.emplace_back(b - 1, v);
    }
    const bool flat = std::all_of(lane.points.begin(), lane.points.end(), [&](const auto& q) { return std::fabs(q.second - lane.points[0].second) < 0.05f; });
    if (!flat) p.automation.push_back(std::move(lane));
}

}  // namespace

void planMix(Ctx& c) {
    const GenreDef& g = c.g;
    for (PartPlan& p : c.plan.parts) {
        chainOf(c, p);
        p.targetLufs = g.mix.lufs[size_t(p.part)];
        if (p.part == Part::Bass) p.targetLufs += 1.3f * float(c.r.bass);
        if (p.part == Part::Kick) p.targetLufs += 0.5f * float(c.r.bass) + 0.4f * float(c.r.energy);
        if (p.part == Part::Snare) p.targetLufs += 0.5f * float(c.r.energy);
        if (p.part == Part::Hats) p.targetLufs += 0.7f * float(c.r.bright);
        // Lo que se pide tiene que oirse, aunque en el genero vaya detras.
        const bool perc = p.part == Part::Perc && std::any_of(c.r.want.begin(), c.r.want.end(), [](Sound s) { return s >= Sound::Congas && s <= Sound::Toms; });
        if (perc) p.targetLufs += 2.5f;
        const bool corrido = g.genre == Genre::Corrido;
        switch (p.part) {
            case Part::Chords:
            case Part::Arp:
            case Part::Pad:
                if (!corrido) filterLane(c, p);
                volumeLane(c, p, 0.5f, -1.5f, 0.0f, 1.0f);
                break;
            case Part::Lead:
                if (!corrido) filterLane(c, p);
                volumeLane(c, p, 0.0f, -3.0f, 0.0f, corrido ? 0.5f : -1.0f);
                break;
            case Part::Bass: volumeLane(c, p, -1.5f, -0.8f, 0.0f, -1.0f); break;
            case Part::Kick:
            case Part::Snare: volumeLane(c, p, -1.0f, -0.6f, 0.0f, -1.0f); break;
            default: break;
        }
    }
}

}  // namespace surge::beat
