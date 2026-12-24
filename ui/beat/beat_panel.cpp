// Ventana «Crear una instrumental»: se dice cómo se quiere (escribiendo o con botones, que escriben en la misma frase), se
// oyen varias ideas y se mete en la canción la que gusta, con cada instrumento en su pista. Después se le piden cambios.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <random>

#include "engine/audio/media_decoder.h"
#include "imgui.h"
#include "imgui_internal.h"
#include "json.hpp"
#include "services/beat/beat_phrase.h"
#include "services/producer/ear.h"
#include "services/producer/mix_moves.h"
#include "services/producer/producer.h"
#include "services/producer/replies.h"
#include "services/projects/project_io.h"
#include "services/util/paths.h"
#include "services/vocal/vocal_analysis.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/fx/fx.h"
#include "ui/heavy.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/timeline/clip_tools.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace ui;
using namespace theme;
using namespace beat;
using State = BeatIdea::State;
using heavy::Cancel;
using heavy::Progress;

namespace {

struct GenreLook {
    const char* name;
    unsigned color;
};
// En el orden de beat::Genre.
constexpr GenreLook kGenres[] = {{"Trap", 0x8965FF},   {"Reggaetón", 0xFF7A59}, {"Perreo", 0xFF5C9E}, {"Dembow", 0xFFC145}, {"Drill", 0x5E7BFF}, {"Boom bap", 0xD0925A}, {"R&B", 0xB07CFF},
                                 {"Afrobeat", 0x35D08B}, {"Corrido", 0xE8A93A},   {"House", 0x3FD2F2},  {"Pop", 0xFF78C0},    {"Lo-fi", 0x86BFA8}, {"Balada", 0x7EA9FF}};
static_assert(IM_ARRAYSIZE(kGenres) == int(Genre::Count));

using beatui::MoodLook;
constexpr MoodLook kMoods[] = {{Mood::Dark, "Oscuro", 0x8A6BE0}, {Mood::Sad, "Triste", 0x5D8BF0}, {Mood::Romantic, "Romántico", 0xFF6FA0}, {Mood::Happy, "Alegre", 0xFFC94A}, {Mood::Aggressive, "Agresivo", 0xFF5A50},
                              {Mood::Chill, "Tranquilo", 0x4CC9C0}, {Mood::Epic, "Épico", 0xFF9A45}, {Mood::Party, "De fiesta", 0xE963D8}, {Mood::Dreamy, "Soñador", 0xA9A2FF}};

}  // namespace

// ---- Piezas compartidas con «Canción desde la letra» ----

namespace beatui {

const char* genreName(Genre g) { return kGenres[std::clamp(int(g), 0, int(Genre::Count) - 1)].name; }
unsigned genreColor(Genre g) { return kGenres[std::clamp(int(g), 0, int(Genre::Count) - 1)].color; }
const std::vector<MoodLook>& moods() {
    static const std::vector<MoodLook> k(std::begin(kMoods), std::end(kMoods));
    return k;
}
unsigned sectionColor(SectionKind k) {
    switch (k) {
        case SectionKind::Chorus: return kPink;
        case SectionKind::PreChorus: return mix(kViolet, kPink, 0.5f);
        case SectionKind::Verse: return kViolet;
        case SectionKind::Bridge: return kCyan;
        default: return kBlue;
    }
}
bool hasOwnMaterial(const Project& p) {
    const auto in = [](const auto& list, const std::string& id) { return std::any_of(list.begin(), list.end(), [&](const auto& x) { return x.second == id; }); };
    return std::any_of(p.tracks.begin(), p.tracks.end(), [&](const Track& t) { return !t.clips.empty() && t.id != p.song.melodyId && t.id != p.song.choirId && !in(p.beat.tracks, t.id) && !in(p.song.tracks, t.id); });
}
std::string loneVoice(const Project& p) {
    const auto in = [](const auto& list, const std::string& id) { return std::any_of(list.begin(), list.end(), [&](const auto& x) { return x.second == id; }); };
    std::string best;
    std::pair<bool, int64_t> most{false, 0};
    for (const Track& t : p.tracks) {
        if (t.clips.empty() || t.id == p.song.melodyId || t.id == p.song.choirId || in(p.beat.tracks, t.id) || in(p.song.tracks, t.id)) continue;
        const TrackRole role = t.role == TrackRole::Other ? guessRoleFromName(t.name) : t.role;
        if (t.isInstrument() || (!isVocalRole(role) && role != TrackRole::Other)) return {};   // hay música: el tempo del proyecto es el suyo
        int64_t length = 0;
        for (const Clip& c : t.clips) length += c.muted ? 0 : c.length;
        if (const std::pair<bool, int64_t> it{role == TrackRole::LeadVocal, length}; length > 0 && (best.empty() || it > most)) best = t.id, most = it;
    }
    return best;
}
std::string bpmText(double v) {
    char s[24];
    std::snprintf(s, sizeof s, std::fabs(v - std::round(v)) < 0.05 ? "%.0f" : "%.1f", v);
    return s;
}
std::string clock(double seconds) {
    char s[24];
    const int t = int(std::max(0.0, seconds) + 0.5);
    std::snprintf(s, sizeof s, "%d:%02d", t / 60, t % 60);
    return s;
}
void flow(float width, float gap) {
    if (phone::touch()) gap = std::max(gap, ImGui::GetStyle().ItemSpacing.x);  // que un dedo no toque dos
    const ImGuiWindow* w = ImGui::GetCurrentWindow();
    if (ImGui::GetItemRectMax().x + gap + width <= w->WorkRect.Max.x + 0.5f) ImGui::SameLine(0, gap);
}
float chipWidth(const char* label, float s) { return ImGui::CalcTextSize(label).x + 24 * s; }
bool chip(const char* label, bool on, unsigned color, float s, const char* tip) {
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 14 * s);
    const bool hit = chipButton(label, on, color, ImVec2(chipWidth(label, s), (phone::touch() ? 37 : 27) * s), tip);
    ImGui::PopStyleVar();
    return hit;
}
void heading(const char* text) {
    ImGui::PushFont(fonts().semibold);
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
    ImGui::TextUnformatted(text);
    ImGui::PopStyleColor();
    ImGui::PopFont();
}
void understood(const ParsedRequest& q, float s) {
    bool any = false;
    const auto put = [&](const std::string& t, unsigned color) {
        const float w = ImGui::CalcTextSize(t.c_str()).x + 14 * s;
        if (any) flow(w, 5 * s);
        tag(t.c_str(), color);
        any = true;
    };
    for (const std::string& u : q.understood) {
        const auto is = [&](const char* k) { return u.rfind(k, 0) == 0; };
        put(u, is("Género") ? kVioletHi : is("Ambiente") || is("Más") || is("Menos") ? kPink : is("Tempo") ? kCyan : is("Tonalidad") ? kGreen : is("Duración") || is("Bucle") ? kBlue : kText2);
    }
    for (const std::string& u : q.notUnderstood) put("¿" + u + "?", kYellow);
}

}  // namespace beatui

using namespace beatui;

namespace {

constexpr int kColumns = 170;            // columnas de la onda de una tarjeta
constexpr size_t kMaxIdeas = platform::kIsWeb ? 3 : 6;  // una idea de dos minutos y medio ocupa unos 60 MB

struct SoundLook {
    Sound sound;
    const char* name;
};
constexpr SoundLook kSounds[] = {{Sound::Bell, "Campanas"}, {Sound::Piano, "Piano"}, {Sound::NylonGuitar, "Guitarra"}, {Sound::Flute, "Flauta"}, {Sound::Strings, "Cuerdas"}, {Sound::Choir, "Coro"}, {Sound::Organ, "Órgano"},
                                {Sound::Marimba, "Marimba"}, {Sound::Accordion, "Acordeón"}, {Sound::Trumpet, "Trompeta"}, {Sound::SynthLead, "Sinte"}, {Sound::Bass808, "808"}};

const char* kKeys[] = {"Do", "Do#", "Re", "Mib", "Mi", "Fa", "Fa#", "Sol", "Lab", "La", "Sib", "Si"};


bool wantsSound(const BeatRequest& r, Sound s) { return std::find(r.want.begin(), r.want.end(), s) != r.want.end(); }



// La silueta de una idea antes de que suene: cuánto toca en cada momento, sacado de sus notas.
std::vector<float> shapeOf(const BeatPlan& p, int columns) {
    std::vector<float> v(size_t(columns), 0.0f);
    const double total = double(p.bars()) * p.barTicks();
    if (total <= 0) return v;
    for (const PartPlan& x : p.parts) {
        float weight = 0.4f;
        switch (x.part) {
            case Part::Kick: case Part::Bass: weight = 1.0f; break;
            case Part::Snare: case Part::Lead: weight = 0.8f; break;
            case Part::Chords: weight = 0.55f; break;
            case Part::Fx: case Part::Ambience: weight = 0.15f; break;
            default: break;
        }
        for (size_t i = 0; i < x.notes.size() && i < p.sections.size(); ++i)
            for (const Note& n : x.notes[i]) {
                const double at = double(p.sections[i].firstBar) * p.barTicks() + n.start;
                const int a = std::clamp(int(at / total * columns), 0, columns - 1);
                const int b = std::clamp(int((at + n.length) / total * columns), a, columns - 1);
                for (int k = a; k <= b; ++k) v[size_t(k)] += weight * float(n.velocity) / 127.0f / (1.0f + 0.35f * float(k - a));
            }
    }
    const float top = std::max(1e-6f, *std::max_element(v.begin(), v.end()));
    for (float& x : v) x = 0.06f + 0.74f * std::pow(x / top, 0.7f);
    return v;
}

// Un compás del estribillo de cada género, tal como lo toca: arriba charles o melodía, en medio caja o acordes, abajo
// bombo o bajo.
BeatUi::Pattern patternOf(Genre g) {
    BeatUi::Pattern out;
    out.ready = true;
    BeatRequest r;
    r.genre = g;
    r.seeds = BeatSeeds::from(3);
    const BeatPlan p = beat::compose(r);
    out.bpm = p.bpm;
    out.steps = std::clamp(4 * p.num * 4 / p.den, 1, 16);
    size_t best = 0;
    for (size_t i = 0; i < p.sections.size(); ++i)
        if (p.sections[i].kind == SectionKind::Chorus) {
            best = i;
            break;
        }
    const std::array<std::array<Part, 4>, 3> rows = {{{Part::Hats, Part::Arp, Part::Lead, Part::Perc}, {Part::Snare, Part::Chords, Part::Perc, Part::Pad}, {Part::Kick, Part::Bass, Part::Pad, Part::Chords}}};
    for (size_t k = 0; k < rows.size(); ++k)
        for (const Part part : rows[k]) {
            const PartPlan* x = p.find(part);
            if (!x || best >= x->notes.size() || x->notes[best].empty()) continue;
            for (const Note& n : x->notes[best]) {
                if (n.start >= p.barTicks()) continue;
                const int at = std::min(out.steps - 1, n.start * out.steps / p.barTicks());
                float& hit = out.hits[k][size_t(at)];
                hit = std::max(hit, float(n.velocity) / 127.0f);
            }
            break;
        }
    return out;
}

uint32_t nextSeed(BeatUi& bt) {
    if (bt.seed == 0) bt.seed = std::random_device{}() | 1u;
    bt.seed = bt.seed * 1664525u + 1013904223u;
    return bt.seed >> 8 | 1u;
}

// ---- Hacer las ideas ----

void next(App& app);

void start(App& app, BeatIdea& d) {
    d.state = State::Making;
    BuildOptions o;
    o.sampleRate = app.hasProject_ ? app.project_.sampleRate : app.settings_.sampleRate;
    o.listen = true;
    const int id = d.id;
    heavy::beat(app, "Creando «" + d.plan.title + "»", d.request, o, kColumns, d.cancel, d.progress, [&app, id](std::shared_ptr<remote::Beat> b) {
        if (BeatIdea* const x = app.bt_->find(id)) {
            b->build.plan.title = x->plan.title;
            x->readyAt = ImGui::GetTime();
            x->build = std::shared_ptr<BeatBuild>(b, &b->build);
            x->error = b->build.error;
            x->heard = b->heard;
            x->wave = b->wave;
            x->state = b->build.ok ? State::Ready : State::Failed;
            if (b->build.ok && beatui::ai::maker(app) != beatui::ai::Maker::Surge) beatui::ai::play(app, id, -1, 0, false, true);
        }
        next(app);
    }, [&app, id](const std::string& why) {
        if (BeatIdea* const x = app.bt_->find(id)) x->state = State::Failed, x->error = why;
        next(app);
    });
}

void next(App& app) {
    auto& bt = *app.bt_;
    for (const BeatIdea& d : bt.ideas)
        if (d.state == State::Making) return;
    for (BeatIdea& d : bt.ideas)
        if (d.state == State::Waiting) return start(app, d);
}

BeatIdea ideaOf(BeatUi& bt, const BeatRequest& r, bool toSong) {
    BeatIdea d;
    d.id = bt.nextId++;
    d.batch = bt.batch;
    d.request = r;
    d.plan = beat::compose(r);
    if (const int n = ++bt.named[d.plan.title]; n > 1) d.plan.title += " " + std::to_string(n);  // dos ideas no se llaman igual
    d.shape = shapeOf(d.plan, kColumns);
    d.toSong = toSong;
    return d;
}

// Es la que tiene ahora la canción (y no la que se puso: se puede haber deshecho).
bool inSong(const App& app, const BeatIdea& d) {
    BeatRequest now;
    return app.hasProject_ && d.build && currentRequest(app.project_, now) && now == d.build->plan.request;
}

// Quita las más viejas que sobran. La que suena, las que se están haciendo y las 'fresh' primeras, que se acaban de pedir, no se tocan.
void trim(App& app, size_t fresh = 0) {
    auto& ideas = app.bt_->ideas;
    for (size_t k = ideas.size(); k-- > fresh && ideas.size() > kMaxIdeas;) {
        if (ideas[k].state == State::Making || ideas[k].ai.making || app.previewPath_ == beatui::tagOf(ideas[k])) continue;
        if (ideas[k].ai.asked) std::erase_if(app.bt_->ai.queue, [&](const auto& a) { return a.idea == ideas[k].id; });   // la IA aún no ha empezado con ella
        BeatIdea old = ideas[k];
        old.ai = AiState();
        const bool keep = old.state == State::Ready && !inSong(app, old);
        ideas.erase(ideas.begin() + long(k));
        if (!keep) continue;
        // El sonido ocupa; la receta no. Con ella vuelve a salir igual.
        old.state = State::Waiting;
        old.build.reset();
        old.heard.reset();
        old.wave.clear();
        old.takes.clear();
        old.take = -1;
        old.lookAt = 0;
        old.progress = std::make_shared<std::atomic<double>>(0.0);
        old.cancel = std::make_shared<std::atomic<bool>>(false);
        app.dropToasts("idea");
        app.offer("Para hacer sitio se ha quitado la idea más antigua, «" + old.plan.title + "».", {{"Recuperarla", [&app, old] {
            auto& now = app.bt_->ideas;
            if (app.bt_->find(old.id)) return;
            now.insert(now.begin(), old);
            trim(app);
            next(app);
        }}}, kViolet, 14);
        app.toasts_.back().tag = "idea";
    }
}

// ---- La voz que ya hay ----

constexpr double kFactoryBpm = 120;   // el de un proyecto recién hecho: si sigue ahí, nadie ha dicho a qué va la canción

// Qué falta por saber de la voz para hacerle una base. Lo que puso la importación por su cuenta no vale más que escucharla.
struct Unknown {
    bool tempo = false, key = false;
    bool any() const { return tempo || key; }
};
Unknown unknown(const App& app, const BeatRequest& r) {
    const Project& p = app.project_;
    if (!app.hasProject_ || !p.song.empty() || loneVoice(p).empty()) return {};
    BeatRequest now;
    if (currentRequest(p, now)) return {};   // ya tiene una base: la voz va con ella
    const bool tempo = std::fabs(p.bpm - kFactoryBpm) < 0.01 || (p.heardBpm > 0 && std::fabs(p.bpm - p.heardBpm) < 0.01);
    return {r.bpm <= 0 && tempo, r.key < 0 && (p.key.empty() || p.key == p.heardKey)};
}
// La canción es una voz (con su base o sin ella): una instrumental nueva se hace a su medida.
bool forVoice(const App& app) { return app.hasProject_ && app.project_.song.empty() && !loneVoice(app.project_).empty(); }
std::string voicePrint(const Project& p) {
    const Track* const t = p.findTrack(loneVoice(p));
    std::string s = t ? t->id : std::string();
    if (t)
        for (const Clip& c : t->clips) s += "|" + c.mediaId + "," + std::to_string(c.start) + "," + std::to_string(c.offset) + "," + std::to_string(c.length) + (c.muted ? "m" : "");
    return s;
}

// La oye entera y por mitades, y al acabar sigue con 'then'. Si ya se sabe, sigue ahora mismo.
void hearVoice(App& app, Cancel cancel, Progress progress, std::function<void()> then) {
    auto& v = app.bt_->singer;
    const std::string print = voicePrint(app.project_);
    if (then) v.then.push_back(std::move(then));
    if (v.listening) return;
    if (v.of == print && v.known) {
        for (const auto& next : std::exchange(v.then, {})) next();
        return;
    }
    v.of = print, v.known = false, v.listening = true;
    v.pace = {}, v.key = -1, v.mode = 0, v.hits.clear(), v.voice = true;
    const Project solo = vocal::rawSoloProject(app.project_, loneVoice(app.project_));
    int64_t from = INT64_MAX, end = 0;
    for (const Clip& c : solo.findTrack(loneVoice(app.project_))->clips)
        if (!c.muted) from = std::min(from, c.start), end = std::max(end, c.end());
    TrackSlots slots;
    const std::shared_ptr<RenderGraph> graph = buildRenderGraph(solo, app.pool_, slots);
    const int64_t to = std::min(end, from + int64_t(90) * solo.sampleRate);   // con minuto y medio basta
    v.from = double(from) / solo.sampleRate;
    const Track* const mine = app.project_.findTrack(loneVoice(app.project_));
    const bool named = mine && isVocalRole(ear::roleOf(*mine));   // se llama «Voz»: no hay que adivinarlo
    const auto finish = [&app, print, cancel] {
        auto& v = app.bt_->singer;
        v.listening = false;
        v.known = v.of == print && !cancel->load();
        for (const auto& next : std::exchange(v.then, {})) next();
    };
    const auto failed = [finish](const std::string&) { finish(); };   // sin saberlo, se pregunta
    heavy::voice(app, "Escuchando tu voz", graph, from, to, nullptr, {}, cancel, progress, [=, &app](std::shared_ptr<AudioBuffer> raw, std::shared_ptr<remote::VoiceHeard> heard) {
        if (!raw || !heard || cancel->load()) return finish();
        auto& v = app.bt_->singer;
        if (heard->report.ok && heard->report.keyOk) v.key = heard->report.key, v.mode = heard->report.scale == int(pitch::Scale::Major) || heard->report.scale == int(pitch::Scale::MajorPentatonic) ? 1 : 2;
        const auto piece = [raw](double a, double z) {
            const auto m = std::make_shared<AudioBuffer>();
            const int64_t at = int64_t(a * double(raw->frames)), n = int64_t(z * double(raw->frames)) - at;
            m->allocate(1, n, raw->sampleRate);
            for (const auto& ch : raw->channels)
                for (int64_t i = 0; i < n; ++i) m->channels[0][size_t(i)] += ch[size_t(at + i)] / float(raw->channels.size());
            return m;
        };
        const auto whole = piece(0, 1);
        v.voice = named || vocal::soundsLikeVoice(heard->report);
        v.hits = voiceHits(whole->channels[0].data(), whole->frames, whole->sampleRate);
        const auto third = std::make_shared<std::array<analysis::TempoResult, 3>>();
        const auto done = [=, &app] {
            app.bt_->singer.pace = voicePace((*third)[0], (*third)[1], (*third)[2]);
            finish();
        };
        heavy::tempo(app, "Buscando el tempo de tu voz", whole, false, [=, &app](const remote::Heard& h) {
            (*third)[0] = h.tempo;
            heavy::tempo(app, "Buscando el tempo de tu voz", piece(0, 0.5), false, [=, &app](const remote::Heard& h) {
                (*third)[1] = h.tempo;
                heavy::tempo(app, "Buscando el tempo de tu voz", piece(0.5, 1), false, [=](const remote::Heard& h) {
                    (*third)[2] = h.tempo;
                    done();
                }, failed);
            }, failed);
        }, failed);
    }, failed);
}
// Lo que se sabe de la voz, a la petición. false: falta el tempo.
bool fitVoice(const App& app, BeatRequest& r) {
    const Unknown u = unknown(app, r);
    const auto& v = app.bt_->singer;
    if (!v.voice && app.project_.heardBpm > 0) {   // un audio que no es una voz: lo que oyó la importación
        if (r.bpm <= 0) r.bpm = app.project_.bpm, r.fixedBpm = true;
        return true;
    }
    if (u.key && v.key >= 0) {
        r.key = v.key, r.fixedKey = true;
        if (r.mode == 0) r.mode = v.mode, r.fixedMode = true;
    }
    if (u.tempo && v.pace.sure) r.bpm = paceFor(v.pace.bpm, r.genre), r.fixedBpm = true;
    return r.bpm > 0 || !u.tempo;
}
// Los tempos entre los que elegir: lo que se ha creído oír y el que tiene puesto el proyecto.
std::vector<double> paces(const App& app, Genre g) {
    std::vector<double> v;
    for (double x : app.bt_->singer.pace.maybe)
        if (const double y = std::round(paceFor(x, g)); std::find(v.begin(), v.end(), y) == v.end() && v.size() < 3) v.push_back(y);
    if (std::find(v.begin(), v.end(), kFactoryBpm) == v.end()) v.push_back(kFactoryBpm);
    return v;
}
std::string unclear(const App& app) {
    const auto& maybe = app.bt_->singer.pace.maybe;
    std::string s = std::string("No oigo claro a qué tempo va ") + (app.bt_->singer.voice ? "tu voz" : "lo que has puesto");
    for (size_t i = 0; i < std::min<size_t>(2, maybe.size()); ++i) s += (i ? " o " : ": puede ser ") + bpmText(maybe[i]);
    return s + (maybe.empty() ? ". " : " BPM. ");
}
// Lo mismo para la ventana: qué se sabe, qué se está oyendo y qué hay que preguntar.
struct Singing {
    bool lone = false, wait = false, ask = false;   // una voz sola; todavía se la está oyendo; no está claro a qué tempo va
    double bpm = 0;
    std::string says;
};
Singing singing(App& app, const BeatRequest& r) {
    Singing s;
    const Unknown u = unknown(app, r);
    s.lone = unknown(app, {}).tempo;
    if (!forVoice(app)) return s;
    auto& v = app.bt_->singer;
    const bool known = v.known && v.of == voicePrint(app.project_);
    if (!known && !v.listening) hearVoice(app, std::make_shared<std::atomic<bool>>(false), std::make_shared<std::atomic<double>>(0.0), nullptr);
    if ((s.wait = !known)) return s.says = "Estoy escuchando tu voz, para hacerla a su medida.", s;
    if (!v.voice && app.project_.heardBpm > 0) return s.lone = false, s;   // no es una voz: manda lo que oyó la importación
    s.ask = u.tempo && !v.pace.sure;
    if (s.lone && v.pace.sure) s.bpm = paceFor(v.pace.bpm, r.genre);
    if (s.ask) return s.says = unclear(app) + "Elige uno o escribe los BPM:", s;
    if (u.tempo) s.says = "Tu voz va a " + bpmText(s.bpm) + " BPM";
    if (u.key && v.key >= 0) s.says += (s.says.empty() ? "Tu voz va en " : " y en ") + pitch::keyName(v.key, v.mode == 1 ? pitch::Scale::Major : pitch::Scale::Minor);
    if (!s.says.empty()) s.says += ": la instrumental se hace así.";
    if (!app.bt_->atCursor && r.seconds <= 0 && r.bars <= 0 && !r.loop && r.sections.empty()) s.says += (s.says.empty() ? "" : " ") + std::string("Durará lo que tu voz, con una entrada delante y un final.");
    if (u.key && v.key < 0) s.says += (s.says.empty() ? "" : " ") + std::string("No oigo claro en qué tono cantas: elígelo tú si lo sabes.");
    return s;
}
// ---- La base a la medida de la voz ----

std::vector<std::string> voicesOf(const Project& p) {
    std::vector<std::string> v;
    for (const Track& t : p.tracks)
        if (!t.isInstrument() && !t.clips.empty() && isVocalRole(ear::roleOf(t))) v.push_back(t.id);
    if (const std::string lone = loneVoice(p); v.empty() && !lone.empty()) v.push_back(lone);
    return v;
}
moves::Span sungSpan(const App& app) {   // de la primera sílaba a la última, entre todas las voces
    Project p = app.project_;
    const std::vector<std::string> who = voicesOf(p);
    std::erase_if(p.tracks, [&](const Track& t) { return std::find(who.begin(), who.end(), t.id) == who.end(); });
    for (Track& t : p.tracks) t.mute = false;
    return moves::audible(p, app.pool_);
}

// Dónde entra la voz, en segundos de la canción: el uno del compás más cercano a su primera sílaba.
struct Entry {
    bool on = false, sure = false;
    bool grid = false;     // ya va con los compases de la canción
    double barAt = 0;      // el uno
    double end = 0;        // y cuándo acaba de cantar
    int room = 0;          // los compases que tiene delante, si va con ellos
};
Entry entryOf(const App& app, double bpm, int num, int den) {
    Entry e;
    if (!forVoice(app) || bpm <= 0) return e;
    const Project& p = app.project_;
    const moves::Span sound = sungSpan(app);
    if (sound.to <= sound.from) return e;
    e.on = true;
    e.end = double(sound.to) / p.sampleRate;
    const auto& v = app.bt_->singer;
    const double first = double(sound.from) / p.sampleRate, beat = 60 / bpm, bar = beat * 4 * num / den;
    const VoiceBeat heard = v.known && v.of == voicePrint(p) ? voiceBeat(v.hits, bpm, std::max(1, 4 * num / den)) : VoiceBeat();
    // Grabada con el metrónomo de la canción: sus compases son los buenos.
    const double zero = p.beat.empty() ? 0 : double(p.beat.start) / p.sampleRate;
    if (std::fabs(p.bpm - bpm) < 0.01 && (heard.ok ? std::fabs(std::remainder(v.from + heard.at - zero, beat)) < 0.05 : !unknown(app, {}).tempo)) {
        e.grid = e.sure = true;
        e.room = int(std::floor((first - zero) / bar + 0.45));
        e.barAt = zero + e.room * bar;
        e.on = e.room >= 0 && e.room <= 16;   // si la ha puesto en mitad de la canción, está donde tiene que estar
        return e;
    }
    e.sure = heard.ok && heard.sure;
    e.barAt = heard.ok ? v.from + heard.barAt : v.pace.sure ? v.from + v.pace.beatAt : first;
    if (!heard.ok && v.pace.sure) e.barAt += std::round((first - e.barAt) / beat) * beat;
    return e;
}
// Una base para una voz dura lo que la voz, con una entrada y un final, si no se ha pedido otra cosa.
void sizeForVoice(const App& app, BeatRequest& r) {
    if (r.seconds > 0 || r.bars > 0 || r.loop || !r.sections.empty() || !app.bt_->singer.voice) return;
    const BeatPlan plan = beat::compose(r);   // el tempo y el compás que le tocan
    const Entry e = entryOf(app, plan.bpm, plan.num, plan.den);
    if (!e.on) return;
    r.bpm = plan.bpm;
    formForVoice(r, int(std::ceil((e.end - e.barAt) * plan.bpm / 60 * plan.den / plan.num / 4 - 0.3)), e.room >= 2 ? e.room : 0);   // si ya había dejado compases delante, esa es la entrada
}

// Mueve lo que hay grabado, con todo lo suyo. Lo que se saldría por el principio se recorta: es el silencio de antes de cantar.
void moveOwn(Project& p, int64_t by) {
    const auto ours = [&](const Track& t) { return std::any_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == t.id; }); };
    for (Track& t : p.tracks) {
        if (ours(t)) continue;
        for (Clip& c : t.clips) {
            c.start += by;
            if (const int64_t cut = std::min(-c.start, c.length - 1); cut > 0) c.offset += cut, c.length -= cut, c.start = 0, c.fadeIn = 0;
        }
        for (AutoPoint& q : t.volumeAuto) q.pos = std::max<int64_t>(0, q.pos + by);
        for (ParamLane& l : t.paramAuto)
            for (AutoPoint& q : l.points) q.pos = std::max<int64_t>(0, q.pos + by);
    }
    for (LyricLine& l : p.lyrics)
        if (l.time >= 0) l.time = std::max<int64_t>(0, l.time + by);
    for (Marker& m : p.markers)
        if (std::find(p.beat.markerIds.begin(), p.beat.markerIds.end(), m.id) == p.beat.markerIds.end()) m.position = std::max<int64_t>(0, m.position + by);
}
// Lo que se sabía de la voz sigue valiendo si solo se ha movido.
void followVoice(App& app, const std::string& before, int64_t by) {
    auto& v = app.bt_->singer;
    if (v.known && v.of == before) v.of = voicePrint(app.project_), v.from += double(by) / app.project_.sampleRate;
}

void offerNudge(App& app, const std::string& why) {
    app.dropToasts("voz a tiempo");
    const auto by = [&app](int n) { return [&app, n] { std::string said; if (!beatui::nudgeVoice(app, n, said)) app.toast(said, kYellow, 6); }; };
    app.offer(why, {{"Una semicorchea antes", by(-1)}, {"Una semicorchea después", by(1)}}, kCyan, 45);
    app.toasts_.back().tag = "voz a tiempo";
}

void create(App& app) {
    auto& bt = *app.bt_;
    const ParsedRequest q = parseRequest(bt.text, nullptr, nextSeed(bt));
    if (q.kind == RequestKind::Nothing) return app.toast(q.summary(), kYellow, 8);
    BeatRequest r = q.request;
    const bool toSong = bt.toSong && app.hasProject_ && hasOwnMaterial(app.project_);
    if (toSong) {
        if (!fitVoice(app, r)) return app.toast(unclear(app) + "Dime sus BPM antes de crearla.", kYellow, 8);
        if (r.bpm <= 0 || !unknown(app, {}).tempo) r.bpm = app.project_.bpm;   // con una voz sola, los BPM que se escriben son los suyos
        r.fixedBpm = true;
        int key = 0;
        pitch::Scale scale = pitch::Scale::Minor;
        if (r.key < 0 && !app.project_.key.empty() && pitch::parseKey(app.project_.key, key, scale)) r.key = key, r.mode = scale == pitch::Scale::Major ? 1 : 2, r.fixedKey = r.fixedMode = true;
        if (!bt.atCursor && forVoice(app)) sizeForVoice(app, r);
    }
    std::vector<BeatIdea> fresh;
    ++bt.batch;
    for (const BeatRequest& x : proposals(r, std::clamp(q.count > 1 ? q.count : bt.count, 1, 3))) fresh.push_back(ideaOf(bt, x, toSong));
    // Los barridos y el ambiente no son una instrumental.
    const auto sounds = [](const BeatPlan& p) { return std::any_of(p.parts.begin(), p.parts.end(), [](const PartPlan& x) { return x.part != Part::Fx && x.part != Part::Ambience; }); };
    for (const BeatIdea& d : fresh)
        if (!sounds(d.plan)) return app.toast("Con todo lo que has quitado no queda nada que suene. Deja al menos la batería, el bajo o la melodía.", kYellow, 8);
    // Lo que estaba en cola y no se había empezado ya no hace falta.
    std::erase_if(bt.ideas, [](const BeatIdea& d) { return d.state == State::Waiting || d.state == State::Failed; });
    bt.ideas.insert(bt.ideas.begin(), fresh.begin(), fresh.end());
    bt.face = 1;
    trim(app, fresh.size());
    next(app);
}

void another(App& app, int id) {
    auto& bt = *app.bt_;
    const BeatIdea* const d = bt.find(id);
    if (!d) return;
    const ParsedRequest q = parseRequest("otra parecida", &d->request, nextSeed(bt));
    ++bt.batch;
    const BeatIdea fresh = ideaOf(bt, q.request, d->toSong);
    const size_t at = size_t(d - bt.ideas.data());
    bt.ideas.insert(bt.ideas.begin() + long(at), fresh);
    trim(app, at + 1);
    next(app);
}

// ---- Meterla en la canción ----

// Lo que va con la instrumental en el mismo paso de deshacer.
struct Along {
    double bpm = 0;       // la canción entera pasa a este tempo, con lo grabado estirado y en su compás
    int key = -1, mode = 0, by = 0;   // y la instrumental, a este tono, con las notas que tenga
    Entry voice;          // la voz va detrás de la entrada de la instrumental
    bool beside = false;  // la instrumental no empieza al principio: la voz solo se arrima al tiempo más cercano
};
Along besideVoice(const App& app, const BeatPlan& plan, bool atCursor) {
    Along a;
    a.voice = entryOf(app, plan.bpm, plan.num, plan.den);
    a.beside = atCursor;
    return a;
}
void faster(App& app, double bpm) {
    const double k = app.project_.bpm / bpm;
    beat::retime(app.project_, bpm);
    clips::scaleAudio(app, k);
}

bool place(App& app, const BeatBuild& b, const ApplyOptions& o, const std::string& label, Along along = {}) {
    const double was = app.project_.bpm;
    Project copy = app.project_;  // se prueba en una copia: si no se puede, no ha cambiado nada
    ApplyResult r;
    std::string error;
    if (along.bpm > 0) beat::retime(copy, along.bpm);
    if (along.key >= 0) beat::rekey(copy, along.key, along.mode, along.by, &app.pool_);
    if (!apply(copy, b, o, r, error)) {
        app.toast(error, kRed, 8);
        return false;
    }
    app.beginEdit(label);
    // Un proyecto recien abierto y sin nombre toma el de la idea: es el que se propone al guardar.
    if (app.projectFile_.empty() && copy.name == Project().name && !hasOwnMaterial(app.project_)) copy.name = b.plan.title;
    app.project_ = std::move(copy);
    if (along.bpm > 0) clips::scaleAudio(app, was / along.bpm);
    std::string voice;
    if (along.voice.on) {
        Project& p = app.project_;
        const double sr = p.sampleRate, beat = p.samplesPerBeat(), at = along.voice.barAt * sr;
        const int intro = !b.plan.sections.empty() && b.plan.sections[0].kind == SectionKind::Intro ? b.plan.sections[0].bars : 0;
        const double to = double(p.beat.start) + intro * p.samplesPerBar();
        const int64_t by = std::llround(along.beside ? -std::remainder(at - double(p.beat.start), beat) : to - at);
        if (std::llabs(by) > std::llround(0.035 * sr)) {
            const std::string before = voicePrint(p);
            moveOwn(p, by);
            followVoice(app, before, by);
        }
        if (!along.beside) voice = intro ? "Tu voz entra en el compás " + std::to_string(int(std::lround(double(p.beat.start) / p.samplesPerBar())) + intro + 1) + ", detrás de la entrada." : "Tu voz entra con la música.";
        if (Track* const t = p.findTrack(loneVoice(p)); t && t->role == TrackRole::Other && app.bt_->singer.voice && app.bt_->singer.known) t->role = TrackRole::LeadVocal;   // se la ha reconocido al oírla
    }
    if (b.plan.request.loop && o.only.empty()) {  // un bucle se oye dando vueltas
        Project& p = app.project_;
        p.loopStart = p.beat.start;
        p.loopEnd = p.beat.start + int64_t(double(b.plan.bars()) * p.samplesPerBar() + 0.5);
        p.loopEnabled = true;
    }
    app.endEdit();
    if (along.bpm > 0) app.seek(std::llround(double(app.engine_.position()) * was / along.bpm));   // el cursor sigue en su compás
    app.selectedClip_.clear();
    app.multiSel_.clear();
    if (!r.trackIds.empty()) app.selectedTrack_ = r.trackIds.front();
    for (const std::string& n : b.notes) app.toast(n, kText2, 7);
    for (const std::string& n : r.notes) app.toast(n, kText2, 8);
    if (!voice.empty() && along.voice.sure) app.toast(voice, kText2, 8);
    if (along.voice.on && !along.voice.sure) offerNudge(app, voice + (voice.empty() ? "" : " ") + "No oigo claro en qué golpe se apoya: si suena adelantada o atrasada, muévela.");
    return true;
}

void useIdea(App& app, int id) {
    auto& bt = *app.bt_;
    BeatIdea* const d = bt.find(id);
    if (!d || d->state != State::Ready || !d->build) return;
    app.stopPreview();
    if (!app.hasProject_) app.newUntitledProject();
    if (!app.project_.song.empty()) {   // la canción se queda con su letra y su forma, y cambia de música
        app.openSong();
        return songui::changeMusic(app, d->request, d->take >= 0 && d->take < int(d->takes.size()));
    }
    ApplyOptions o;
    o.at = bt.atCursor && hasOwnMaterial(app.project_) ? app.engine_.position() : 0;  // sin nada grabado, la casilla ni se ve
    // Hecha al tempo de la canción no hay nada que cambiarle; al de una voz que no lo tenía puesto, sí.
    o.setTempoAndKey = !(hasOwnMaterial(app.project_) && d->toSong && std::fabs(d->plan.bpm - app.project_.bpm) < 0.01);
    if (!place(app, *d->build, o, "Crear instrumental", d->toSong ? besideVoice(app, d->build->plan, bt.atCursor) : Along())) return;
    const bool played = d->take >= 0 && d->take < int(d->takes.size()) && beatui::ai::use(app, d->takes[size_t(d->take)], "Con el sonido de la IA");
    if (played) bt.ai.songTakes = d->takes, bt.ai.songTake = d->take, bt.ai.songOf = app.project_.id + "\n" + app.project_.beat.recipe;
    app.backupSoon();
    app.seek(app.project_.beat.start);
    app.fitPending_ = true;
    const bool hers = played && d->takes[size_t(d->take)].freedom == musicai::kInvented;
    app.toast(hers ? "Dentro, la que ha hecho la IA. Debajo tienes la de SURGE, con cada instrumento en su pista, callada." : played ? "Dentro, tocada por la IA. Debajo tienes cada instrumento de SURGE en su pista, callado, por si quieres cambiar algo." : "Dentro, con cada instrumento en su pista. Dale a reproducir, graba encima (Ctrl+R) o pídele cambios aquí.", kGreen, 9);
}

// ---- Piezas de dibujo ----


bool genreTile(App& app, Genre g, bool on, ImVec2 size) {
    const float s = app.uiScale(), r = 10 * s;
    const GenreLook& look = kGenres[int(g)];
    const BeatUi::Pattern& pat = app.bt_->patterns[size_t(g)];
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    const bool hit = ImGui::InvisibleButton(look.name, size);
    const bool over = ImGui::IsItemHovered();
    fx::tintItem(look.color);
    const float hv = fx::hoverOf(ImGui::GetItemID()), pr = fx::pressOf(ImGui::GetItemID());
    ImGui::SetItemTooltip("%s", genreAbout(g));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    fx::gradientV(dl, a, b, mix(kPanelHi, look.color, on ? 0.34f : 0.06f + 0.10f * hv), mix(kPanel, look.color, on ? 0.16f : 0.02f + 0.05f * hv), r);
    if (on) {
        fx::additive(dl);
        fx::glow(dl, a, b, 9 * s, col(look.color, 0.30f), r);
        fx::normal(dl);
    }
    dl->AddRect(a, b, on ? col(mix(look.color, 0xFFFFFF, 0.25f), 0.9f) : col(mix(kBorder, look.color, 0.55f * hv)), r, 0, on ? 1.6f * s : 1.0f);
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(a.x + 10 * s, a.y + 6 * s + pr), col(on ? kText : mix(kText2, kText, 0.45f + 0.55f * hv)), look.name);
    ImGui::PopFont();
    if (!pat.ready) return hit;
    // El compás, con una luz que lo recorre a su tempo mientras se señala.
    const float x0 = a.x + 10 * s, cw = (size.x - 20 * s) / float(pat.steps), y0 = a.y + size.y - 25 * s, rh = 6.2f * s;
    const double beat = over && !app.reducedMotion() ? std::fmod(ImGui::GetTime() * pat.bpm / 60.0 * 4.0, double(pat.steps)) : -9.0;
    if (beat >= 0) app.animating_ = true;
    for (int k = 0; k < 3; ++k)
        for (int i = 0; i < pat.steps; ++i) {
            const float v = pat.hits[size_t(k)][size_t(i)];
            const ImVec2 p(x0 + cw * float(i), y0 + rh * float(k)), q(p.x + cw - 1.3f * s, p.y + rh - 1.6f * s);
            if (v <= 0) {
                if (k == 2 || i % 4 == 0) dl->AddRectFilled(p, q, col(kText, 0.05f), 1.5f * s);
                continue;
            }
            const double since = beat - i;
            const float lit = beat >= 0 && since >= 0 && since < 2 ? float(1.0 - since / 2) : 0.0f;
            dl->AddRectFilled(p, q, col(mix(look.color, 0xFFFFFF, 0.7f * lit), 0.25f + 0.65f * v), 1.5f * s);
            if (lit > 0.05f) {
                fx::additive(dl);
                fx::glowDot(dl, ImVec2((p.x + q.x) * 0.5f, (p.y + q.y) * 0.5f), 9 * s, col(look.color, 0.55f * lit));
                fx::normal(dl);
            }
        }
    return hit;
}

// La onda de una idea con sus partes de color. Devuelve por dónde se ha pulsado (0..1), o −1.
float ideaWave(App& app, BeatIdea& d, ImVec2 size, bool playing) {
    const float s = app.uiScale();
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + size.x, a.y + size.y);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    float hit = -1;
    ImGui::InvisibleButton("##onda", size);
    const bool can = d.state == State::Ready && d.sound();
    const std::vector<float>& wave = d.shown();
    if (can && ImGui::IsItemClicked()) hit = std::clamp((ImGui::GetIO().MousePos.x - a.x) / size.x, 0.0f, 1.0f);
    const bool over = can && ImGui::IsItemHovered();
    if (over) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    if (can && d.grown < 1) {
        d.grown = app.reducedMotion() ? 1.0f : std::min(1.0f, d.grown + ImGui::GetIO().DeltaTime * 2.2f);
        app.animating_ = true;
    }
    const float labels = 15 * s, mid = a.y + labels + (size.y - labels) * 0.5f, half = (size.y - labels) * 0.5f, cw = size.x / float(kColumns);
    const double at = playing ? app.engine_.previewProgress() : d.lookAt, bars = std::max(1, d.plan.bars());
    const float doneTo = d.state == State::Making ? float(d.progress->load()) : 1.0f, ease = d.grown * d.grown * (3 - 2 * d.grown);
    size_t sec = 0;
    for (int k = 0; k < kColumns; ++k) {
        const double t = (k + 0.5) / kColumns;
        while (sec + 1 < d.plan.sections.size() && double(d.plan.sections[sec + 1].firstBar) / bars <= t) ++sec;
        const unsigned c = d.plan.sections.empty() ? kViolet : sectionColor(d.plan.sections[sec].kind);
        const float shape = d.shape.empty() ? 0.1f : d.shape[size_t(k)], real = wave.size() == size_t(kColumns) ? wave[size_t(k)] : shape;
        const float v = std::max(0.03f, shape + (real - shape) * ease);
        const bool past = (playing || d.lookAt > 0) && t <= at;
        float alpha = can ? (past ? 1.0f : 0.42f) : 0.16f;
        if (!can && d.state == State::Making && t <= doneTo) alpha = 0.55f;
        const float x = a.x + cw * float(k);
        dl->AddRectFilled(ImVec2(x, mid - half * v), ImVec2(x + std::max(1.0f, cw - 1.2f * s), mid + half * v), col(past ? mix(c, 0xFFFFFF, 0.18f) : c, alpha), 1.2f * s);
    }
    // Nombres de las partes, donde caben.
    ImFont* const font = fonts().regular;
    const float fs = ImGui::GetFontSize() * 0.80f;
    for (size_t i = 0; i < d.plan.sections.size(); ++i) {
        const SectionPlan& x = d.plan.sections[i];
        const float x0 = a.x + size.x * float(x.firstBar / bars), x1 = a.x + size.x * float((x.firstBar + x.bars) / bars);
        if (i > 0) dl->AddLine(ImVec2(x0, a.y + labels), ImVec2(x0, b.y), col(kText, 0.10f));
        const ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0, x.name.c_str());
        if (ts.x + 4 * s < x1 - x0) dl->AddText(font, fs, ImVec2(x0 + 2 * s, a.y - 1 * s), col(mix(kText2, sectionColor(x.kind), 0.45f)), x.name.c_str());
    }
    if (playing || (d.lookAt > 0 && can)) {
        const float x = a.x + size.x * float(at);
        dl->AddRectFilled(ImVec2(x - 0.8f * s, a.y + labels - 2 * s), ImVec2(x + 0.8f * s, b.y + 1 * s), col(kText, playing ? 0.95f : 0.5f));
        if (playing) {
            fx::additive(dl);
            fx::glowDot(dl, ImVec2(x, mid), 16 * s, col(kVioletHi, 0.55f));
            fx::normal(dl);
        }
    }
    if (over) {
        const float x = std::clamp(ImGui::GetIO().MousePos.x, a.x, b.x);
        dl->AddLine(ImVec2(x, a.y + labels), ImVec2(x, b.y), col(kText, 0.35f));
        const double t = (x - a.x) / size.x;
        const char* name = "";
        for (const SectionPlan& z : d.plan.sections)
            if (double(z.firstBar) / bars <= t) name = z.name.c_str();
        ImGui::SetTooltip("%s  %s", clock(t * d.plan.seconds()).c_str(), name);
    }
    return hit;
}

enum class Act { None, Use, Again };

Act ideaCard(App& app, BeatIdea& d, float w) {
    Act act = Act::None;
    const bool ph = phone::on();  // más alta: los botones, abajo, y el nombre con todo el ancho
    const float s = app.uiScale(), extra = beatui::ai::rowHeight(app, d), body = (ph ? 184 : 126) * s, h = body + extra, r = 12 * s, pad = 12 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    const bool playing = app.previewPath_ == beatui::tagOf(d) && app.engine_.previewActive(), can = d.state == State::Ready && d.sound();
    ImGui::PushID(d.id);
    ImGui::SetNextItemAllowOverlap();
    ImGui::Dummy(ImVec2(w, h));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const unsigned c = kGenres[int(d.request.genre)].color;
    fx::gradientV(dl, a, b, mix(kPanelHi, c, playing ? 0.22f : 0.08f), mix(kPanel, c, playing ? 0.10f : 0.02f), r);
    if (playing || d.state == State::Making) fx::rgbBorder(dl, a, b, r, 1.5f * s, 4 * s, 8 * s, playing ? 1.0f : 0.65f);
    const auto& song = app.bt_->ai;
    const bool mine = inSong(app, d), ai = mine && beat::hasAi(app.project_), used = mine && (d.take < 0 ? !ai : ai && song.songTake == d.take && song.songTakes.size() == d.takes.size());
    if (!playing && d.state != State::Making) dl->AddRect(a, b, col(used ? kGreen : kBorder, used ? 0.7f : 1.0f), r);

    // Oír, o cómo va.
    const float d0 = (ph ? 46 : 38) * s;
    const ImVec2 o(a.x + pad + d0 * 0.5f, a.y + pad + d0 * 0.5f);
    const auto listen = [&](double from) {
        app.engine_.pause();
        app.previewBuffer(d.sound(), beatui::tagOf(d), d.plan.request.loop, from);
    };
    if (can) {
        ImGui::SetCursorScreenPos(ImVec2(o.x - d0 * 0.5f, o.y - d0 * 0.5f));
        if (ImGui::InvisibleButton("##oir", ImVec2(d0, d0))) {
            if (playing) d.lookAt = app.engine_.previewProgress(), app.stopPreview();
            else listen(d.lookAt > 0.985 ? 0.0 : d.lookAt);
        }
        const float hv = fx::hoverOf(ImGui::GetItemID());
        ImGui::SetItemTooltip("%s", playing ? "Pausar" : "Oír");
        fx::additive(dl);
        fx::glowDot(dl, o, d0 * (0.75f + 0.25f * hv), col(c, playing ? 0.55f : 0.18f + 0.3f * hv));
        fx::normal(dl);
        dl->AddCircleFilled(o, d0 * 0.5f, col(mix(c, 0x000000, 0.12f), 0.75f + 0.25f * hv), 40);
        drawIcon(dl, playing ? Icon::Pause : Icon::Play, o, 17 * s, col(0xFFFFFF));
    } else if (d.state == State::Failed) {
        drawIcon(dl, Icon::Warning, o, 22 * s, col(kYellow));
    } else {
        progressRing(dl, o, d0 * 0.48f, 3 * s, d.state == State::Making ? d.progress->load() : 0.0);
    }

    // Botones de la derecha.
    const float likeW = ph ? buttonWidth("Otra parecida") : 0, bh = (ph ? 44 : 30) * s, use = ph ? w - 2 * pad - 8 * s - likeW : 98 * s, by = ph ? a.y + body - pad - bh : a.y + pad + 3 * s;
    float right = b.x - pad;
    if (can) {
        ImGui::SetCursorScreenPos(ImVec2(right - use, by));
        // Aquí mismo estaba la ✕ de cancelar: quien iba a pulsarla justo al acabar no quiere esto.
        if (primaryButton(used ? "Puesta" : "Usar esta", ImVec2(use, bh)) && ImGui::GetTime() - d.readyAt > 0.7) act = Act::Use;
        ImGui::SetItemTooltip("%s", app.hasProject_ && !app.project_.beat.empty() ? "La mete en la canción en lugar de la instrumental que hay. Se puede deshacer."
                                                                                : "La mete en la canción con cada instrumento en su pista.");
        ImGui::SameLine(0, 0);
        ImGui::SetCursorScreenPos(ph ? ImVec2(a.x + pad, by) : ImVec2(right - use - 6 * s - bh, by));
        if (ph ? sideButton("Otra parecida", likeW) : iconButton("otra", Icon::Loop, bh, false, false, "Otra parecida: los mismos sonidos con otras notas")) act = Act::Again;
        if (!ph) right -= use + 12 * s + bh;
    } else {
        ImGui::SetCursorScreenPos(ImVec2(right - bh, a.y + pad + 3 * s));
        if (iconButton("fuera", Icon::Cross, bh, false, false, d.state == State::Failed ? "Quitar" : "Cancelar")) {
            d.cancel->store(true);
            if (d.state != State::Making) d.id = -d.id;  // se quita al acabar el dibujo
        }
        right -= bh + 6 * s;
    }

    const float x = o.x + d0 * 0.5f + 11 * s, tw = right - x - 6 * s, lh = ImGui::GetTextLineHeight();
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(x, a.y + pad + 1 * s), col(kText), fitText(d.plan.title.c_str(), tw).c_str());
    ImGui::PopFont();
    std::string line = std::string(kGenres[int(d.request.genre)].name) + " · " + bpmText(d.plan.bpm) + " BPM · " + d.plan.keyText() + " · " +
                       (d.plan.request.loop ? std::to_string(d.plan.bars()) + " compases" : clock(d.plan.seconds()));
    if (d.state == State::Waiting && !ph) line = "En cola · " + line;
    if (ph && !can && d.state != State::Failed) {  // donde irán los botones
        const char* const now = d.state == State::Making ? "Haciéndola: en cuanto esté, se oye aquí." : "En cola: empieza al acabar la otra.";
        dl->AddText(ImVec2(a.x + (w - ImGui::CalcTextSize(now).x) * 0.5f, by + (bh - ImGui::GetTextLineHeight()) * 0.5f), col(kText2), now);
    }
    if (d.state == State::Failed) line = d.error;
    dl->AddText(ImVec2(x, a.y + pad + 3 * s + lh), col(d.state == State::Failed ? kYellow : kText2), fitText(line.c_str(), tw).c_str());
    const std::string chords = d.plan.chordsText();
    if (d.state != State::Failed && !chords.empty()) dl->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.86f, ImVec2(x, a.y + pad + 5 * s + 2 * lh), col(kTextOff), fitText(chords.c_str(), tw).c_str());

    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, a.y + (ph ? 70 : 68) * s));
    if (const float at = ideaWave(app, d, ImVec2(w - 2 * pad, ph ? 50 * s : body - 68 * s - 9 * s), playing); at >= 0) {
        d.lookAt = at;
        if (playing) app.engine_.seekPreview(at);
        else listen(at);
    }
    if (playing && app.previewPath_ == beatui::tagOf(d)) d.lookAt = app.engine_.previewProgress();  // recién pausada, se queda donde estaba
    if (extra > 0) {
        ImGui::SetCursorScreenPos(ImVec2(a.x + pad, a.y + body - 2 * s));
        beatui::ai::row(app, d, w - 2 * pad);
    }
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
    return act;
}


// ---- Las dos pestañas ----

const char* const kExamples[] = {"trap a 140 en fa menor", "reggaetón romántico con guitarra", "balada solo a piano", "drill agresivo sin melodía", "bucle de 8 compases de R&B"};

void surprise(BeatUi& bt) {
    const auto pick = [&](size_t n) { return size_t(nextSeed(bt) >> 5) % n; };
    const Genre g = Genre(pick(size_t(Genre::Count)));
    std::string t = withMood(withGenre("", g), kMoods[pick(IM_ARRAYSIZE(kMoods))].mood);
    const size_t first = pick(IM_ARRAYSIZE(kSounds) - 1);
    t = withSound(t, kSounds[first].sound, true);
    if (pick(2)) t = withSound(t, kSounds[(first + 1 + pick(IM_ARRAYSIZE(kSounds) - 2)) % (IM_ARRAYSIZE(kSounds) - 1)].sound, true);
    bt.text = t;
}

void phraseBox(App& app) {
    auto& bt = *app.bt_;
    const float s = app.uiScale();
    if (ImGui::IsWindowAppearing() && mayFocus()) ImGui::SetKeyboardFocusHere();  // se abre y se escribe
    const bool ph = phone::on();  // alli los ejemplos van dentro del cuadro: ocupaban media pantalla
    if (inputPhrase("##frase", &bt.text, ImVec2(-1, 66 * s), ph ? "Dime cómo la quieres: trap a 140 en fa menor,\nreggaetón romántico con guitarra..." : "Dime cómo la quieres, con tus palabras")) create(app);
    if (bt.text != bt.readText) {
        bt.readText = bt.text;
        bt.read = parseRequest(bt.text, nullptr, 1);
        BuildOptions o;
        o.listen = true;
        bt.seconds = bt.read.kind == RequestKind::Nothing ? 0 : estimateBuildSeconds(bt.read.request, o);
    }
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (bt.text.empty() && ph) {
        ImGui::Dummy(ImVec2(0, ImGui::GetTextLineHeight() + 4 * s));
    } else if (bt.text.empty()) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("Por ejemplo");
        for (const char* e : kExamples) {
            flow(chipWidth(e, s), 6 * s);
            if (chip(e, false, kViolet, s)) bt.text = e;
        }
    } else {
        // Con una canción empezada manda su tempo, aunque se haya escrito otro.
        const bool song = bt.toSong && app.hasProject_ && hasOwnMaterial(app.project_) && !unknown(app, {}).tempo;   // con una voz sola, el tempo de fábrica no es el suyo
        ParsedRequest q = bt.read;
        if (song)
            for (std::string& u : q.understood)
                if (u.rfind("Tempo", 0) == 0) u = "Tempo: " + bpmText(app.project_.bpm) + " BPM, el de tu canción";
        understood(q, s);
    }
    // El mismo hueco con ejemplos y sin ellos: si no, al pulsar un botón los demás se moverían de sitio.
    const float used = ImGui::GetCursorScreenPos().y - at.y;
    if (bt.text.empty()) bt.headRoom = used;
    else if (used < bt.headRoom) ImGui::Dummy(ImVec2(0, bt.headRoom - used - ImGui::GetStyle().ItemSpacing.y));
    for (const std::string& t : bt.read.warnings)
        if (!bt.text.empty()) voiceui::note(kText2, t);
}

void creating(App& app, float width) {
    auto& bt = *app.bt_;
    const float s = app.uiScale(), gap = 7 * s;
    const bool ph = phone::on();
    const float foot = ph ? phone::state().in.keyboard > 0 ? 0.0f : 86 * s : 52 * s;  // escribiendo, el teclado ya quita bastante sitio
    ImGui::BeginChild("##como", ImVec2(width, -foot));
    beatui::ai::makerBox(app, bt.read.request);
    phraseBox(app);
    const BeatRequest& r = bt.read.request;
    bool named = false;
    for (const PhrasePart& p : phraseParts(bt.text)) named = named || p.facet == Facet::Genre || p.facet == Facet::Artist;

    // Estilos: su ritmo de verdad, dibujado. Se calcula uno por fotograma para que la ventana abra al momento.
    for (size_t k = 0; k < bt.patterns.size(); ++k)
        if (!bt.patterns[k].ready) {
            bt.patterns[k] = patternOf(Genre(k));
            break;
        }
    const float avail = ImGui::GetContentRegionAvail().x;
    const int cols = std::clamp(int(avail / (100 * s)), 2, 7), total = int(Genre::Count) + 1;
    const ImVec2 tile((avail - gap * float(cols - 1)) / float(cols), 56 * s);
    for (int k = 0; k < total; ++k) {
        if (k % cols) ImGui::SameLine(0, gap);
        if (k < int(Genre::Count)) {
            const bool on = named && r.genre == Genre(k);
            if (genreTile(app, Genre(k), on, tile)) bt.text = withGenre(bt.text, Genre(k));
            continue;
        }
        const float w = tile.x * float(cols - k % cols) + gap * float(cols - k % cols - 1);
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + tile.y);
        if (ImGui::InvisibleButton("##sorpresa", ImVec2(w, tile.y))) surprise(bt);
        const float hv = fx::hoverOf(ImGui::GetItemID());
        ImGui::SetItemTooltip("Elige por ti un estilo, un ambiente y los instrumentos. Púlsalo las veces que quieras.");
        ImDrawList* dl = ImGui::GetWindowDrawList();
        fx::gradientV(dl, a, b, mix(kPanelHi, kPink, 0.05f + 0.12f * hv), mix(kPanel, kCyan, 0.05f + 0.10f * hv), 10 * s);
        fx::rgbBorder(dl, a, b, 10 * s, 1.2f * s, 3 * s, 4 * s, 0.35f + 0.5f * hv);
        ImGui::PushFont(fonts().semibold);
        const char* const t = "Sorpréndeme";
        const float tx = ImGui::CalcTextSize(t).x + 24 * s;
        const ImVec2 q(a.x + (w - tx) * 0.5f, a.y + (tile.y - ImGui::GetTextLineHeight()) * 0.5f);
        drawIcon(dl, Icon::Spark, ImVec2(q.x + 8 * s, q.y + ImGui::GetTextLineHeight() * 0.5f), 16 * s, col(mix(kPink, 0xFFFFFF, 0.3f)));
        dl->AddText(ImVec2(q.x + 24 * s, q.y), col(kText), t);
        ImGui::PopFont();
    }
    ImGui::Dummy(ImVec2(0, 1 * s));
    bool first = true;
    for (const MoodLook& m : kMoods) {
        if (!first) flow(chipWidth(m.name, s), 6 * s);
        first = false;
        const bool on = r.mood == m.mood || r.mood2 == m.mood;
        if (chip(m.name, on, m.color, s)) bt.text = withMood(bt.text, on ? Mood::None : m.mood);
    }
    ImGui::Dummy(ImVec2(0, 1 * s));
    first = true;
    for (const SoundLook& x : kSounds) {
        if (!first) flow(chipWidth(x.name, s), 6 * s);
        first = false;
        const bool on = wantsSound(r, x.sound) || (x.sound == Sound::Bass808 && r.glide);
        if (!chip(x.name, on, kCyan, s, x.sound == Sound::Bass808 ? "Una pulsación, el 808; otra, con glides; otra, fuera" : nullptr)) continue;
        if (x.sound != Sound::Bass808) bt.text = withSound(bt.text, x.sound, !on);
        else if (r.glide) bt.text = withSound(withGlide(bt.text, false), Sound::Bass808, false);
        else if (on) bt.text = withGlide(withSound(bt.text, Sound::Bass808, false), true);
        else bt.text = withSound(bt.text, Sound::Bass808, true);
    }
    const bool some = r.only || std::any_of(r.want.begin(), r.want.end(), [](Sound x) { return x < Sound::Congas; });
    flow(chipWidth("Solo estos", s), 6 * s);
    ImGui::BeginDisabled(!some);
    if (chip("Solo estos", r.only, kYellow, s, "Que no toque nadie más: «solo a piano», «solo guitarra y 808»")) bt.text = withOnly(bt.text, !r.only);
    ImGui::EndDisabled();
    flow(chipWidth("Sin melodía", s), 6 * s);
    if (chip("Sin melodía", r.noMelody, kYellow, s, "Solo ritmo y bajo")) bt.text = withoutPart(bt.text, Facet::Melody, !r.noMelody);
    flow(chipWidth("Sin batería", s), 6 * s);
    if (chip("Sin batería", r.noDrums, kYellow, s)) bt.text = withoutPart(bt.text, Facet::Drums, !r.noDrums);
    ImGui::Dummy(ImVec2(0, 1 * s));

    // Duración, tempo y tono.
    struct Length {
        const char* name;
        int seconds;
        const char* tip;
    };
    constexpr Length kLengths[] = {{"Bucle", -1, "Ocho compases que se repiten sin que se note donde se unen"}, {"1 min", 60, nullptr}, {"2 min", 120, nullptr}, {"3 min", 180, nullptr}};
    first = true;
    for (const Length& x : kLengths) {
        if (!first) ImGui::SameLine(0, 6 * s);
        first = false;
        const bool on = x.seconds < 0 ? r.loop : !r.loop && r.bars == 0 && int(r.seconds + 0.5) == x.seconds;
        if (chip(x.name, on, kBlue, s, x.tip)) bt.text = x.seconds < 0 ? withLoop(bt.text, on ? 0 : 8) : withLength(bt.text, on ? 0 : x.seconds);
    }
    const bool song = app.hasProject_ && hasOwnMaterial(app.project_);
    // Una voz sin nada debajo no va al tempo que tenga puesto el proyecto: se la escucha y, si no está claro, se pregunta.
    const Singing voice = song && bt.toSong ? singing(app, r) : Singing{};
    const bool fixed = song && bt.toSong && !voice.lone;
    const float half = ph ? (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f : 118 * s;
    if (phone::touch() && r.bpm > 0 && !fixed) {
        const char* const back = voice.lone ? "El tempo de mi voz" : "El tempo del estilo";
        flow(chipWidth(back, s), 6 * s);
        if (chip(back, false, kCyan, s)) bt.text = withTempo(bt.text, 0);
    }
    if (!ph) flow(118 * s, 12 * s);
    ImGui::BeginDisabled(fixed || voice.wait);
    ImGui::SetNextItemWidth(half);
    int bpm = int(r.bpm + 0.5), lo = 60, mid = 120, hi = 180;
    genreTempo(r.genre, lo, mid, hi);
    int shown = fixed ? int(app.project_.bpm + 0.5) : bpm > 0 ? bpm : voice.bpm > 0 ? int(voice.bpm + 0.5) : mid;
    if (ImGui::DragInt("##tempo", &shown, 0.35f, 50, 200, voice.wait ? "Escuchando..." : voice.ask ? "¿BPM?" : bpm > 0 || fixed || voice.lone ? "%d BPM" : "%d BPM (auto)")) bt.text = withTempo(bt.text, std::clamp(shown, 50, 200));
    if (bpm > 0 && ImGui::IsItemClicked(ImGuiMouseButton_Right)) bt.text = withTempo(bt.text, 0);
    ImGui::SetItemTooltip("%s", fixed ? "El tempo de tu canción" : voice.lone && bpm <= 0 && !voice.ask ? "El tempo de tu voz. Si no es ese, arrastra o haz doble clic y escríbelo." : bpm > 0 ? "Arrastra para cambiarlo, o haz doble clic y escríbelo. Botón derecho: el del estilo." : "Arrastra para elegir el tempo, o haz doble clic y escríbelo. Si no, el del estilo.");
    ImGui::EndDisabled();
    flow(half, 6 * s);
    ImGui::SetNextItemWidth(half);
    const std::string key = r.key < 0 ? "Tono (auto)" : std::string(kKeys[r.key % 12]) + (r.mode == 1 ? " mayor" : " menor");
    if (beginCombo("##tono", key.c_str())) {
        if (ImGui::Selectable("El que mejor le vaya", r.key < 0)) bt.text = withKey(bt.text, -1, 0);
        for (int mode : {2, 1})
            for (int k = 0; k < 12; ++k)
                if (ImGui::Selectable((std::string(kKeys[k]) + (mode == 1 ? " mayor" : " menor")).c_str(), r.key == k && r.mode == mode)) bt.text = withKey(bt.text, k, mode);
        ImGui::EndCombo();
    }
    if (song) {
        ui::checkbox("Al tempo de mi canción", &bt.toSong);
        if (voice.lone) ImGui::SetItemTooltip("La canción solo tiene tu voz: la instrumental se hace a su tempo y en su tono.");
        else ImGui::SetItemTooltip("La canción ya tiene algo grabado: la instrumental se hace a %s BPM%s y no se le cambia el tempo.", bpmText(app.project_.bpm).c_str(), app.project_.key.empty() ? "" : " y en su tono");
        if (ph) sameLineIfFits(markWidth("Desde el cursor"));
        else ImGui::SameLine(0, 14 * s);
        ui::checkbox("Desde el cursor", &bt.atCursor);
        ImGui::SetItemTooltip("Empieza en el compás donde está el cursor de reproducción. Si no, al principio.");
    }
    if (!voice.says.empty()) {
        ImGui::PushStyleColor(ImGuiCol_Text, vec(voice.ask ? kYellow : kText2));
        ImGui::TextWrapped("%s", voice.says.c_str());
        ImGui::PopStyleColor();
        first = true;
        for (double x : voice.ask ? paces(app, r.genre) : std::vector<double>()) {
            const std::string t = bpmText(x) + " BPM";
            if (!first) flow(chipWidth(t.c_str(), s), 6 * s);
            first = false;
            if (chip(t.c_str(), false, kCyan, s)) bt.text = withTempo(bt.text, int(std::lround(x)));
        }
    }
    // Si hay que contestar para seguir, que se vea: la pregunta sale al final de la lista, y quedaba cortada por debajo.
    bool* const seen = ImGui::GetStateStorage()->GetBoolRef(ImGui::GetID("##pregunta"), false);
    if (voice.ask && !*seen) ImGui::SetScrollHereY(1.0f);
    *seen = voice.ask;
    ImGui::EndChild();

    if (foot <= 0) return;
    // Pie: cuántas y crear.
    if (!ph) ImGui::SetCursorPosY(ImGui::GetCursorPosY() + 4 * s);
    const float x0 = ImGui::GetCursorScreenPos().x;
    const int making = int(std::count_if(bt.ideas.begin(), bt.ideas.end(), [](const BeatIdea& d) { return d.state == State::Making || d.state == State::Waiting; }));
    const char* const counts[] = {"1 idea", "2 ideas", "3 ideas"};
    int which = bt.count - 1;
    const bool ready = bt.read.kind != RequestKind::Nothing && !bt.text.empty();
    std::string when;
    if (!ready) when = "Elige un estilo o escríbelo";
    else if (voice.wait) when = "Escuchando tu voz...";
    else if (voice.ask) when = "Dime antes los BPM de tu voz";
    else when = "Unos " + std::to_string(std::max(1, int(std::ceil(bt.seconds)))) + " s cada una" + (beatui::ai::alone(app) ? ", y luego la IA" : "");
    if (ph) dimText("%s", when.c_str());
    if (segmented("cuantas", &which, counts, 3, ph ? std::min(width * 0.58f, 260 * s) : 208 * s)) bt.count = which + 1;
    ImGui::SameLine(0, 10 * s);
    ImGui::BeginDisabled(!ready || making > 3 || voice.wait || voice.ask);
    if (primaryButton("Crear", ImVec2(ph ? -1 : 130 * s, 34 * s))) create(app);
    ImGui::EndDisabled();
    if (ph) return;
    ImGui::SameLine(0, 12 * s);
    ImGui::AlignTextToFramePadding();
    const float left = x0 + width - ImGui::GetCursorScreenPos().x;
    ImGui::TextDisabled("%s", fitText(when.c_str(), left).c_str());
}

// Cambios de un toque, por grupos. Cada uno es una frase de las que entiende parseRequest.
struct Quick {
    const char *label, *phrase;
};
constexpr Quick kQuick[][6] = {
    {{"Más oscura", "más oscura"}, {"Más alegre", "más alegre"}, {"Más triste", "más triste"}, {"Más romántica", "más romántica"}, {"Más agresiva", "más agresiva"}, {nullptr, nullptr}},
    {{"Más rápida", "más rápida"}, {"Más lenta", "más lenta"}, {"Más energía", "con más energía"}, {"Más tranquila", "más tranquila"}, {"Más bajo", "más bajo"}, {"Menos bajo", "menos bajo"}},
    {{"Más larga", "más larga"}, {"Más corta", "más corta"}, {"Sube un tono", "sube un tono"}, {"Baja un tono", "baja un tono"}, {"Con puente", "con puente"}, {"Sin intro", "sin intro"}},
};
constexpr Quick kRedo[] = {{"Melodía", "cambia solo la melodía"}, {"Batería", "cambia solo la batería"}, {"Bajo", "cambia solo el bajo"}, {"Acordes", "cambia los acordes"}, {"Sonidos", "cambia los sonidos"}, {"Toda", "otra parecida"}};

void changing(App& app, float width) {
    auto& bt = *app.bt_;
    const float s = app.uiScale();
    BeatRequest now;
    if (!currentRequest(app.project_, now)) return;
    if (const std::string recipe = requestToText(now); bt.planRecipe != recipe) bt.planRecipe = recipe, bt.plan = beat::compose(now), bt.readChange = bt.change + "?";
    ImGui::BeginChild("##cambios", ImVec2(width, 0), phone::on() ? ImGuiChildFlags_AutoResizeY : 0);
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(fitText(bt.plan.title.c_str(), ImGui::GetContentRegionAvail().x).c_str());
    ImGui::PopFont();
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
    const std::string about = bt.plan.describe();
    ImGui::TextWrapped("%s", about.substr(0, about.rfind(" · ")).c_str());  // el nombre ya esta arriba
    if (!bt.plan.chords.empty()) ImGui::TextWrapped("Acordes: %s", bt.plan.chordsText().c_str());
    ImGui::PopStyleColor();
    ImGui::Spacing();
    const auto go = [&](const std::string& what) {
        if (!bt.changing) return app.createBeat(what);
        bt.waiting += (bt.waiting.empty() ? "" : ", ") + what;
        bt.waitingFor = app.project_.id;
    };
    bool space = false;
    if (inputPhrase("##cambio", &bt.change, ImVec2(-1, 48 * s), "Dime qué le cambio: más triste y sin piano, súbela a 150...", &space) && !bt.change.empty()) go(bt.change), bt.change.clear();
    if (space) app.togglePlay();
    if (!bt.waiting.empty() && beatui::waiting(bt.waiting, s)) bt.waiting.clear();
    ImGui::BeginDisabled(bt.changing);
    if (bt.change != bt.readChange) bt.readChange = bt.change, bt.changeRead = bt.change.empty() ? ParsedRequest() : parseRequest(bt.change, &now, 1);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    if (!bt.change.empty()) {
        understood(bt.changeRead, s);
        ImGui::BeginDisabled(bt.changeRead.kind == RequestKind::Nothing);
        if (primaryButton("Cambiarla", ImVec2(130 * s, 32 * s))) go(bt.change), bt.change.clear();
        ImGui::EndDisabled();
    }
    const float used = ImGui::GetCursorScreenPos().y - at.y, room = 62 * s;
    if (used < room) ImGui::Dummy(ImVec2(0, room - used - ImGui::GetStyle().ItemSpacing.y));
    constexpr unsigned kTint[] = {0xFF6FA0, 0x3FD2F2, 0x8965FF};
    for (size_t g = 0; g < IM_ARRAYSIZE(kQuick); ++g) {
        bool first = true;
        for (const Quick& q : kQuick[g]) {
            if (!q.label) continue;
            if (!first) flow(chipWidth(q.label, s), 6 * s);
            first = false;
            if (chip(q.label, false, kTint[g], s)) go(q.phrase);
        }
        if (g + 1 == IM_ARRAYSIZE(kQuick) && app.project_.song.empty() && !voicesOf(app.project_).empty()) {
            flow(chipWidth("Que dure lo que mi voz", s), 6 * s);
            if (chip("Que dure lo que mi voz", false, kTint[g], s, "Quita las partes que sobran detrás de tu voz, o repite las que faltan. Le deja un final corto.")) {
                std::string said;
                const bool ok = beatui::lastAsVoice(app, said);
                app.toast(said, ok ? kGreen : kYellow, 7);
            }
        }
        ImGui::Dummy(ImVec2(0, 1 * s));
    }
    if (const auto act = beatui::ai::songBox(app)) act();
    heading("Probar otra cosa solo en");
    bool first = true;
    for (const Quick& q : kRedo) {
        const float w = chipWidth(q.label, s) + 20 * s, bh = tap(32 * s);
        if (!first) flow(w, 6 * s);
        first = false;
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 10 * s);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        if (ImGui::Button((std::string("    ") + q.label + "##otra").c_str(), ImVec2(w + 6 * s, bh))) go(q.phrase);
        ImGui::PopStyleVar();
        ImGui::SetItemTooltip("Hace otra versión de esto y deja lo demás nota por nota. Si no te gusta, deshaz.");
        drawIcon(ImGui::GetWindowDrawList(), Icon::Loop, ImVec2(p.x + 16 * s, p.y + bh * 0.5f), 14 * s, col(kVioletHi));
    }
    ImGui::EndDisabled();
    ImGui::Spacing();
    if (bt.changing) {
        voiceui::progress(bt.changingWhat, bt.changeProgress ? bt.changeProgress->load() : 0.0);
        if (ImGui::Button("Cancelar") && bt.changeCancel) bt.changeCancel->store(true), bt.waiting.clear();
    } else {
        ImGui::BeginDisabled(!app.history_.canUndo());
        if (ImGui::Button("Deshacer", ImVec2(0, tap(30 * s)))) app.undo();
        ImGui::EndDisabled();
        ImGui::SameLine();
        ImGui::BeginDisabled(!app.history_.canRedo());
        if (ImGui::Button("Rehacer", ImVec2(0, tap(30 * s)))) app.redo();
        ImGui::EndDisabled();
        if (!phone::on()) ImGui::SameLine(), ImGui::AlignTextToFramePadding();
        if (phone::on()) dimText("Lo que retoques a mano se respeta al cambiar otra parte.");
        else ImGui::TextDisabled("%s", fitText("Lo que retoques a mano se respeta al cambiar otra parte.", ImGui::GetContentRegionAvail().x).c_str());
    }
    ImGui::EndChild();
}

// Las pistas de la que hay, a la derecha: qué toca cada una y cuándo.
void parts(App& app) {
    auto& bt = *app.bt_;
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x;
    heading("Lo que hay en tu canción");
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const double total = std::max(1.0, double(bt.plan.bars()) * bt.plan.barTicks());
    const Project& p = app.project_;
    const double len = std::max(1.0, double(bt.plan.bars()) * p.samplesPerBar());
    const double head = (double(app.engine_.position()) - double(p.beat.start)) / len;
    for (const auto& [key, id] : p.beat.tracks) {
        const Track* t = p.findTrack(id);
        if (!t) continue;
        const PartPlan* x = nullptr;
        for (const PartPlan& q : bt.plan.parts)
            if (key == partKey(q.part)) x = &q;
        const float h = tap(38 * s);
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
        ImGui::PushID(id.c_str());
        if (ImGui::InvisibleButton("##pista", ImVec2(w, h))) app.selectedTrack_ = id;
        const float hv = fx::hoverOf(ImGui::GetItemID());
        ImGui::SetItemTooltip("Elegir esta pista. Sus notas se abren con doble clic en su clip.");
        const bool on = app.selectedTrack_ == id;
        dl->AddRectFilled(a, b, col(kText, 0.035f + 0.03f * hv + (on ? 0.05f : 0.0f)), 8 * s);
        dl->AddRectFilled(a, ImVec2(a.x + 4 * s, b.y), col(t->color), 8 * s, ImDrawFlags_RoundCornersLeft);
        dl->AddText(ImVec2(a.x + 12 * s, a.y + 3 * s), col(t->mute ? kTextOff : kText), fitText(t->name.c_str(), w - 20 * s).c_str());
        const float x0 = a.x + 12 * s, x1 = b.x - 8 * s, y0 = a.y + 22 * s, y1 = b.y - 5 * s;
        dl->AddRectFilled(ImVec2(x0, y0), ImVec2(x1, y1), col(kText, 0.05f), 2 * s);
        if (beat::isAiPart(key)) {   // es audio: su onda, si es de las que se acaban de hacer
            const auto& made = bt.ai;
            const bool known = made.songTake >= 0 && made.songTake < int(made.songTakes.size()) && made.songTakes[size_t(made.songTake)].pieces.size() == 1;
            const std::vector<float>* const wave = known ? &made.songTakes[size_t(made.songTake)].wave : nullptr;
            const int n = wave ? int(wave->size()) : 1;
            for (int i = 0; i < n; ++i) {
                const float v = wave ? std::max(0.08f, (*wave)[size_t(i)]) : 0.6f, mid = (y0 + y1) * 0.5f, half = (y1 - y0) * 0.5f * v, w1 = (x1 - x0) / float(n);
                dl->AddRectFilled(ImVec2(x0 + w1 * float(i), mid - half), ImVec2(x0 + w1 * float(i + 1) - (n > 1 ? 0.8f : 0.0f), mid + half), col(t->color, t->mute ? 0.35f : 0.85f));
            }
        }
        for (size_t i = 0; x && i < x->notes.size() && i < bt.plan.sections.size(); ++i) {
            float last = -9;
            for (const Note& n : x->notes[i]) {
                const double at = double(bt.plan.sections[i].firstBar) * bt.plan.barTicks() + n.start;
                const float q0 = x0 + (x1 - x0) * float(at / total), q1 = std::max(q0 + 1.0f, x0 + (x1 - x0) * float((at + n.length) / total));
                if (q1 - last < 1.0f) continue;  // a esta escala ya no se distingue
                dl->AddRectFilled(ImVec2(std::max(q0, last), y0), ImVec2(q1, y1), col(t->color, 0.30f + 0.5f * float(n.velocity) / 127.0f));
                last = q1;
            }
        }
        if (head >= 0 && head <= 1) dl->AddLine(ImVec2(x0 + (x1 - x0) * float(head), y0 - 2 * s), ImVec2(x0 + (x1 - x0) * float(head), y1 + 2 * s), col(kText, 0.8f));
        ImGui::PopID();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
    ImGui::TextWrapped("Las notas, los sonidos y la mezcla se pueden tocar en el piano roll y el mezclador, como en cualquier pista.");
    ImGui::PopStyleColor();
}

void ideas(App& app) {
    auto& bt = *app.bt_;
    const float s = app.uiScale();
    if (bt.ideas.empty()) {
        // Sin ideas todavía: qué va a pasar aquí.
        const ImVec2 a = ImGui::GetCursorScreenPos(), av = ImGui::GetContentRegionAvail();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const float w = std::min(av.x - 20 * s, 380 * s), x = a.x + (av.x - w) * 0.5f, mid = a.y + av.y * 0.30f;
        const double t = app.reducedMotion() ? 0.0 : ImGui::GetTime();
        for (int k = 0; k < 64; ++k) {
            const float f = float(k) / 63.0f, env = std::sin(f * 3.14159f);
            const float v = env * (0.25f + 0.75f * std::fabs(std::sin(f * 23.0f + float(t) * 0.6f) * std::cos(f * 9.0f - float(t) * 0.35f)));
            const float px = x + w * f;
            dl->AddRectFilled(ImVec2(px, mid - 34 * s * v - 1), ImVec2(px + 3 * s, mid + 34 * s * v + 1), col(mix(kViolet, kCyan, f), 0.16f + 0.24f * env), 1.5f * s);
        }
        const auto centred = [&](const char* text, ImFont* font, unsigned c, float y) {
            ImGui::PushFont(font);
            const ImVec2 ts = ImGui::CalcTextSize(text, nullptr, false, w);
            ImGui::SetCursorScreenPos(ImVec2(a.x + (av.x - ts.x) * 0.5f, y));
            ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ts.x + 1);
            ImGui::PushStyleColor(ImGuiCol_Text, vec(c));
            ImGui::TextUnformatted(text);
            ImGui::PopStyleColor();
            ImGui::PopTextWrapPos();
            ImGui::PopFont();
            return y + ts.y;
        };
        float y = centred("Aquí salen las ideas", fonts().semibold, kText, mid + 52 * s) + 6 * s;
        y = centred("Óyelas antes de elegir: nada entra en tu canción hasta que pulses «Usar esta».", fonts().regular, kText2, y) + 14 * s;
        const auto who = beatui::ai::maker(app);
        centred(who == beatui::ai::Maker::Surge ? "Todo suena con los instrumentos de SURGE, calculados en tu equipo: ni muestras ni bucles de nadie."
                : who == beatui::ai::Maker::Ai  ? "Primero suena la de SURGE, al momento. En cuanto la IA acaba la suya, sale en la misma tarjeta para compararlas."
                                                : "Primero suena la de SURGE, al momento. En cuanto la IA la ha tocado, sale en la misma tarjeta para compararlas.",
                fonts().regular, kTextOff, y);
        return;
    }
    const float w = ImGui::GetContentRegionAvail().x;
    int use = 0, again = 0;  // se hace al acabar: cambia la lista
    for (BeatIdea& d : bt.ideas) {
        const Act act = ideaCard(app, d, w);
        if (act != Act::None) (act == Act::Use ? use : again) = d.id;
        ImGui::Dummy(ImVec2(0, 2 * s));
    }
    if (use) useIdea(app, use);
    if (again) another(app, again);
    std::erase_if(bt.ideas, [](const BeatIdea& d) { return d.id < 0 || (d.state == State::Failed && d.cancel->load()); });
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kTextOff));
    const bool ai = std::any_of(bt.ideas.begin(), bt.ideas.end(), [](const BeatIdea& d) { return !d.takes.empty(); });
    ImGui::TextWrapped("%s", ai ? "«SURGE» la compone y la toca el programa. Las «IA» las hace la red en tu equipo: al publicarlas hay que decir que llevan IA. Guarda el proyecto como prueba de tu trabajo."
                               : "Sonidos y melodías calculados por SURGE: ni muestras ni bucles de nadie. Elegir, cambiar y grabar encima es lo que la hace tuya: guarda el proyecto como prueba de tu trabajo.");
    ImGui::PopStyleColor();
}

}  // namespace

BeatIdea* BeatUi::find(int id) {
    for (BeatIdea& d : ideas)
        if (d.id == id) return &d;
    return nullptr;
}

std::string beatui::tagOf(const BeatIdea& d) { return "idea:" + std::to_string(d.id); }

void App::openBeat() {
    if (!hasProject_) newUntitledProject();
    openWindow(&showBeat_);
}

namespace {

// Pedir los BPM: en la conversación, con botones que lo piden otra vez con cada tempo, y si no, en un aviso.
void askPace(App& app, const std::string& text, Genre g, bool tell) {
    const std::string why = unclear(app) + "La base tiene que ir a los suyos, o no casarán.";
    std::vector<std::pair<std::string, std::string>> choices;
    for (double v : paces(app, g)) choices.push_back({bpmText(v) + " BPM" + (v == kFactoryBpm ? ", como la canción" : ""), text + " a " + bpmText(v) + " bpm"});
    if (tell) {
        app.producerSay(why + " Elige uno o dímelos: «" + text + " a 95 bpm».", kYellow);
        for (const auto& [name, ask] : choices) app.producer_.log.back().options.push_back({name, ask});
        app.producerMissed();
        return;
    }
    std::vector<std::pair<std::string, std::function<void()>>> buttons;
    for (const auto& [name, ask] : choices) buttons.push_back({name, [&app, ask = ask] { app.createBeat(ask); }});
    app.dropToasts("tempo de la voz");
    app.offer(why + " Elige uno, o añade los BPM a la petición.", std::move(buttons), kYellow, 40);
    app.toasts_.back().tag = "tempo de la voz";
}

void order(App& app, const std::string& text, bool tell);

// Lo grabado encima, al tono al que ha ido la música.
// Audio que ha puesto la persona. El de la IA va con la instrumental.
bool recorded(const Project& p, const Track& t) {
    return !t.isInstrument() && !t.clips.empty() && std::none_of(p.beat.tracks.begin(), p.beat.tracks.end(), [&](const auto& x) { return x.second == t.id; });
}

void toneOfOwn(App& app, int semitones) {
    Project& P = app.project_;
    std::vector<std::string> ids;
    for (const Track& t : P.tracks)
        if (recorded(P, t) && t.role != TrackRole::Drums)
            for (const Clip& c : t.clips) ids.push_back(c.id);
    if (ids.empty() || semitones == 0) return;
    const std::vector<std::string> was = app.selectedClipIds();
    app.beginEdit("Tono de lo grabado");
    ++app.editGroup_;
    app.setClipSelection(ids);
    clips::change(app, "Tono", [semitones](auto& s, bool) { s.semitones += semitones; });
    app.setClipSelection(was);
    --app.editGroup_;
    for (Track& t : P.tracks)
        for (Effect& e : t.inserts)
            if (e.type == FxType::Tune && !t.isInstrument()) e.params[fxp::TuneKey] = float(((int(std::lround(e.params[fxp::TuneKey])) + semitones) % 12 + 12) % 12);   // el autotune va con ella
    app.endEdit();
}
void offerTone(App& app, const std::string& text, int semitones) {
    app.dropToasts("tono de lo grabado");
    app.offer(text, {{"Moverlo también", [&app, semitones] { toneOfOwn(app, semitones); }}}, kGreen, 30);
    app.toasts_.back().tag = "tono de lo grabado";
}

// Lo que ha cambiado, si es poca cosa: quien había retocado algo a mano quiere saber que sigue ahí.
std::string onlyThese(const Project& p, const std::vector<Part>& parts) {
    const auto in = [&](Part x) { return std::find(parts.begin(), parts.end(), x) != parts.end(); };
    if (parts.empty() || parts.size() >= p.beat.tracks.size()) return "";
    const bool kit = in(Part::Kick) && in(Part::Snare) && in(Part::Hats);
    std::vector<std::string> names;
    if (kit) names.push_back("la batería");
    for (Part x : parts)
        if (!(kit && (x == Part::Kick || x == Part::Snare || x == Part::Hats || x == Part::Perc)))
            for (const auto& [key, id] : p.beat.tracks)
                if (const Track* t = key == partKey(x) ? p.findTrack(id) : nullptr) names.push_back("«" + t->name + "»");
    if (names.empty() || names.size() > 4) return "";
    std::string s = "Solo he cambiado ";
    for (size_t i = 0; i < names.size(); ++i) s += (i == 0 ? "" : i + 1 == names.size() ? " y " : ", ") + names[i];
    return s + ": lo demás sigue nota a nota.";
}

void working(BeatUi& bt, const std::string& what) {
    bt.changing = true;
    bt.changingWhat = what;
    bt.changeCancel = std::make_shared<std::atomic<bool>>(false);
    bt.changeProgress = std::make_shared<std::atomic<double>>(0.0);
}

}  // namespace

// Crea una instrumental nueva, o cambia la que hay, con una frase. Es lo que usan la ventana para los cambios, la paleta
// de órdenes y el asistente.
void App::createBeat(const std::string& text) {
    if (bt_->changing) return toast("Espera a que termine el cambio de antes.", kYellow, 5);
    if (!hasProject_) newUntitledProject();
    if (!project_.song.empty()) {  // es la música de una canción: el cambio pasa por ella, para que la voz siga casando
        openSong();
        return songui::request(*this, text);
    }
    order(*this, text, producer_.stepping);   // lo pide el asistente: el resultado se cuenta también allí
}

namespace {

void order(App& app, const std::string& text, bool tell) {
    auto& bt = *app.bt_;
    Project& P = app.project_;
    BeatRequest now;
    const bool has = currentRequest(P, now), own = hasOwnMaterial(P);
    if (has && std::fabs(now.bpm - P.bpm) > 0.01) now = atTempo(now, P.bpm);   // se ha cambiado el tempo de la canción a mano: la instrumental va con ella
    ParsedRequest q = parseRequest(text, has ? &now : nullptr, nextSeed(bt));
    BeatRequest& r = q.request;
    if (q.kind == RequestKind::Nothing) return app.toast(q.summary(), kYellow, 8);
    // Para una voz: antes de hacerle la base hay que saber a qué tempo va, dónde se apoya y, mejor, en qué tono.
    const bool voice = q.kind != RequestKind::Change && forVoice(app);
    if ((voice || unknown(app, r).any()) && !(bt.singer.known && bt.singer.of == voicePrint(P))) {
        working(bt, "Escuchando tu voz");
        const auto cancel = bt.changeCancel;
        return hearVoice(app, cancel, bt.changeProgress, [&app, text, tell, cancel, id = P.id] {
            app.bt_->changing = false;
            if (!cancel->load() && app.hasProject_ && app.project_.id == id) return order(app, text, tell);
            if (tell) app.producerSay("La instrumental se ha quedado sin hacer: se canceló.", kYellow), app.producerMissed();
        });
    }
    if (!fitVoice(app, r)) return askPace(app, text, r.genre, tell);
    app.toast(q.summary(), kGreen, 8);
    const bool deaf = unknown(app, r).key;

    BuildOptions bo;
    bo.sampleRate = P.sampleRate;
    ApplyOptions ao;
    Along along;
    std::string moved;   // lo que hay que decir de lo que ya estaba
    bool apart = false;  // la música ha cambiado de tono y lo grabado encima no
    if (q.kind == RequestKind::Change) {
        if (own) {   // con algo grabado encima, ni el tempo ni el modo se mueven sin pedirlo: «más triste», «la misma en drill»
            if (!q.tempo) r.bpm = P.bpm;
            if (!r.fixedMode) r.mode = now.mode;
        }
        keepForm(now, r, own);
        const BeatPlan was = beat::compose(now), will = beat::compose(r);
        const bool parts = std::equal(was.sections.begin(), was.sections.end(), will.sections.begin(), will.sections.end(), [](const SectionPlan& a, const SectionPlan& b) { return a.kind == b.kind && a.bars == b.bars; });
        BeatRequest from = now;
        if (std::fabs(will.bpm - was.bpm) > 0.01) {
            along.bpm = will.bpm;
            from = atTempo(now, will.bpm);
            moved = "De " + bpmText(was.bpm) + " a " + bpmText(will.bpm) + " BPM. ";
            if (parts) moved += own ? "Las partes siguen igual, y lo que habías puesto encima va con ellas, sin cambiar de tono." : "Las partes siguen igual.";
        }
        const bool turned = will.scale != was.scale;
        if (will.key != was.key || turned) {   // otro tono: las mismas notas, movidas, y sobre eso lo que se haya pedido de más
            along.key = will.key, along.mode = will.scale == pitch::Scale::Major ? 1 : 2, along.by = q.semitones;
            from = inKey(from, along.key, along.mode);
        }
        const bool same = sameBeat(from, r);
        if (along.key >= 0 && (will.key != was.key || r.fixedMode)) {   // si no, lo ha cambiado el ambiente que se pide
            const bool sung = own && std::any_of(P.tracks.begin(), P.tracks.end(), [&](const Track& t) { return recorded(P, t) && t.role != TrackRole::Drums; });
            const bool mine = bt.singer.known && bt.singer.of == voicePrint(P) && bt.singer.key == will.key;
            moved += (moved.empty() ? "De " : " De ") + was.keyText() + " a " + will.keyText() + (!same ? ". Lo que no has pedido cambiar toca las mismas notas, movidas." : turned ? ": las mismas notas, cambiando las que hacen falta." : ": las mismas notas, también las que pusiste a mano.");
            if (sung) moved += mine ? " Tu voz ya cantaba en ese tono: no la he tocado." : turned ? " Lo que has grabado encima no puede pasar de " + std::string(will.scale == pitch::Scale::Major ? "menor a mayor" : "mayor a menor") + ": sigue como estaba." : " Lo que has grabado encima sigue en su tono.";
            apart = sung && !mine && !turned;
        }
        if (own && !parts) moved += "Las partes ya no están donde estaban: mira si lo que habías puesto encima sigue en su sitio.";
        for (Part x : q.named)   // una pista que se borró a mano y que ahora se pide
            if (std::any_of(P.beat.tracks.begin(), P.beat.tracks.end(), [&](const auto& t) { return t.first == partKey(x) && !P.findTrack(t.second); })) ao.back.push_back(x);
        if (same && ao.back.empty()) {   // solo cambia el tempo o el tono, o nada: no hay que volver a hacerla
            const bool any = along.bpm > 0 || along.key >= 0;
            if (any) {
                const bool hers = ai::hers(app);
                const int way = ai::forget(app);
                const double k = along.bpm > 0 ? P.bpm / along.bpm : 1;
                app.beginEdit(along.key < 0 ? "Tempo de la instrumental" : along.bpm > 0 ? "Tempo y tono de la instrumental" : "Tono de la instrumental");
                if (along.bpm > 0) faster(app, along.bpm);
                if (along.key >= 0) beat::rekey(P, along.key, along.mode, along.by, &app.pool_);
                app.endEdit();
                moved += ai::turned(app, hers, way, tell);
                if (along.bpm > 0) app.seek(std::llround(double(app.engine_.position()) * k));
                app.backupSoon();
            }
            const std::string done = any ? moved : "Con eso no cambia nada: la instrumental ya está así.";
            if (apart && tell) {   // pedido hablando: se pregunta donde se está hablando
                app.producerSay(done, any ? kGreen : kYellow);
                const auto& log = app.producer_.log;
                if (const auto asked = std::find_if(log.rbegin(), log.rend(), [](const auto& m) { return m.user; }); asked != log.rend() && replies::leavesVoice(asked->text)) return;   // ya ha dicho que la voz no
                app.producerQuestion("Lo que has grabado sigue en el tono de antes, y ahora desafina con la música. ¿Lo muevo también?", {{std::any_of(P.tracks.begin(), P.tracks.end(), [](const Track& t) { return !t.isInstrument() && isVocalRole(t.role) && !t.clips.empty(); }) ? "Mover también mi voz" : "Mover también lo grabado", [&app, by = along.by ? along.by : semitonesTo(was.key, will.key)] { app.dropToasts("tono de lo grabado"), toneOfOwn(app, by); }}, {"Dejarlo como está", [] {}}});
                app.producer_.waits = false;   // lo pedido, que era el tono de la instrumental, ya está
                return;
            }
            if (apart) offerTone(app, done, along.by ? along.by : semitonesTo(was.key, will.key));
            else app.toast(done, any ? kGreen : kYellow, 8);
            if (tell) app.producerSay(done, any ? kGreen : kYellow);
            return;
        }
        ao.only = changedParts(from, r);
        if (same || !ao.only.empty()) ao.only.insert(ao.only.end(), ao.back.begin(), ao.back.end());
    } else if (own) {   // otra idea para lo que ya hay grabado: a su tempo y en su tono, salvo que se pidan otros
        int key = 0;
        pitch::Scale scale = pitch::Scale::Minor;
        if (r.bpm <= 0) r.bpm = P.bpm, r.fixedBpm = true;
        if (r.key < 0 && !P.key.empty() && pitch::parseKey(P.key, key, scale)) r.key = key, r.mode = scale == pitch::Scale::Major ? 1 : 2, r.fixedKey = r.fixedMode = true;
        if (voice) sizeForVoice(app, r);
    }
    const int tone = along.key < 0 ? 0 : along.by ? along.by : semitonesTo(beat::compose(now).key, along.key);
    bo.only = ao.only;
    working(bt, has ? "Cambiando la instrumental" : "Creando la instrumental");
    const auto cancel = bt.changeCancel;
    const std::string projectId = P.id;
    // También es cosa de la IA si aún la está tocando: lo que lleva hecho es de la de antes, y se pone con la nueva.
    const bool fresh = q.kind != RequestKind::Change, hers = ai::hers(app);
    const int way = ai::forget(app);
    const auto resume = [&app, way, tell, projectId] {   // el cambio no ha salido: sigue con la que había
        if (way < 0 || app.project_.id != projectId) return;
        MusicAiUi::Ask a;
        a.freedom = way, a.count = 0, a.tell = tell, a.project = projectId;
        app.bt_->ai.after = {a};
    };
    heavy::beat(app, bt.changingWhat, r, bo, 0, cancel, bt.changeProgress, [=, &app](std::shared_ptr<remote::Beat> made) mutable {
        const BeatBuild& b = made->build;
        app.bt_->changing = false;
        if (cancel->load() || app.project_.id != projectId) {  // cancelado, o se abrió otro proyecto
            resume();
            if (tell) app.producerSay("La instrumental se ha quedado sin hacer: se canceló.", kYellow), app.producerMissed();
            return;
        }
        const bool playing = app.engine_.isPlaying();
        if (voice) along = besideVoice(app, b.plan, false);
        if (!place(app, b, ao, has ? "Cambiar instrumental" : "Crear instrumental", along)) {
            resume();
            if (tell) app.producerSay("No he podido ponerla: " + (b.error.empty() ? std::string("mira el aviso de abajo.") : b.error), kRed), app.producerMissed();
            return;
        }
        app.backupSoon();
        // Si las hace la IA, también esta. Y si la que sonaba era la suya, el cambio es para ella.
        if (beatui::ai::alone(app) && app.bt_->ai.after.empty() && (fresh || hers)) {
            MusicAiUi::Ask a;
            a.freedom = fresh && app.project_.song.empty() ? app.settings_.musicFreedom : way, a.count = 0, a.tell = tell;   // un cambio, con la manera que llevaba
            a.alone = !tell, a.project = projectId;
            app.bt_->ai.after = {a};
        }
        if (!playing && !has) app.fitPending_ = true;
        std::string more = moved.empty() ? onlyThese(app.project_, ao.only) : moved;
        if (!more.empty()) more = " " + more;
        if (deaf) more += " No oigo claro en qué tono cantas: si no casa, pídela en otro, por ejemplo «en sol menor».";
        if (apart) offerTone(app, more.substr(1), tone);
        else if (!more.empty()) app.toast(more.substr(1), deaf ? kYellow : kText2, 10);
        if (voice && along.voice.on) {
            const bool intro = !b.plan.sections.empty() && b.plan.sections[0].kind == SectionKind::Intro;
            more += intro ? " Tu voz entra detrás de los " + std::to_string(b.plan.sections[0].bars) + " compases de entrada." : " Tu voz entra con ella.";
            if (!along.voice.sure) more += " No oigo claro en qué golpe se apoya: si suena adelantada o atrasada, muévela con los botones de abajo.";
        }
        if (tell) {
            const std::string what = b.plan.describe();   // "Trap triste · 140 BPM · Mi menor · 2:31 · Guitarra y humo"
            app.producerSay((has ? "Cambiada: " + what + "." : "Ya está en tu canción, con cada instrumento en su pista (" + std::to_string(b.plan.parts.size()) + "): " + what + ".") + more, kGreen);
        }
    }, [&app, tell, resume](const std::string& why) {
        app.bt_->changing = false;
        resume();
        if (tell) app.producerSay("La instrumental se ha quedado sin hacer. " + why, kRed), app.producerMissed();
    });
}

}  // namespace

bool beatui::nudgeVoice(App& app, int steps, std::string& said) {
    if (!app.hasProject_ || steps == 0) return said = "Di hacia dónde: -1, una semicorchea antes; 1, después", false;
    const std::vector<std::string> who = voicesOf(app.project_);
    if (who.empty()) return said = "No hay ninguna voz grabada que mover", false;
    Project& p = app.project_;
    const int64_t by = std::llround(steps * p.samplesPerBeat() / 4);
    int64_t first = INT64_MAX;
    for (const std::string& id : who)
        for (const Clip& c : p.findTrack(id)->clips) first = std::min(first, c.start);
    if (first + by < 0) return said = "Tu voz ya está al principio de la canción: no puede ir antes", false;
    const std::string before = voicePrint(p);
    app.beginEdit(steps < 0 ? "La voz, un pelo antes" : "La voz, un pelo después");
    for (const std::string& id : who) {
        Track& t = *p.findTrack(id);
        for (Clip& c : t.clips) c.start += by;
        for (AutoPoint& q : t.volumeAuto) q.pos = std::max<int64_t>(0, q.pos + by);
        for (ParamLane& l : t.paramAuto)
            for (AutoPoint& q : l.points) q.pos = std::max<int64_t>(0, q.pos + by);
    }
    app.endEdit();
    followVoice(app, before, by);
    app.backupSoon();
    char ms[48];
    std::snprintf(ms, sizeof ms, "%.0f milésimas", std::fabs(double(by)) * 1000 / p.sampleRate);
    said = std::string("Tu voz va ahora ") + ms + (steps < 0 ? " antes." : " después.");
    offerNudge(app, said + " ¿Ya cae con la música?");
    return true;
}

bool beatui::lastAsVoice(App& app, std::string& said) {
    if (!app.hasProject_) return said = "No hay ninguna canción abierta", false;
    Project& P = app.project_;
    if (!P.song.empty()) return said = "En una canción hecha desde la letra, la música ya dura lo que la voz. Para acortarla, quítale partes", false;
    const std::vector<std::string> who = voicesOf(P);
    if (who.empty()) return said = "No hay ninguna voz en la canción: no sé cuánto tiene que durar", false;
    const moves::Span sung = sungSpan(app);
    if (sung.to <= sung.from) return said = "La voz está vacía: no sé cuánto tiene que durar", false;
    Project copy = P;   // se prueba en una copia: si no se puede, no ha cambiado nada
    bool ok = false;
    if (BeatRequest now; currentRequest(P, now)) {
        ok = beat::fitToVoice(copy, sung.to, said);
    } else {
        const moves::Result r = moves::endWith(copy, who, sung.to);
        ok = r.ok, said = r.text;
    }
    if (!ok) return false;
    if (Track* const t = copy.findTrack(loneVoice(copy)); t && t->role == TrackRole::Other && app.bt_->singer.voice && app.bt_->singer.known) t->role = TrackRole::LeadVocal;   // se la ha reconocido
    app.beginEdit("La base, lo que dura la voz");
    P = std::move(copy);
    app.endEdit();
    app.backupSoon();
    app.fitPending_ = true;
    return true;
}

void beatui::tick(App& app) {
    ai::tick(app);
    auto& bt = *app.bt_;
    if (bt.waiting.empty() || bt.changing) return;
    const std::string text = std::move(bt.waiting);
    bt.waiting.clear();
    if (app.hasProject_ && app.project_.id == bt.waitingFor) app.createBeat(text);
}

bool beatui::waiting(const std::string& what, float s) {
    ImGui::AlignTextToFramePadding();
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kCyan));
    ImGui::TextUnformatted(fitText(("Al terminar: «" + what + "»").c_str(), ImGui::GetContentRegionAvail().x - 34 * s).c_str());
    ImGui::PopStyleColor();
    ImGui::SameLine(0, 6 * s);
    return iconButton("##quitar", Icon::Cross, tap(26 * s), false, false, "Quitar este cambio");
}

bool beatui::making(const App& app) {
    const auto& bt = *app.bt_;
    return bt.changing || std::any_of(bt.ideas.begin(), bt.ideas.end(), [](const BeatIdea& d) { return d.state == State::Making || d.state == State::Waiting; });
}

void beatui::saveDraft(App& app) {
    auto& bt = *app.bt_;
    if (!platform::kIsWeb || !bt.loaded) return;
    using nlohmann::json;
    json ideas = json::array();
    // Con una ya en la canción, las demás no hacen falta.
    if (std::none_of(bt.ideas.begin(), bt.ideas.end(), [&](const BeatIdea& d) { return inSong(app, d); }))
        for (const BeatIdea& d : bt.ideas)
            if (d.id > 0 && d.state != State::Failed) ideas.push_back({{"recipe", requestToText(d.request)}, {"title", d.plan.title}, {"song", d.toSong}});
    json j = {{"text", bt.text}, {"count", bt.count}, {"ideas", ideas}};
    const std::string now = j.dump(-1, ' ', false, json::error_handler_t::replace);
    if (now == bt.saved) return;
    j["when"] = int64_t(std::time(nullptr));
    std::string error;
    if (!writeFileAtomic(configDirectory() / "instrumental.json", j.dump(-1, ' ', false, json::error_handler_t::replace), error)) return;
    bt.saved = now;
    platform::persistStorage();
}

void beatui::loadDraft(App& app) {
    auto& bt = *app.bt_;
    if (std::exchange(bt.loaded, true)) return;
    using nlohmann::json;
    std::string text, error;
    std::error_code e;
    const fs::path file = configDirectory() / "instrumental.json";
    if (!fs::exists(file, e) || !readFileToString(file, text, error)) return;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return;
    if (j.contains("text") && j["text"].is_string()) bt.text = j["text"].get<std::string>();
    if (j.contains("count") && j["count"].is_number_integer()) bt.count = std::clamp(j["count"].get<int>(), 1, 3);
    const int64_t when = j.contains("when") && j["when"].is_number_integer() ? j["when"].get<int64_t>() : 0;
    if (int64_t(std::time(nullptr)) - when > 24 * 3600 || !j.contains("ideas") || !j["ideas"].is_array()) return;
    // El sonido no se guarda: con la receta vuelven a salir iguales.
    for (const json& x : j["ideas"]) {
        BeatRequest r;
        if (!x.is_object() || bt.ideas.size() >= kMaxIdeas || !x.contains("recipe") || !x["recipe"].is_string() || !requestFromText(x["recipe"].get<std::string>(), r)) continue;
        BeatIdea d = ideaOf(bt, r, x.contains("song") && x["song"].is_boolean() && x["song"].get<bool>());
        if (x.contains("title") && x["title"].is_string()) d.plan.title = x["title"].get<std::string>();
        bt.ideas.push_back(std::move(d));
    }
    if (bt.ideas.empty()) return;
    bt.face = 1;
    app.offer(bt.ideas.size() == 1 ? "Tienes una idea de instrumental sin usar: «" + bt.ideas[0].plan.title + "»." : "Tienes " + std::to_string(bt.ideas.size()) + " ideas de instrumental sin usar.",
              {{"Seguir con ellas", [&app] { app.openBeat(); }}}, kViolet, 40);
}

void beatui::window(App& app) {
    auto& bt = *app.bt_;
    const float s = app.uiScale();
    next(app);   // las que se quedaron en la cola al cerrarse la página
    if (const double t = ImGui::GetTime(); t > bt.saveAt) bt.saveAt = t + 2, saveDraft(app);
    if (!beginTool("Crear una instrumental", &app.showBeat_, ImVec2(1040 * s, 740 * s), Icon::Keys)) {
        ImGui::End();
        return;
    }
    BeatRequest now;
    const bool has = app.hasProject_ && currentRequest(app.project_, now);
    if (has != bt.sawBeat) bt.sawBeat = has, bt.tab = has ? bt.tab : 0;
    if (phone::on()) {  // una cosa a la vez: pedirla, oír las ideas o cambiar la que hay
        std::string count = bt.ideas.empty() ? "Ideas" : "Ideas (" + std::to_string(bt.ideas.size()) + ")";
        const char* const faces[] = {"Pedirla", count.c_str(), "La que hay"};
        if (!has && bt.face == 2) bt.face = 0;
        segmented("cara", &bt.face, faces, has ? 3 : 2);
        const float w = ImGui::GetContentRegionAvail().x;
        if (bt.face == 0) {
            creating(app, w);
        } else {
            ImGui::BeginChild(bt.face == 1 ? "##ideas" : "##lahay");
            if (bt.face == 1) ideas(app);
            else changing(app, w), parts(app);
            ImGui::EndChild();
        }
        return ImGui::End();
    }
    if (has) {
        const char* const tabs[] = {"Crear otra", "Cambiar la que hay"};
        segmented("modo", &bt.tab, tabs, 2, std::min(380 * s, ImGui::GetContentRegionAvail().x));
        ImGui::Dummy(ImVec2(0, 2 * s));
    }
    const float avail = ImGui::GetContentRegionAvail().x, gap = 16 * s;
    const bool change = has && bt.tab == 1;
    const auto left = [&](float w) { change ? changing(app, w) : creating(app, w); };
    const auto right = [&] { change ? parts(app) : ideas(app); };
    if (avail > 720 * s) {
        const float w = std::floor((avail - gap) * 0.555f);
        ImGui::BeginGroup();
        left(w);
        ImGui::EndGroup();
        ImGui::SameLine(0, gap);
        ImGui::BeginChild("##derecha");
        right();
        ImGui::EndChild();
    } else {  // estrecha: lo de la derecha, debajo y cuando hay algo que enseñar
        const bool both = change || !bt.ideas.empty();
        ImGui::BeginChild("##arriba", ImVec2(0, both ? ImGui::GetContentRegionAvail().y * 0.6f : 0));
        left(ImGui::GetContentRegionAvail().x);
        ImGui::EndChild();
        if (both) {
            ImGui::BeginChild("##abajo");
            right();
            ImGui::EndChild();
        }
    }
    ImGui::End();
}

}  // namespace surge
