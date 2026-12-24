// «Canción desde la letra»: lo que hace la ventana (crear, cambiar, cantar, otras tomas). El dibujo está en song_panel.cpp.
//
// Todo lo que tarda va en trabajos en segundo plano, y nada toca el proyecto hasta que está terminado: entonces entra en un
// solo paso de deshacer. Mientras canta se puede seguir trabajando: lo que se cambie a mano manda, y lo cantado que ya no
// case con ello queda pendiente.
#include <algorithm>
#include <cmath>
#include <random>

#include "engine/audio/media_decoder.h"
#include "engine/timeline/clip_stretch.h"
#include "engine/timeline/edit_time.h"
#include "services/lyrics/lyrics.h"
#include "services/projects/project_io.h"
#include "services/util/paths.h"
#include "ui/beat/beat_ui.h"
#include "ui/heavy.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace theme;
using nlohmann::json;
using song::Song;
using song::SongRequest;
using Stage = SongUi::Stage;

namespace {

bool blank(const std::string& t) { return t.find_first_not_of(" \t\r\n") == std::string::npos; }

// Una tanda de canto, de principio a fin.
struct Turn {
    Song base, sent;                      // la del proyecto al empezar, y la que se canta
    song::SingJob job;
    std::vector<std::string> rewritten;   // líneas con melodía nueva: entra a la vez que su voz
    std::string label, projectId, voice;  // paso de deshacer, proyecto y nombre de la voz
    fs::path dir;
    bool whole = false;                   // la canción entera
    std::set<std::string> have;           // voces que ya tienen pista
    std::vector<song::SungFile> files;
    std::vector<song::VoiceMix> mix;
    voice::SungResult result;
};

uint64_t hashOf(uint64_t h, const void* data, size_t n) {
    const auto* p = static_cast<const unsigned char*>(data);
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 1099511628211ull;
    return h;
}
template <class T>
uint64_t hashOf(uint64_t h, const T& v) {
    return hashOf(h, &v, sizeof v);
}

// Cambia en cuanto cambia algo de la canción: su receta, las notas de su melodía, el tempo o la voz elegida.
uint64_t stampOf(App& app) {
    const Project& p = app.project_;
    if (!app.hasProject_ || p.song.empty()) return 0;
    uint64_t h = 1469598103934665603ull;
    h = hashOf(h, p.song.recipe.data(), p.song.recipe.size());
    h = hashOf(h, p.id.data(), p.id.size());
    h = hashOf(hashOf(h, p.bpm), p.song.start);
    if (const Track* const t = p.findTrack(p.song.melodyId))
        for (const Clip& c : t->clips) {
            h = hashOf(hashOf(hashOf(h, c.start), c.offset), c.length);
            for (const MidiNote& n : c.notes) h = hashOf(hashOf(hashOf(hashOf(h, n.start), n.length), n.pitch), n.velocity);
        }
    for (const auto& [part, id] : p.song.tracks) {   // si se borra o se calla un trozo de voz, ese verso vuelve a faltar
        const Track* const t = p.findTrack(id);
        h = hashOf(h, t != nullptr);
        if (t)
            for (const Clip& c : t->clips) h = hashOf(hashOf(hashOf(hashOf(h, c.start), c.length), c.muted), c.mediaId.data(), c.mediaId.size());
    }
    h = hashOf(h, app.vl_.model.data(), app.vl_.model.size());
    return h | 1u;
}

fs::path newVoicesFolder(App& app, const std::string& title) {
    const fs::path base = (!app.projectDir().empty() ? pathFromUtf8(app.projectDir()) / "Audio"
                           : app.settings_.projectsDir.empty() ? defaultDocumentsDirectory()
                                                               : pathFromUtf8(app.settings_.projectsDir)) / "Voces cantadas";
    // Restos de un cierre a medias. De hoy no: puede ser de otra ventana del programa.
    std::vector<fs::path> old;
    std::error_code ec, e;
    for (fs::recursive_directory_iterator it(base, ec), end; !ec && it != end; it.increment(ec)) {
        const std::string ext = pathToUtf8(it->path().extension());
        if ((ext == ".part" || ext == ".antes") && fs::file_time_type::clock::now() - it->last_write_time(e) > std::chrono::hours(24) && !e) old.push_back(it->path());
    }
    for (const fs::path& f : old) fs::remove(f, e);
    return base / pathFromUtf8(sanitizeFileName(title.empty() ? "Canción" : title) + " " + newId().substr(0, 6));
}

// Quita lo que haya dejado a medias una tanda. Solo sus archivos, y la carpeta si se queda vacía.
void discard(const Turn& t) {
    std::error_code e;
    for (const song::SingOutput& o : t.job.outputs) {
        fs::remove(pathFromUtf8(o.path), e);
        fs::remove(pathFromUtf8(o.path + ".part"), e);
    }
    fs::remove(t.dir, e);
}

void begin(SongUi& sg, Stage stage) {
    sg.stage = stage;
    sg.error.clear();
    sg.cancel = std::make_shared<std::atomic<bool>>(false);
    sg.progress = std::make_shared<std::atomic<double>>(0.0);
    sg.watch = std::make_shared<SongUi::Watch>();
}

// Si lo pidió el asistente, cómo ha acabado se cuenta también en la conversación.
void tellBack(App& app, const std::string& text, unsigned color = kGreen) {
    if (app.sg_->tell) app.producerSay(text, color);
    app.sg_->tell = false;
}

void fail(App& app, const std::string& what) {
    app.sg_->error = what;
    app.toast(what, kRed, 10);
    if (app.sg_->tell) app.producerMissed();
    tellBack(app, what, kRed);
}

// Los versos que ya no suenan o no dicen lo mismo que antes. El tempo no cuenta.
std::set<std::string> movedLines(const Song& before, const Song& after) {
    const auto key = [](const song::SungLine& l) {
        std::string t = l.line.text;
        for (const auto& v : l.notes)
            for (const song::SungNote& n : v) t += " " + std::to_string(n.start - l.start()) + "," + std::to_string(n.length) + "," + std::to_string(n.pitch);
        return t;
    };
    std::multiset<std::string> was;
    for (const song::SungLine* l : songui::verses(before)) was.insert(key(*l));
    std::set<std::string> out;
    for (const song::SungLine* l : songui::verses(after)) {
        if (const auto it = was.find(key(*l)); it != was.end()) was.erase(it);
        else out.insert(l->id);
    }
    return out;
}

// Los audios que hay debajo de un verso: si cambian, se ha vuelto a grabar.
std::string takesOn(const App& app, const std::string& line) {
    const auto& n = app.sg_->now;
    std::string out;
    for (const song::SungLine* l : songui::verses(n.song)) {
        if (l->id != line) continue;
        const auto at = [&](int tick) { return n.start + int64_t(n.song.secondsOf(tick) * app.project_.sampleRate); };
        for (const Track& t : app.project_.tracks)
            if (!t.isInstrument() && !edit::setAside(app.project_, t))
                for (const Clip& c : t.clips)
                    if (!c.muted && c.start < at(l->end()) && c.end() > at(l->start())) out += edit::stretchSource(c) + "|";
    }
    return out;
}

// Mete en el proyecto la canción (con su instrumental, si viene), en un solo paso de deshacer. 'follow': el proyecto toma el
// tempo y el tono de la canción; se decide al pedirla, no con lo que haya cuando está hecha.
bool put(App& app, Song s, const beat::BeatBuild* b, const std::vector<beat::Part>& only, const std::string& label, bool fresh, bool follow, const SongUi::Said& said = {}) {
    auto& sg = *app.sg_;
    Project copy = app.project_;   // se prueba en una copia: si no se puede, no ha cambiado nada
    std::string error;
    const bool own = beatui::hasOwnMaterial(app.project_);
    song::PutOptions o;
    o.only = only;
    o.fresh = fresh, o.follow = follow, o.back = said.reform;
    // Sin voz entrenada que los cante, los coros son para que los grabe la persona: con ellos, o al pedir más.
    const SongRequest &q = s.request, &had = sg.now.song.request;
    o.choirs = said.choirs || (fresh ? !sg.withVoice : app.project_.song.tracks.empty() && (q.harmonies != had.harmonies || q.doubles != had.doubles || q.adlibs != had.adlibs));
    o.semitones = said.semitones, o.silence = said.silence, o.key = said.key;
    song::PutResult r;
    if (!song::putSong(copy, s, b, app.pool_, o, r, error)) {
        fail(app, error);
        return false;
    }
    app.beginEdit(label);
    // Un proyecto recién abierto y sin nombre toma el de la canción: es el que se propone al guardar.
    if (app.projectFile_.empty() && copy.name == Project().name && !own && !s.title.empty()) copy.name = s.title;
    app.project_ = std::move(copy);
    app.endEdit();
    if (r.had && r.was.bpm != s.bpm) app.seek(std::llround(double(app.engine_.position()) * r.was.bpm / s.bpm));   // el cursor sigue en su compás
    for (const std::string& n : r.notes) app.toast(n, kText2, 8);
    songui::look(app, true);
    if (fresh) sg.whole = false, sg.wholeText.clear(), sg.editingId.clear(), sg.own.redo.clear();   // la caja abierta era la letra de la anterior
    sg.changed = r.had ? movedLines(r.was, s) : std::set<std::string>();
    sg.changedAt = ImGui::GetTime();
    // Lo que le ha pasado a la voz de la persona se dice siempre: es lo que no se puede volver a hacer con un botón.
    for (const std::string& id : r.own.redo) sg.own.redo[id] = takesOn(app, id);
    if (const std::string text = r.own.text(); !text.empty()) {
        const bool work = !r.own.redo.empty() || !r.own.aside.empty() || r.own.stuck > 0;
        app.toast(text, work ? kYellow : kGreen, work ? 16 : 9);
        if (sg.tell) app.producerSay(text, work ? kYellow : 0);
    }
    return true;
}

beat::BeatRequest inTone(const beat::BeatRequest& r, const song::KeyMove& k) { return k.any() ? beat::inKey(r, k.key, k.major ? 1 : 2) : r; }

// Hace la instrumental que pide la canción y lo mete todo. Sin 'music', la música se queda como está y es al momento.
// La música de una canción nueva la toca la IA, si es quien hace las instrumentales: con las notas de SURGE, que son las de la melodía de la voz. Y la vuelve a tocar si
// sonaba ella y la música ha cambiado. Cuando ya se ha cantado: las dos redes a la vez no caben en la tarjeta.
void build(App& app, const Song& s, const std::string& label, bool music, bool fresh, bool thenSing, const SongUi::Said& said = {}) {
    auto& sg = *app.sg_;
    sg.warnings.clear();
    sg.range = {};
    const std::string done = label == "Cambiar la letra" ? "La letra nueva ya está en la canción." : "La canción ya está cambiada.";
    const bool follow = !fresh || !sg.toSong || !beatui::hasOwnMaterial(app.project_);
    if (!music) {
        if (!put(app, s, nullptr, {}, label, fresh, follow, said)) return;
        if (thenSing) songui::sing(app);
        else tellBack(app, done);
        return;
    }
    begin(sg, Stage::Music);
    sg.withVoice = thenSing;
    if (fresh) songui::polishForget(app);
    beat::BuildOptions o;
    o.sampleRate = app.project_.sampleRate;
    // Un cambio pequeño (la melodía de la música calla donde ahora se canta) no rehace los demás instrumentos.
    beat::BeatRequest music0;
    Song base;
    if (!fresh && beat::currentRequest(app.project_, music0)) o.only = beat::changedParts(inTone(music0, said.key), s.beat);
    if (!fresh) song::currentSong(app.project_, base);
    const auto cancel = sg.cancel;
    const auto progress = sg.progress;
    const std::string projectId = app.project_.id;
    const bool hers = !fresh && beatui::ai::hers(app);   // también si aún la está tocando
    if (!fresh) beatui::ai::forget(app);
    heavy::beat(app, "Creando «" + s.title + "»", s.beat, o, 0, cancel, progress, [=, &app](std::shared_ptr<remote::Beat> made) {
        const beat::BeatBuild* const b = &made->build;
        auto& sg = *app.sg_;
        sg.stage = Stage::Idle;
        if (app.project_.id != projectId) return;   // se abrió otro proyecto
        if (cancel->load()) {
            if (sg.tell) app.producerMissed();
            return tellBack(app, "La canción se ha quedado sin hacer: se canceló.", kYellow);
        }
        if (!b->ok) return fail(app, b->error.empty() ? "La instrumental no ha salido. Vuelve a intentarlo." : b->error);
        Song next = s;
        if (!fresh) {   // si mientras tanto se ha tocado la canción, el cambio se hace sobre lo que hay ahora
            Song now;
            beat::BeatRequest music1;
            if (!song::currentSong(app.project_, now) || !beat::currentRequest(app.project_, music1)) return app.toast("La canción ya no está en el proyecto: no he cambiado nada.", kYellow, 7);
            if (!(music1 == music0)) return sg.answered = said, songui::change(app, s.request, label, thenSing);
            if (!(now == base)) {
                now = song::inKey(now, said.key);
                next = song::recompose(s.request, now);
                if (!next.ok) return fail(app, next.error);
                if (!(next.beat == s.beat) && !song::keepMusic(next, now, s.beat)) return sg.answered = said, songui::change(app, s.request, label, thenSing);
            }
        }
        const bool playing = app.engine_.isPlaying();
        if (!put(app, next, b, o.only, label, fresh, follow, said)) return;
        app.backupSoon();
        sg.band = fresh || hers || sg.bandSure ? app.project_.id : std::string();   // lo hace beatui::ai::tick
        sg.tab = 0;
        if (fresh) {
            app.selectedClip_.clear();
            app.multiSel_.clear();
            app.selectedTrack_ = app.project_.song.melodyId;
            if (!playing) app.seek(sg.now.start), app.fitPending_ = true;
        }
        if (thenSing) return songui::sing(app);
        tellBack(app, done);
        if (fresh)
            app.offer("«" + s.title + "» ya está en tu proyecto, con cada instrumento en su pista y la melodía de la voz con su letra.",
                      {{"Oírla", [&app] { app.seek(app.sg_->now.start), app.play(); }}}, kGreen);
    }, [&app](const std::string&) { app.sg_->stage = Stage::Idle; });
}

void finish(App& app, const std::shared_ptr<Turn>& t, const MasterPlan* plan);

int g_questions = 0;   // cuántas van: así se sabe si un cambio se ha hecho o se ha quedado en pregunta

// Antes de tocar nada. El último botón es siempre el de dejarla como está. Si lo ha pedido el asistente se contesta en la conversación, y allí se cuenta cómo acaba.
void question(App& app, const std::string& text, std::vector<std::pair<std::string, std::function<void()>>> choices) {
    ++g_questions;
    const bool talk = std::exchange(app.sg_->tell, false);
    if (talk)
        for (auto& [name, act] : choices) act = [&app, act = std::move(act)] { app.sg_->tell = true, act(); };
    choices.push_back({"Dejarla como está", [&app] { app.sg_->bandSure = false; }});
    app.dropToasts("pregunta de la canción");
    if (talk) return app.producerQuestion(text, std::move(choices));
    app.offer(text, std::move(choices), kYellow, 40);
    app.toasts_.back().tag = "pregunta de la canción";
}

// La voz va sobre la forma de la letra. Si se le han quitado, repetido o movido partes a la canción, lo que se cante caería en otro sitio: antes se pregunta.
// 'then' lo hace con la canción ya de vuelta en su forma.
void askShape(App& app, const std::string& yes, std::function<void()> then) {
    const bool mine = song::ownVoice(app.project_, app.sg_->now.song, &app.pool_).lines.size() > 0;
    question(app, "La canción tiene partes quitadas, repetidas o cambiadas de sitio, y para esto tiene que volver a la forma de la letra. " +
                      std::string(mine ? "Lo que has grabado se va con sus versos; lo que ya no tenga sitio se queda aparte, sin borrarse." : app.sg_->now.song.sungBy.empty() ? "" : "La voz hay que cantarla otra vez."),
             {{yes, std::move(then)}});
}
void askShape(App& app, bool thenSing) {
    askShape(app, thenSing ? "Volver a su forma y cantarla" : "Volver a su forma", [&app, thenSing] {
        songui::look(app, true);
        if (!app.sg_->now.has || songui::busy(*app.sg_)) return;
        app.sg_->answered.reform = true;
        songui::change(app, app.sg_->now.song.request, "Volver a la forma de la letra", thenSing);
    });
}

// Un cambio que deja sin valor lo que la persona ya ha grabado, o que lo saca de tono, se pregunta. false: se puede hacer tal cual.
bool askVoice(App& app, const Song& before, const Song& next, const std::set<std::string>& recorded, const SongUi::Said& said, const std::function<void(const SongUi::Said&)>& then) {
    const song::Against x = song::against(before, next, recorded);
    const std::string versos = x.recorded == 1 ? "el verso que has grabado" : "los " + std::to_string(x.recorded) + " versos que has grabado";
    const auto with = [&](int semitones, bool silence) {
        SongUi::Said s = said;
        s.voice = true, s.semitones = semitones, s.silence = silence;
        return [then, s] { then(s); };
    };
    if (2 * x.tune > x.recorded || (x.tune > 3 && x.words == 0 && x.lost == 0))
        return question(app, "Con eso cambia la melodía de " + (x.tune == x.recorded ? versos : std::to_string(x.tune) + " de " + versos) + ", y habría que grabar" + (x.tune == 1 ? "lo" : "los") + " otra vez. Lo de ahora se quedaría callado en su pista, sin borrarse.",
                        {{x.tune == 1 ? "Cambiarla y grabarlo otra vez" : "Cambiarla y grabarlos otra vez", with(0, true)}}), true;
    if (x.semitones != 0) {
        const int n = std::abs(x.semitones);
        const std::string verb = x.semitones > 0 ? "sube " : "baja ";
        return question(app, "La canción " + verb + std::to_string(n) + (n == 1 ? " semitono" : " semitonos") + ", y tu voz está grabada en el tono de ahora: si no va con ella, desafina." + (n > 3 ? " Movida tanto, puede sonar rara." : ""),
                        {{x.semitones > 0 ? "Subir también mi voz" : "Bajar también mi voz", with(x.semitones, false)}, {"La grabo otra vez", with(0, true)}}), true;
    }
    if (2 * (x.lost + x.words) > x.recorded && x.lost + x.words > 2)
        return question(app, "De " + versos + ", " + std::to_string(x.lost + x.words) + " no están en esta letra. Lo grabado de esos se queda aparte o hay que cantarlo otra vez; no se borra nada.", {{"Cambiar la letra", with(0, false)}}), true;
    return false;
}

// Un trozo de asentar la voz, en su hilo: 'work' cuenta lo que lleva, de 'from' a 'to' del total. Si falla o se cancela, lo cantado no se
// pierde: entra tal cual, sin el máster nuevo.
void settling(App& app, const std::shared_ptr<Turn>& t, double from, double to, std::function<void(const std::atomic<bool>&, std::atomic<double>&)> work, std::function<void()> then) {
    const auto cancel = app.sg_->cancel;
    const auto progress = app.sg_->progress;
    const auto whatever = [&app, t] {
        app.sg_->stage = Stage::Idle;
        finish(app, t, nullptr);
    };
    app.jobs_.submit("Mezclando la voz", [=](Job& job) -> std::function<void()> {
        {
            std::atomic<double> part{0};
            const ProgressMirror mirror([&] {
                progress->store(from + (to - from) * part.load());
                job.progress.store(progress->load());
                if (job.cancel.load()) cancel->store(true);
            });
            work(*cancel, part);
        }
        return [=] { cancel->load() ? whatever() : then(); };
    }, [whatever](const std::string&) { whatever(); });
}

// Al cantar hay que asentar la voz en la mezcla: se mide lo que suena de verdad (la instrumental de SURGE con sus volúmenes de ahora, o la que
// haya traído la persona) y la voz se pone a su lado. La primera vez, o al cantarla entera, se ensaya también el máster en una copia.
// Las mezclas se montan aquí, en el hilo de la interfaz, porque pueden llevar complementos VST3.
void rehearse(App& app, const std::shared_ptr<Turn>& t) {
    auto& sg = *app.sg_;
    const auto sung = sg.watch;  // los versos siguen marcados como cantados
    begin(sg, Stage::Mixing);
    sg.watch = sung;
    syncPluginStates(app);
    const auto music = std::make_shared<song::Mixdown>(song::musicMix(app.project_, app.pool_));
    settling(app, t, 0, t->whole ? 0.6 : 1, [=](const std::atomic<bool>& cancel, std::atomic<double>& done) {
        std::vector<song::SungFile> need;
        for (const song::SungFile& f : t->files)
            if (t->whole || !t->have.count(f.part)) need.push_back(f);
        std::atomic<double> heard{0}, voices{0};
        const ProgressMirror mirror([&] { done.store(0.3 * heard.load() + 0.7 * voices.load()); });
        const double lufs = song::musicLoudness(*music, &cancel, &heard);
        heard.store(1);
        t->mix = song::planVoices(t->sent, need, lufs, &cancel, &voices);
    }, [=, &app] {
        Project copy = app.project_;
        MediaPool pool = app.pool_;
        for (const song::SungFile& f : t->files) pool.add(f.media);
        Song s = t->sent;
        song::PlaceResult r;
        std::string error;
        const auto mix = std::make_shared<song::Mixdown>();
        if (t->whole && copy.id == t->projectId && song::placeVoices(copy, s, t->job, t->files, t->mix, r, error)) *mix = song::songMix(std::move(copy), pool);
        if (!mix->graph) {
            app.sg_->stage = Stage::Idle;
            return finish(app, t, nullptr);
        }
        const auto plan = std::make_shared<MasterPlan>();
        settling(app, t, 0.6, 1, [=](const std::atomic<bool>& cancel, std::atomic<double>& done) { *plan = song::planSongMaster(*mix, &cancel, &done); }, [=, &app] {
            app.sg_->stage = Stage::Idle;
            finish(app, t, plan->ok ? plan.get() : nullptr);
        });
    });
}

void nextAsked(App& app) {
    auto& sg = *app.sg_;
    while (sg.stage == Stage::Idle && !sg.queue.empty()) {
        const SongUi::Ask a = sg.queue.front();
        sg.queue.erase(sg.queue.begin());
        songui::again(app, a.line, a.melody);
    }
}

// Las voces cantadas, al proyecto.
void finish(App& app, const std::shared_ptr<Turn>& t, const MasterPlan* plan) {
    auto& sg = *app.sg_;
    const auto lost = [&](const std::string& why) {   // lo que esperaba detrás era para esta canción
        sg.queue.clear();
        fail(app, why + " Las voces están en " + pathToUtf8(t->dir) + ".");
    };
    Song now;
    if (app.project_.id != t->projectId || !app.hasProject_) return lost("Ya ha terminado de cantar, pero esa canción no está abierta.");
    if (!song::currentSong(app.project_, now)) return lost("Ya ha terminado de cantar, pero la canción ya no está en el proyecto.");
    Project copy = app.project_;
    Song next = t->sent;
    if (!(now == t->base)) {   // se ha tocado algo mientras cantaba: manda lo que hay ahora
        next = now;
        song::landSung(next, t->base, t->sent, t->rewritten, t->job);
        if (t->job.lines.empty()) return lost("La canción ha cambiado mientras cantaba y lo cantado ya no casa con ella. No se ha tocado nada: vuelve a pedirlo.");
    }
    // Mientras cantaba se puede haber quitado o movido una parte: lo de esos versos no tiene dónde ir.
    if (const std::set<std::string> gone = song::astray(app.project_); std::erase_if(t->job.lines, [&](const std::string& id) { return gone.count(id) != 0; }) > 0) {
        t->whole = false;
        if (t->job.lines.empty()) return lost("Esa parte se ha quitado o movido mientras cantaba, y lo cantado ya no tiene su sitio. No se ha tocado nada.");
        app.toast("Mientras cantaba se han quitado o movido partes: lo de esos versos no lo he puesto.", kYellow, 9);
    }
    song::PlaceResult r;
    std::string error;
    if (!song::placeVoices(copy, next, t->job, t->files, t->mix, r, error)) return lost(error);
    if (t->rewritten.empty()) song::store(copy, next);
    else if (song::ApplyResult ar; !song::apply(copy, next, {-1, false}, ar, error)) return lost(error);
    for (const song::SungFile& f : t->files) app.pool_.add(f.media);
    if (plan) song::setSongMaster(copy, *plan);
    const bool first = t->have.empty();
    app.beginEdit(t->label);
    app.project_ = std::move(copy);
    app.endEdit();
    platform::persistStorage();
    if (first && !r.trackIds.empty()) {
        app.selectedClip_.clear();
        app.multiSel_.clear();
        app.selectedTrack_ = r.trackIds.front();
        if (!app.engine_.isPlaying()) app.fitPending_ = true;
    }
    for (const std::string& n : r.tell) app.toast(n, kText2, 9);
    sg.warnings = t->result.warnings;
    if (t->whole) {
        sg.range = t->result.range;
        if (sg.range.suggest != 0 && !sg.warnings.empty()) sg.warnings.pop_back();  // el del registro es el último, y la ventana lo dice con su botón
    }
    songui::look(app, true);
    sg.polish.after = true, sg.polish.project = app.project_.id;   // si se repasa siempre, ahora le toca a la IA
    const size_t left = sg.now.pending.size();
    if (!sg.queue.empty()) return nextAsked(app);
    if (t->whole) {
        const std::string text = "«" + next.title + "» ya la canta " + t->voice + (left ? ". Quedan " + std::to_string(left) + " líneas por cantar." : ". Cada voz va en su pista.");
        app.offer(text, {{"Oírla", [&app] { app.seek(app.sg_->now.start), app.play(); }}}, left ? kYellow : kGreen);
        tellBack(app, text);
    } else if (t->job.lines.size() == 1) {
        const std::string id = t->job.lines[0];
        const song::SungLine* l = sg.now.song.find(id);
        const std::string text = "Ya está la línea nueva" + (l ? ": «" + l->line.text + "»" : std::string("."));
        app.offer(text, {{"Oírla", [&app, id] { songui::hear(app, id); }}}, kGreen, 8);
        tellBack(app, text);
    } else {
        const std::string text = std::to_string(t->job.lines.size()) + " líneas cantadas y puestas en su sitio.";
        app.toast(text, kGreen, 7);
        tellBack(app, text);
    }
}

// Manda cantar 'sent'. Al acabar entra en el proyecto con el nombre de paso 'label'.
void perform(App& app, const Song& base, const Song& sent, const std::vector<std::string>& lines, const std::vector<std::string>& rewritten, const std::string& label, const std::set<std::string>& skip = {}) {
    auto& sg = *app.sg_;
    const voice::VoiceCard* const card = songui::singer(app);
    if (!card) return;
    const auto t = std::make_shared<Turn>();
    t->base = base;
    t->sent = sent;
    t->rewritten = rewritten;
    t->label = label;
    t->projectId = app.project_.id;
    t->voice = card->name;
    t->dir = newVoicesFolder(app, sent.title);
    for (const auto& [part, id] : app.project_.song.tracks)
        if (app.project_.findTrack(id)) t->have.insert(part);
    const std::set<std::string> asked(lines.begin(), lines.end());
    const auto all = songui::verses(sent);
    t->whole = std::all_of(all.begin(), all.end(), [&](const song::SungLine* l) { return asked.count(l->id) != 0; });
    song::SingOptions o;
    const voice::Paths paths = app.vl_.paths;
    o.baseDir = pathToUtf8(paths.base);
    o.guideDir = pathToUtf8(voice::guideDir(paths));
    o.outDir = pathToUtf8(t->dir);
    o.sampleRate = app.project_.sampleRate;
    o.seed = sent.request.seeds.melody | 1u;
    if (!t->whole) o.lines = lines;
    o.skip = skip;
    std::string error;
    if (!song::makeSingJob(sent, *card, o, t->job, error)) return fail(app, error);
    std::error_code ec;
    fs::create_directories(t->dir, ec);
    if (ec) return fail(app, "No se pudo crear la carpeta " + pathToUtf8(t->dir) + ": " + ec.message());
    voice::applyCompute(t->job.request, app.voiceCompute(), false);
    if (t->whole) songui::polishForget(app, false);   // la que se estaba repasando ya no va a ser la suya

    begin(sg, Stage::Singing);
    sg.withVoice = true;
    sg.watch->sing.expect(t->job.request);
    const auto watch = sg.watch;
    const auto cancel = sg.cancel;
    const int sampleRate = app.project_.sampleRate;
    app.jobs_.submit("Cantando «" + sent.title + "»", [=, &app](Job& job) -> std::function<void()> {
        const auto stop = [&](const std::string& why) -> std::function<void()> {
            discard(*t);
            const bool cancelled = cancel->load() || why == "Cancelado";
            return [&app, why, cancelled] {
                auto& sg = *app.sg_;
                sg.stage = Stage::Idle;
                sg.queue.clear();
                if (cancelled) {
                    songui::look(app, true);
                    const int left = sg.now.has ? int(sg.now.pending.size()) : 0;
                    const std::string text = left ? "He dejado de cantar. " + std::string(left == 1 ? "Queda 1 verso" : "Quedan " + std::to_string(left) + " versos") + " por cantar." : std::string("He dejado de cantar. No ha cambiado nada en tu canción.");
                    app.toast(text, kText2, 6);
                    if (sg.tell) app.producerMissed();
                    tellBack(app, text, kYellow);
                } else {
                    sg.tools = {};  // puede que falte una pieza que antes estaba: se vuelve a mirar, y el siguiente «Cantar» la pone
                    fail(app, why);  // ya es una frase entera
                }
            };
        };
        voice::WorkerResult r;
        {
            // Puede callar medio minuto mientras convierte una línea: al cerrar el programa no se le espera.
            const ProgressMirror mirror([&] { if (job.cancel.load()) cancel->store(true); });
            r = voice::runWorker(paths, voiceui::processRunner(), "sing", t->job.request,
                                 [&](const voice::WorkerEvent& ev) {
                                     if (ev.event == "notice") app.postNotice(ev.message);
                                     const std::lock_guard<std::mutex> lk(watch->m);
                                     watch->sing.feed(ev);
                                     job.progress.store(watch->sing.value);
                                 },
                                 cancel.get());
        }
        if (cancel->load() || r.cancelled) return stop("Cancelado");
        if (!r.ok) return stop(r.error);
        if (r.result.value("status", std::string()) == "cancelled") return stop("Cancelado");
        std::vector<std::string> failed;
        {
            const std::lock_guard<std::mutex> lk(watch->m);
            failed = watch->sing.failed();
        }
        const auto none = [&] { return stop(t->result.warnings.empty() ? "No ha salido ninguna línea." : t->result.warnings.front()); };
        if (!voice::parseSung(r.result, t->result)) return none();
        if (!failed.empty() && !song::dropFailed(t->sent, t->job, failed)) return none();
        std::string error;
        for (const voice::SungTrack& x : t->result.parts) {
            const fs::path f = pathFromUtf8(x.path);
            auto m = std::make_shared<MediaItem>();
            m->id = newId();
            m->path = x.path;
            m->name = pathToUtf8(f.filename());
            m->buffer = decodeMedia(f, sampleRate, error, nullptr, &m->info);
            if (!m->buffer) return stop("No se ha podido abrir lo cantado. " + error + ".");
            m->peaks = std::make_shared<PeakCache>(m->buffer);
            t->files.push_back({x.part, std::move(m)});
        }
        job.progress.store(1.0);
        return [t, &app] {
            app.sg_->stage = Stage::Idle;
            const bool fresh = std::any_of(t->files.begin(), t->files.end(), [&](const song::SungFile& f) { return !t->have.count(f.part); });
            if (app.project_.id == t->projectId && !app.project_.song.empty() && (t->whole || fresh)) rehearse(app, t);
            else finish(app, t, nullptr);
        };
    }, [&app, t](const std::string&) {
        discard(*t);
        app.sg_->stage = Stage::Idle;
        app.sg_->queue.clear();
        if (std::exchange(app.sg_->tell, false)) app.producerMissed();
    });
}

// Pone lo que falte para cantar y sigue con lo que se iba a hacer.
void install(App& app, std::function<void()> then) {
    auto& sg = *app.sg_;
    begin(sg, Stage::Guide);
    sg.withVoice = true;
    const auto watch = sg.watch;
    const auto cancel = sg.cancel;
    const auto progress = sg.progress;
    const voice::Paths paths = app.vl_.paths;
    const std::string projectId = app.project_.id;
    app.jobs_.submit("Preparando la voz guía", [=, &app](Job& job) -> std::function<void()> {
        voice::SingTools t;
        std::string error;
        const ProgressMirror mirror([&] { if (job.cancel.load()) cancel->store(true); });
        const bool ok = voice::installSinger(paths, voiceui::processRunner(),
                                             [&](const std::string& text, double v, const std::string& line) {
                                                 const std::lock_guard<std::mutex> lk(watch->m);
                                                 watch->text = text;
                                                 watch->line = line;
                                                 progress->store(v);
                                                 job.progress.store(v);
                                             },
                                             cancel.get(), t, error);
        job.progress.store(1.0);
        return [=, &app] {
            auto& sg = *app.sg_;
            sg.stage = Stage::Idle;
            if (t.known) sg.tools = t;
            if (ok && app.hasProject_ && app.project_.id == projectId) return then();
            sg.queue.clear();
            if (ok) return app.toast("La voz guía ya está lista. Vuelve a la canción y pídele que la cante.", kGreen, 9);   // ahora hay otra abierta: la que hay no lo ha pedido
            if (cancel->load() || error == "Cancelado") app.toast("Descarga parada. La próxima vez sigue por donde iba.", kText2, 6);
            else fail(app, error);
        };
    }, [&app](const std::string&) {
        app.sg_->stage = Stage::Idle;
        app.sg_->queue.clear();
    });
}

// Líneas que suenan distinto entre dos canciones.
std::vector<std::string> changedLines(const Song& before, const Song& after) {
    const std::vector<std::string> was = song::pendingLines(before);
    std::vector<std::string> out;
    for (const std::string& id : song::pendingLines(after))
        if (std::find(was.begin(), was.end(), id) == was.end()) out.push_back(id);
    return out;
}

// Lo que se sabe de cómo canta esa voz y se ha pedido usar: su manera, su ritmo, las dos cosas o ninguna.
voice::SingerHabits habitsOf(const voice::VoiceCard& c, const SongRequest& r) {
    voice::SingerHabits all = voice::habitsFrom(c.manner()), out;
    if (r.ownWay) out = all;
    out.flow = r.ownFlow ? std::move(all.flow) : voice::SingerHabits::Flow{};
    return out;
}

// Lo escrito, convertido en una petición: la frase del estilo, y encima lo elegido con los botones.
SongRequest requestOf(App& app) {
    auto& sg = *app.sg_;
    std::vector<std::string> words;
    std::string summary;
    SongRequest r = song::requestFrom(sg.lyrics, sg.style, sg.seed, &summary), scratch;
    sg.styleRead = beat::parseRequest(song::readVoiceWords(sg.style, scratch, words), nullptr, sg.seed);
    sg.styleNote = sg.styleRead.kind == beat::RequestKind::Nothing ? summary.substr(0, summary.find('\n')) : std::string();
    sg.styleRead.understood.insert(sg.styleRead.understood.end(), words.begin(), words.end());

    // Lo elegido con los botones manda, salvo que la frase acabe de decir otra cosa.
    auto& k = sg.pick;
    const SongRequest& was = sg.said;
    if (r.accent != was.accent) k.accent = -1;
    if (r.verse != was.verse) k.verse = -1;
    if (r.chorus != was.chorus) k.chorus = -1;
    if (r.doubles != was.doubles || r.harmonies != was.harmonies || r.adlibs != was.adlibs) k.backing = -1;
    if (r.tune != was.tune) k.tune = -1;
    if (r.pace != was.pace) k.pace = -2;
    if (r.voice.mid != was.voice.mid) k.who = -1;
    if (r.ownWay != was.ownWay) k.way = -1;
    if (r.ownFlow != was.ownFlow) k.flow = -1;
    sg.said = r;
    sg.said.lyrics.clear();
    if (k.accent >= 0) r.accent = song::Accent(k.accent);
    if (k.verse >= 0) r.verse = song::Delivery(k.verse);
    if (k.chorus >= 0) r.chorus = song::Delivery(k.chorus);
    if (k.backing >= 0) r.doubles = r.harmonies = r.adlibs = k.backing == 3 ? -1 : k.backing;
    constexpr float tunes[] = {0.1f, 0.35f, 0.9f, -1.0f};
    if (k.tune >= 0) r.tune = tunes[k.tune];
    if (k.pace >= -1) r.pace = k.pace;
    if (k.way >= 0) r.ownWay = k.way == 1;
    if (k.flow >= 0) r.ownFlow = k.flow == 1;
    r.transpose = std::clamp(r.transpose + k.transpose, -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
    if (k.who >= 0 && size_t(k.who) < song::singers().size()) r.voice = song::singers()[size_t(k.who)].range;
    // La voz entrenada trae su propio registro: manda sobre lo que diga la frase.
    if (const voice::VoiceCard* c = sg.sing ? songui::singer(app) : nullptr) {
        if (const voice::VoiceRange range = c->range(); range.known()) r.voice = range;
        r.singer = habitsOf(*c, r);   // y cómo canta: registro cómodo, velocidad, dibujo de sus frases y su ritmo
    }
    if (sg.toSong && app.hasProject_ && beatui::hasOwnMaterial(app.project_)) {
        r.beat.bpm = app.project_.bpm;
        r.beat.fixedBpm = true;
        int key = 0;
        pitch::Scale scale = pitch::Scale::Minor;
        if (r.beat.key < 0 && !app.project_.key.empty() && pitch::parseKey(app.project_.key, key, scale))
            r.beat.key = key, r.beat.mode = scale == pitch::Scale::Major ? 1 : 2, r.beat.fixedKey = r.beat.fixedMode = true;
    }
    return r;
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------------

namespace songui {

bool busy(const SongUi& sg) { return sg.stage != Stage::Idle; }

uint32_t nextSeed(SongUi& sg) {
    if (sg.seed == 0) sg.seed = std::random_device{}() | 1u;
    sg.seed = sg.seed * 1664525u + 1013904223u;
    return sg.seed = (sg.seed >> 4) | 1u;
}

std::vector<const song::SungLine*> verses(const Song& s) {
    std::vector<const song::SungLine*> out;
    for (const song::VoicePart& p : s.parts)
        if (&p == &s.parts[0] || p.id == "coros")
            for (const song::SungLine& l : p.lines)
                if (!l.empty() && std::none_of(out.begin(), out.end(), [&](const song::SungLine* x) { return x->id == l.id; })) out.push_back(&l);
    std::stable_sort(out.begin(), out.end(), [](const song::SungLine* a, const song::SungLine* b) { return a->start() < b->start(); });
    return out;
}

const voice::VoiceCard* singer(App& app) {
    if (platform::kIsWeb) return nullptr;
    const voice::VoiceCard* c = voiceui::current(app);
    return c && c->error().empty() && c->rights.complete() ? c : nullptr;
}

std::string blocked(App& app) {
    if (platform::kIsWeb) return "La voz se canta en el programa de Windows: aquí se hace la música y la melodía.";
    if (const std::string why = voiceui::convertBlocked(app); !why.empty()) return why;
    const voice::VoiceCard* const c = singer(app);
    if (c && c->info.contains("f0") && c->info["f0"].is_boolean() && !c->info["f0"].get<bool>()) return "Esta voz no sabe entonar: habla, pero no canta. Elige otra o vuelve a entrenarla.";
    return {};
}

void ready(App& app) {
    if (!platform::kIsWeb) {
        app.voiceEnsurePaths();
        if (!app.vl_.installRead) app.voiceRefreshInstall();
        if (!app.vl_.voicesListed) app.voiceRefreshLibrary();
    }
    look(app, true);
}
void prepare(App& app, bool tell) {
    ready(app);
    app.sg_->tell = tell;
    if (!tell || (singer(app) && blocked(app).empty() && !app.sg_->tools.ready)) app.openSong();
}

void checkTools(App& app) {
    auto& sg = *app.sg_;
    if (platform::kIsWeb || sg.checking || sg.tools.known || busy(sg)) return;
    app.voiceEnsurePaths();
    if (!app.vl_.installRead) app.voiceRefreshInstall();
    if (!app.vl_.install.installed || app.vl_.install.outdated || app.vl_.installing) return;
    sg.checking = true;
    const voice::Paths paths = app.vl_.paths;
    app.jobs_.submit("Mirando la voz guía", [&app, paths](Job& job) -> std::function<void()> {
        const auto r = voice::runWorker(paths, voiceui::processRunner(), "sing-check", {{"guide_dir", pathToUtf8(voice::guideDir(paths))}}, nullptr, &job.cancel, 90 * 1000);
        job.progress.store(1.0);
        voice::SingTools t = voice::parseSingTools(r.result);
        if (!r.ok) t = {}, t.known = true, t.message = r.error;
        return [&app, t] {
            app.sg_->checking = false;
            app.sg_->tools = t;
        };
    }, [&app](const std::string& why) {
        app.sg_->checking = false;
        app.sg_->tools.known = true;
        app.sg_->tools.message = why;
    });
}

void read(App& app, bool now) {
    auto& sg = *app.sg_;
    if (sg.seed == 0) nextSeed(sg);
    const voice::VoiceCard* const c = sg.sing ? singer(app) : nullptr;
    const voice::VoiceRange range = c ? c->range() : voice::VoiceRange{};
    const bool own = sg.toSong && app.hasProject_ && beatui::hasOwnMaterial(app.project_);
    const int knows = c ? int(c->hasManner()) + 2 * int(c->hasFlow()) : 0;
    char tail[270];
    std::snprintf(tail, sizeof tail, "\x1f%d %d %d %d %d %d %d %d %d %d%d\x1f%.1f %.1f %.1f\x1f%.3f %s\x1f%u", sg.pick.accent, sg.pick.verse, sg.pick.chorus, sg.pick.backing, sg.pick.tune, sg.pick.pace, sg.pick.transpose, sg.pick.who, sg.pick.way, sg.pick.flow, knows,
                  range.low, range.mid, range.high, own ? app.project_.bpm : 0.0, own ? app.project_.key.substr(0, 40).c_str() : "", sg.seed);
    const std::string key = sg.lyrics + "\x1f" + sg.style + tail;
    const double t = ImGui::GetTime();
    if (key != sg.askedKey) {
        sg.askedKey = key;
        sg.readAt = t + 0.3;
    }
    if (key == sg.readKey || (!now && t < sg.readAt)) return;
    sg.readKey = key;
    sg.asked = requestOf(app);
    sg.letter = song::readLyrics(sg.lyrics, sg.asked.accent);
    sg.draft = song::compose(sg.asked);
    beat::BuildOptions o;
    sg.musicSeconds = sg.draft.ok ? beat::estimateBuildSeconds(sg.draft.beat, o) : 0;
}

void look(App& app, bool now) {
    auto& n = app.sg_->now;
    const double t = ImGui::GetTime();
    if (!now && t < n.lookAt) return;
    n.lookAt = t + 0.25;
    const uint64_t stamp = stampOf(app);
    if (stamp == n.stamp) return;
    n.stamp = stamp;
    if (auto& sg = *app.sg_; sg.seen != app.project_.id) {   // lo que se contaba era de la canción de antes
        sg.seen = app.project_.id;
        sg.error.clear();
        sg.range = {};
        sg.warnings.clear();
        sg.changed.clear();
        sg.editingId.clear();
        sg.wholeText.clear();
        sg.whole = false;
    }
    n.pending.clear();
    n.edits.clear(), n.selfEdits.clear();
    n.has = stamp != 0 && song::currentSong(app.project_, n.song, &n.edits);
    if (n.has && !n.edits.empty()) n.selfEdits = song::handNotes(app.project_, true);
    if (!n.has) {
        n.song = Song();
        return polishLook(app);
    }
    n.start = song::songStart(app.project_, n.song);
    const voice::VoiceCard* const c = singer(app);
    for (const std::string& id : song::pendingLines(n.song, c ? c->path : std::string())) n.pending.insert(id);
    polishLook(app);
}

void create(App& app) {
    auto& sg = *app.sg_;
    if (busy(sg)) return;
    if (!app.hasProject_) app.newUntitledProject();
    read(app, true);
    if (!sg.draft.ok) return app.toast(sg.draft.error, kYellow, 8);
    const bool voice = sg.sing && blocked(app).empty() && singer(app);
    const Song s = sg.draft;
    nextSeed(sg);   // si se pide otra, que salga distinta
    build(app, s, "Crear canción", true, true, voice);
}

// Cambia de tono o de tempo lo que hay, sin volver a componer nada: se mueven las notas, con lo retocado a mano y las partes donde estén, y la voz con ellas.
static void shift(App& app, const Song& was, const song::KeyMove& key, double bpm, const std::string& label, bool recorded, bool thenSing, const SongUi::Said& said) {
    auto& sg = *app.sg_;
    int stuck = 0;
    std::vector<std::string> redo;
    Project copy = app.project_;
    if (key.any() && !song::rekey(copy, app.pool_, key, {said.semitones, said.silence}, &redo)) return fail(app, "No he podido cambiar el tono: la canción ya no está en el proyecto.");
    if (bpm > 0 && !song::retime(copy, app.pool_, bpm, &stuck)) return fail(app, "A " + beatui::bpmText(bpm) + " BPM no puede ir: pídela entre 40 y 300.");
    const bool was0 = beatui::ai::hers(app);
    const int way = beatui::ai::forget(app);
    app.beginEdit(label);
    app.project_ = std::move(copy);
    app.endEdit();
    if (bpm > 0) app.seek(std::llround(double(app.engine_.position()) * was.bpm / bpm));
    app.backupSoon();
    look(app, true);
    for (const std::string& id : redo) sg.own.redo[id] = takesOn(app, id);
    std::string text;
    if (key.any()) {
        text = "De " + beat::compose(was.beat).keyText() + " a " + beat::compose(sg.now.song.beat).keyText() + ": las mismas notas, " + (key.turn ? "cambiando las que hacen falta, y también las que pusiste a mano." : "también las que pusiste a mano.");
        if (said.semitones != 0) text += said.semitones > 0 ? " Tu voz sube con ella." : " Tu voz baja con ella.";
        if (said.silence) text += " Lo que habías grabado se queda callado en su pista, sin borrarse.";
        else if (!redo.empty()) text += redo.size() == 1 ? " Hay un verso que tienes que volver a grabar: está marcado en la lista." : " Hay " + std::to_string(redo.size()) + " versos que tienes que volver a grabar: están marcados en la lista.";
    }
    text += beatui::ai::turned(app, was0, way, false);
    if (bpm > 0) {
        song::OwnChange own;
        own.stretched = recorded, own.stuck = stuck;
        text += (text.empty() ? "" : " ") + std::string("De ") + beatui::bpmText(was.bpm) + " a " + beatui::bpmText(bpm) + " BPM. " + own.text();
    }
    app.toast(text, stuck || !redo.empty() ? kYellow : kGreen, 9);
    if (thenSing) return songui::sing(app);
    tellBack(app, text);
}

void forSinger(App& app, SongRequest& r, bool other) {
    const voice::VoiceCard* const c = singer(app);
    if (!c) return;
    const voice::VoiceRange v = c->range();
    const voice::SingerHabits habits = habitsOf(*c, r);
    if (other) r = song::forVoice(r, v.known() ? v : r.voice, habits);
    // La misma voz es la que la cantó, aunque se haya vuelto a entrenar y su registro ya no sea idéntico.
    else if (app.sg_->now.song.sungBy == c->path || (v.low == r.voice.low && v.mid == r.voice.mid && v.high == r.voice.high)) r.singer = habits;
}

bool setFlow(App& app, SongRequest& r, bool own) {
    if (own) {
        const voice::VoiceCard* const c = singer(app);
        if (!c || !c->hasFlow()) return false;
        r.singer.flow = voice::habitsFrom(c->manner()).flow;
    }
    r.ownFlow = own;
    return true;
}

void change(App& app, const SongRequest& asked, const std::string& label, bool thenSing) {
    auto& sg = *app.sg_;
    if (busy(sg)) return;
    SongUi::Said said = std::exchange(sg.answered, {});
    const bool back = said.reform;
    look(app, true);
    if (!sg.now.has) return;
    const Song was = sg.now.song;
    const bool moved = song::reshaped(app.project_);
    const std::set<std::string> recorded = song::ownVoice(app.project_, was, &app.pool_).lines;
    const auto again = [&app, asked, label, thenSing](const SongUi::Said& s) { app.sg_->answered = s, change(app, asked, label, thenSing); };
    const bool sings = thenSing && blocked(app).empty() && singer(app);
    // Otro tono: primero se mueve lo que hay, y lo que se pida además se hace sobre eso.
    SongRequest r = asked;
    const song::KeyMove key = song::otherKey(was, r, said.by);
    const Song before = song::inKey(was, key);
    // Solo otro tono. O solo otro tempo, con algo que no se puede volver a hacer: una voz grabada o las partes cambiadas de sitio. Va todo con él, y ni una
    // nota se mueve de su compás.
    double bpm = 0;
    const bool tempo = (moved || !recorded.empty()) && song::onlyTempo(before, r, bpm);
    if (!back && (tempo || (key.any() && song::sameRequest(before, r)))) {
        if (key.any() && !said.voice && !recorded.empty() && askVoice(app, was, before, recorded, said, again)) return;
        return shift(app, was, key, tempo ? bpm : 0, label, !recorded.empty(), sings, said);
    }
    if (!back && moved) return askShape(app, "Cambiarla así", [again, said] {
        SongUi::Said s = said;
        s.reform = true;
        again(s);
    });
    Song next = song::recompose(r, before);
    if (!next.ok) return app.toast(next.error, kYellow, 8), tellBack(app, next.error, kYellow);
    if (next == before && !key.any() && !back) return app.toast("La canción ya estaba así.", kText2, 4), tellBack(app, "La canción ya estaba así.", kText2);
    if (!said.voice && !recorded.empty() && askVoice(app, was, next, recorded, said, again)) return;
    said.key = key;
    // Si se ha borrado la instrumental (para cantar sobre otra música), no se vuelve a hacer sola.
    beat::BeatRequest music;
    bool rebuild = beat::currentRequest(app.project_, music);
    music = rebuild ? inTone(music, key) : music;
    rebuild = rebuild && !(next.beat == music);
    if (rebuild) rebuild = !song::keepMusic(next, before, music);
    build(app, next, label, rebuild, false, sings, said);
}

// Otra letra, lo que pide una frase, o las dos cosas a la vez (así la música se hace una sola vez).
static void ask(App& app, const std::string* lyrics, const std::string& phrase) {
    auto& sg = *app.sg_;
    if (busy(sg)) return;
    look(app, true);
    if (!sg.now.has) return;
    SongRequest r = sg.now.song.request;
    const bool words = lyrics && *lyrics != r.lyrics;
    bool other = false, held = false;
    int by = 0;
    std::string said;
    if (words) r.lyrics = *lyrics;
    if (!blank(phrase)) {
        std::vector<std::string> voice;
        const bool lacks = song::flowAsked(phrase) == 1 && !setFlow(app, r, true), flow = r.ownFlow;   // «con su ritmo»: el de la voz elegida, si lo trae
        const std::string rest = song::readVoiceWords(phrase, r, voice);
        const beat::BeatRequest music = song::musicOf(sg.now.song);
        beat::ParsedRequest q = beat::parseRequest(rest, &music, nextSeed(sg));
        const bool nothing = q.kind == beat::RequestKind::Nothing;
        if (lacks) {
            const std::string why = singer(app) ? "De esta voz aún no se sabe con qué ritmo canta. Si la entrenaste aquí, se le puede mirar en «Cómo canta»." : "El ritmo lo trae una voz entrenada: elígela primero en la canción.";
            app.toast(why, kYellow, 9);
            r.ownFlow = flow;
            std::erase(voice, "Ritmo: el suyo");
            std::replace(voice.begin(), voice.end(), std::string("Voz: a su manera y con su ritmo"), std::string("Voz: a su manera"));
            if (nothing && voice.empty() && !lyrics) return tellBack(app, why, kYellow);
        }
        other = !nothing || !voice.empty();
        // Con algo ya cantado encima, un ambiente no mueve los acordes ni el tempo sin que se pidan.
        held = !nothing && !song::ownVoice(app.project_, sg.now.song, &app.pool_).lines.empty() && song::holdMusic(sg.now.song, q, q.request);
        if (!nothing) r.beat = song::withMusic(sg.now.song, q.request).beat, by = q.semitones;
        said = nothing && other ? std::string() : q.summary();
        for (const std::string& w : voice) said += (said.empty() ? "" : " ") + w + ".";
        if (!other) app.toast(said, kYellow, 9);
        if (!other && !words && !lyrics) return tellBack(app, said, kYellow);
    }
    if (!words && !other && !lyrics) return;
    // Si ya estaba cantada, las líneas nuevas se cantan solas. Un cambio de la canción entera espera a que la persona lo pida.
    const int asked = g_questions;
    sg.answered.by = by;
    change(app, r, other ? "Cambiar la canción" : "Cambiar la letra", words && !other && !sg.now.song.sungBy.empty());
    if (!other || g_questions != asked) return;   // si se ha quedado en pregunta, no hay nada hecho que contar
    if (held) said += " El tempo y los acordes se quedan como estaban, que ya has cantado encima.";
    app.toast(said, kGreen, 8);
}

void changeLyrics(App& app, const std::string& lyrics) { ask(app, &lyrics, {}); }

void changePhrase(App& app, const std::string& text) {
    if (!blank(text)) ask(app, nullptr, text);
}

void request(App& app, const std::string& text) {
    auto& sg = *app.sg_;
    if (blank(text)) return;
    if (!busy(sg)) return changePhrase(app, text);
    sg.waiting += (sg.waiting.empty() ? "" : ", ") + text;
    sg.waitingFor = app.project_.id;
}

const SongUi::Rewrite* rewritten(const SongUi& sg, int source) {
    for (auto it = sg.rewrites.rbegin(); it != sg.rewrites.rend(); ++it)
        if (it->source == source) return &*it;
    return nullptr;
}

void rewrite(App& app, int source, const std::string& text) {
    auto& sg = *app.sg_;
    if (!sg.now.has || blank(text)) return;
    const SongUi::Rewrite* const last = rewritten(sg, source);
    const std::string was = last ? last->now : song::lyricLine(sg.now.song.request.lyrics, source);
    if (text == was) return;
    sg.waitingFor = app.project_.id;
    if (last && !last->sent) {
        auto& x = sg.rewrites[size_t(last - sg.rewrites.data())];
        x.now = text;
        if (x.now == x.was) sg.rewrites.erase(sg.rewrites.begin() + (&x - sg.rewrites.data()));   // vuelve a decir lo de antes
    } else {
        sg.rewrites.push_back({source, was, text});
    }
    tick(app);
}

void changeMusic(App& app, const beat::BeatRequest& music, bool byAi) {
    auto& sg = *app.sg_;
    if (byAi) sg.bandSure = true;
    if (busy(sg)) {
        sg.waitingMusic = std::make_shared<const beat::BeatRequest>(music);
        sg.waitingFor = app.project_.id;
        return app.toast("En cuanto acabe lo que está haciendo, cambio la música.", kCyan, 7);
    }
    look(app, true);
    if (!sg.now.has) return;
    const Song& s = sg.now.song;
    beat::BeatRequest m = music;
    const bool mine = !song::ownVoice(app.project_, s, &app.pool_).lines.empty();
    if (mine) {   // la voz que ya está grabada manda: la música nueva va a su tempo, en su tono y con sus acordes
        m.bpm = s.bpm, m.key = s.key, m.mode = s.scale == pitch::Scale::Major ? 1 : 2;
        m.progression.clear();
        for (const compose::Chord& c : s.chords) m.progression += (m.progression.empty() ? "" : " ") + compose::chordName(c);
    }
    const int asked = g_questions;
    change(app, song::withMusic(s, m), "Cambiar la música de la canción", false);
    if (g_questions == asked) app.toast((mine ? "Hago esta música con la forma de tu canción, y a tu tempo y en tu tono, que ya has cantado encima." : "Hago esta música con la forma de tu canción.") +
                                            std::string(byAi ? " Luego la toca la IA con esas notas, que son las de tu melodía: no sonará igual que en la tarjeta." : ""), kGreen, 9);
}

void sing(App& app, std::vector<std::string> lines) {
    auto& sg = *app.sg_;
    if (busy(sg)) return;
    if (const std::string why = blocked(app); !why.empty()) return app.toast(why, kYellow, 7);
    const voice::VoiceCard* const card = singer(app);
    look(app, true);
    if (!card || !sg.now.has) return;
    if (!sg.tools.ready) return install(app, [&app, lines] { sing(app, lines); });
    const Song s = sg.now.song;
    if (lines.empty()) lines = song::pendingLines(s, card->path);
    if (lines.empty()) return app.toast("Esta voz ya la ha cantado entera.", kText2, 4), tellBack(app, "Esa voz ya la ha cantado entera. Si algo no te gusta, pídeme otra toma.", kText2);
    if (const std::set<std::string> gone = song::astray(app.project_); std::any_of(lines.begin(), lines.end(), [&](const std::string& id) { return gone.count(id) != 0; })) return askShape(app, true);
    perform(app, s, s, lines, {}, "Poner las voces");
}

void againAll(App& app) {
    auto& sg = *app.sg_;
    if (busy(sg)) return;
    if (const std::string why = blocked(app); !why.empty()) return app.toast(why, kYellow, 7);
    look(app, true);
    if (!singer(app) || !sg.now.has) return;
    if (!sg.tools.ready) return install(app, [&app] { againAll(app); });
    const Song before = sg.now.song;
    Song s = before;
    std::vector<std::string> lines;
    for (const song::SungLine* l : verses(before))
        if (song::anotherTake(s, l->id)) lines.push_back(l->id);
    if (const std::set<std::string> gone = song::astray(app.project_); std::any_of(lines.begin(), lines.end(), [&](const std::string& id) { return gone.count(id) != 0; })) return askShape(app, true);
    // Las voces de apoyo que ya la cantaron y cuya pista se ha borrado no vuelven: la persona no las quería.
    std::set<std::string> skip;
    for (const song::VoicePart& p : before.parts) {
        const auto t = std::find_if(app.project_.song.tracks.begin(), app.project_.song.tracks.end(), [&](const auto& x) { return x.first == p.id; });
        const bool gone = t == app.project_.song.tracks.end() || !app.project_.findTrack(t->second);
        if (p.role != song::VoiceRole::Lead && gone && std::any_of(before.parts[0].lines.begin(), before.parts[0].lines.end(), [&](const song::SungLine& l) { return l.sung.find("," + p.id + ",") != std::string::npos; })) skip.insert(p.id);
    }
    if (!lines.empty()) perform(app, before, s, lines, {}, "Cantarla otra vez", skip);
}

void again(App& app, const std::string& line, bool melody) {
    auto& sg = *app.sg_;
    if (sg.stage == Stage::Guide || sg.stage == Stage::Singing || sg.stage == Stage::Mixing) {   // se hace en cuanto acabe
        for (SongUi::Ask& a : sg.queue)
            if (a.line == line) {
                a.melody = a.melody || melody;
                return;
            }
        sg.queue.push_back({line, melody});
        return;
    }
    if (busy(sg)) return;
    look(app, true);
    if (!sg.now.has) return;
    if (melody ? song::reshaped(app.project_) : song::astray(app.project_).count(line) != 0) return askShape(app, false);
    const Song before = sg.now.song;
    Song s = before;
    // En un estribillo la melodía cambia en todas sus vueltas: si no, dejaría de ser el estribillo.
    const bool ok = melody ? song::rewriteLine(s, line, nextSeed(sg), true) : song::anotherTake(s, line);
    if (!ok) return app.toast("Esa línea ya no está en la canción.", kYellow, 5);
    const std::string label = melody ? "Otra melodía" : "Otra toma";
    if (!blocked(app).empty() || !singer(app)) {
        if (!melody) return app.toast(blocked(app), kYellow, 6);
        // Se oye enseguida: así se van probando melodías hasta dar con la buena. Si ya estaba sonando, no se corta.
        if (!put(app, s, nullptr, {}, label, false, true)) return;
        if (const Track* const t = app.project_.findTrack(app.project_.song.melodyId); t && t->mute) {   // callada porque ya cantas tú: la nueva no se oiría
            app.offer("La melodía de guía está callada: no vas a oír la nueva.", {{"Volver a oírla", [&app, line] { muteGuide(app, false), hear(app, line); }}}, kYellow, 12);
            app.toasts_.back().tag = "guía";
        } else if (!app.engine_.isPlaying()) {
            hear(app, line);
        }
        return tellBack(app, "Otra melodía puesta. Si no te gusta, pídeme otra.");
    }
    std::vector<std::string> lines = changedLines(before, s);
    if (std::find(lines.begin(), lines.end(), line) == lines.end()) lines.push_back(line);
    if (!sg.tools.ready) return install(app, [&app, line, melody] { again(app, line, melody); });
    perform(app, before, s, lines, melody ? lines : std::vector<std::string>(), label);
}

void hear(App& app, const std::string& line) {
    look(app, true);
    const auto& n = app.sg_->now;
    if (!n.has) return;
    for (const song::SungLine* l : verses(n.song))
        if (l->id == line) {
            app.seek(n.start + int64_t(std::max(0.0, n.song.secondsOf(l->start()) - 0.6) * app.project_.sampleRate));
            return app.play();
        }
}

void addChoirs(App& app) {
    look(app, true);
    if (!app.sg_->now.has || busy(*app.sg_)) return;
    if (song::reshaped(app.project_)) return askShape(app, false);
    SongUi::Said said;
    said.choirs = true;
    const Song s = app.sg_->now.song;
    if (put(app, s, nullptr, {}, "Melodía de los coros", false, true, said)) app.toast("La melodía de los coros ya está en su pista, callada. Enciéndela para aprendértelos.", kGreen, 7);
}

void muteGuide(App& app, bool mute) {
    Track* const t = app.project_.findTrack(app.project_.song.melodyId);
    if (!t || t->mute == mute) return;
    app.dropToasts("guía");
    app.beginEdit(mute ? "Callar la melodía de guía" : "Oír la melodía de guía");
    t->mute = mute;
    app.endEdit();
    if (!mute) return;
    app.offer("La melodía de guía está callada. Sigue en su pista, para cuando la necesites.", {{"Volver a oírla", [&app] { muteGuide(app, false); }}}, kGreen, 8);
    app.toasts_.back().tag = "guía";
}

int tuneVoice(App& app, int step) {
    std::vector<std::string> ids = app.sg_->own.voice.tracks;
    std::erase_if(ids, [&](const std::string& id) { return !app.project_.findTrack(id); });
    if (ids.empty()) return -1;
    const auto effect = [&](const std::string& id) -> Effect* {
        for (Effect& e : app.project_.findTrack(id)->inserts)
            if (e.type == FxType::Tune && e.enabled) return &e;
        return nullptr;
    };
    if (step >= 0) {
        int key = 0;
        pitch::Scale scale = pitch::Scale::Minor;
        const bool known = pitch::parseKey(app.project_.key, key, scale);
        app.beginEdit("Autotune de tu voz");
        for (const std::string& id : ids) {
            std::vector<Effect>& chain = app.project_.findTrack(id)->inserts;
            Effect* e = effect(id);
            if (step == 0) {
                std::erase_if(chain, [](const Effect& x) { return x.type == FxType::Tune; });
                continue;
            }
            if (!e) {
                const std::string added = edit::addEffect(chain, FxType::Tune);
                if (added.empty()) continue;
                std::rotate(chain.begin(), chain.end() - 1, chain.end());   // el primero: afina mejor la voz sin tratar
                e = &chain.front();
                e->params[fxp::TuneKey] = float(key), e->params[fxp::TuneScale] = float(int(known ? scale : pitch::Scale::Chromatic));
            }
            e->params[fxp::TuneSpeed] = step == 1 ? 60.0f : 4.0f, e->params[fxp::TuneAmount] = step == 1 ? 70.0f : 100.0f;
        }
        app.endEdit();
    }
    const Effect* const e = effect(ids[0]);
    return !e ? 0 : e->params[fxp::TuneSpeed] > 25 || e->params[fxp::TuneAmount] < 85 ? 1 : 2;
}

void playNote(App& app, int midi) {
    const auto b = std::make_shared<AudioBuffer>();
    const int rate = std::max(8000, app.project_.sampleRate);
    b->allocate(1, int64_t(1.6 * rate), rate);
    const double hz = 440 * std::pow(2.0, (midi - 69) / 12.0);
    for (int64_t i = 0; i < b->frames; ++i) {
        const double t = double(i) / rate, shape = std::min(1.0, t / 0.04) * std::min(1.0, (1.6 - t) / 0.35);
        double x = 0;
        for (int h = 1; h <= 5; ++h) x += std::sin(2 * 3.14159265358979 * hz * h * t) / (h * h);
        b->channels[0][size_t(i)] = float(0.22 * shape * x);
    }
    app.previewBuffer(b, "nota:" + std::to_string(midi), false);
}

bool guideOver(const App& app) {
    static struct {   // se pregunta en cada fotograma, y oír la voz cuesta
        std::string project;
        uint64_t top = 0;
        double at = -10;
        bool over = false;
    } last;
    if (!app.hasProject_ || app.project_.song.empty()) return false;
    const uint64_t top = app.history_.topId();
    if (const double t = ImGui::GetTime(); last.project != app.project_.id || last.top != top || t - last.at > 3)
        last = {app.project_.id, top, t, !song::guideOver(app.project_, &app.pool_).empty()};
    return last.over;
}

// La guía es un sinte que toca lo mismo que se canta: con una voz de verdad encima, sobra. Al grabarla o traerla se ofrece callarla. Sola no se calla: puede
// que falten versos por grabar, y entonces hace falta.
static void watchVoice(App& app) {
    auto& m = app.sg_->own;
    const Project& p = app.project_;
    if (!app.hasProject_ || p.song.empty()) return void(m = {});
    const double t = ImGui::GetTime();
    if (t < m.lookAt || app.rec_.active) return;
    m.lookAt = t + 0.6;
    uint64_t h = hashOf(hashOf(1469598103934665603ull, p.song.recipe.data(), p.song.recipe.size()), p.bpm);
    for (const Track& x : p.tracks) {
        if (x.id == p.song.melodyId) h = hashOf(h, x.mute);
        if (x.isInstrument()) continue;
        h = hashOf(hashOf(h, x.mute), int(x.role));
        for (const Clip& c : x.clips) {
            const auto a = app.pool_.get(edit::stretchSource(c));
            h = hashOf(hashOf(hashOf(hashOf(hashOf(h, c.start), c.length), c.offset), c.muted), a && a->buffer);
        }
    }
    if (h == m.stamp && m.project == p.id) return;
    const bool opened = m.project != p.id;
    if (opened) m = {};
    m.project = p.id, m.stamp = h, m.lookAt = t + 0.6;
    look(app, true);
    if (!app.sg_->now.has) return;
    const std::set<std::string> before = m.voice.heard;
    m.voice = song::ownVoice(p, app.sg_->now.song, &app.pool_);
    std::erase_if(m.redo, [&](const auto& x) { return takesOn(app, x.first) != x.second; });   // ya está grabado otra vez
    const std::set<std::string>& now = m.voice.heard;
    if (opened) return void(m.known = now);
    if (now.size() < m.known.size()) m.known = now;   // se ha quitado, o se ha deshecho
    const Track* const guide = p.findTrack(p.song.melodyId);
    if (now.size() <= m.known.size() || !guide || guide->mute) return;
    const size_t all = verses(app.sg_->now.song).size(), most = all * 4 / 5;
    if (m.known.empty() || (m.known.size() < most && now.size() >= most)) {   // al empezar, y otra vez cuando ya está casi entera
        app.dropToasts("guía");
        std::vector<std::pair<std::string, std::function<void()>>> what = {{"Callar la melodía", [&app] { muteGuide(app, true); }}};
        // Si pidió autotune al crearla, ya hay voz a la que ponérselo.
        if (const float tune = app.sg_->now.song.request.tune; tune >= 0.22f && tuneVoice(app) == 0)
            what.push_back({"Callarla y ponerme autotune", [&app, step = tune < 0.65f ? 1 : 2] {
                app.beginEdit("Tu voz, con autotune y sin la guía");
                ++app.editGroup_;
                muteGuide(app, true);
                tuneVoice(app, step);
                --app.editGroup_;
                app.endEdit();
            }});
        what.push_back({now.size() < most ? "Dejarla, me faltan versos" : "Dejarla", [] {}});
        app.offer("Ya se oye tu voz en la canción. La melodía de guía suena a la vez, con tus mismas notas.", std::move(what), kVioletHi, 40);
        app.toasts_.back().tag = "guía";
    }
    m.known = now;
}

bool takeLyricsFile(App& app, const std::string& path) {
    if (!app.showSong_) return false;
    std::string bytes, error;
    std::error_code e;
    if (const auto size = fs::file_size(pathFromUtf8(path), e); e || size > 2u * 1024 * 1024 || !readFileToString(pathFromUtf8(path), bytes, error)) {
        app.toast("No se pudo leer la letra de " + pathToUtf8(pathFromUtf8(path).filename()), kRed, 6);
        return true;
    }
    // Los .lrc llevan el momento de cada línea: aquí solo interesa la letra.
    std::string text = song::decodeLyricsFile(bytes);
    if (const auto lines = lyrics::parse(text, 48000); std::any_of(lines.begin(), lines.end(), [](const LyricLine& l) { return l.time >= 0; })) text = lyrics::toText(lines);
    if (blank(text)) {
        app.toast("Ese archivo no tiene texto", kYellow, 6);
        return true;
    }
    const std::string before = std::exchange(app.sg_->lyrics, text);
    if (app.sg_->now.has) app.sg_->tab = 1;
    if (!blank(before) && before != text)
        app.offer("Puesta la letra de «" + pathToUtf8(pathFromUtf8(path).stem()) + "».", {{"Volver a la que tenía", [&app, before] { app.sg_->lyrics = before; }}}, kGreen, 12);
    return true;
}

void tick(App& app) {
    auto& sg = *app.sg_;
    if (std::exchange(sg.shown, app.showSong_) && !app.showSong_) saveDraft(app);
    watchVoice(app);
    polishTick(app);
    if (busy(sg)) return;
    if (const auto music = std::exchange(sg.waitingMusic, nullptr); music && app.hasProject_ && app.project_.id == sg.waitingFor) {
        changeMusic(app, *music);
        if (busy(sg)) return;
    }
    const auto done = [&] { std::erase_if(sg.rewrites, [](const SongUi::Rewrite& x) { return x.sent; }); };
    done();
    if (sg.waiting.empty() && sg.rewrites.empty()) return;
    const std::string phrase = std::move(sg.waiting);
    sg.waiting.clear();
    look(app, true);
    if (!sg.now.has || app.project_.id != sg.waitingFor) return sg.rewrites.clear();
    std::string text = sg.now.song.request.lyrics;
    for (SongUi::Rewrite& x : sg.rewrites) {
        x.sent = true;
        // Si la letra ha cambiado de largo mientras tanto, el verso está más arriba o más abajo.
        const int lines = int(std::count(text.begin(), text.end(), '\n')) + 1;
        int at = -1;
        for (int d = 0; d < lines && at < 0; ++d)
            for (int y : {x.source - d, x.source + d})
                if (at < 0 && y >= 1 && y <= lines && song::lyricLine(text, y) == x.was) at = y;
        if (at > 0) text = song::withLyricLine(text, at, x.now);
        else app.toast("«" + x.was + "» ya no está en la letra: ese cambio no se ha hecho.", kYellow, 7);
    }
    ask(app, sg.rewrites.empty() ? nullptr : &text, phrase);
    if (!busy(sg)) done();
}

void cancel(App& app) {
    auto& sg = *app.sg_;
    sg.queue.clear();
    sg.waiting.clear();
    sg.waitingMusic.reset();
    std::erase_if(sg.rewrites, [](const SongUi::Rewrite& x) { return !x.sent; });
    sg.cancel->store(true);
}

// ---- El borrador: lo que se está escribiendo no se pierde al cerrar ----

void saveDraft(App& app) {
    auto& sg = *app.sg_;
    if (!sg.loaded) return;
    const std::string text = json{{"lyrics", sg.lyrics}, {"style", sg.style}, {"sing", sg.sing}, {"accent", sg.pick.accent}, {"who", sg.pick.who}, {"whole", sg.whole && sg.wholeText != sg.now.song.request.lyrics ? sg.wholeText : sg.wholeLeft},
                                  {"of", sg.whole ? sg.now.song.request.lyrics : sg.wholeOf}}.dump(-1, ' ', false, json::error_handler_t::replace);
    if (text == sg.saved) return;
    std::string error;
    if (!writeFileAtomic(configDirectory() / "cancion.json", text, error)) return;
    sg.saved = text;
    platform::persistStorage();
}

void loadDraft(App& app) {
    auto& sg = *app.sg_;
    if (sg.loaded) return;
    sg.loaded = true;
    std::string text, error;
    std::error_code e;
    if (!fs::exists(configDirectory() / "cancion.json", e) || !readFileToString(configDirectory() / "cancion.json", text, error)) return;
    const json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return;
    if (sg.lyrics.empty() && j.contains("lyrics") && j["lyrics"].is_string()) sg.lyrics = j["lyrics"].get<std::string>();
    if (sg.style.empty() && j.contains("style") && j["style"].is_string()) sg.style = j["style"].get<std::string>();
    if (j.contains("sing") && j["sing"].is_boolean()) sg.sing = j["sing"].get<bool>();   // quién canta y con qué acento se eligen una vez
    if (j.contains("accent") && j["accent"].is_number_integer()) sg.pick.accent = std::clamp(j["accent"].get<int>(), -1, 1);
    if (j.contains("whole") && j["whole"].is_string() && j.contains("of") && j["of"].is_string()) sg.wholeLeft = j["whole"].get<std::string>(), sg.wholeOf = j["of"].get<std::string>();
    if (j.contains("who") && j["who"].is_number_integer()) sg.pick.who = std::clamp(j["who"].get<int>(), -1, int(song::singers().size()) - 1);
    sg.saved = text;
}

}  // namespace songui

void App::openSong() {
    if (!hasProject_) newUntitledProject();
    showSong_ = sg_->front = true;
}

void App::singWith(const std::string& model) {
    voiceSelect(model);
    sg_->sing = true;
    openSong();
}

}  // namespace surge
