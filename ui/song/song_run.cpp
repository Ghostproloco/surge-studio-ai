// «Canción desde la letra»: lo que hace la ventana (crear, cambiar, cantar, otras tomas). El dibujo está en song_panel.cpp.
//
// Todo lo que tarda va en trabajos en segundo plano, y nada toca el proyecto hasta que está terminado: entonces entra en un
// solo paso de deshacer. Mientras canta se puede seguir trabajando: lo que se cambie a mano manda, y lo cantado que ya no
// case con ello queda pendiente.
#include <algorithm>
#include <cmath>
#include <random>

#include "engine/audio/media_decoder.h"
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
            for (const Clip& c : t->clips) h = hashOf(hashOf(hashOf(h, c.start), c.length), c.muted);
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

// Las mismas palabras con las mismas notas en el mismo sitio: solo cambia la manera de cantarla.
bool sameTune(const Song& a, const Song& b) {
    const auto x = songui::verses(a), y = songui::verses(b);
    return a.bpm == b.bpm && std::equal(x.begin(), x.end(), y.begin(), y.end(), [](const song::SungLine* p, const song::SungLine* q) { return p->line.text == q->line.text && p->notes == q->notes; });
}

// Mete en el proyecto la canción (con su instrumental, si viene), en un solo paso de deshacer. 'follow': el proyecto toma el
// tempo y el tono de la canción; se decide al pedirla, no con lo que haya cuando está hecha.
// 'back': la canción vuelve a la forma de su letra, después de haberle quitado o movido partes a mano.
bool put(App& app, Song s, const beat::BeatBuild* b, const std::vector<beat::Part>& only, const std::string& label, bool fresh, bool follow, bool back = false) {
    Project copy = app.project_;   // se prueba en una copia: si no se puede, no ha cambiado nada
    std::string error;
    std::vector<std::string> notes;
    const bool own = beatui::hasOwnMaterial(app.project_);
    Song was;
    const bool had = !fresh && song::currentSong(copy, was);
    if (fresh) {   // la voz de la canción anterior no pinta nada en esta
        for (const auto& [part, id] : copy.song.tracks) edit::removeTrack(copy, id);
        copy.song.tracks.clear();
    } else if (had && !back) {
        song::moveSung(copy, was, s);   // si ahora hay más o menos compases, lo cantado se va con su verso
    }
    if (b) {
        beat::ApplyOptions o;
        // Si el tempo del proyecto ya no es el de la canción (se ha cambiado mientras tanto), su melodía va a cambiarlo: la música, también.
        o.setTempoAndKey = follow || std::fabs(copy.bpm - s.bpm) > 0.01;
        o.only = only;
        beat::ApplyResult r;
        if (!beat::apply(copy, *b, o, r, error)) {
            fail(app, error);
            return false;
        }
        notes = b->notes;
        notes.insert(notes.end(), r.notes.begin(), r.notes.end());
    }
    song::ApplyResult r;
    song::ApplyOptions where;
    if (back) where.at = copy.beat.empty() ? copy.song.start : copy.beat.start;
    if (!song::apply(copy, s, where, r, error)) {
        fail(app, error);
        return false;
    }
    notes.insert(notes.end(), r.notes.begin(), r.notes.end());
    // Si no queda ninguna línea que case con lo que ya estaba cantado, esa voz va por otro lado: se quita de las pistas (con
    // Ctrl+Z vuelve) y suena otra vez la melodía de guía hasta que se cante. Si las notas son las mismas (más autotune, otro
    // acento), la que hay sigue valiendo mientras tanto; y si se vuelve atrás, no hay que cantarla otra vez.
    if (back || (song::pendingLines(s).size() >= songui::verses(s).size() && !(had && sameTune(was, s)))) {
        song::clearSung(copy);
        if (Track* t = copy.findTrack(copy.song.melodyId)) t->mute = false;
    }
    app.beginEdit(label);
    // Un proyecto recién abierto y sin nombre toma el de la canción: es el que se propone al guardar.
    if (app.projectFile_.empty() && copy.name == Project().name && !own && !s.title.empty()) copy.name = s.title;
    app.project_ = std::move(copy);
    app.endEdit();
    for (const std::string& n : notes) app.toast(n, kText2, 8);
    songui::look(app, true);
    if (fresh) app.sg_->whole = false, app.sg_->wholeText.clear(), app.sg_->editingId.clear();   // la caja abierta era la letra de la anterior
    app.sg_->changed = had ? movedLines(was, s) : std::set<std::string>();
    app.sg_->changedAt = ImGui::GetTime();
    return true;
}

// Hace la instrumental que pide la canción y lo mete todo. Sin 'music', la música se queda como está y es al momento.
void build(App& app, const Song& s, const std::string& label, bool music, bool fresh, bool thenSing, bool back = false) {
    auto& sg = *app.sg_;
    sg.warnings.clear();
    sg.range = {};
    const std::string done = label == "Cambiar la letra" ? "La letra nueva ya está en la canción." : "La canción ya está cambiada.";
    const bool follow = !fresh || !sg.toSong || !beatui::hasOwnMaterial(app.project_);
    if (!music) {
        if (!put(app, s, nullptr, {}, label, fresh, follow, back)) return;
        if (thenSing) songui::sing(app);
        else tellBack(app, done);
        return;
    }
    begin(sg, Stage::Music);
    sg.withVoice = thenSing;
    beat::BuildOptions o;
    o.sampleRate = app.project_.sampleRate;
    // Un cambio pequeño (la melodía de la música calla donde ahora se canta) no rehace los demás instrumentos.
    beat::BeatRequest music0;
    Song base;
    if (!fresh && beat::currentRequest(app.project_, music0)) o.only = beat::changedParts(music0, s.beat);
    if (!fresh) song::currentSong(app.project_, base);
    const auto cancel = sg.cancel;
    const auto progress = sg.progress;
    const std::string projectId = app.project_.id;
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
            if (!(music1 == music0)) return songui::change(app, s.request, label, thenSing);
            if (!(now == base)) {
                next = song::recompose(s.request, now);
                if (!next.ok) return fail(app, next.error);
                if (!(next.beat == s.beat) && !song::keepMusic(next, now, s.beat)) return songui::change(app, s.request, label, thenSing);
            }
        }
        const bool playing = app.engine_.isPlaying();
        if (!put(app, next, b, o.only, label, fresh, follow, back)) return;
        app.backupSoon();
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

// La voz va sobre la forma de la letra. Si se le han quitado o movido partes a la canción con sus herramientas, lo que se cante caería en otro sitio:
// antes se pregunta. 'then' lo hace con la canción ya de vuelta en su forma.
void askShape(App& app, const std::string& yes, std::function<void()> then) {
    const std::string text = "Has quitado o movido partes de la canción a mano, y la voz va sobre la forma de la letra. Para esto la canción vuelve a esa forma, y hay que cantarla otra vez.";
    app.dropToasts("forma de la letra");
    app.offer(text, {{yes, std::move(then)}, {"Dejarla como está", [] {}}}, kYellow, 40);
    app.toasts_.back().tag = "forma de la letra";
    if (app.sg_->tell) app.producerMissed();
    tellBack(app, text + " Si quieres, dilo en el aviso de abajo.", kYellow);
}
void askShape(App& app, bool thenSing) {
    askShape(app, thenSing ? "Volver a su forma y cantarla" : "Volver a su forma", [&app, thenSing] {
        songui::look(app, true);
        if (!app.sg_->now.has || songui::busy(*app.sg_)) return;
        app.sg_->reform = true;
        songui::change(app, app.sg_->now.song.request, "Volver a la forma de la letra", thenSing);
    });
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
        if (t->job.lines.empty()) return lost("Has quitado o movido esa parte mientras cantaba, y lo cantado ya no tiene su sitio. No se ha tocado nada.");
        app.toast("Has quitado o movido partes mientras cantaba: lo de esos versos no lo he puesto.", kYellow, 9);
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
void perform(App& app, const Song& base, const Song& sent, const std::vector<std::string>& lines, const std::vector<std::string>& rewritten, const std::string& label) {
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
    std::string error;
    if (!song::makeSingJob(sent, *card, o, t->job, error)) return fail(app, error);
    std::error_code ec;
    fs::create_directories(t->dir, ec);
    if (ec) return fail(app, "No se pudo crear la carpeta " + pathToUtf8(t->dir) + ": " + ec.message());
    voice::applyCompute(t->job.request, app.voiceCompute(), false);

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
    sg.said = r;
    sg.said.lyrics.clear();
    if (k.accent >= 0) r.accent = song::Accent(k.accent);
    if (k.verse >= 0) r.verse = song::Delivery(k.verse);
    if (k.chorus >= 0) r.chorus = song::Delivery(k.chorus);
    if (k.backing >= 0) r.doubles = r.harmonies = r.adlibs = k.backing == 3 ? -1 : k.backing;
    constexpr float tunes[] = {0.1f, 0.35f, 0.9f, -1.0f};
    if (k.tune >= 0) r.tune = tunes[k.tune];
    if (k.pace >= -1) r.pace = k.pace;
    r.transpose = std::clamp(r.transpose + k.transpose, -SongRequest::kMaxTranspose, SongRequest::kMaxTranspose);
    // La voz entrenada trae su propio registro: manda sobre lo que diga la frase.
    if (const voice::VoiceCard* c = sg.sing ? songui::singer(app) : nullptr)
        if (const voice::VoiceRange range = c->range(); range.known()) r.voice = range;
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
    char tail[220];
    std::snprintf(tail, sizeof tail, "\x1f%d %d %d %d %d %d %d\x1f%.1f %.1f %.1f\x1f%.3f %s\x1f%u", sg.pick.accent, sg.pick.verse, sg.pick.chorus, sg.pick.backing, sg.pick.tune, sg.pick.pace, sg.pick.transpose,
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
    n.edits.clear();
    n.has = stamp != 0 && song::currentSong(app.project_, n.song, &n.edits);
    if (!n.has) {
        n.song = Song();
        return;
    }
    n.start = song::songStart(app.project_, n.song);
    const voice::VoiceCard* const c = singer(app);
    for (const std::string& id : song::pendingLines(n.song, c ? c->path : std::string())) n.pending.insert(id);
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

void change(App& app, const SongRequest& r, const std::string& label, bool thenSing) {
    auto& sg = *app.sg_;
    if (busy(sg)) return;
    const bool back = std::exchange(sg.reform, false);
    look(app, true);
    if (!sg.now.has) return;
    if (!back && beat::formChanged(app.project_))
        return askShape(app, "Cambiarla así", [&app, r, label, thenSing] { app.sg_->reform = true, change(app, r, label, thenSing); });
    const Song before = sg.now.song;
    Song next = song::recompose(r, before);
    if (!next.ok) return app.toast(next.error, kYellow, 8), tellBack(app, next.error, kYellow);
    if (next == before && !back) return app.toast("La canción ya estaba así.", kText2, 4), tellBack(app, "La canción ya estaba así.", kText2);
    // Si se ha borrado la instrumental (para cantar sobre otra música), no se vuelve a hacer sola.
    beat::BeatRequest music;
    bool rebuild = beat::currentRequest(app.project_, music) && !(next.beat == music);
    if (rebuild) rebuild = !song::keepMusic(next, before, music);
    build(app, next, label, rebuild, false, thenSing && blocked(app).empty() && singer(app), back);
}

// Otra letra, lo que pide una frase, o las dos cosas a la vez (así la música se hace una sola vez).
static void ask(App& app, const std::string* lyrics, const std::string& phrase) {
    auto& sg = *app.sg_;
    if (busy(sg)) return;
    look(app, true);
    if (!sg.now.has) return;
    SongRequest r = sg.now.song.request;
    const bool words = lyrics && *lyrics != r.lyrics;
    bool other = false;
    if (words) r.lyrics = *lyrics;
    if (!blank(phrase)) {
        std::vector<std::string> voice;
        const std::string rest = song::readVoiceWords(phrase, r, voice);
        const beat::BeatRequest music = song::musicOf(sg.now.song);
        const beat::ParsedRequest q = beat::parseRequest(rest, &music, nextSeed(sg));
        const bool nothing = q.kind == beat::RequestKind::Nothing;
        other = !nothing || !voice.empty();
        if (!nothing) r.beat = song::withMusic(sg.now.song, q.request).beat;
        std::string said = nothing && other ? std::string() : q.summary();
        for (const std::string& w : voice) said += (said.empty() ? "" : " ") + w + ".";
        app.toast(said, other ? kGreen : kYellow, other ? 8.0 : 9.0);
        if (!other && !words && !lyrics) return tellBack(app, said, kYellow);
    }
    if (!words && !other && !lyrics) return;
    // Si ya estaba cantada, las líneas nuevas se cantan solas. Un cambio de la canción entera espera a que la persona lo pida.
    change(app, r, other ? "Cambiar la canción" : "Cambiar la letra", words && !other && !sg.now.song.sungBy.empty());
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

void changeMusic(App& app, const beat::BeatRequest& music) {
    auto& sg = *app.sg_;
    if (busy(sg)) {
        sg.waitingMusic = std::make_shared<const beat::BeatRequest>(music);
        sg.waitingFor = app.project_.id;
        return app.toast("En cuanto acabe lo que está haciendo, cambio la música.", kCyan, 7);
    }
    look(app, true);
    if (!sg.now.has) return;
    app.toast("Hago esta música con la forma de tu canción.", kGreen, 7);
    change(app, song::withMusic(sg.now.song, music), "Cambiar la música de la canción", false);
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
    if (melody ? beat::formChanged(app.project_) : song::astray(app.project_).count(line) != 0) return askShape(app, false);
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
        if (!app.engine_.isPlaying()) hear(app, line);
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
    const std::string text = json{{"lyrics", sg.lyrics}, {"style", sg.style}, {"sing", sg.sing}, {"accent", sg.pick.accent}}.dump(-1, ' ', false, json::error_handler_t::replace);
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
    sg.saved = text;
}

}  // namespace songui

void App::openSong() {
    if (!hasProject_) newUntitledProject();
    showSong_ = sg_->front = true;
}

}  // namespace surge
