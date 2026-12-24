// «Que suene más natural (IA)»: la IA de música repasa lo que ha cantado la voz entrenada, para quitarle lo que suena a robot. Lo que se le pide, quién decide qué versos
// valen y cómo entra en la canción está en services/song/song_polish.h; aquí, el botón, la espera y el turno de la tarjeta.
//
// Va por detrás, como las instrumentales de la IA (ui/beat/beat_ai_panel.cpp), y con sus mismas reglas: la tarjeta es de una en una, si la voz la necesita se aparta y
// sigue después, lo pedido es para una canción, y no toca nada hasta que está terminado. Lo que se cambie mientras tanto manda: lo repasado solo entra en los versos que
// sigan siendo los que oyó.
#include <algorithm>
#include <cmath>

#include "dsp/analysis/loudness.h"
#include "engine/audio/media_decoder.h"
#include "imgui.h"
#include "services/export/wav_writer.h"
#include "services/media/links.h"
#include "services/projects/project_io.h"
#include "services/settings/settings.h"
#include "services/util/paths.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace ui;
using namespace theme;
using song::PolishState;
using Stage = SongUi::Stage;

namespace {

constexpr const char* kNet = "normal";   // la red que canta: es con la que está medido, y la grande no dice qué versos ha cantado
constexpr int kNetRate = 48000;

bool onCard(const App& app) { return app.bt_->ai.state.device == "cuda" && app.settings_.musicDevice != "cpu"; }
bool hasNet(App& app) { return beatui::ai::ready(app) && app.bt_->ai.state.has(kNet); }

// Qué falta para poder hacerlo, y lo que ocupa. Solo la red que canta: la que compone instrumentales aquí no hace falta.
std::string lacks(const App& app) {
    const auto& m = app.bt_->ai;
    if (m.state.outdated) return "hay que actualizar la IA de música (la red ya bajada se aprovecha).";
    if (m.state.installed) return "falta bajar la red normal de la IA de música: una vez, unos " + std::to_string(int(std::ceil(musicai::gigabytes(kNet) - 0.05))) + " GB.";
    return "falta instalar la IA de música: una vez, unos " + std::to_string(int(std::ceil(musicai::gigabytes(kNet) + musicai::kPackagesGb[m.cuda == 1 ? 1 : 0] - 0.05))) + " GB.";
}
void openInstaller(App& app) {
    app.bt_->ai.lean = !app.bt_->ai.state.has(musicai::kPlanner);
    app.openWindow(&app.showMusicAi_);
}

// Segundos que tardará en este ordenador, con lo que tardó la última vez. Sin haberlo hecho nunca: con el procesador, medido con dos hilos; en una tarjeta, lo que tarda
// en cargar y poco más (sin probar).
double estimate(const App& app, double seconds) {
    const double own = app.settings_.polishPerSecond;
    return onCard(app) ? 30 + (own > 0 ? own : 0.5) * seconds : 20 + (own > 0 ? own : 5.0) * seconds;
}
std::string about(double seconds) {
    const int m = int(std::ceil(seconds / 60));
    return seconds < 75 ? "un minuto" : m < 60 ? "unos " + std::to_string(m) + " minutos" : m < 90 ? "más o menos una hora" : "unas " + std::to_string(int(std::lround(m / 60.0))) + " horas";
}
std::string versos(int n) { return std::to_string(n) + (n == 1 ? " verso" : " versos"); }
// "En los otros 3" / "En uno": los que se quedan como estaban, sin alarmar.
std::string asWere(const std::string& where, int n) { return " " + where + (n == 1 ? " no mejoraba, y se queda como estaba." : " no mejoraba, y se quedan como estaban."); }
song::PolishScope scopeOf(const SongUi::Polish& x) { return x.again ? song::PolishScope::All : x.alone ? song::PolishScope::New : song::PolishScope::Missing; }

// A qué espera para ponerse. Vacío: a nada.
std::string waitsFor(const App& app) {
    const auto& sg = *app.sg_;
    const auto& m = app.bt_->ai;
    if (sg.stage == Stage::Music) return "esté la música";
    if (songui::busy(sg) || !sg.queue.empty()) return "acabe de cantar";
    if (m.installing) return "acabe de instalarse";
    if (m.busy >= 0) return "acabe la instrumental que está tocando";   // es la misma IA: una cosa detrás de otra
    return beatui::ai::waitsFor(app, true);
}

// Todo lo que necesita el hilo de trabajo, sin tocar nada de la aplicación.
struct Run {
    song::Song song;
    song::PolishPlan plan;
    std::map<std::string, AudioBufferPtr> voices, had;   // lo cantado y, de lo que ya se había repasado algo, cómo quedó
    std::map<std::string, fs::path> files;
    std::string projectId, device;
    voice::Paths paths;
    fs::path spare;                                      // dónde dejarlo si la carpeta de lo cantado ya no está
    bool card = false;
    song::PolishResult result;
    std::vector<song::PolishedVoice> made;
    std::string error;
    double perSecond = 0;
};

// Lo que cuenta el motor, dicho para una voz, y por dónde va de verdad: con el procesador, escuchar y pasar a sonido son tres cuartas partes.
std::string told(const std::string& stage) {
    return stage.rfind("Leyendo", 0) == 0 ? "Leyendo la letra" : stage.rfind("Escuchando", 0) == 0 ? "Escuchando la voz" : stage.rfind("Tocando", 0) == 0 ? "Cantándola encima" : stage;
}
double evenly(double v, bool card) {
    if (card) return v;
    constexpr double from[] = {0, 0.05, 0.2, 0.7, 1}, to[] = {0, 0.05, 0.42, 0.66, 1};
    for (int k = 1; k < 5; ++k)
        if (v <= from[k]) return to[k - 1] + (v - from[k - 1]) / (from[k] - from[k - 1]) * (to[k] - to[k - 1]);
    return 1;
}

void work(Run& t, std::atomic<bool>& cancel, const std::function<void(const std::string&, double)>& say) {
    const auto fail = [&](const std::string& why) { t.error = cancel.load() ? "Cancelado" : why; };
    std::error_code ec;
    const fs::path in = t.paths.tmp / ("voz_" + newId());
    fs::create_directories(in, ec);
    struct Clean {
        fs::path dir;
        ~Clean() {
            std::error_code e;
            fs::remove_all(dir, e);
        }
    } const clean{in};
    say("Preparando la voz", 0.005);
    const auto base = song::polishBase(t.plan, t.voices);
    if (!base) return fail("No se ha podido abrir lo cantado.");
    const double hz = song::voiceHeight(*base);
    if (cancel.load()) return fail("");
    // Se le da a -18 LUFS, que es a lo que está medido; lo que devuelve vuelve al nivel de la canción.
    auto level = std::make_shared<AudioBuffer>(*base);
    const double lufs = integratedLoudness(*level), peak = level->peakAbs();
    const float gain = lufs > -70 ? float(std::min(std::pow(10.0, (-18 - lufs) / 20), 0.9 / std::max(1e-6, peak))) : 1.0f;
    for (auto& ch : level->channels)
        for (float& v : ch) v *= gain;
    const int rate = base->sampleRate;
    const AudioBufferPtr net = atRate(level, kNetRate);
    WavWriteOptions wo;
    wo.format = WavFormat::Float32;
    std::string why;
    const fs::path file = in / "voz.wav";
    if (!net || !writeWav(file, *net, wo, why)) return fail("No se ha podido preparar la voz: " + why);
    musicai::Order o = song::polishOrder(t.song, t.plan, hz, pathToUtf8(file));
    o.model = kNet;
    o.device = t.device;
    for (int k = 0; k < (t.card ? 2 : 1); ++k) o.seeds.push_back((uint32_t(std::hash<std::string>{}(newId())) & 0x7FFFFFFFu) | 1u);   // en una tarjeta, dos: donde falla una vale la otra
    const auto r = voice::runWorker(t.paths, voiceui::processRunner(), "make", musicai::makeRequest(t.paths, o, in, "repasada"), [&](const voice::WorkerEvent& ev) {
        if (ev.event == "progress") say(told(ev.stage), 0.01 + 0.93 * evenly(std::clamp(ev.value, 0.0, 1.0), t.card));
    }, &cancel);
    std::vector<musicai::Made> made;
    if (!r.ok) return fail(r.error);
    if (!musicai::parseMade(r.result, made)) return fail("La IA no ha devuelto nada.");
    if (r.result.contains("took") && r.result["took"].is_number()) t.perSecond = std::max(0.02, (r.result["took"].get<double>() - (t.card ? 15 : 12)) / std::max(1.0, t.plan.seconds));
    std::vector<AudioBufferPtr> takes;
    std::vector<std::vector<double>> seen;
    for (const musicai::Made& m : made) {
        const auto x = decodeMedia(pathFromUtf8(m.path), rate, why);
        if (!x || cancel.load()) return fail("No se puede leer lo que ha devuelto la IA: " + why);
        takes.push_back(x);
        seen.push_back(song::polishSeen(t.plan, m.verses));
    }
    t.result = song::polishJudge(t.plan, *base, takes, seen, [&](double v) { return say("Comparando verso a verso", 0.94 + 0.05 * v), !cancel.load(); });
    if (!t.result.audio) return fail("No se ha podido comparar con lo cantado.");
    if (t.result.good() == 0) return;
    for (const auto& [media, sung] : t.voices) {
        bool any = false;
        for (size_t i = 0; i < t.plan.lines.size(); ++i) any = any || (t.plan.lines[i].media == media && t.result.verdicts[i].good());
        if (!any) continue;
        const auto had = t.had.find(media);
        const auto voice = song::polishedVoice(t.plan, t.result, media, *sung, had == t.had.end() ? nullptr : had->second.get());
        const fs::path was = t.files[media], dir = fs::exists(was.parent_path(), ec) ? was.parent_path() : t.spare;
        fs::create_directories(dir, ec);
        const fs::path out = uniquePath(dir / pathFromUtf8(sanitizeFileName(pathToUtf8(was.stem())) + " repasada.wav"));
        if (!writeWav(out, *voice, wo, why)) return fail("No se ha podido guardar la voz repasada: " + why);   // como lo cantado: en decimales no se recorta nada
        auto m = std::make_shared<MediaItem>();
        m->id = newId();
        m->path = pathToUtf8(out);
        m->name = pathToUtf8(out.filename());
        m->buffer = decodeMedia(out, rate, why, nullptr, &m->info);
        if (!m->buffer) return fail("No se puede leer la voz repasada: " + why);
        m->peaks = std::make_shared<PeakCache>(m->buffer);
        t.made.push_back({media, std::move(m)});
    }
    say("Lista", 1);
}

// Lo que haya que contar, donde se ha pedido.
void say(App& app, const std::string& text, unsigned color, bool tell, double seconds = 9) { tell ? app.producerSay(text, color) : app.toast(text, color, seconds); }

// Ya está: entra en la canción, en los versos que siguen siendo los que oyó.
void land(App& app, const std::shared_ptr<Run>& t, bool tell) {
    const int all = int(t->plan.lines.size()), good = t->result.good(), rest = all - good;
    if (good == 0) return say(app, all == 1 ? "La IA no ha mejorado ese verso: se queda como estaba. Puedes pedirle otra pasada." : "Esta vez la IA no ha mejorado ningún verso: la voz se queda como estaba. Puedes pedirle otra pasada.", kYellow, tell);
    Project copy = app.project_;
    if (song::putPolish(copy, t->plan, t->result, t->made) == 0) return say(app, "La voz ha cambiado mientras la IA la repasaba: no he puesto nada. Vuelve a pedírselo.", kYellow, tell);
    for (const song::PolishedVoice& v : t->made) app.pool_.add(v.audio);
    app.beginEdit("Que suene más natural");
    app.project_ = std::move(copy);
    app.endEdit();
    platform::persistStorage();
    app.backupSoon();
    songui::look(app, true);
    std::string text = all == 1 ? "Ese verso ya va repasado por la IA." : "La voz ya va repasada por la IA: misma melodía, misma letra y misma voz.";
    if (rest > 0) text = "La IA ha repasado " + std::to_string(good) + " de " + versos(all) + "." + asWere(rest == 1 ? "En el otro" : "En los otros " + std::to_string(rest), rest);
    app.offer(text, {{"Oírla", [&app, id = t->plan.lines[0].id] { songui::hear(app, id); }}, {"Volver a la de antes", [&app] { songui::polishSound(app, false); }}}, kGreen, 14);
    if (tell) app.producerSay(text + " En la ventana de la canción puedes comparar las dos.", kGreen);
}

void start(App& app) {
    auto& sg = *app.sg_;
    auto& x = sg.polish;
    x.asked = false;
    songui::look(app, true);
    if (!sg.now.has) return;
    const auto t = std::make_shared<Run>();
    t->song = sg.now.song;
    t->plan = song::polishPlan(app.project_, t->song, scopeOf(x));
    if (t->plan.empty()) return;
    for (const song::PolishLine& l : t->plan.lines) {
        if (t->voices.count(l.media)) continue;
        const auto m = app.pool_.get(l.media);
        if (!m || !m->buffer) {
            x.error = m && !m->missing ? "El audio de la voz aún se está abriendo. Vuelve a pedirlo en unos segundos." : "El audio de lo cantado no está en su sitio. Vuelve a cantarla.";
            return say(app, x.error, kYellow, std::exchange(x.tell, false));
        }
        t->voices[l.media] = m->buffer;
        t->files[l.media] = pathFromUtf8(m->path);
        for (const SungPolish& v : app.project_.song.polish)
            if (const auto had = v.from == l.media ? app.pool_.get(v.to) : nullptr; had && had->buffer) t->had[l.media] = had->buffer;
    }
    t->projectId = app.project_.id;
    t->device = app.settings_.musicDevice;
    t->card = onCard(app);
    t->paths = app.bt_->ai.paths;
    t->spare = (!app.projectDir().empty() ? pathFromUtf8(app.projectDir()) / "Audio" : app.settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(app.settings_.projectsDir)) / "Voces cantadas";
    x.making = true;
    x.error.clear();
    x.since = ImGui::GetTime();
    x.cancel = std::make_shared<std::atomic<bool>>(false);
    x.progress = std::make_shared<std::atomic<double>>(0.0);
    x.prog = std::make_shared<App::VoiceProgress>();
    const auto cancel = x.cancel;
    const auto progress = x.progress;
    const auto prog = x.prog;
    const auto done = [&app, t](const std::string& why) {
        auto& x = app.sg_->polish;
        x.making = false;
        x.prog.reset();
        const bool quiet = std::exchange(x.quiet, false), back = std::exchange(x.back, false);
        if (why == "Cancelado" && back && x.project == app.project_.id) {   // se ha apartado para que cante la voz: le toca otra vez
            x.asked = true;
            return;
        }
        if (why == "Cancelado" && quiet) return;
        const bool tell = std::exchange(x.tell, false);
        if (!why.empty()) {
            const bool cancelled = why == "Cancelado";
            if (!cancelled) x.error = why;
            say(app, cancelled ? "La IA ha dejado de repasar la voz: se queda como estaba." : "La IA no ha podido repasar la voz: " + why, cancelled ? kText2 : kRed, tell, cancelled ? 6 : 12);
            if (tell) app.producerMissed();
            return;
        }
        if (t->perSecond > 0) {
            app.settings_.polishPerSecond = t->perSecond;
            std::string err;
            saveSettings(app.settings_, err);
        }
        if (app.project_.id != t->projectId) return;
        x.land = [&app, t, tell] { land(app, t, tell); };   // en cuanto se pueda: si se está grabando, al acabar
    };
    app.jobs_.submit("La IA está repasando la voz", [=](Job& job) -> std::function<void()> {
        {
            const ProgressMirror mirror([&] {   // al cerrar SURGE no se espera a que la red diga algo
                if (job.cancel.load()) cancel->store(true);
            });
            work(*t, *cancel, [&](const std::string& what, double v) {
                progress->store(v);
                job.progress.store(v);
                const std::lock_guard<std::mutex> lk(prog->m);
                prog->text = what;
            });
        }
        return [=] { done(t->error); };
    }, done);
}

}  // namespace

namespace songui {

bool polishing(const App& app) {
    const auto& x = app.sg_->polish;
    return x.making || x.asked || (x.after && app.settings_.polishVoice);
}

void polish(App& app, bool again, bool tell, bool alone) {
    auto& sg = *app.sg_;
    auto& x = sg.polish;
    if (platform::kIsWeb) return say(app, "La IA que repasa la voz va en el programa de Windows, no en el navegador.", kYellow, tell);
    look(app, true);
    if (x.making || x.asked || x.land) return alone ? void() : say(app, x.land ? "Ya está repasada: entra en cuanto acabes de grabar." : "Ya la está repasando.", kText2, tell, 5);
    if (!sg.now.has || x.all == 0) return alone ? void() : say(app, "Primero la tiene que cantar una voz entrenada: después, la IA la repasa.", kYellow, tell);
    if (!again && x.left + (alone ? 0 : x.missed) == 0) {
        if (alone) return;
        const bool before = x.state == PolishState::Before;
        if (before) polishSound(app, true);
        return say(app, before ? "Ya estaba repasada: vuelve a sonar la repasada." : "Ya va repasada entera. Si algún verso no te gusta, pídele otra pasada.", before ? kGreen : kText2, tell, 7);
    }
    x.project = app.project_.id, x.again = again, x.tell = tell, x.alone = alone;
    x.error.clear();
    if (!hasNet(app)) {   // se guarda lo pedido, y se hace en cuanto esté instalada
        x.install = true;
        const bool installing = app.bt_->ai.installing;
        const std::string text = installing ? "Se está instalando la IA de música: en cuanto acabe, repasa la voz." : "Para repasar la voz " + lacks(app) + " Al terminar, la repasa sola.";
        if (tell) app.producerSay(text, kYellow);
        if (installing) return tell ? void() : app.toast(text, kText2, 8);
        if (alone) return app.offer(text, {{"Instalarla", [&app] { openInstaller(app); }}, {"Ahora no", [&app] { app.sg_->polish.install = false; }}}, kViolet, 30);
        return openInstaller(app);
    }
    x.asked = true;
    const std::string wait = waitsFor(app), time = about(estimate(app, x.seconds));
    if (!wait.empty()) return alone ? void() : say(app, "La IA se pone con la voz en cuanto " + wait + ".", kText2, tell, 8);
    if (tell) app.producerSay("La IA está repasando la voz. Tardará " + time + ". Sigue con lo tuyo: te aviso aquí.", kText2);
    else if (!alone && !onCard(app)) app.toast("La IA está repasando la voz: tardará " + time + ". Mientras, puedes seguir con lo tuyo.", kText2, 8);
}

void polishCancel(App& app) {
    auto& x = app.sg_->polish;
    x.asked = x.install = x.after = x.back = false;
    if (x.making) x.cancel->store(true);
}

void polishForget(App& app, bool all) {
    auto& x = app.sg_->polish;
    const bool install = x.install && !all;
    x.quiet = x.making;
    x.land = nullptr;
    x.error.clear();
    polishCancel(app);
    x.install = install;
}

void polishAside(App& app) {
    auto& x = app.sg_->polish;
    if (!x.making || !onCard(app) || x.cancel->load()) return;
    x.back = true;
    x.cancel->store(true);
}

void polishSound(App& app, bool polished) {
    Project copy = app.project_;
    if (!app.hasProject_ || song::soundPolish(copy, polished) == 0) return;   // no hay nada repasado, o ya suena esa
    for (const SungPolish& v : copy.song.polish)
        if (const auto m = app.pool_.get(polished ? v.to : v.from); !m || m->missing) return app.toast(polished ? "El audio de la voz repasada no está en su sitio. Pide otra pasada." : "El audio de la voz sin repasar no está en su sitio.", kYellow, 8);
    app.beginEdit(polished ? "Oír la voz repasada" : "Oír la voz sin repasar");
    app.project_ = std::move(copy);
    app.endEdit();
    look(app, true);
}

void polishLook(App& app) {
    auto& x = app.sg_->polish;
    const auto& n = app.sg_->now;
    x.state = PolishState::None;
    x.lines.clear();
    x.all = x.left = x.missed = 0, x.seconds = 0;
    if (!n.has || app.project_.song.tracks.empty()) return;
    const auto plan = [&](song::PolishScope v) { return song::polishPlan(app.project_, n.song, v); };
    const song::PolishPlan all = plan(song::PolishScope::All), missing = plan(song::PolishScope::Missing);
    x.all = int(all.lines.size()), x.left = int(plan(song::PolishScope::New).lines.size()), x.missed = int(missing.lines.size()) - x.left;
    x.seconds = missing.empty() ? all.seconds : missing.seconds;
    if (app.project_.song.polish.empty()) return;
    x.state = song::polishState(app.project_);
    x.lines = song::polishedLines(app.project_, n.song);
}

void polishTick(App& app) {
    auto& sg = *app.sg_;
    auto& x = sg.polish;
    if (x.project != app.project_.id && (x.asked || x.making || x.install || x.land || x.after)) polishForget(app);   // se ha abierto otra: lo pedido era para la de antes
    if (x.land && !app.rec_.active) std::exchange(x.land, nullptr)();
    if (busy(sg) || !sg.queue.empty()) return;
    if (x.after && !x.making && !x.asked && !x.land) {   // si está con otros versos, detrás
        x.after = false;
        if (app.settings_.polishVoice) polish(app, false, false, true);
    }
    if (x.install && hasNet(app) && !app.bt_->ai.installing) {
        x.install = false, x.asked = true;
        if (!app.showSong_) app.openSong();
    }
    if (x.asked && !x.making && waitsFor(app).empty()) start(app);
}

// ---- El dibujo ----

std::function<void()> polishCard(App& app) {
    auto& x = app.sg_->polish;
    if (platform::kIsWeb || phone::on() || (x.all == 0 && !x.making)) return {};
    const float s = app.uiScale(), wd = ImGui::GetContentRegionAvail().x, pad = 12 * s;
    std::function<void()> act;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    ImDrawList* const dl = ImGui::GetWindowDrawList();
    const auto body = [&](float h, bool lit) {
        const ImVec2 b(a.x + wd, a.y + h);
        fx::gradientV(dl, a, b, mix(kPanelHi, kViolet, lit ? 0.18f : 0.09f), mix(kPanel, kCyan, lit ? 0.06f : 0.02f), 12 * s);
        if (lit) fx::rgbBorder(dl, a, b, 12 * s, 1.3f * s, 3 * s, 6 * s, 0.75f);
        else dl->AddRect(a, b, col(kBorder), 12 * s);
        return b;
    };
    const auto text = [&](float left, float top, const std::string& t, float width) {   // en las líneas que hagan falta
        dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(a.x + left, a.y + top), col(x.error.empty() ? kText2 : kYellow), t.c_str(), nullptr, width);
    };
    const auto end = [&](float h) {
        ImGui::SetCursorScreenPos(ImVec2(a.x, a.y + h));
        ImGui::Dummy(ImVec2(wd, 3 * s));
    };
    const bool waiting = x.install && app.bt_->ai.installing;
    if (x.making || x.asked || x.land || waiting) {   // cómo va
        const float h = 58 * s, bw = 88 * s;
        const ImVec2 b = body(h, true);
        const double v = x.progress->load(), gone = ImGui::GetTime() - x.since;
        std::string what = "Preparando la voz", sub;
        if (x.making && x.prog) {
            const std::lock_guard<std::mutex> lk(x.prog->m);
            if (!x.prog->text.empty()) what = x.prog->text;
        }
        if (x.land) what = "La voz ya está repasada", sub = "Entra en la canción en cuanto acabes de grabar.";
        else if (waiting) what = "Se está instalando la IA de música", sub = "En cuanto acabe, repasa la voz sola.";
        else if (!x.making) what = "La IA va a repasar la voz", sub = "Se pone en cuanto " + waitsFor(app) + ".";
        else {
            const double left = v > 0.1 && gone > 8 ? gone * (1 - v) / v : std::max(20.0, estimate(app, x.seconds) - gone);
            sub = what + ". Quedan " + (left < 50 ? std::string("unos segundos") : links::roughTime(left)) + ": puedes seguir con lo tuyo.";
            what = "La IA está repasando la voz";
        }
        progressRing(dl, ImVec2(a.x + 31 * s, a.y + h * 0.5f), 17 * s, 3.4f * s, x.land ? 1.0 : x.making && v > 0.003 ? v : -1.0);
        const float tx = a.x + 62 * s, room = b.x - bw - 24 * s - tx;
        ImGui::PushFont(fonts().semibold);
        dl->AddText(ImVec2(tx, a.y + 11 * s), col(kText), fitText(what.c_str(), room).c_str());
        ImGui::PopFont();
        dl->AddText(ImVec2(tx, a.y + 31 * s), col(kText2), fitText(sub.c_str(), room).c_str());
        ImGui::SetCursorScreenPos(ImVec2(b.x - bw - 12 * s, a.y + (h - 30 * s) * 0.5f));
        const bool stopping = x.making && x.cancel->load();
        ImGui::BeginDisabled(stopping);
        if (ImGui::Button(stopping ? "Parando...##repaso" : "Cancelar##repaso", ImVec2(bw, 30 * s))) act = [&app] { app.sg_->polish.land = nullptr, polishCancel(app); };
        ImGui::EndDisabled();
        end(h);
        return act;
    }
    if (busy(*app.sg_)) return {};
    if (x.state != PolishState::None) {   // hay una repasada: cuál suena
        const int missing = x.left + x.missed;
        std::string t = missing == 0 ? "Repasada entera por la IA." : "Repasada por la IA: " + std::to_string(x.all - missing) + " de " + versos(x.all) + ".";
        if (x.missed > 0) t += asWere(x.missed == 1 ? "En uno" : "En " + std::to_string(x.missed), x.missed);
        if (x.left > 0) t += x.left == 1 ? " Hay uno nuevo sin repasar." : " Hay " + std::to_string(x.left) + " sin repasar.";
        if (!x.error.empty()) t = "La IA no ha podido: " + x.error;
        int which = x.state == PolishState::Polished ? 1 : 0;
        const char* const both[] = {"Oír sin repasar", "Oír repasada"};
        const char* const more = missing > 0 ? "Repasar lo que falta" : "Otra pasada";
        const std::string tip = (x.left > 0 ? "Los versos que has cambiado después" + std::string(x.missed > 0 ? ", y otra vez en los que no mejoraba." : ".") : missing > 0 ? "Otra vez en los que no mejoraba. Los demás no se tocan." : "Cada vez sale un poco distinta. Donde no mejore, se queda la de ahora.") +
                                (onCard(app) ? "" : "\nAquí tardará " + about(estimate(app, x.seconds)) + ".");
        // El texto, al lado de los botones si cabe en dos líneas; si no, debajo: la lista de versos necesita el sitio.
        const float w = wd - 2 * pad, mw = ImGui::CalcTextSize(more).x + 24 * s, sw = std::min(330 * s, w - mw - 10 * s), side = w - sw - mw - 26 * s;
        const auto tall = [&](float width) { return ImGui::CalcTextSize(t.c_str(), nullptr, false, width).y; };
        const bool beside = side > 200 * s && tall(side) < 2.5f * ImGui::GetTextLineHeight();
        const float h = beside ? 50 * s : 55 * s + tall(w), top = beside ? 10 * s : 9 * s;
        body(h, false);
        ImGui::SetCursorScreenPos(ImVec2(a.x + pad, a.y + top));
        if (segmented("repaso", &which, both, 2, sw)) act = [&app, which] { polishSound(app, which == 1); };
        ImGui::SetItemTooltip("Las dos van en el mismo punto de la canción y al mismo volumen. Se puede deshacer.");
        ImGui::SetCursorScreenPos(ImVec2(a.x + pad + sw + 10 * s, a.y + top));
        if (ImGui::Button(more, ImVec2(mw, 30 * s))) act = [&app, again = missing == 0] { polish(app, again); };
        ImGui::SetItemTooltip("%s", tip.c_str());
        beside ? text(wd - pad - side, (h - tall(side)) * 0.5f, t, side) : text(pad, 46 * s, t, w);
        end(h);
        return act;
    }
    // Sin repasar todavía: el botón, a la vista, y qué hace.
    std::string t = "¿Te suena a robot? La IA la repasa: misma melodía, misma letra y misma voz.";
    if (!x.error.empty()) t = "No ha podido: " + x.error;
    else if (x.install) t += " En cuanto instales la IA de música, se pone.";
    else if (!hasNet(app)) t += " Para eso " + lacks(app);
    else if (!onCard(app)) t += " Sin tarjeta NVIDIA tarda: aquí, " + about(estimate(app, x.seconds)) + ", y puedes seguir con lo tuyo.";
    const float w = wd - 2 * pad, th = ImGui::CalcTextSize(t.c_str(), nullptr, false, w).y, h = 34 * s + th + 26 * s;
    body(h, true);
    const char* const label = "Que suene más natural (IA)";
    ImGui::PushFont(fonts().semibold);
    const float bw = std::min(w, ImGui::CalcTextSize(label).x + 66 * s);
    ImGui::PopFont();
    ImGui::SetCursorScreenPos(ImVec2(a.x + pad, a.y + 10 * s));
    if (primaryButton((std::string("     ") + label).c_str(), ImVec2(bw, 34 * s))) act = [&app] { polish(app); };
    drawIcon(dl, Icon::Spark, ImVec2(a.x + pad + 20 * s, a.y + 10 * s + 17 * s), 16 * s, col(textOnAccent()));
    text(pad, 51 * s, t, w);
    end(h);
    return act;
}

void polishRow(App& app) {
    if (platform::kIsWeb || phone::on()) return;
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x, h = 30 * s;
    const char* const label = "Repasarla con la IA";
    const float x = ImGui::CalcTextSize(label).x + 14 * s;
    const ImVec2 a = ImGui::GetCursorScreenPos();
    const char* const tip = "En cuanto acaba de cantar, la IA de música la repasa para que no suene a robot: misma melodía, misma letra y misma voz. La de antes se queda, para comparar.";
    if (w > x + 110 * s) {
        ImGui::GetWindowDrawList()->AddText(ImVec2(a.x, a.y + (h - ImGui::GetTextLineHeight()) * 0.5f), col(kText), label);
        ImGui::Dummy(ImVec2(x - 8 * s, h));
        ImGui::SetItemTooltip("%s", tip);
        ImGui::SetCursorScreenPos(ImVec2(a.x + x, a.y));
    } else {
        ImGui::TextUnformatted(label);
        ImGui::SetItemTooltip("%s", tip);
    }
    int on = app.settings_.polishVoice ? 1 : 0;
    const char* const items[] = {"No", "Sí"};
    if (segmented("repasar", &on, items, 2)) {
        app.settings_.polishVoice = on == 1;
        std::string err;
        saveSettings(app.settings_, err);
    }
    if (!app.settings_.polishVoice) return;
    ImGui::PushStyleColor(ImGuiCol_Text, vec(kText2));
    if (!hasNet(app)) ImGui::TextWrapped("Para eso %s", lacks(app).c_str());
    else if (!onCard(app)) {
        const auto& sg = *app.sg_;
        const double long_ = sg.now.has && sg.tab == 0 ? sg.now.song.seconds() : sg.draft.ok ? sg.draft.seconds() : 0;
        if (long_ > 0) ImGui::TextWrapped("Sin tarjeta NVIDIA son %s más después de cantarla. Mientras, puedes seguir con lo tuyo.", about(estimate(app, long_)).c_str());
    }
    ImGui::PopStyleColor();
    if (!hasNet(app) && !app.bt_->ai.installing && ui::smallButton(app.bt_->ai.state.outdated ? "Actualizarla" : "Instalarla")) openInstaller(app);
}

}  // namespace songui
}  // namespace surge
