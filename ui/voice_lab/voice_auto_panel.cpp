// «Entrenar una voz» de principio a fin: de quién es, sus audios (vídeos, archivos o clips), la calidad y un botón.
//
// El trabajo lo hace el trabajador de Python (ai/worker/surge_voice/autovoice.py): mide el ordenador, escucha, limpia,
// elige las mejores frases, entrena y guarda. Aquí se prepara lo que necesita, se enseña cómo va y se contestan sus
// preguntas. Todo queda en la carpeta del entrenamiento, así que se puede parar y seguir otro día.
#include <SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <thread>
#include <utility>

#include "engine/audio/media_decoder.h"
#include "imgui.h"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/voice/own_python.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/links/links_ui.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"
#include "surge_version.h"

namespace surge {

using namespace ui;
using namespace theme;
using json = nlohmann::json;
using Run = App::VoiceAuto::Run;

// Lo que se puede añadir: lo que abre SURGE y, con las herramientas de enlaces, cualquier vídeo o audio corriente.
static const std::vector<std::string> kMediaExt = {"wav",  "mp3", "flac", "m4a", "aac", "ogg", "opus", "wma", "aif", "aiff",
                                                   "wave", "mp4", "mov",  "m4v", "mkv", "webm", "avi", "3gp"};

static std::string extOf(const fs::path& p) {
    std::string e = pathToUtf8(p.extension());
    if (!e.empty()) e.erase(0, 1);
    for (char& c : e) c = char(std::tolower(static_cast<unsigned char>(c)));
    return e;
}
static bool isWav(const fs::path& p) { return extOf(p) == "wav" || extOf(p) == "wave"; }

static fs::path trainRoot() { return trainingsDirectory(); }

// ---- Lo elegido ----

std::string App::voiceAutoBlocked() const {
    if (vl_.installing) return "Se está instalando el motor de voz";
    if (!vl_.install.installed) return "Falta instalar el motor de voz";
    if (vl_.install.outdated) return "Hay que actualizar el motor de voz";
    if (vl_.converting || vl_.trying) return "Espera a que termine la conversión";
    if (!vt_.busy.empty()) return "Hay otro entrenamiento en marcha";
    if (bt_ && bt_->ai.busy >= 0) return "La IA de música está usando el ordenador: espera a que acabe";
    if (!vl_.manner.model.empty()) return "Estoy mirando cómo canta una voz: es un momento";
    return {};
}

static void forgetTimes(App::VoiceAuto& va) { va.times = voice::autoQualities(); }

// Deja la ventana como recién abierta, sin tocar nada del disco.
static void clear(App::VoiceAuto& va) {
    va.draft = {};
    va.links.list = links::List();
    va.links.inbox = std::make_shared<App::LinksUi::Inbox>();   // lo que se esté mirando era para la otra voz
    va.links.looking = 0;
    va.links.text.clear();
    va.links.error.clear();
    va.cur = {};
    va.hasCur = va.finished = va.paused = va.pasting = false;
    va.document.clear();
    va.message.clear();
    va.before.clear();
    va.startWhenKnown = Run::None;
    va.restart = va.withoutLinks = false;
    va.disk = {};
    va.clips.clear();
    forgetTimes(va);
    va.status = {};
    va.ask = {};
    va.answer = nullptr;
    va.done = {};
    va.error.clear();
}

// Lo cambiado con el entrenamiento en pausa (audios, enlaces, calidad) se apunta antes de pasar a otra cosa.
static void keepDraft(App& app) {
    if (app.va_.hasCur && app.va_.run == Run::None && !app.va_.finished) app.voiceAutoSave();
}

void App::voiceAutoNew() {
    if (va_.run != Run::None) return;
    keepDraft(*this);
    dropToasts("voz");
    clear(va_);
}

void App::voiceAutoLook() { va_.disk = va_.hasCur ? voice::readAutoState(va_.cur.dir) : voice::AutoState(); }

void App::voiceAutoOpen(const std::string& dirUtf8) {
    if (va_.run != Run::None) return;
    keepDraft(*this);   // antes de leer: puede ser la misma
    voice::Training t;
    std::string err;
    if (!voice::loadTraining(pathFromUtf8(dirUtf8), t, err) || !voice::isGuided(t)) {
        toast("No se pudo abrir el entrenamiento" + (err.empty() ? std::string() : ": " + err), kRed, 8);
        return;
    }
    dropToasts("voz");
    clear(va_);
    va_.draft = voice::draftFromJson(t.meta["auto"]);
    if (t.meta.contains("question")) voice::parseQuestion(t.meta["question"], va_.ask);
    if (t.meta.contains("result")) va_.finished = voice::parseDone(t.meta["result"], va_.done);
    if (t.meta.contains("times")) voice::readQualityTimes(t.meta["times"], va_.times);
    const std::string st = t.meta.value("status", std::string());
    va_.paused = st == "paused" || st == "running" || st == "failed";  // "running": el programa se cerró de golpe
    // Los enlaces que quedaron sin bajar siguen en la lista: se bajan al darle a seguir. Los que ni se habían mirado, en el recuadro.
    if (t.meta.contains("links") && t.meta["links"].is_array()) {
        va_.links.list.restore(t.meta["links"]);
        for (const auto& u : t.meta["links"])
            if (u.is_object() && u.value("look", false)) va_.links.text += u.value("url", std::string()) + "\n";
    }
    va_.pasting = !va_.links.text.empty();
    if (!lt_.now.known) linksCheck();   // para seguir hace falta saber si se pueden bajar, y abrir un M4A o un vídeo
    va_.cur = std::move(t);
    va_.hasCur = true;
    voiceAutoLook();
    // El permiso va en la carpeta del entrenamiento: si ya no está, se vuelve a pedir.
    std::error_code ec;
    if (auto& doc = va_.draft.rights.document; !doc.empty() && !fs::exists(va_.cur.dir / pathFromUtf8(doc), ec)) doc.clear();
}

bool App::voiceAutoSave() {
    if (!va_.hasCur) return true;
    json& m = va_.cur.meta;
    m["auto"] = voice::draftToJson(va_.draft);
    m["name"] = va_.draft.name;
    m["consent"] = voice::rightsToJson(va_.draft.rights);
    m["question"] = voice::questionToJson(va_.ask);
    m["links"] = va_.links.list.kept();
    std::string err;
    static const std::string kFailed = "No se pudo guardar el entrenamiento: ";
    if (voice::saveTraining(va_.cur, err)) {
        if (va_.error.rfind(kFailed, 0) == 0) va_.error.clear();   // el de antes no pudo, y este sí
        return true;
    }
    va_.error = kFailed + err;
    return false;
}

void App::voiceAutoAddFiles(const std::vector<std::string>& files) {
    std::vector<fs::path> found;
    int refused = 0;
    auto wanted = [](const fs::path& p) { return std::find(kMediaExt.begin(), kMediaExt.end(), extOf(p)) != kMediaExt.end(); };
    for (const auto& f : files) {
        const fs::path p = pathFromUtf8(f);
        std::error_code ec;
        if (fs::is_directory(p, ec)) {
            for (auto it = fs::recursive_directory_iterator(p, fs::directory_options::skip_permission_denied, ec);
                 !ec && it != fs::recursive_directory_iterator() && found.size() < 500; it.increment(ec))
                if (std::error_code e; it->is_regular_file(e) && wanted(it->path())) found.push_back(it->path());
        } else if (wanted(p)) {
            found.push_back(p);
        } else {
            ++refused;
        }
    }
    std::sort(found.begin(), found.end());
    std::vector<std::pair<std::string, fs::path>> fresh;
    for (const auto& p : found) {
        const std::string path = pathToUtf8(p);
        if (std::any_of(va_.draft.sources.begin(), va_.draft.sources.end(), [&](const auto& s) { return s.path == path; })) continue;
        fresh.emplace_back(va_.draft.add(path, printable(pathToUtf8(p.stem()))).id, p);
    }
    if (refused > 0) toast(refused == 1 ? "Un archivo no es audio ni vídeo y se ha dejado fuera." : std::to_string(refused) + " archivos no son audio ni vídeo y se han dejado fuera.", kYellow, 6);
    if (fresh.empty()) return;
    forgetTimes(va_);
    const auto inbox = va_.inbox;  // la duración de un MP3 obliga a recorrerlo entero: aparte
    jobs_.submit("Mirando los audios", [inbox, fresh](Job& job) -> std::function<void()> {
        for (size_t i = 0; i < fresh.size() && !job.cancel.load(); ++i) {
            const MediaInfo mi = probeMedia(fresh[i].second);
            if (mi.ok) {
                std::lock_guard<std::mutex> lk(inbox->m);
                inbox->events.push_back({{"event", "source"}, {"id", fresh[i].first}, {"seconds", mi.durationSeconds()}});
            }
            job.progress.store(double(i + 1) / double(fresh.size()));
        }
        return [] {};
    });
}

void App::voiceAutoDrop(const std::vector<std::string>& files) {
    // Con «Tengo su permiso», un documento o una foto suelta es el permiso.
    if (files.size() == 1 && va_.draft.rights.basis == "written_permission") {
        const std::string e = extOf(pathFromUtf8(files[0]));
        for (const char* d : {"pdf", "jpg", "jpeg", "png", "heic", "docx", "txt", "eml"})
            if (e == d) {
                va_.document = files[0];
                va_.message.clear();
                va_.draft.rights.document = pathToUtf8(pathFromUtf8(files[0]).filename());
                return;
            }
    }
    if (va_.finished) va_.finished = false;
    voiceAutoAddFiles(files);
}

void App::voiceAutoAddClips(bool wholeTrack) {
    int n = 0;
    auto add = [&](const Clip& c) {
        const auto item = c.midi ? nullptr : pool_.get(c.mediaId);
        if (!item || !item->buffer) return;
        const int64_t len = std::min<int64_t>(c.length, item->buffer->frames - c.offset);
        if (len <= 0) return;
        const auto& s = va_.draft.add("", printable(c.name.empty() ? "Clip del proyecto" : c.name), double(len) / std::max(1, project_.sampleRate));
        va_.clips[s.id] = {item->buffer, {c.offset, len}};
        ++n;
    };
    if (wholeTrack) {
        if (const Track* t = project_.findTrack(selectedTrack_))
            for (const Clip& c : t->clips)
                if (!c.muted) add(c);
    } else if (const Clip* c = project_.findClip(selectedClip_)) {
        add(*c);
    }
    if (n == 0) return void(toast(wholeTrack ? "Elige antes una pista que tenga voz." : "Elige antes un clip de voz en la canción.", kYellow, 5));
    forgetTimes(va_);
}

void App::voiceAutoAddLinks(const std::vector<const links::Link*>& list) {
    showVoiceLab_ = true;
    vl_.wantTab = "entrenar";
    va_.manual = false;
    if (va_.run != Run::None) return void(toast("Hay un entrenamiento en marcha: páusalo para añadir más audio.", kYellow, 6));
    if (va_.finished) voiceAutoNew();
    int added = 0;
    for (const links::Link* l : list) {
        const std::string path = l->path.empty() ? l->mp3 : l->path;
        if (l->state != links::State::Done ||
            std::any_of(va_.draft.sources.begin(), va_.draft.sources.end(), [&](const auto& s) { return s.path == path; }))
            continue;
        va_.draft.add(path, printable(l->title.empty() ? l->url : l->title), l->seconds);
        ++added;
    }
    if (added == 0) return void(toast(list.size() == 1 ? "Ese audio ya está en la lista." : "Esos audios ya están en la lista.", kText2, 4));
    forgetTimes(va_);
    toast(added == 1 ? "Añadido a «Entrenar una voz»: " + va_.draft.sources.back().title
                     : std::to_string(added) + " audios añadidos a «Entrenar una voz»", kGreen, 5);
}

// ---- Trabajo ----

void App::voiceCall(const std::string& what, const char* button, unsigned color) {
    dropToasts("voz");
    offer(what, {{button, [this] { openVoiceLab("entrenar"); }}}, color, 3600);
    toasts_.back().tag = "voz";
    SDL_FlashWindow(window_, SDL_FLASH_UNTIL_FOCUSED);
}

// Los títulos de lo que está por bajar.
static std::vector<std::string> coming(links::List& list, const std::vector<std::string>& ids) {
    std::vector<std::string> out;
    for (const auto& id : ids)
        if (const links::Link* l = list.find(id)) out.push_back(l->title);
    return out;
}

// La carpeta se crea al empezar, no antes: mientras se rellena la ventana no queda nada en el disco.
static bool ensureFolder(App& app) {
    auto& va = app.va_;
    auto& r = va.draft.rights;
    std::string err;
    if (r.basis == "own") r.owner.clear(), r.document.clear(), va.document.clear(), va.message.clear();
    const bool fresh = !va.hasCur;
    // Sin el permiso guardado no se queda a medias una carpeta recién creada, en la que aún no hay nada.
    const auto fail = [&](const std::string& why) {
        va.error = why;
        if (fresh) {
            std::error_code e;
            fs::remove_all(va.cur.dir, e);
            va.cur = {};
            va.hasCur = false;
        }
        return false;
    };
    if (fresh) {
        voice::VoiceRights told = r;
        told.document.clear();   // se apunta cuando esté en la carpeta
        if (!voice::createTraining(trainRoot(), va.draft.name, "", "40k", voice::rightsToJson(told), va.cur, err, {voice::trainingsRoot(defaultDocumentsDirectory())})) {
            va.error = err;
            return false;
        }
        va.hasCur = true;
        app.vt_.listed = false;
    }
    if (!va.document.empty()) {
        const fs::path from = pathFromUtf8(va.document), to = uniquePath(va.cur.dir / pathFromUtf8("permiso" + pathToUtf8(from.extension())));
        std::error_code ec;
        fs::copy_file(from, to, ec);
        if (ec) return fail("No se pudo copiar el permiso: " + ec.message());
        r.document = pathToUtf8(to.filename());
        r.date = timestampIso();
        va.document.clear();
        va.before.clear();
    } else if (voice::messageEnough(va.message)) {
        const fs::path to = uniquePath(va.cur.dir / "permiso.txt");
        if (!voice::writePermission(to, va.message, err)) return fail("No se pudo guardar el permiso: " + err);
        r.document = pathToUtf8(to.filename());
        r.date = timestampIso();
        va.message.clear();
        va.before.clear();
    }
    return true;
}

namespace {

bool writeClip(const AudioBufferPtr& b, int64_t from, int64_t len, const fs::path& out, std::string& err) {
    AudioBuffer r;
    r.allocate(int(b->channels.size()), len, b->sampleRate);  // la de su cancion, que puede no ser la que hay abierta ahora
    for (size_t c = 0; c < b->channels.size(); ++c)
        std::copy(b->channels[c].begin() + from, b->channels[c].begin() + from + len, r.channels[c].begin());
    WavWriteOptions o;
    o.format = WavFormat::Float32;
    return writeWav(out, r, o, err);
}

// Pasa a WAV lo que el trabajador no puede leer tal cual, siempre en una copia dentro del entrenamiento.
struct Prepare {
    voice::Paths paths;
    voice::Training training;
    std::map<std::string, std::pair<AudioBufferPtr, std::pair<int64_t, int64_t>>> clips;
    int rate = 48000;  // la del proyecto, para los clips
    bool tools = false;
    std::shared_ptr<App::VoiceAuto::Inbox> inbox;
    std::atomic<bool>* cancel = nullptr;
    fs::path pause;

    void say(json ev) const {
        std::lock_guard<std::mutex> lk(inbox->m);
        inbox->events.push_back(std::move(ev));
    }
    bool stopped() const {
        std::error_code ec;
        return cancel->load() || fs::exists(pause, ec);
    }

    bool file(const fs::path& in, const fs::path& out, double& seconds, std::string& err) const {
        const MediaInfo mi = probeMedia(in);
        if (!mi.ok) {
            err = mi.error;
            return false;
        }
        WavStreamWriter w;
        const fs::path part = pathFromUtf8(pathToUtf8(out) + ".parte");
        const int ch = mi.channels == 1 ? 1 : 2;
        if (!w.open(part, ch, mi.sampleRate, err)) return false;
        int64_t frames = 0;
        const bool read = streamMedia(in, mi, [&](const float* x, size_t n) {
            frames += int64_t(n);
            return w.append(x, n) && !stopped();
        }, err);
        const bool ok = w.close(err) && read;
        seconds = double(frames) / mi.sampleRate;
        if (ok) return replaceFileAtomic(part, out, err);
        std::error_code ec;
        fs::remove(part, ec);
        return false;
    }

    bool video(const fs::path& in, const fs::path& out, double& seconds, std::string& path, std::string& err) const {
        if (!tools) {
            err = "Para abrir este tipo de archivo hacen falta las herramientas de enlaces: instálalas con «Desde enlaces».";
            return false;
        }
        const auto r = voice::runWorker(paths, voiceui::processRunner(), "media-decode",
                                        {{"in", pathToUtf8(in)}, {"out", pathToUtf8(out)}, {"cancel_file", pathToUtf8(pause)}}, nullptr, cancel, 0);
        err = r.error;
        if (!r.ok) return false;
        seconds = r.result.value("seconds", 0.0);
        path = r.result.value("path", pathToUtf8(out));
        return true;
    }

    // false: se ha pedido parar. Un audio que no se puede abrir se aparta y se sigue con los demás.
    bool all(voice::AutoDraft& d) const {
        for (auto& s : d.sources) {
            if (stopped()) return false;
            std::error_code ec;
            const fs::path from = pathFromUtf8(s.path);
            if (!s.wav.empty() && fs::exists(pathFromUtf8(s.wav), ec)) continue;  // ya se hizo la otra vez
            const auto held = clips.find(s.id);
            if (held == clips.end() && isWav(from)) continue;
            say({{"event", "prepare"}, {"message", "Preparando «" + s.title + "»."}});
            const fs::path out = voice::sourceTarget(training, s.title);
            fs::create_directories(out.parent_path(), ec);
            std::string err, path = pathToUtf8(out);
            double seconds = s.seconds;
            bool ok;
            if (held != clips.end()) ok = writeClip(held->second.first, held->second.second.first, held->second.second.second, out, err);
            else if (isSupportedAudioExtension(from)) ok = file(from, out, seconds, err);
            else ok = video(from, out, seconds, path, err);
            if (!ok && stopped()) return false;
            if (ok) s.wav = path, s.seconds = seconds;
            json ev = {{"event", "source"}, {"id", s.id}, {"seconds", seconds}};
            ok ? ev["wav"] = path : ev["error"] = err;
            say(ev);
            if (!ok) s.path.clear(), s.wav.clear();  // sin archivo no se manda al trabajador
        }
        return true;
    }
};

// Hace falta la persona, que puede llevar horas en otra cosa: el aviso se queda, con un botón que lleva allí, y el icono de la barra de tareas
// parpadea hasta que vuelve. Voice Lab no se abre ni se pone delante sola: le quitaría el teclado a quien esté escribiendo.
void callForYou(App& app, const std::string& what, const char* button, unsigned color) { app.voiceCall(what, button, color); }

void ended(App& app, const voice::WorkerResult& r, bool planOnly) {
    app.voiceAutoTick();  // lo último que haya llegado
    auto& va = app.va_;
    va.run = Run::None;
    va.pauseAt = -1;
    json& m = va.cur.meta;
    const std::string st = r.ok ? r.result.value("status", std::string()) : std::string();
    if (st == "plan") {
        voice::readQualityTimes(r.result, va.times);
        m["times"] = {{"qualities", r.result["qualities"]}};
        m["status"] = "ready";
        app.toast("Ya sé cuánto tardaría cada calidad en este ordenador.", kGreen, 6);
    } else if (st == "done" && voice::parseDone(r.result, va.done)) {
        va.finished = true;
        m["status"] = "trained";
        m["result"] = r.result;
        m["result"]["flow"] = voice::loadCard(pathFromUtf8(va.done.output)).hasFlow();   // su ritmo ya se ha mirado: si no se distingue, no se ofrece otra vez
        app.voiceKeep(pathFromUtf8(va.done.output), va.cur, va.draft.rights, pathFromUtf8(va.done.preview));
        callForYou(app, "Tu voz «" + va.draft.name + "» está lista.", "Oírla", kGreen);
    } else if (st == "need" && va.ask) {
        m["status"] = "question";
        callForYou(app, va.ask.what == "speaker" ? "Para seguir con la voz tienes que decir cuáles son suyas." : "Para seguir con la voz tienes que decidir una cosa.", "Contestar", kYellow);
    } else if (st == "paused" || st == "cancelled" || r.cancelled) {
        va.paused = true;
        m["status"] = "paused";
    } else {
        va.error = r.error.empty() ? "El entrenamiento se ha parado sin decir por qué. Dale a seguir: lo hecho no se pierde." : r.error;
        va.paused = true;
        m["status"] = "failed";
        callForYou(app, "El entrenamiento de «" + printable(va.draft.name) + "» se ha parado. Lo hecho no se pierde.", "Ver por qué", kRed);
    }
    if (planOnly && st != "need") va.next = Run::None;
    app.voiceAutoLook();
    // Medir no deja «sin empezar» lo que ya estaba a medias, aunque solo llevara la limpieza.
    if (planOnly && st == "plan" && (va.disk.half || va.statusWas == "paused" || va.statusWas == "failed")) m["status"] = "paused", va.paused = true;
    app.voiceAutoSave();
    app.vt_.listed = false;
}

// Lo contestado sobre quitar la música, y con qué separador: si se pausa mientras baja, no se vuelve a preguntar.
void keepStems(App& app, const json& answer) {
    if (!app.va_.hasCur || !answer.is_object() || !answer.contains("stems_model")) return;
    app.va_.cur.meta["stems"] = answer["stems_model"];
    app.va_.cur.meta["stemsWith"] = app.voiceBestSeparator() ? "best" : "light";
}

// Hay canciones limpias con el separador de antes, y se pueden sacar mejor. Quien dijo que no a quitar la música no va a tener el nuevo.
bool cleanerNow(const App& app) {
    return app.va_.disk.oldClean && app.voiceBestSeparator() && (app.voiceSeparatorReady() || app.va_.disk.stems != "skip");
}

void launch(App& app, bool planOnly) {
    auto& va = app.va_;
    if (!ensureFolder(app)) return;
    std::error_code ec;
    fs::remove(voice::autoPauseFile(va.cur), ec);
    fs::remove(voice::autoCancelFile(va.cur), ec);
    app.dropToasts("voz");
    keepStems(app, va.answer);   // contestado antes de que hubiera carpeta
    const bool restart = std::exchange(va.restart, false), goBack = std::exchange(va.goBack, false) && va.disk.again;
    va.withoutLinks = false;
    for (auto& s : va.draft.sources) s.state.clear(), s.stateText.clear(), s.note.clear(), s.warn.clear(), s.value = 0;
    va.run = va.next = planOnly ? Run::Plan : Run::Train;
    va.error.clear();
    va.ask = {};
    va.finished = va.paused = false;
    va.pauseAt = -1;
    va.status = {};
    va.status.message = "Empezando.";
    va.stop = std::make_shared<std::atomic<bool>>(false);
    va.alive = std::make_shared<std::atomic<bool>>(true);
    const fs::path out = voice::autoOutput(va.cur, voiceui::modelsDirectory());
    va.statusWas = va.cur.meta.value("status", std::string());
    va.cur.meta["status"] = "running";
    if (!planOnly) va.cur.meta.erase("result");
    if (!app.voiceAutoSave()) {
        va.run = Run::None;
        return;
    }
    Prepare prep;
    prep.paths = app.vl_.paths;
    prep.training = va.cur;
    prep.clips = std::move(va.clips);
    va.clips.clear();
    prep.rate = app.project_.sampleRate;
    prep.tools = app.lt_.now.ready;
    prep.inbox = va.inbox;
    prep.pause = voice::autoPauseFile(va.cur);
    const auto stop = va.stop, alive = va.alive;
    const voice::ComputePrefs compute = app.voiceCompute();
    voice::AutoDraft draft = va.draft;  // la copia del trabajo: al preparar los audios apunta dónde está cada WAV
    const json answer = std::exchange(va.answer, json());
    app.jobs_.submit(planOnly ? "Calculando cuánto tarda la voz" : "Entrenando la voz «" + draft.name + "»",
                     [&app, prep, stop, alive, compute, draft, answer, out, planOnly, restart, goBack, best = app.voiceBestSeparator()](Job& job) mutable -> std::function<void()> {
        prep.cancel = stop.get();
        fs::create_directories(out.parent_path());
        voice::WorkerResult r;
        json consent;
        if (!prep.all(draft)) {
            r.cancelled = true;
        } else if (voice::autoConsent(draft, prep.training.dir, consent, r.error)) {
            json req = voice::makeAutoRequest(prep.paths, prep.training, draft, consent, out, SURGE_VERSION_STRING, answer, planOnly, restart);
            voice::applyCompute(req, compute, true);
            req["separator"] = best ? "best" : "light";
            if (goBack) req["restart"] = false;   // dicho a tiempo: lo de antes sigue entero
            bool asked = false;
            if (req["sources"].empty()) {
                r.error = "No se ha podido abrir ningún audio. Mira el motivo al lado de cada uno.";
            } else {
                r = voice::runWorker(prep.paths, voiceui::processRunner(), "auto", req,
                                     [&](const voice::WorkerEvent& ev) {
                                         if (ev.event == "notice") app.postNotice(ev.message);
                                         if (ev.event == "auto") job.progress.store(ev.value);
                                         if (job.cancel.load() && !asked) {  // cancelar desde la barra de tareas: guardando
                                             std::string e;
                                             asked = writeFileAtomic(prep.pause, "pausa", e);
                                         }
                                         prep.say(ev.data);
                                     },
                                     stop.get());
            }
        }
        alive->store(false);
        job.progress.store(1.0);
        return [&app, r, planOnly] { ended(app, r, planOnly); };
    }, [&app, alive, planOnly](const std::string& why) {
        alive->store(false);
        voice::WorkerResult r;
        r.error = why;
        ended(app, r, planOnly);
    });
}

}  // namespace

// El entrenamiento terminado del que salió esa voz, si se hizo aquí.
static const voice::Training* trainingOf(App& app, const std::string& model) {
    if (model.empty() || platform::kIsWeb) return nullptr;
    if (!app.vt_.listed) app.voiceTrainRefresh();
    for (const auto& t : app.vt_.list)
        if (voice::isGuided(t) && t.meta.contains("result") && t.meta["result"].is_object() && t.meta["result"].value("output", std::string()) == model) return &t;
    return nullptr;
}

static bool flowKnown(App& app, const std::string& model) {
    const auto c = std::find_if(app.vl_.voices.begin(), app.vl_.voices.end(), [&](const auto& v) { return v.path == model; });
    return c != app.vl_.voices.end() && c->hasFlow();
}

bool App::voiceCanLearnManner(const std::string& model) {
    const voice::Training* const t = trainingOf(*this, model);
    // Su ritmo se mira desde la 1.18. Si se ha mirado y no se distingue, no se vuelve a ofrecer.
    return t && (!t->meta["result"].contains("manner") || (!t->meta["result"].contains("flow") && !flowKnown(*this, model)));
}

void App::voiceLearnManner(const std::string& model) {
    const voice::Training* const found = trainingOf(*this, model);
    if (!found || !vl_.manner.model.empty()) return;
    const voice::Training t = *found;
    const voice::AutoDraft draft = voice::draftFromJson(t.meta.value("auto", json::object()));
    std::string why = va_.run != Run::None ? "Se está entrenando una voz: cuando acabe, prueba otra vez" : voiceAutoBlocked();
    json consent;
    if (why.empty()) voice::autoConsent(draft, t.dir, consent, why);
    if (!why.empty()) return toast(why + (why.back() == '.' ? "" : "."), kYellow, 7);
    voiceEnsurePaths();
    const voice::Paths paths = vl_.paths;
    json req = voice::makeAutoRequest(paths, t, draft, consent, pathFromUtf8(model), SURGE_VERSION_STRING, nullptr, false, false);
    voice::applyCompute(req, voiceCompute(), true);
    req["only"] = "manner";
    req.erase("pause_file");
    req.erase("cancel_file");
    vl_.manner = {model, std::make_shared<std::atomic<double>>(0.0)};
    const auto value = vl_.manner.value;
    const std::string name = printable(draft.name);
    const auto done = [this, t, model, name](const voice::WorkerResult& r) {
        vl_.manner = {};
        voice::AutoDone d;
        if (!r.ok || !voice::parseDone(r.result, d) || !d.learned) {
            if (!r.cancelled) toast("No se ha podido mirar cómo canta «" + name + "». La voz está como estaba. " + r.error, kYellow, 10);
            return;
        }
        voice::Training now;   // como esté ahora en el disco: solo cambia lo que se sabe de ella
        std::string err;
        json result = r.result;
        const bool flow = result["flow"] = voice::loadCard(pathFromUtf8(model)).hasFlow(), had = t.meta["result"].contains("manner");
        if (voice::loadTraining(t.dir, now, err)) {
            now.meta["result"] = result;
            voice::saveTraining(now, err);
            if (va_.hasCur && va_.cur.dir == t.dir && va_.run == Run::None) {
                va_.cur.meta["result"] = result;
                if (va_.finished) va_.done = d;
            }
            voiceKeep(pathFromUtf8(model), now, voice::draftFromJson(now.meta.value("auto", json::object())).rights, {}, false);
        }
        vt_.listed = false;
        toast(d.words.empty() && !flow ? "En las frases de «" + name + "» no se distingue una manera de cantar: canta con la del estilo."
              : had && !flow           ? "En las frases de «" + name + "» no se distingue un ritmo claro: sus canciones llevan el del estilo. Con más canciones suyas puede salir."
                                       : "Ya sé cómo canta «" + name + "»" + (flow ? " y con qué ritmo" : "") + ". Las canciones que le hagas las cantará así.", kGreen, 8);
    };
    jobs_.submit("Mirando cómo canta «" + name + "»", [=, this](Job& job) -> std::function<void()> {
        std::atomic<bool> stop{false};
        const ProgressMirror mirror([&] { if (job.cancel.load()) stop.store(true); });
        const auto r = voice::runWorker(paths, voiceui::processRunner(), "auto", req, [&](const voice::WorkerEvent& ev) {
            if (ev.event != "auto") return;
            const double v = ev.data.value("phase_value", 0.0);
            value->store(v);
            job.progress.store(v);
        }, &stop);
        return [done, r] { done(r); };
    }, [done](const std::string& why) {
        voice::WorkerResult r;
        r.error = why;
        done(r);
    });
}

void App::voiceAutoStart(bool planOnly) {
    auto& va = va_;
    if (va.run != Run::None) return;
    voiceEnsurePaths();
    // A medias se sigue con lo que ya tenía: bajar o añadir algo ahora obligaría a empezar de cero, y eso solo lo decide la persona.
    const bool carry = !planOnly && ((va.disk.half && !va.restart) || (va.disk.again && va.goBack));
    if (!carry) {   // los vídeos marcados de una lista cuentan, aunque no se haya dado a «Añadir»
        std::vector<std::string> lists;
        for (const auto& l : va.links.list.links)
            if (l.isList() && l.chosen() > 0) lists.push_back(l.id);
        for (const auto& id : lists) va.links.list.takeChosen(id);
    }
    const auto ids = carry || va.withoutLinks ? std::vector<std::string>() : va.links.list.pending();
    std::string why = voiceAutoBlocked();
    if (why.empty()) why = voice::draftMissing(va.draft, !ids.empty());
    if (!why.empty()) return void(toast(why + ".", kYellow, 5));
    va.error.clear();
    if (carry) return launch(*this, false);
    if (va.pasting && lt_.now.ready && va.links.text.find_first_not_of(" \t\r\n") != std::string::npos) {
        linksLook(va.links);
        return void(toast("Miro primero los enlaces del recuadro. En cuanto salgan en la lista, dale otra vez.", kYellow, 8));
    }
    // Lo que haya que preguntar, ahora que la persona está delante, y no cuando ya se ha ido a otra cosa. Si todo es la voz sola no hay nada que separar.
    const bool music = va.draft.needsSeparator(coming(va.links.list, ids));
    if (va.answer.is_null() && va.hasCur && va.cur.meta.value("stems", std::string()) == "accept" && va.cur.meta.value("stemsWith", std::string()) == (voiceBestSeparator() ? "best" : "light"))
        va.answer = {{"stems_model", "accept"}};   // ya lo dijo, y se paró mientras bajaba
    if (music && va.answer.is_null() && !voiceSeparatorReady() && !(va.hasCur && (va.cur.meta.value("stems", std::string()) == "skip" || va.disk.stems == "skip"))) {
        va.ask = {};
        va.ask.what = "stems_model";
        va.ask.message = "Hay que bajar una sola vez, gratis, lo que saca la voz de tus canciones y le quita la música, la reverb y los dobles. Cuanto más limpia sale, mejor aprende. Tu audio no sale de este ordenador.";
        va.next = planOnly ? Run::Plan : Run::Train;
        return;
    }
    // Recién abierto el programa aún no se sabe si las herramientas de enlaces están puestas (las usan también los M4A y los vídeos): es un momento.
    const bool needs = !ids.empty() || std::any_of(va.draft.sources.begin(), va.draft.sources.end(), [](const auto& s) { return s.wav.empty() && !s.path.empty() && !isWav(pathFromUtf8(s.path)); });
    if (needs && !lt_.now.known) {
        va.startWhenKnown = planOnly ? Run::Plan : Run::Train;
        return linksCheck();
    }
    if (!ids.empty() && !lt_.now.ready) {   // no se sigue sin ellos por su cuenta
        va.ask = {};
        va.ask.what = "links";
        va.ask.message = (ids.size() == 1 ? "Hay un enlace por bajar" : "Hay " + std::to_string(ids.size()) + " enlaces por bajar") + std::string(", y las herramientas que los bajan no están listas.") +
                         (lt_.now.message.empty() ? "" : " " + lt_.now.message);
        va.ask.canContinue = !va.draft.sources.empty();
        va.next = planOnly ? Run::Plan : Run::Train;
        return;
    }
    if (ids.empty()) return launch(*this, planOnly);
    // Lo rellenado, con el permiso y los enlaces, queda guardado desde ya: bajar los vídeos puede tardar, y el programa se puede cerrar.
    if (!ensureFolder(*this)) return;
    keepStems(*this, va.answer);   // contestado antes de que hubiera carpeta
    if (va.cur.meta.value("status", std::string()) == "new") va.cur.meta["status"] = "paused";   // al abrir otra vez SURGE, sale este
    if (!voiceAutoSave()) return;
    // Los clips de la canción solo están en memoria: a su archivo, por si se cierra SURGE mientras bajan los vídeos.
    for (auto& s : va.draft.sources) {
        const auto held = va.clips.find(s.id);
        if (held == va.clips.end()) continue;
        const auto& [audio, where] = held->second;
        const fs::path out = voice::sourceTarget(va.cur, s.title);
        std::error_code ec;
        fs::create_directories(out.parent_path(), ec);
        if (std::string e; !writeClip(audio, where.first, where.second, out, e)) continue;   // se vuelve a intentar al empezar
        s.path = s.wav = pathToUtf8(out);
        va.clips.erase(held);
    }
    voiceAutoSave();
    // Primero se bajan los vídeos. Lo declarado para la voz vale para ellos: la casilla habla de las dos cosas.
    va.links.rights = {va.draft.rights.basis == "own" ? 0 : 1, true};
    va.links.wantMp3 = false;
    va.next = planOnly ? Run::Plan : Run::Train;
    linksGet(va.links, ids);
    if (va.links.getting) va.run = Run::Links;
    else va.error = "Las herramientas de enlaces no están listas.";
}

void App::voiceAutoAnswer(const json& answer) {
    if (va_.run != Run::None || !va_.ask) return;
    // Mientras se instala el motor o se convierte una voz no se entrena. La pregunta, con lo marcado, se queda para cuando acabe.
    if (const std::string why = voiceAutoBlocked(); !why.empty()) return void(toast(why + ".", kYellow, 6));
    const bool links = answer.is_object() && answer.contains("links");
    if (!links) va_.answer = answer;   // si no, lo que acaba de decir de la limpieza sigue valiendo
    va_.ask = {};
    dropToasts("voz");
    const bool plan = va_.next == Run::Plan;
    if (links) {
        va_.withoutLinks = true;
        return voiceAutoStart(plan);
    }
    if (!answer.is_object() || !answer.contains("stems_model")) return launch(*this, plan);
    // Esta se hace antes de empezar: aún puede faltar bajar los vídeos.
    keepStems(*this, answer);
    voiceAutoStart(plan);
}

void App::voiceAutoPause() {
    auto& va = va_;
    if (va.run == Run::Links) {
        va.next = Run::None;
        linksCancel(va.links, {});
        return;
    }
    if (va.run == Run::None || !va.hasCur) return;
    // La primera vez, por las buenas: acaba el paso y guarda. Si se insiste, el trabajador sale en un par de segundos.
    std::string err;
    if (!writeFileAtomic(va.pauseAt < 0 ? voice::autoPauseFile(va.cur) : voice::autoCancelFile(va.cur), "parar", err))
        toast("No se pudo pedir la pausa: " + err, kRed, 6);
    else if (va.pauseAt < 0)
        va.pauseAt = ImGui::GetTime();
}

void App::voiceAutoTick() {
    auto& va = va_;
    linksTick(va.links);
    std::vector<json> events;
    {
        std::lock_guard<std::mutex> lk(va.inbox->m);
        events.swap(va.inbox->events);
    }
    for (const json& ev : events) {
        if (va.status.apply(ev, va.draft.sources)) continue;
        if (voice::parseQuestion(ev, va.ask)) continue;
        const std::string what = ev.value("event", std::string());
        if (what == "prepare") va.status.message = ev.value("message", std::string());
        if (what != "source") continue;
        for (auto& s : va.draft.sources) {
            if (s.id != ev.value("id", std::string())) continue;
            if (const double t = ev.value("seconds", 0.0); t > 0) s.seconds = t;
            if (ev.contains("wav")) s.wav = ev["wav"].get<std::string>();
            if (ev.contains("error")) s.state = "failed", s.stateText = "No se puede usar", s.note = ev["error"].get<std::string>();
        }
    }
    if (!va.status.finished.empty() && va.hasCur) {
        for (const json& e : va.status.finished) voice::addEpoch(va.cur.meta["history"], e);
        va.status.finished.clear();
        voiceAutoSave();
    }
    // Los vídeos ya bajados pasan a la lista de audios.
    std::vector<std::string> got;
    for (const auto& l : va.links.list.links) {
        if (l.state != links::State::Done || l.path.empty()) continue;
        va.draft.add(l.path, printable(l.title.empty() ? l.url : l.title), l.seconds);
        got.push_back(l.id);
    }
    for (const auto& id : got) va.links.list.remove(id);
    if (!got.empty()) {
        forgetTimes(va);
        voiceAutoSave();
    }
    if (va.run == Run::Links && !va.links.getting) {
        va.run = Run::None;
        const Run next = std::exchange(va.next, Run::None);
        if (next != Run::None) {
            const int missed = va.links.list.count(links::State::Failed);
            if (va.draft.sources.empty()) {
                va.error = "No se ha podido bajar ningún vídeo. Mira el motivo al lado de cada uno.";
                callForYou(*this, "No se ha podido bajar ningún vídeo para la voz.", "Ver por qué", kYellow);
            } else {
                if (missed > 0) toast((missed == 1 ? "Un enlace no ha bajado" : std::to_string(missed) + " enlaces no han bajado") + ": se sigue con los demás. " + (missed == 1 ? "Queda" : "Quedan") + " en la lista para otra vez.", kYellow, 14);
                launch(*this, next == Run::Plan);
            }
        }
    }
    if (va.startWhenKnown != Run::None && lt_.now.known && va.run == Run::None) voiceAutoStart(std::exchange(va.startWhenKnown, Run::None) == Run::Plan);
    if (vl_.cardAfterPause && !voiceTrainingNow() && !vl_.installing && !vl_.converting && !lt_.installing && !lt_.checking) {
        if (!vl_.pythonChecked) {
            voiceCheckPython();
        } else {
            vl_.cardAfterPause = false;
            if (vl_.python.usable() && voice::visualC() != voice::VisualC::Missing) {   // el botón ya decía qué se baja: se pone y se sigue, sin esperar a nadie
                vl_.afterInstall = "entrenar";
                vl_.goOnAfter = true;
                voiceStartInstall();
            } else {
                voiceAskInstall("entrenar");
                callForYou(*this, "Para poner el motor de tu NVIDIA falta una cosa.", "Ver qué", kYellow);
            }
        }
    }
    static bool awake = false;
    if (awake != voiceTrainingNow()) platform::keepAwake(awake = !awake);
}

// Al cerrar SURGE: pausa limpia y, si tarda, salida rápida (lo del disco vale en cualquier momento).
void App::voiceAutoShutdown() {
    auto& va = va_;
    if (!va.alive || !va.alive->load() || !va.hasCur) return keepDraft(*this);
    std::string err;
    // Puede tardar unos segundos: se dice, y se atiende a la ventana para que Windows no la dé por colgada y ofrezca matarla.
    SDL_SetWindowTitle(window_, "Guardando el entrenamiento para poder seguir otro día...");
    auto wait = [&](int tenths) {
        for (int i = 0; i < tenths && va.alive->load(); ++i) {
            SDL_PumpEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
        return !va.alive->load();
    };
    writeFileAtomic(voice::autoPauseFile(va.cur), "pausa", err);
    if (!wait(250)) writeFileAtomic(voice::autoCancelFile(va.cur), "parar", err);
    if (!wait(40)) va.stop->store(true);
    va.cur.meta["status"] = "paused";
    voiceAutoSave();
}

// ---- Dibujo ----

namespace voiceui {

using linksui::Row;

// "1 · Los audios", con una marca verde cuando esa parte ya está.
static void step(int n, const char* text, bool ok) {
    const float s = ImGui::GetFontSize() / 15.0f, d = 22 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos(), c(p.x + d * 0.5f, p.y + d * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddCircleFilled(c, d * 0.5f, ok ? col(kGreen, 0.18f) : col(kViolet, 0.30f));
    if (ok) {
        drawIcon(dl, Icon::Check, c, 13 * s, col(kGreen));
    } else {
        char t[4];
        std::snprintf(t, sizeof t, "%d", n);
        const ImVec2 ts = ImGui::CalcTextSize(t);
        dl->AddText(ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col(kText), t);
    }
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(p.x + d + 9 * s, p.y + (d - ImGui::GetTextLineHeight()) * 0.5f), col(kText), text);
    ImGui::PopFont();
    ImGui::Dummy(ImVec2(ImGui::GetContentRegionAvail().x, d + 2 * s));
}

static std::string minutesText(double seconds) {
    const int m = int(std::lround(seconds / 60)), t = int(std::lround(seconds));
    if (t < 90) return std::to_string(t) + " s";
    if (t < 600) return std::to_string(t / 60) + " min" + (t % 60 ? " " + std::to_string(t % 60) + " s" : "");
    return m < 60 ? std::to_string(m) + " min" : std::to_string(m / 60) + " h" + (m % 60 ? " " + std::to_string(m % 60) + " min" : "");
}

// "Acabaría hacia las 18:40", "... mañana hacia las 3:15". Vacío si no se sabe o falta demasiado para prometer una hora.
static std::string finishText(double eta) {
    if (eta < 60 || eta > 40 * 3600) return {};
    const std::time_t now = std::time(nullptr), then = now + std::time_t(eta);
    const std::tm a = *std::localtime(&now), b = *std::localtime(&then);
    const int days = b.tm_yday - a.tm_yday + (b.tm_year != a.tm_year ? 365 : 0);
    char t[80];
    std::snprintf(t, sizeof t, "Acabaría%s hacia la%s %d:%02d.", days == 0 ? "" : days == 1 ? " mañana" : " pasado mañana", b.tm_hour == 1 ? "" : "s", b.tm_hour, b.tm_min);
    return t;
}

void openHalfDone(App& app) {
    auto& va = app.va_;
    if (!app.vt_.listed) app.voiceTrainRefresh();
    if (std::exchange(va.offered, true) || va.hasCur || !va.draft.name.empty() || !va.draft.sources.empty() || !va.links.text.empty() || !va.links.list.links.empty()) return;
    for (const auto& t : app.vt_.list) {
        const std::string st = t.meta.value("status", std::string());
        if (voice::isGuided(t) && (st == "paused" || st == "question" || st == "running" || st == "failed")) return app.voiceAutoOpen(pathToUtf8(t.dir));
    }
}

// Selector: los entrenamientos guiados que hay, y empezar otro.
static void picker(App& app) {
    auto& va = app.va_;
    auto& vt = app.vt_;
    const float s = app.uiScale();
    openHalfDone(app);
    ImGui::BeginDisabled(va.run != Run::None);
    const bool some = std::any_of(vt.list.begin(), vt.list.end(), [](const auto& t) { return voice::isGuided(t); });
    const float right = (some ? 196 : 78) * s;
    if (some) {
        ImGui::SetNextItemWidth(std::max(130 * s, ImGui::GetContentRegionAvail().x - right));
        if (beginCombo("##voces", va.draft.name.empty() ? "Voz nueva" : printable(va.draft.name).c_str())) {
            for (const auto& t : vt.list) {
                if (!voice::isGuided(t)) continue;
                const std::string dir = pathToUtf8(t.dir), st = t.meta.value("status", std::string());
                const char* how = st == "trained" ? "terminada" : st == "question" ? "tiene una pregunta" : st == "ready" ? "sin empezar" : "a medias";
                if (ImGui::Selectable((printable(t.name()) + "  ·  " + how + "##" + dir).c_str(), va.hasCur && va.cur.dir == t.dir)) app.voiceAutoOpen(dir);
            }
            ImGui::EndCombo();
        }
        ImGui::SameLine();
        if (ImGui::Button("Voz nueva")) app.voiceAutoNew();
        ImGui::SameLine();
    } else {
        ImGui::AlignTextToFramePadding();
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted(fitText("Entrena una voz con tus vídeos y audios", ImGui::GetContentRegionAvail().x - right).c_str());
        ImGui::PopFont();
        ImGui::SameLine(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 62 * s);
    }
    if (ImGui::Button("Manual")) va.manual = true;
    ImGui::SetItemTooltip("Control paso a paso, con todos los ajustes: preparar, entrenar y exportar por separado.");
    ImGui::EndDisabled();
}

static void ownerStep(App& app) {
    auto& va = app.va_;
    auto& r = va.draft.rights;
    const float s = app.uiScale();
    const bool named = va.draft.name.find_first_not_of(" \t") != std::string::npos;
    step(1, "¿De quién es la voz?", named && r.complete() && r.basis != "open_license");
    ImGui::SetNextItemWidth(-1);
    inputText("##nombre", &va.draft.name, "Nombre para la voz, por ejemplo: Lucía");
    const float gap = 8 * s, w = ImGui::GetContentRegionAvail().x;
    const bool narrow = w < 360 * s;
    const ImVec2 tile(narrow ? w : (w - gap) * 0.5f, 64 * s);
    const std::string before = r.basis;
    if (optionTile("##mia", Icon::Mic, "Es mi voz", "La que suena soy yo.", r.basis == "own", tile)) r.basis = "own";
    if (!narrow) ImGui::SameLine(0, gap);
    if (optionTile("##ajena", Icon::File, "Tengo su permiso", "Por escrito: un mensaje vale.", r.basis == "written_permission", tile)) r.basis = "written_permission";
    if (r.basis != before) r.confirmed = false;
    if (r.basis == "written_permission") {
        ImGui::SetNextItemWidth(-1);
        if (inputText("##persona", &r.owner, "Nombre de la persona")) r.confirmed = false;   // lo que se confirma es de esa persona
        // El permiso: el mensaje donde lo da, pegado tal cual, o un archivo. 'kPasted' es solo la marca de que ya hay mensaje: el .txt se escribe al empezar.
        static const char* const kPasted = "el mensaje pegado";
        const bool file = !r.document.empty() && r.document != kPasted;
        if (!file) {
            inputMultiline("##mensaje", &va.message, ImVec2(-1, 52 * s), "Pega aquí el mensaje o el correo entero:\nquién lo manda, cuándo y qué te deja hacer.");
            r.document = voice::messageEnough(va.message) ? kPasted : "";
        }
        if (ImGui::Button(file ? "Cambiar el documento..." : "Adjuntar un archivo...")) {
            const auto f = platform::openAnyFile("Permiso por escrito", "Documentos y fotos", {"pdf", "jpg", "jpeg", "png", "heic", "docx", "txt", "eml"});
            if (f.accepted && !f.paths.empty()) va.document = f.paths.front(), va.message.clear(), r.document = pathToUtf8(pathFromUtf8(va.document).filename());
            if (!f.available) app.toast("No hay ventana de archivos en este sistema: suelta el documento aquí encima.", kYellow, 7);
        }
        ImGui::SameLine();
        if (file) {
            if (ImGui::Button("Cambiar por un mensaje")) {
                if (va.document.empty()) va.before = r.document;
                va.document.clear(), va.message.clear(), r.document.clear();
            }
            ImGui::SameLine();
        } else if (!va.before.empty()) {
            if (ImGui::Button("Dejar el que había")) r.document = std::exchange(va.before, {}), va.message.clear();
            ImGui::SameLine();
        }
        ImGui::AlignTextToFramePadding();
        std::string hint = file ? (va.document.empty() ? "Guardado: " : "") + r.document : "O una captura, una foto o un PDF.";
        if (file && ImGui::CalcTextSize(hint.c_str()).x > ImGui::GetContentRegionAvail().x) hint = r.document;
        ImGui::PushStyleColor(ImGuiCol_Text, vec(file ? kGreen : kTextOff));
        ImGui::TextUnformatted(fitText(hint.c_str(), ImGui::GetContentRegionAvail().x).c_str());
        ImGui::PopStyleColor();
    }
    if (r.basis == "own" || r.basis == "written_permission") {
        const bool was = r.confirmed;
        ui::checkbox("##confirmo", &r.confirmed);
        ImGui::SameLine();
        ImGui::BeginGroup();
        ImGui::AlignTextToFramePadding();
        ImGui::PushTextWrapPos(0);
        ImGui::TextUnformatted(r.basis == "own" ? "Confirmo que la voz es mía y que puedo usar los vídeos y audios que añado."
                                                : "Confirmo que esa persona me deja entrenar su voz y usar los vídeos y audios que añado.");
        ImGui::PopTextWrapPos();
        ImGui::EndGroup();
        if (ImGui::IsItemClicked()) r.confirmed = !r.confirmed;
        if (r.confirmed && !was) r.date = timestampIso();
    }
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
    ImGui::TextWrapped("Que un vídeo o una canción estén en internet no da permiso para copiar la voz de quien canta. Lo que declares se guarda dentro de la voz, y el permiso, en un archivo a su lado.");
    ImGui::PopStyleColor();
}

static void sourceRow(App& app, voice::AutoSource& src, int& removeAt, int at) {
    auto& va = app.va_;
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x;
    const bool live = va.run != Run::None, narrow = w < 430 * s;
    Row r;
    r.id = src.id;
    r.title = src.title;
    r.audio = src.file();
    r.bad = src.state == "failed";
    r.done = src.state == "done" || src.state == "enough";
    r.busy = live && src.working();
    r.waiting = live && src.state == "waiting";
    if (r.busy) r.audio.clear(), r.bar = src.value;
    const voice::Treat treat = va.draft.treatOf(src);
    const bool alone = treat == voice::Treat::Voice;
    const std::string length = src.seconds > 0 ? links::mmss(src.seconds) : std::string();
    if (r.bad) r.line = src.note.empty() ? "No se puede usar" : src.note;
    else if (!src.stateText.empty()) r.line = src.stateText + (src.good + src.regular > 0 ? " · " + minutesText(src.good + src.regular) + " que sirven" : length.empty() ? "" : " · " + length);
    else r.line = (length.empty() ? "Audio" : length) + (!alone ? "" : src.named && !src.byHand && !va.draft.alone ? " · voz sola: lo dice su nombre" : " · voz sola");
    if (!r.bad && !src.warn.empty()) r.warn = true, r.line = src.warn + " · " + r.line;
    if (!r.bad) r.tip = src.note;
    const float cw = narrow ? 28 * s : 158 * s, room = live ? 0 : 34 * s + cw;
    linksui::row(app, r, room, [&](float bh) {
        if (live) return;
        // Lo que se elige aquí manda en este audio, aunque la casilla de todos diga otra cosa.
        const auto choose = [&](voice::Treat t) { src.treat = t, src.byHand = true, src.warn.clear(), forgetTimes(va); };
        if (narrow) {   // sin sitio para la lista: solo si ya es la voz sola
            const char* tip = alone ? "Ya es la voz sola: no se separa nada. Pulsa si lleva música." : "¿Ya es la voz sola, sin instrumental? Pulsa aquí.";
            if (iconButton("solas", Icon::Mic, bh, alone, false, tip)) choose(alone ? voice::Treat::Auto : voice::Treat::Voice);
        } else {
            const char* items[voice::kTreats];
            for (int i = 0; i < voice::kTreats; ++i) items[i] = voice::treatLabel(voice::Treat(i));
            int t = int(treat);
            ImGui::SetNextItemWidth(cw);
            if (combo("##trato", &t, items, voice::kTreats)) choose(voice::Treat(t));
            ImGui::SetItemTooltip("Decide SURGE: escucha el audio y quita la música si la hay o, si no, el ruido de fondo.\n"
                                  "Ya es la voz sola: no lleva instrumental. No se separa nada y se usa tal cual.");
        }
        ImGui::SameLine(0, 6 * s);
        if (iconButton("quitar", Icon::Cross, bh, false, false, "Quitar de la lista. El archivo no se borra.")) removeAt = at;
    });
}

// Enlaces por bajar, o vídeos marcados de una lista.
static bool toCome(const links::List& list) {
    return !list.pending().empty() || std::any_of(list.links.begin(), list.links.end(), [](const links::Link& l) { return l.isList() && l.chosen() > 0; });
}

// La web ha cambiado y la herramienta de descarga se ha quedado antigua: el botón, donde se ve el fallo.
static void toolRow(App& app) {
    const auto& ls = app.va_.links.list.links;
    const auto failed = [&](const char* how) { return std::any_of(ls.begin(), ls.end(), [&](const links::Link& l) { return l.state == links::State::Failed && l.retry == how; }); };
    const bool old = failed("update");
    if (!old && !(app.va_.links.list.count(links::State::Failed) > 1 && failed("now"))) return;
    const float s = app.uiScale();
    note(kYellow, old ? "La herramienta que baja los vídeos se ha quedado antigua." : "Varios enlaces no han bajado. Si sigue igual, puede que la herramienta que los baja se haya quedado antigua.");
    ImGui::BeginDisabled(app.lt_.checking || app.lt_.installing);
    if (ImGui::Button(app.lt_.installing ? "Actualizando...###actualizar" : app.lt_.checking ? "Mirando...###actualizar" : "Actualizar la herramienta de descarga###actualizar", ImVec2(0, 30 * s))) app.linksCheck(true);
    ImGui::EndDisabled();
    ImGui::Spacing();
}

// Para todos los audios a la vez, también los que se añadan después. Se pulsa toda la tarjeta, no solo el cuadrito.
static void aloneBox(App& app) {
    bool& on = app.va_.draft.alone;
    const char* const name = "Mis audios ya son la voz sola, sin instrumental";
    const char* const gain = "No se separa nada: tarda menos y la voz queda tal cual.";
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x, box = 24 * s, pad = 12 * s, left = pad + box + 11 * s, wrap = w - left - pad;
    const float big = ImGui::GetFontSize(), small = big * 0.92f;
    const auto tall = [&](ImFont* f, float size, const char* t) { return f->CalcTextSizeA(size, FLT_MAX, wrap, t).y; };
    const float th = tall(fonts().semibold, big, name), gh = tall(ImGui::GetFont(), small, gain), h = std::max(box, th + 3 * s + gh) + 17 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    if (ImGui::InvisibleButton("##solas", ImVec2(w, h))) on = !on, forgetTimes(app.va_);
    const float hv = fx::hoverOf(ImGui::GetItemID()), y = a.y + (h - th - 3 * s - gh) * 0.5f;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, on ? col(kViolet, 0.17f + 0.07f * hv) : col(kText, 0.045f + 0.03f * hv), 10 * s);
    dl->AddRect(a, b, col(kViolet, on ? 0.75f : 0.28f + 0.25f * hv), 10 * s, 0, 1.3f * s);
    const ImVec2 c(a.x + pad, a.y + (h - box) * 0.5f), d(c.x + box, c.y + box);
    if (on) {
        fx::gradientV(dl, c, d, mix(kViolet, 0xFFFFFF, 0.14f), mix(kViolet, 0x000000, 0.10f), 7 * s);
        drawIcon(dl, Icon::Check, ImVec2(c.x + box * 0.5f, c.y + box * 0.5f), 16 * s, col(textOnAccent()));
    } else {
        dl->AddRectFilled(c, d, col(kBg), 7 * s);
        dl->AddRect(c, d, col(mix(kBorderHi, kVioletHi, hv)), 7 * s, 0, 1.3f * s);
    }
    dl->AddText(fonts().semibold, big, ImVec2(a.x + left, y), col(kText), name, nullptr, wrap);
    dl->AddText(ImGui::GetFont(), small, ImVec2(a.x + left, y + th + 3 * s), col(kText2), gain, nullptr, wrap);
}

static void audioStep(App& app) {
    auto& va = app.va_;
    auto& src = va.draft.sources;
    auto& lk = va.links;
    const float s = app.uiScale();
    const bool live = va.run != Run::None;
    if (!live) {
        step(2, "Sus audios", !src.empty() || toCome(lk.list));
        if (ImGui::Button("Desde enlaces", ImVec2(0, 32 * s))) va.pasting = !va.pasting;
        ImGui::SetItemTooltip("Vídeos de YouTube y de otras webs, sueltos o listas enteras. Tienen que ser tuyos o de quien te dio permiso.");
        ImGui::SameLine();
        if (ImGui::Button("Añadir archivos", ImVec2(0, 32 * s))) {
            const auto f = platform::openAnyFile("Audios o vídeos con la voz", "Audio y vídeo", kMediaExt, true);
            if (f.accepted) app.voiceAutoAddFiles(f.paths);
            if (!f.available) app.toast("Suelta aquí encima los archivos o la carpeta entera.", kText2, 6);
        }
        ImGui::SameLine();
        if (ImGui::Button("Del proyecto", ImVec2(0, 32 * s))) ImGui::OpenPopup("##delproyecto");
        if (ImGui::BeginPopup("##delproyecto")) {
            if (ImGui::MenuItem("El clip elegido")) app.voiceAutoAddClips(false);
            if (ImGui::MenuItem("La pista elegida entera")) app.voiceAutoAddClips(true);
            ImGui::EndPopup();
        }
        aloneBox(app);
        // En cuanto entran los enlaces se cierra el recuadro de pegar: lo que importa entonces es la lista.
        int* const seen = ImGui::GetStateStorage()->GetIntRef(ImGui::GetID("##vistos"), 0);
        if (int(lk.list.links.size()) > *seen && lk.text.empty()) va.pasting = false;
        *seen = int(lk.list.links.size());
        if (va.pasting) {
            ImGui::Spacing();
            ImGui::PushID("enlaces");
            if (linksui::toolsReady(app)) {
                linksui::pasteBox(app, lk);
                note(kText2, "YouTube solo deja bajar vídeos tuyos o con autorización. Los tuyos también se pueden descargar en YouTube Studio y soltarlos aquí.");
            }
            ImGui::PopID();
        }
        linksui::remarks(lk.list);
        if (!lk.error.empty()) note(kRed, lk.error);
        toolRow(app);
        double total = va.draft.seconds();
        for (const auto& l : lk.list.links)
            if (!l.isList()) total += l.seconds;
        if (const size_t n = src.size() + lk.list.pending().size(); n > 0) {
            ImGui::TextDisabled("%s", (std::to_string(n) + (n == 1 ? " audio" : " audios") + (total > 0 ? " · " + minutesText(total) : std::string())).c_str());
            if (total > 0 && total < voice::kRecommendedDatasetSeconds) {
                ImGui::SameLine();
                ImGui::TextColored(vec(kYellow), "%s", fitText("Es poco: con 10 minutos o más de voz se parece mucho más.", ImGui::GetContentRegionAvail().x).c_str());
            }
            const bool songs = va.draft.needsSeparator(coming(lk.list, lk.list.pending())),
                       voices = va.draft.alone || std::any_of(src.begin(), src.end(), [&](const auto& x) { return va.draft.treatOf(x) == voice::Treat::Voice; });
            if (songs || voices)
                note(kTextOff, !voices ? "Valen canciones normales: al entrenar, la música se quita sola."
                               : songs ? "A las canciones se les quita la música; las voces solas se usan tal cual."
                                       : "Se usan tal cual. Si en alguno se oye música debajo, te lo digo.");
        }
        ImGui::Spacing();
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 6 * s));
    int removeAt = -1;
    for (int i = 0; i < int(src.size()); ++i) sourceRow(app, src[size_t(i)], removeAt, i);
    for (auto& l : lk.list.links) {
        const Row r = linksui::rowOf(l);
        const bool running = l.state == links::State::Waiting || l.state == links::State::Downloading || l.state == links::State::Converting;
        linksui::row(app, r, 28 * s, [&](float bh) {
            if (iconButton("quitar", Icon::Cross, bh, false, l.state == links::State::Looking, running ? "Cancelar este" : "Quitar de la lista"))
                running ? app.linksCancel(lk, l.id) : void(lk.take = "-" + l.id);
        });
        if (l.isList()) linksui::videoPicker(app, lk, l);
    }
    ImGui::PopStyleVar();
    if (removeAt >= 0) {
        va.clips.erase(src[size_t(removeAt)].id);
        src.erase(src.begin() + removeAt);
        forgetTimes(va);
    }
    app.linksTake(lk);
    if (live) return;
    if (src.empty() && lk.list.links.empty()) {
        if (va.pasting) return;  // ya se está enseñando otra manera de añadir
        const float w = ImGui::GetContentRegionAvail().x, h = 110 * s;
        const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const bool over = ImGui::IsMouseHoveringRect(a, b);
        dl->AddRectFilled(a, b, col(kViolet, over ? 0.10f : 0.05f), 10 * s);
        dl->AddRect(a, b, col(kViolet, over ? 0.55f : 0.28f), 10 * s, 0, 1.3f * s);
        drawIcon(dl, Icon::Wave, ImVec2(a.x + w * 0.5f, a.y + 28 * s), 26 * s, col(kVioletHi));
        const char* lines[] = {"Suelta aquí audios, vídeos o una carpeta entera", va.draft.alone ? "Con la voz sola, sin música debajo." : "Valen canciones normales: la música se quita sola.", "Con 10 minutos de voz ya sale una buena voz."};
        for (int i = 0; i < 3; ++i) {
            const std::string t = fitText(lines[i], w - 20 * s);
            dl->AddText(ImVec2(a.x + (w - ImGui::CalcTextSize(t.c_str()).x) * 0.5f, a.y + (49 + 19 * i) * s), col(i ? kText2 : kText), t.c_str());
        }
        ImGui::Dummy(ImVec2(w, h));
    }
}

static void qualityStep(App& app) {
    auto& va = app.va_;
    const float s = app.uiScale(), gap = 8 * s, w = ImGui::GetContentRegionAvail().x;
    step(3, "Calidad", true);
    const bool narrow = w < 420 * s;
    const Icon icons[] = {Icon::Forward, Icon::Check, Icon::Spark};
    bool known = false;
    for (size_t i = 0; i < va.times.size(); ++i) {
        const auto& q = va.times[i];
        if (i && !narrow) ImGui::SameLine(0, gap);
        const std::string text = std::to_string(int(q.minutes)) + " min de voz limpia\n" + (q.eta >= 0 ? "Como mucho " + links::roughTime(q.eta) : std::string("Tiempo: por medir"));
        if (optionTile(q.id.c_str(), icons[i], q.label.c_str(), text.c_str(), va.draft.quality == q.id, ImVec2(narrow ? w : (w - 2 * gap) / 3, 82 * s))) va.draft.quality = q.id;
        known = known || q.eta >= 0;
    }
    const bool ready = app.voiceAutoBlocked().empty() && voice::draftMissing(va.draft, toCome(va.links.list)).empty();
    if (known) {
        note(kText2, "Medido en este ordenador con tus audios. Suele acabar antes: para solo cuando la voz ya no mejora.");
    } else {
        ImGui::BeginDisabled(!ready);
        if (ImGui::Button("Ver cuánto tarda en mi ordenador")) app.voiceAutoStart(true);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Escucha los audios y cronometra este ordenador, sin entrenar todavía. Tarda unos minutos.");
    }
}

static void cardNote(App& app, const char* text) {
    const float s = app.uiScale();
    note(kYellow, text);
    if (!app.vl_.installError.empty() && app.vl_.installError != "Cancelado") note(kRed, "No se pudo poner: " + app.vl_.installError);
    if (ImGui::Button("Poner el motor de mi NVIDIA (2,3 GB)", ImVec2(0, 30 * s))) app.voiceAskCard();
    ImGui::Spacing();
}

static void startRow(App& app) {
    auto& va = app.va_;
    const float s = app.uiScale();
    const std::string blocked = app.voiceAutoBlocked();
    const std::string missing = !blocked.empty() ? blocked : va.links.looking ? "Mirando los enlaces" : voice::permissionHint(voice::draftMissing(va.draft, toCome(va.links.list) || va.disk.half), va.message);
    const bool resume = va.paused && va.hasCur;
    if (const float room = ImGui::GetContentRegionAvail().y - 74 * s; room > 0 && room < 90 * s && !app.voiceOnlyCpu() && !(resume && va.disk.half)) ImGui::Dummy(ImVec2(0, room * 0.5f));
    // Con una NVIDIA sin usar son horas en vez de minutos: se dice donde se ve, antes de empezar.
    if (app.voiceOnlyCpu()) cardNote(app, "Ahora va con el procesador, y entrenar son horas. Con tu NVIDIA son minutos.");
    // A medias, lo nuevo no entra ahora: se dice, y se puede elegir lo contrario sabiendo lo que cuesta.
    if (va.disk.half && resume) {
        const auto any = [&](auto&& f) { return std::any_of(va.draft.sources.begin(), va.draft.sources.end(), f); };
        const bool more = toCome(va.links.list) || any([&](const auto& x) { return !va.disk.knows(x.path) && !va.disk.knows(x.wav); });
        const bool other = any([&](const auto& x) { const auto t = va.draft.treatOf(x); return va.disk.changed(x.path, t) || va.disk.changed(x.wav, t); });
        const bool cleaner = cleanerNow(app);   // se empezó con la limpieza de antes
        if (more || other || cleaner) {
            const std::string done = va.disk.epochs > 0 ? " (lleva " + std::to_string(va.disk.epochs) + (va.disk.epochs == 1 ? " vuelta)" : " vueltas)") : std::string();
            std::vector<std::string> late;
            if (more) late.push_back("lo que has añadido");
            if (other) late.push_back("lo que has cambiado en los audios");
            if (cleaner) late.push_back(late.empty() ? "la limpieza nueva, que saca la voz mucho mejor de las canciones," : "la limpieza nueva de tus canciones");
            std::string what = late[0];
            for (size_t i = 1; i < late.size(); ++i) what += (i + 1 < late.size() ? ", " : " y ") + late[i];
            what[0] = 'L';
            note(kText2, "Sigue donde estaba" + done + ". " + what + (late.size() > 1 ? " entran después" : " entra después") + ": cuando acabe, pulsa «Añadir audio y mejorarla».");
            ui::checkbox(cleaner ? "Prefiero empezar otra vez, con la limpieza nueva" : more ? "Prefiero empezar otra vez, con todo"
                                                                                             : "Prefiero empezar otra vez, con lo que he cambiado", &va.restart);
            ImGui::Spacing();
        } else {
            va.restart = false;
        }
    }
    // Ha pedido empezar otra vez, y de momento no se ha borrado nada: se puede arrepentir.
    if (va.disk.again && resume) {
        note(kText2, "Se está empezando otra vez. La que estaba a medias" + (va.disk.epochs > 0 ? " (" + std::to_string(va.disk.epochs) + (va.disk.epochs == 1 ? " vuelta)" : " vueltas)") : std::string()) + " sigue guardada hasta que se entrene la nueva.");
        ui::checkbox("Prefiero volver a la que estaba a medias", &va.goBack);
        ImGui::Spacing();
    } else {
        va.goBack = false;
    }
    if (!app.vl_.installError.empty() && app.voiceEngineMissing()) note(kRed, "No se pudo instalar: " + app.vl_.installError);
    // Sin el motor no se entrena: el botón es el de ponerlo, y dice qué es.
    const bool engine = app.voiceEngineMissing();
    ImGui::BeginDisabled(!engine && !missing.empty());
    if (engine) {
        if (primaryButton(app.vl_.install.outdated ? "Actualizar el motor de voz###entrenar" : "Instalar el motor de voz###entrenar", ImVec2(-FLT_MIN, 44 * s))) app.voiceAskInstall("entrenar");
    } else if (primaryButton(resume ? (va.disk.half && va.restart ? "Empezar otra vez###entrenar" : va.goBack ? "Volver a la de antes###entrenar" : "Seguir entrenando###entrenar") : "Entrenar la voz###entrenar", ImVec2(-FLT_MIN, 44 * s))) {
        app.voiceAutoStart(false);
    }
    ImGui::EndDisabled();
    const std::string t = engine ? "Es la parte que entrena y canta. Se baja una sola vez; después, «Entrenar la voz»." : missing.empty() ? "Se puede pausar y seguir otro día. Tu audio no sale de este ordenador." : missing + ".";
    const float w = ImGui::GetContentRegionAvail().x, tw = ImGui::CalcTextSize(t.c_str()).x;
    if (tw < w) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (w - tw) * 0.5f);
    ImGui::PushStyleColor(ImGuiCol_Text, vec(engine || missing.empty() ? kText2 : kYellow));
    ImGui::TextWrapped("%s", t.c_str());
    ImGui::PopStyleColor();
}

// Los siete pasos en una línea: hechos, el de ahora y los que faltan.
static void phases(App& app, int now) {
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x, h = 40 * s, r = 6 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float cell = w / 7, y = a.y + 9 * s;
    const bool names = cell > 58 * s;
    for (int i = 0; i < 7; ++i) {
        const float x = a.x + cell * (i + 0.5f);
        const bool done = i + 1 < now, here = i + 1 == now;
        if (i < 6) dl->AddLine(ImVec2(x + r + 4 * s, y), ImVec2(x + cell - r - 4 * s, y), col(done ? kGreen : kText, done ? 0.6f : 0.14f), 2 * s);
        if (here) {
            fx::additive(dl);
            fx::glowDot(dl, ImVec2(x, y), r * 2.6f, col(kViolet, 0.6f));
            fx::normal(dl);
        }
        dl->AddCircleFilled(ImVec2(x, y), r, done ? col(kGreen) : here ? col(kVioletHi) : col(kText, 0.18f));
        if (done) drawIcon(dl, Icon::Check, ImVec2(x, y), 8 * s, col(kBg));
        if (names || here) {
            const char* t = voice::kAutoPhases[i].label;
            const ImVec2 ts = ImGui::CalcTextSize(t);
            dl->AddText(ImVec2(std::clamp(x - ts.x * 0.5f, a.x, a.x + w - ts.x), a.y + 20 * s), col(here ? kText : done ? kText2 : kTextOff), t);
        }
    }
    ImGui::Dummy(ImVec2(w, h));
}

// Oír la voz que se está entrenando y las mismas frases en la de verdad.
static void listen(App& app, const std::string& made, const std::string& real, const char* label) {
    const float s = app.uiScale();
    std::error_code ec;
    if (made.empty() || !fs::exists(pathFromUtf8(made), ec)) return;
    auto button = [&](const std::string& path, const char* text) {
        const bool on = app.previewPath_ == path && app.engine_.previewActive();
        if (ImGui::Button(on ? (std::string("Parar###") + text).c_str() : text, ImVec2(150 * s, 32 * s))) on ? app.stopPreview() : app.previewFile(path);
    };
    button(made, label);
    if (real.empty() || !fs::exists(pathFromUtf8(real), ec)) return;
    ImGui::SameLine();
    button(real, "Oír la de verdad");
}

// Cuánto se va acercando a la voz real, vuelta a vuelta.
static void curve(App& app, const json& history) {
    const auto c = voice::learningCurve(history);
    if (c.size() < 2) return;
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x, h = 64 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, col(kText, 0.035f), 8 * s);
    float top = 0.05f, low = 0;
    for (float v : c) top = std::max(top, v), low = std::min(low, v);
    const float pad = 8 * s;
    auto at = [&](size_t i) {
        return ImVec2(a.x + pad + (w - 2 * pad) * float(i) / float(c.size() - 1), b.y - pad - (h - 2 * pad) * (c[i] - low) / (top - low));
    };
    std::vector<ImVec2> pts;
    for (size_t i = 0; i < c.size(); ++i) pts.push_back(at(i));
    for (size_t i = 1; i < pts.size(); ++i)
        dl->AddRectFilledMultiColor(ImVec2(pts[i - 1].x, std::min(pts[i - 1].y, pts[i].y)), ImVec2(pts[i].x, b.y - pad), col(kViolet, 0.20f), col(kCyan, 0.20f), col(kCyan, 0.0f), col(kViolet, 0.0f));
    dl->AddPolyline(pts.data(), int(pts.size()), col(kVioletHi), 0, 2.2f * s);
    dl->AddCircleFilled(pts.back(), 3.5f * s, col(kCyan));
    ImGui::Dummy(ImVec2(w, h));
    ImGui::TextDisabled("%s", fitText(voice::qualityText(voice::trainQuality(history)).c_str(), w).c_str());
}

static void running(App& app) {
    auto& va = app.va_;
    const auto& st = va.status;
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x, r = 41 * s;
    const bool links = va.run == Run::Links, plan = va.run == Run::Plan;
    const auto& L = va.links.list;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    // Con el plan solo se hacen los dos primeros pasos: su avance es el de esos dos.
    const double v = links ? L.value : plan ? std::clamp((st.phase - 1 + st.phaseValue) / 2.0, 0.0, 1.0) : st.value;
    const bool known = links ? L.value > 0 : plan ? v > 0 : st.eta >= 0 || v >= 0.01;
    progressRing(dl, ImVec2(a.x + r + 4 * s, a.y + r + 4 * s), r - 4 * s, 7 * s, known ? v : -1);
    ImGui::SetCursorScreenPos(ImVec2(a.x + 2 * r + 20 * s, a.y + 8 * s));
    ImGui::BeginGroup();
    ImGui::PushFont(fonts().title);
    const float tw = w - 2 * r - 24 * s;
    std::string head = links ? "Bajando los vídeos" : plan ? "Midiendo cuánto tarda" : "Entrenando «" + printable(va.draft.name) + "»";
    if (va.pauseAt >= 0) head = "Guardando para poder seguir";
    ImGui::TextUnformatted(fitText(head.c_str(), tw).c_str());
    ImGui::PopFont();
    const std::string line = links ? (L.stage.empty() ? "Empezando." : L.stage + ".") : va.pauseAt >= 0 ? "Acaba lo que tiene entre manos y para." : st.message;
    ImGui::TextUnformatted(fitText(line.c_str(), tw).c_str());
    std::string eta = links ? (L.eta >= 0 ? "Faltan " + links::roughTime(L.eta) + "." : std::string()) : plan || va.pauseAt >= 0 ? std::string() : st.etaText;
    if (!links && !plan && va.pauseAt < 0) eta += (eta.empty() ? "" : " ") + finishText(st.eta);
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kVioletHi));
    ImGui::TextUnformatted(fitText(eta.c_str(), tw).c_str());
    ImGui::PopStyleColor();
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + 2 * r + 12 * s));
    ImGui::Dummy(ImVec2(0, 0));
    if (app.voiceOnlyCpu() && va.pauseAt < 0) cardNote(app, "Va con el procesador, y son horas. Con tu NVIDIA son minutos: se pausa, se instala su motor y sigue solo donde estaba.");
    if (!links) {
        phases(app, st.phase);
        if (st.goal > 0 && st.phase >= 2 && st.phase <= 5)
            progress("Voz limpia: " + minutesText(st.good) + " de " + minutesText(st.goal), std::min(1.0, st.good / st.goal));
        if (st.phase == 6) {
            curve(app, va.cur.meta.value("history", json()));
            listen(app, st.preview, st.previewReal, "Oír cómo va");
        }
    }
    ImGui::Spacing();
    if (va.pauseAt >= 0) {
        ImGui::BeginDisabled(ImGui::GetTime() - va.pauseAt < 3);
        if (ImGui::Button("Parar ya", ImVec2(130 * s, 34 * s))) app.voiceAutoPause();
        ImGui::EndDisabled();
        ImGui::SetItemTooltip("Sin esperar a que acabe el paso. Se repite solo lo que no estaba guardado: como mucho, un cuarto de hora de trabajo.");
    } else if (ImGui::Button(links ? "Cancelar" : "Pausar", ImVec2(130 * s, 34 * s))) {
        app.voiceAutoPause();
    }
    ImGui::SameLine();
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("%s", fitText("Puedes seguir usando SURGE mientras tanto.", ImGui::GetContentRegionAvail().x).c_str());
}

// De una pregunta a la lista de audios, sin contestar todavía.
static void back(App& app) {
    app.va_.ask = {};
    app.va_.paused = true;
    app.va_.cur.meta["status"] = "paused";
    app.dropToasts("voz");
    app.voiceAutoSave();
}

static void question(App& app) {
    auto& va = app.va_;
    auto& q = va.ask;
    const float s = app.uiScale();
    ImGui::PushFont(fonts().title);
    ImGui::TextUnformatted(q.what == "speaker" ? q.songs ? "Quita las voces que sean de otra persona" : "¿Cuál es la voz?" : q.what == "more_audio" ? "Hay poca voz limpia" : q.what == "links" ? "Faltan enlaces por bajar" : "Para quitar la música");
    ImGui::PopFont();
    ImGui::TextWrapped("%s", q.message.c_str());
    ImGui::Spacing();
    json answer;
    if (q.what == "speaker") {
        for (size_t i = 0; i < q.speakers.size(); ++i) {
            auto& p = q.speakers[i];
            ImGui::PushID(int(i));
            const float w = ImGui::GetContentRegionAvail().x, h = 52 * s;
            const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
            ImDrawList* dl = ImGui::GetWindowDrawList();
            dl->AddRectFilled(a, b, p.chosen ? col(kViolet, 0.20f) : col(kText, 0.045f), 10 * s);
            if (p.chosen) fx::rgbBorder(dl, a, b, 10 * s, 1.5f * s, 3 * s, 6 * s, 0.9f);
            ImGui::SetCursorScreenPos(ImVec2(a.x + 12 * s, a.y + (h - ImGui::GetFrameHeight()) * 0.5f));
            const std::string tone = p.tone <= 0 ? "" : p.tone < 135 ? " · voz grave" : p.tone < 190 ? " · voz media" : " · voz aguda";
            const std::string where = !q.songs || p.audios < 1 ? "" : p.audios == 1 ? " · en 1 canción" : " · en " + std::to_string(p.audios) + " canciones";
            ui::checkbox(("Voz " + std::to_string(i + 1) + " · " + minutesText(p.seconds) + tone + where).c_str(), &p.chosen);
            float x = b.x - 12 * s;
            for (size_t k = p.samples.size(); k-- > 0;) {
                const auto& m = p.samples[k];
                ImGui::PushID(int(k));
                x -= 32 * s;
                ImGui::SetCursorScreenPos(ImVec2(x, a.y + (h - 30 * s) * 0.5f));
                const bool on = app.previewPath_ == m.path && app.engine_.previewActive();
                if (iconButton("oir", on ? Icon::Stop : Icon::Play, 30 * s, on, false, ("«" + m.title + "», minuto " + m.at).c_str())) on ? app.stopPreview() : app.previewFile(m.path);
                x -= 6 * s;
                ImGui::PopID();
            }
            ImGui::SetCursorScreenPos(a);
            ImGui::Dummy(ImVec2(w, h));
            ImGui::PopID();
        }
        const json picked = voice::speakerAnswer(q);
        ImGui::Spacing();
        ImGui::BeginDisabled(picked.is_null());
        if (primaryButton(q.songs ? "Seguir con las marcadas" : "Es esta: seguir", ImVec2(-FLT_MIN, 40 * s))) answer = picked;
        ImGui::EndDisabled();
        if (ImGui::Button("Cambiar los audios", ImVec2(170 * s, 34 * s))) back(app);
    } else if (q.what == "links") {
        if (primaryButton("Poner las herramientas", ImVec2(200 * s, 38 * s))) q = {}, va.pasting = true;
        if (q.canContinue) {
            ImGui::SameLine();
            if (ImGui::Button("Seguir sin esos enlaces", ImVec2(200 * s, 38 * s))) answer = {{"links", "skip"}};
            ImGui::SetItemTooltip("Se quedan en la lista. Entran cuando mejores la voz.");
        }
    } else if (q.what == "more_audio") {
        if (primaryButton("Añadir más audio", ImVec2(180 * s, 38 * s))) back(app);
        if (q.canContinue) {
            ImGui::SameLine();
            if (ImGui::Button("Seguir con lo que hay", ImVec2(180 * s, 38 * s))) answer = {{"more_audio", "continue"}};
        }
        // Lo que falta puede ser por algo que se contestó antes: se puede cambiar.
        if (q.apart > 30) {
            if (ImGui::Button("Volver a elegir la voz", ImVec2(180 * s, 34 * s))) answer = {{"speaker", "again"}};
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", fitText((minutesText(q.apart) + " se han dejado fuera por ser de otra voz.").c_str(), ImGui::GetContentRegionAvail().x).c_str());
        }
        if (q.noStems) {
            if (ImGui::Button(app.voiceBestSeparator() ? "Quitar la música (bajar 1,8 GB)" : "Quitar la música (bajar 80 MB)", ImVec2(240 * s, 34 * s))) answer = {{"stems_model", "accept"}};
            ImGui::SameLine();
            ImGui::AlignTextToFramePadding();
            ImGui::TextDisabled("%s", fitText("Lo que tenía música se ha dejado fuera.", ImGui::GetContentRegionAvail().x).c_str());
        }
    } else {
        const bool have = voice::stemsModelPresent(app.vl_.paths), card = app.vl_.install.device == "cuda";
        const float w = ImGui::GetContentRegionAvail().x;
        auto solo = va.draft;
        solo.alone = true;
        const char* const alone = "Mis audios ya son la voz sola";
        if (!solo.needsSeparator() && optionTile("##solas", Icon::Mic, alone, "Sin instrumental: no hay que bajar nada y se usan tal cual.", false, ImVec2(w, 58 * s))) {
            const bool plan = va.next == Run::Plan;
            va.draft.alone = true;
            q = {};
            forgetTimes(va);
            return app.voiceAutoStart(plan);
        }
        struct Way { const char *title, *text; };
        const Way ways[] = {{"La mejor limpieza (1,8 GB)", card ? "La voz sale mucho más limpia. Con tu NVIDIA debería ir rápido." : "La voz sale mucho más limpia. Con el procesador puede tardar más de 10 minutos por canción."},
                            {have ? "Seguir con la de ahora" : "La ligera (80 MB)", "Más rápida, pero deja restos de música, reverb y dobles, y la voz entrenada los aprende."}};
        for (int i = 0; i < 2; ++i) {
            if (optionTile(i ? "##ligera" : "##mejor", i ? Icon::Forward : Icon::Spark, ways[i].title, ways[i].text, i == 0, ImVec2(w, 58 * s))) {
                // «Empezar otra vez» era para tener la limpieza nueva: con la de ahora no se gana nada, y se tiraría lo entrenado.
                if (i == 1 && cleanerNow(app)) va.restart = false;
                app.voiceSetSeparator(i == 0);
                answer = {{"stems_model", "accept"}};
            }
        }
        ImGui::Spacing();
        if (!have) {   // con el ligero ya puesto, «Seguir con la de ahora» es mejor en todo
            if (ImGui::Button("Seguir sin quitar la música", ImVec2(210 * s, 34 * s))) answer = {{"stems_model", "skip"}};
            ImGui::SetItemTooltip("Los trozos con música se dejarán fuera.");
            ImGui::SameLine();
        }
        if (ImGui::Button("Volver", ImVec2(90 * s, 34 * s))) q = {};
        ImGui::Spacing();
        note(kTextOff, "De las páginas de sus autores. La mejor: Mel-Band RoFormer de Kimberley Jensen (licencia MIT) y su versión para quitar reverb, de anvuew (GPL-3.0). La ligera: HTDemucs, de Meta; su autor avisa de que la licencia del modelo no está clara del todo.");
    }
    if (!answer.is_null()) app.stopPreview(), app.voiceAutoAnswer(answer);
}

static void finished(App& app) {
    auto& va = app.va_;
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    emblem(ImGui::GetWindowDrawList(), ImVec2(a.x + 34 * s, a.y + 34 * s), 28 * s, va.draft.name, 0.6f);
    ImGui::SetCursorScreenPos(ImVec2(a.x + 80 * s, a.y + 8 * s));
    ImGui::BeginGroup();
    ImGui::PushFont(fonts().title);
    ImGui::TextUnformatted(fitText(("Tu voz «" + printable(va.draft.name) + "» está lista").c_str(), w - 84 * s).c_str());
    ImGui::PopFont();
    std::string t = "Entrenada con " + minutesText(va.done.voiceSeconds) + " de voz limpia";
    if (va.done.bestEpoch > 0) t += ". Se guarda la vuelta " + std::to_string(va.done.bestEpoch) + ", la mejor";
    ImGui::TextUnformatted(fitText((t + ".").c_str(), w - 84 * s).c_str());
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + 76 * s));
    ImGui::Dummy(ImVec2(0, 0));
    // Lo primero que se quiere hacer con ella. Antes solo se ofrecía lo segundo, y nadie sabía que una voz entrenada canta canciones enteras.
    const float half = (w - 10 * s) * 0.5f;
    if (primaryButton("Que cante una canción", ImVec2(half, 44 * s))) app.singWith(std::string(va.done.output));
    ImGui::SetItemTooltip("Pones la letra y el estilo: SURGE hace la música y la melodía, y la canta esta voz.");
    ImGui::SameLine(0, 10 * s);
    if (ImGui::Button("Cambiar la voz de una toma", ImVec2(half, 44 * s))) {
        app.voiceSelect(va.done.output);
        app.vl_.wantTab = "convertir";
    }
    ImGui::SetItemTooltip("Cantas tú, y suena con esta voz.");
    ImGui::Spacing();
    listen(app, va.done.preview, va.done.previewReal, "Oír la voz");
    curve(app, va.cur.meta.value("history", json()));
    if (!va.done.words.empty()) {
        ImGui::Spacing();
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted("Así canta");
        ImGui::PopFont();
        for (const auto& t : va.done.words) note(kText2, t);
        note(kTextOff, flowKnown(app, va.done.output) ? "Cuando le hagas una canción, la cantará a su manera y con su ritmo." : "Cuando le hagas una canción, la cantará a su manera.");
        ImGui::Spacing();
    }
    for (const auto& tip : va.done.tips) note(kText2, tip);
    if (cleanerNow(app)) note(kVioletHi, "Se hizo con la limpieza de antes. La nueva saca la voz mucho mejor de las canciones: pulsa «Añadir audio y mejorarla» y entrénala, aunque no añadas nada.");
    ImGui::Spacing();
    if (sideButton("Abrir la carpeta")) platform::revealInFileManager(pathToUtf8(pathFromUtf8(va.done.output).parent_path()));
    ImGui::SameLine();
    if (sideButton("Añadir audio y mejorarla")) {
        va.finished = false;
        va.paused = false;
    }
    ImGui::SetItemTooltip("Vuelve a entrenar con lo que ya hay y lo que añadas. La voz de ahora se guarda hasta que termine la nueva.");
    ImGui::SameLine();
    if (const bool rhythm = va.done.learned; !rhythm || app.voiceCanLearnManner(va.done.output)) {   // entrenada antes de que se mirara, eso o su ritmo
        const bool looking = app.vl_.manner.model == va.done.output;
        ImGui::BeginDisabled(!app.vl_.manner.model.empty());
        const std::string label = (looking ? "Mirando cómo canta... " + std::to_string(int(100 * app.vl_.manner.value->load())) + " %" : std::string(rhythm ? "Que copie también su ritmo" : "Que cante a su manera")) + "###manera";
        if (sideButton(label.c_str())) app.voiceLearnManner(va.done.output);
        ImGui::EndDisabled();
        ImGui::SetItemTooltip(rhythm ? "Mira en sus frases cómo reparte las palabras por el compás: dónde entra, dónde se apoya, cuándo respira.\nLas canciones que le hagas irán con su ritmo. Son unos minutos: no la entrena otra vez."
                                     : "Mira en sus frases cómo canta: el vibrato, cómo pasa de una nota a otra, por dónde se mueve su voz y con qué ritmo.\nSe guarda con ella para cuando le hagas canciones. Son unos minutos: no la entrena otra vez.");
        ImGui::SameLine();
    }
    if (sideButton("Entrenar otra voz")) app.voiceAutoNew();
    if (va.done.again) {
        ImGui::SameLine();
        if (sideButton("Volver a elegir la voz")) {
            va.finished = false;
            va.answer = {{"speaker", "again"}};
            app.voiceAutoStart(false);
        }
        ImGui::SetItemTooltip("Algún audio se quedó fuera porque parecía de otra persona. Si era la suya, márcala y se entrena otra vez.");
    }
}

// Con sitio, dos columnas: así el botón de entrenar se ve siempre, sin desplazarse.
template <class Left, class Right>
static void columns(bool wide, float height, const char* id, Left&& left, Right&& right) {
    const float gap = 22 * ImGui::GetFontSize() / 15.0f, w = ImGui::GetContentRegionAvail().x;
    if (!wide) {
        left();
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        right();
        return;
    }
    ImGui::PushID(id);
    ImGui::BeginChild("izquierda", ImVec2((w - gap) * 0.5f, height));
    left();
    ImGui::EndChild();
    ImGui::SameLine(0, gap);
    ImGui::BeginChild("derecha", ImVec2(0, height));
    right();
    ImGui::EndChild();
    ImGui::PopID();
}

void autoTab(App& app) {
    auto& va = app.va_;
    const float s = app.uiScale();
    picker(app);
    ImGui::Separator();
    ImGui::Spacing();
    if (ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem)) va.hoverAt = ImGui::GetTime();
    linksui::updateWindow(app);
    if (va.finished && va.run == Run::None) return finished(app);
    if (va.ask && va.run == Run::None) return question(app);
    const ImVec2 room = ImGui::GetContentRegionAvail();
    const float quality = 166 * s;  // alto de la fila de abajo
    const bool wide = room.x > 780 * s && room.y > quality + 170 * s;
    if (va.run != Run::None) return columns(wide, 0, "marcha", [&] { running(app); }, [&] { audioStep(app); });
    if (!va.error.empty()) {
        status(false, kYellow, va.error);
        ImGui::Spacing();
    } else if (va.paused) {
        status(true, kYellow, "En pausa. Todo lo hecho está guardado: sigue cuando quieras.");
        ImGui::Spacing();
    }
    columns(wide, ImGui::GetContentRegionAvail().y - quality, "datos", [&] { ownerStep(app); }, [&] { audioStep(app); });
    if (!wide) ImGui::Spacing();
    ImGui::Separator();
    ImGui::Spacing();
    columns(wide, 0, "empezar", [&] { qualityStep(app); }, [&] { startRow(app); });
}

}  // namespace voiceui
}  // namespace surge
