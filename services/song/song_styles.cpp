// Cómo se canta cada género: velocidad de la letra, dónde caen los acentos, dibujo de las melodías, voces de apoyo y manera
// de decir. Son costumbres del género, no canciones de nadie.
#include <algorithm>

#include "services/song/song_internal.h"

namespace surge::song {

namespace {

// Fuerza de cada semicorchea. Los pulsos mandan; encima va el acento de cada género.
constexpr std::array<float, 16> kPlain = {1.0f, 0.02f, 0.40f, 0.10f, 0.80f, 0.04f, 0.42f, 0.12f, 0.92f, 0.04f, 0.40f, 0.12f, 0.80f, 0.05f, 0.44f, 0.14f};
// Tresillo caribeño (3-3-2): reggaetón, perreo y dembow.
constexpr std::array<float, 16> kTresillo = {1.0f, 0.02f, 0.34f, 0.72f, 0.62f, 0.04f, 0.78f, 0.12f, 0.94f, 0.04f, 0.34f, 0.72f, 0.64f, 0.05f, 0.70f, 0.12f};
// Medio tiempo del trap: el uno y el tres, con las corcheas a contratiempo.
constexpr std::array<float, 16> kHalf = {1.0f, 0.02f, 0.42f, 0.24f, 0.74f, 0.05f, 0.60f, 0.12f, 0.98f, 0.04f, 0.42f, 0.24f, 0.76f, 0.05f, 0.60f, 0.14f};
constexpr std::array<float, 16> kDrill = {1.0f, 0.02f, 0.34f, 0.66f, 0.62f, 0.05f, 0.70f, 0.12f, 0.94f, 0.04f, 0.34f, 0.60f, 0.80f, 0.05f, 0.62f, 0.14f};
// Clave de tres y dos del afrobeat.
constexpr std::array<float, 16> kClave = {1.0f, 0.02f, 0.36f, 0.72f, 0.64f, 0.05f, 0.78f, 0.12f, 0.78f, 0.04f, 0.68f, 0.14f, 0.82f, 0.05f, 0.46f, 0.14f};
// Rap: la caja en el dos y el cuatro tira de las rimas.
constexpr std::array<float, 16> kSnare = {0.92f, 0.03f, 0.44f, 0.20f, 0.96f, 0.05f, 0.46f, 0.20f, 0.90f, 0.05f, 0.46f, 0.20f, 1.0f, 0.06f, 0.48f, 0.22f};
constexpr std::array<float, 16> kFloor = {1.0f, 0.02f, 0.60f, 0.08f, 0.88f, 0.02f, 0.62f, 0.08f, 0.94f, 0.02f, 0.60f, 0.08f, 0.88f, 0.02f, 0.62f, 0.10f};
// Tres por cuatro del corrido (doce semicorcheas).
constexpr std::array<float, 16> kWaltz = {1.0f, 0.02f, 0.36f, 0.08f, 0.70f, 0.03f, 0.58f, 0.08f, 0.76f, 0.03f, 0.40f, 0.10f, 0, 0, 0, 0};

using enum Delivery;

const std::vector<FlowDef>& defs() {
    static const std::vector<FlowDef> k = {
        {Genre::Trap, Melodic, Sung, 4.6f, 3.9f, 7.8f, kHalf, 0.58f, 0.30f, 0.12f, 0.40f, 0.35f, {0.35f, 0.15f, 0.85f, 0.60f, 0.35f, 0.20f}, 1, 1, 2, "ey|yeah|uh|prr",
         {"a?a.b?a.", "a?a.a?b.", "a?b.a?b.", "a?a.b?c."}, {"a?a.b?a.", "a?b.a?b.", "a?a.a?b.", "a?b.a?c."}, 0},
        {Genre::Reggaeton, Melodic, Sung, 4.6f, 3.9f, 7.2f, kTresillo, 0.60f, 0.30f, 0.14f, 0.0f, 0.25f, {0.30f, 0.20f, 0.70f, 0.70f, 0.30f, 0.15f}, 1, 1, 1, "ey|yeah|uh|dale",
         {"a?b.a?b.", "a?a.b?b.", "a?a.b?a.", "a?b.a?c."}, {"a?b.a?b.", "a?a.b?c.", "a?b.a?c.", "a?a.b?a."}, 0},
        {Genre::Perreo, Melodic, Sung, 4.8f, 4.2f, 7.6f, kTresillo, 0.60f, 0.30f, 0.10f, 0.0f, 0.35f, {0.30f, 0.15f, 0.80f, 0.75f, 0.30f, 0.15f}, 1, 1, 2, "ey|prr|yeah|uh",
         {"a?a.b?b.", "a?a.b?a.", "a?b.a?b.", "a?a.a?b."}, {"a?a.b?a.", "a?b.a?b.", "a?a.b?c.", "a?b.a?c."}, 0},
        {Genre::Dembow, Melodic, Melodic, 5.6f, 4.8f, 8.2f, kTresillo, 0.70f, 0.25f, 0.04f, 0.0f, 0.40f, {0.20f, 0.08f, 0.50f, 0.95f, 0.25f, 0.12f}, 1, 1, 2, "ey|wuh|dale|prr",
         {"a?a.a?b.", "a?a.b?b.", "a?b.a?b.", "a?a.b?a."}, {"a?a.a?b.", "a?a.b?a.", "a?b.a?b.", "a?a.b?b."}, 0},
        {Genre::Drill, Spoken, Melodic, 5.0f, 4.2f, 7.8f, kDrill, 0.95f, 0.20f, 0.05f, 0.20f, 0.30f, {0.35f, 0.08f, 0.40f, 0.75f, 0.40f, 0.20f}, 1, 1, 2, "ey|uh|grr|yeah",
         {"a?a.b?b.", "a?b.a?b.", "a?a.b?c.", "a?a.a?b."}, {"a?a.b?a.", "a?b.a?b.", "a?a.a?b.", "a?b.a?c."}, 0},
        {Genre::BoomBap, Spoken, Melodic, 4.9f, 4.0f, 7.0f, kSnare, 0.95f, 0.20f, 0.06f, 0.0f, 0.25f, {0.25f, 0.12f, 0.12f, 0.70f, 0.40f, 0.30f}, 1, 1, 1, "uh|yeah|ey",
         {"a?a.b?b.", "a?b.a?c.", "a?a.b?c.", "a?b.c?b."}, {"a?b.a?b.", "a?a.b?a.", "a?b.a?c.", "a?a.b?b."}, 0},
        {Genre::RnB, Sung, Sung, 3.5f, 3.0f, 6.2f, kPlain, 0.30f, 0.45f, 0.45f, 0.0f, 0.20f, {0.55f, 0.45f, 0.45f, 0.45f, 0.60f, 0.35f}, 1, 2, 1, "oh|yeah|uh",
         {"a?b.a?c.", "a?a.b?c.", "a?b.a?b.", "a?b.c?b."}, {"a?b.a?c.", "a?b.a?b.", "a?a.b?c.", "a?a.b?a."}, 0},
        {Genre::Afrobeat, Melodic, Sung, 4.1f, 3.5f, 6.4f, kClave, 0.50f, 0.35f, 0.20f, 0.0f, 0.30f, {0.35f, 0.25f, 0.60f, 0.60f, 0.35f, 0.20f}, 1, 1, 1, "ey|oh|yeah",
         {"a?a.b?a.", "a?b.a?b.", "a?a.b?c.", "a?b.a?c."}, {"a?b.a?b.", "a?a.b?a.", "a?b.a?c.", "a?a.b?c."}, 0},
        {Genre::Corrido, Sung, Sung, 3.8f, 3.3f, 5.8f, kWaltz, 0.40f, 0.45f, 0.22f, 0.0f, 0.05f, {0.45f, 0.50f, 0.25f, 0.75f, 0.35f, 0.30f}, 0, 2, 1, "ay|eh",
         {"a?b.a?c.", "a?a.b?c.", "a?b.c?b.", "a?b.a?b."}, {"a?b.a?c.", "a?a.b?c.", "a?b.a?b.", "a?b.c?b."}, 4},
        {Genre::House, Sung, Sung, 3.5f, 2.9f, 5.8f, kFloor, 0.45f, 0.35f, 0.10f, 0.0f, 0.25f, {0.25f, 0.20f, 0.50f, 0.65f, 0.30f, 0.10f}, 1, 1, 1, "oh|yeah|ey",
         {"a?b.a?b.", "a?a.b?c.", "a?b.a?c.", "a?a.b?a."}, {"a?a.b?a.", "a?b.a?b.", "a?a.b?c.", "a?b.a?c."}, 8},
        {Genre::Pop, Sung, Sung, 3.8f, 3.0f, 5.8f, kPlain, 0.35f, 0.45f, 0.15f, 0.0f, 0.12f, {0.30f, 0.30f, 0.35f, 0.60f, 0.35f, 0.15f}, 1, 1, 1, "oh|yeah|eh",
         {"a?b.a?c.", "a?a.b?c.", "a?b.a?b.", "a?a.b?a."}, {"a?b.a?c.", "a?a.b?a.", "a?b.a?b.", "a?a.b?c."}, 0},
        {Genre::LoFi, Melodic, Sung, 4.0f, 3.3f, 6.2f, kPlain, 0.50f, 0.30f, 0.12f, 0.0f, 0.25f, {0.40f, 0.20f, 0.35f, 0.30f, 0.60f, 0.35f}, 1, 1, 1, "oh|uh",
         {"a?a.b?c.", "a?b.a?c.", "a?b.a?b.", "a?a.b?a."}, {"a?b.a?b.", "a?a.b?a.", "a?b.a?c.", "a?a.b?c."}, 0},
        {Genre::Ballad, Sung, Sung, 2.7f, 2.2f, 4.6f, kPlain, 0.30f, 0.50f, 0.35f, 0.0f, 0.08f, {0.50f, 0.55f, 0.20f, 0.50f, 0.60f, 0.30f}, 0, 1, 0, "oh",
         {"a?b.a?c.", "a?a.b?c.", "a?b.c?b.", "a?b.a?b."}, {"a?b.a?c.", "a?a.b?c.", "a?b.a?b.", "a?b.c?b."}, 0},
    };
    return k;
}

}  // namespace

const FlowDef& flowDef(Genre g) {
    for (const FlowDef& f : defs())
        if (f.genre == g) return f;
    return defs()[10];
}

FlowDef flowFor(const SongRequest& r) {
    FlowDef f = flowDef(r.beat.genre);
    const voice::SingerHabits& s = r.singer;
    // Cómo lo dice: a quien solo se le ha oído rapear no se le pone a cantar el verso, ni al revés.
    if (s.known() && s.seconds >= 40) {
        if (s.spoken >= 0.75) {
            if (f.verse == Melodic) f.verse = Spoken;
            if (f.chorus == Sung && f.verse != Sung) f.chorus = Melodic;
        } else if (s.spoken <= 0.15 && f.verse == Spoken) f.verse = Melodic;
    }
    if (r.heldVerse != Delivery::Auto) f.verse = r.heldVerse;
    if (r.heldChorus != Delivery::Auto) f.chorus = r.heldChorus;
    if (!s.known()) return f;
    // Lo deprisa que va, con esa manera de decir. Sin salirse mucho del género.
    const auto pace = [&](Delivery d) -> const voice::SingerHabits::Pace& { return d == Spoken ? s.rap : d == Melodic ? s.melodic : s.sung; };
    const auto toward = [](float rule, double own, double seen, double half, double least, double most) {
        if (own <= 0 || seen <= 0) return rule;
        const double w = seen / (seen + half);
        return float(std::clamp(double(rule) + w * (own - double(rule)), least * double(rule), most * double(rule)));
    };
    const voice::SingerHabits::Pace &v = pace(f.verse), &c = pace(f.chorus);
    f.rateVerse = toward(f.rateVerse, v.rate, v.n, 40, 0.75, 1.30);
    f.rateChorus = toward(f.rateChorus, c.rate, c.n, 40, 0.75, 1.30);
    f.rateMax = std::max(toward(f.rateMax, 1.2 * v.fast, v.n, 40, 0.75, 1.25), 1.25f * std::max(f.rateVerse, f.rateChorus));
    // Lo que se mueve su melodía. Pesa la mitad como mucho: es lo que canta, no siempre lo que compone.
    if (s.moves > 0) {
        const double w = 0.5 * s.moves / (s.moves + 60.0);
        f.repeat = float(std::clamp(double(f.repeat) + w * 1.6 * (s.same - 0.38), 0.05, 1.0));
        f.leap = float(std::clamp(double(f.leap) + w * 1.6 * (s.wide - 0.19), 0.10, 0.75));
        f.melisma = float(std::clamp(double(f.melisma) + 2 * w * (s.melisma - double(f.melisma)), 0.0, 0.7));
    }
    return f;
}

Delivery deliveryOf(const SongRequest& r, const FlowDef& f, SectionKind k, Delivery asked) {
    if (asked != Delivery::Auto) return asked;
    const bool chorus = k == SectionKind::Chorus || k == SectionKind::PreChorus || k == SectionKind::Outro;
    if (chorus) return r.chorus != Delivery::Auto ? r.chorus : k == SectionKind::PreChorus && f.chorus == Delivery::Sung && f.verse != Delivery::Sung ? Delivery::Melodic : f.chorus;
    if (r.verse != Delivery::Auto) return k == SectionKind::Bridge && r.verse == Delivery::Spoken ? f.chorus : r.verse;
    if (k == SectionKind::Bridge) return f.chorus;   // el puente contrasta con el verso
    return f.verse;
}

}  // namespace surge::song
