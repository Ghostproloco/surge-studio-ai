// SURGE PRODUCER: la ventana del asistente.
//
// La persona dice lo que quiere, como le salga. services/producer lo convierte en órdenes de la paleta; aquí se enseña lo que se va a hacer y, con un
// toque, se hace: paso a paso, con las mismas órdenes que se pueden escribir en Ctrl+K, y en un solo paso de deshacer. Los pasos que tardan (mezclar,
// cantar, exportar) se esperan antes de seguir.
//
// Si la persona tiene un modelo de lenguaje en su ordenador, puede usarlo de ayuda: solo se le pregunta lo que las reglas no entienden, solo puede elegir
// de una lista cerrada (tool_api.h) y siempre se confirma. No sale nada del ordenador.
#include <algorithm>
#include <cstdio>

#include "services/beat/beat.h"
#include "services/mastering/mastering.h"
#include "services/producer/local_llm.h"
#include "services/producer/mix_moves.h"
#include "services/producer/replies.h"
#include "services/producer/tool_api.h"
#include "imgui_internal.h"
#include "ui/app.h"
#include "ui/beat/beat_ui.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/fx/fx.h"
#include "ui/platform/file_dialogs.h"
#include "ui/song/song_ui.h"
#include "ui/theme/theme.h"
#include "ui/timeline/sections_band.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using Card = App::ProducerMsg::Card;

namespace {

const char* const kProposal = "Voy a hacer esto:";
const char* const kChoice = "producer.choice";   // lo que hace el botón de una pregunta: no es una orden de la paleta
const char* const kWaiting = "Falta que me contestes, aquí debajo:";

bool starts(const std::string& s, const char* p) { return s.rfind(p, 0) == 0; }
bool oneOf(const ProducerStep& s, std::initializer_list<const char*> prefixes) {
    return std::any_of(prefixes.begin(), prefixes.end(), [&](const char* p) { return starts(s.command, p); });
}
bool choosing(const ProducerStep& s) { return oneOf(s, {"track.select"}); }   // elegir pista o clips no se enseña: es parte del siguiente
bool beatWindow(const ProducerStep& s) { return s.command == "beat.create" && s.arg.empty(); }

// Lo que solo mira, abre o se pide tal cual ("dale al play", "deshaz") no se pregunta.
bool harmless(const ProducerStep& s) {
    return choosing(s) || beatWindow(s) || oneOf(s, {"view.", "transport.", "history.", "record.metronome", "producer.listen", "producer.loudest", "project.where", "vocal.analyze", "voice.library", "voice.train", "voice.alone", "media.links", "audio.", "section.go", "song.open", "project.save", "project.open", "project.folder", "project.untitled", "clip.import", "midi.import"});
}
// Lo que abre una ventana: se queda delante de la conversación.
bool opens(const ProducerStep& s) { return beatWindow(s) || oneOf(s, {"view.", "voice.library", "voice.train", "voice.alone", "media.links", "audio.devices", "song.open", "render.", "clip.import", "midi.import", "project.open"}); }
// Lo que cambia la canción y se puede deshacer.
bool changes(const ProducerStep& s) { return !harmless(s) && !oneOf(s, {"render.", "midi.export", "record.", "project.new", "project.open", "project.close", "project.create_snapshot", "project.download", "producer.undo_all", "app.quit"}); }

std::string shortText(std::string s, size_t n) {
    if (s.size() <= n) return s;
    while (n > 0 && (static_cast<unsigned char>(s[n]) & 0xC0) == 0x80) --n;   // sin partir una letra con tilde
    return s.substr(0, n) + "...";
}
std::string list(const std::vector<std::string>& v, const char* last) {
    std::string s;
    for (size_t i = 0; i < v.size(); ++i) s += (i == 0 ? "" : i + 1 == v.size() ? last : ", ") + ("«" + v[i] + "»");
    return s;
}

}  // namespace

ProducerContext App::producerContext() const {
    ProducerContext c;
    c.hasProject = hasProject_;
    c.web = platform::kIsWeb;
    for (const std::string& file : settings_.recentProjects)
        if (!hasProject_ || file != projectFile_) c.recent.push_back(pathToUtf8(pathFromUtf8(file).stem()));
    c.metronome = settings_.metronome;
    if (!hasProject_) return c;
    const Project& P = project_;
    c.selectedTrack = selectedTrack_;
    c.bpm = P.bpm;
    c.masterVolumeDb = P.masterVolumeDb;
    c.masteringActive = P.mastering.active;
    c.key = P.key;
    c.beat = P.beat.recipe;
    c.song = !P.song.empty();
    if (c.song) c.noVoice = songui::blocked(const_cast<App&>(*this));
    c.seconds = double(P.contentEnd()) / P.sampleRate;
    c.name = P.name;
    c.playing = engine_.playRequested();
    c.loop = P.loopEnabled;
    c.made = [this](uint64_t step) { return history_.has(step); };
    for (const uint64_t step : producer_.talk.steps()) c.mine += history_.has(step);
    if (const Clip* k = P.findClip(selectedClip_)) c.clip = k->name;
    for (const Bus& b : P.buses) c.buses.push_back(b.name);
    for (const sections::Block& b : sections::list(P)) c.sections.push_back({b.name, double(b.from) / P.sampleRate, double(b.to) / P.sampleRate});
    if (c.song)
        for (const song::SongSection& s : sg_->now.song.sections)
            if (s.lyric >= 0 && std::find(c.songParts.begin(), c.songParts.end(), s.name) == c.songParts.end()) c.songParts.push_back(s.name);
    if (c.song && P.findTrack(P.song.melodyId)) c.guide = P.song.melodyId;
    if (c.song && sg_->polish.all > 0) {
        for (const auto& [part, id] : P.song.tracks)
            if (part == "principal") c.sung = id;
        c.polish = sg_->polish.state == song::PolishState::Polished ? ProducerContext::Polish::On : sg_->polish.state == song::PolishState::Before ? ProducerContext::Polish::Off : ProducerContext::Polish::None;
    }
    for (const Track& t : P.tracks) {
        ProducerTrack x;
        x.id = t.id, x.name = t.name;
        x.role = t.id == c.guide ? TrackRole::Other : t.role == TrackRole::Other ? guessRoleFromName(t.name) : t.role;   // «Melodía de la voz» es un sinte
        x.instrument = t.isInstrument();
        x.hasClips = !t.clips.empty();
        x.mute = t.mute, x.solo = t.solo;
        x.volumeDb = t.volumeDb, x.pan = t.pan;
        x.fx = moves::fxOf(P, t);
        for (const Send& s : t.sends)
            if (const Bus* b = P.findBus(s.busId); b && std::any_of(b->inserts.begin(), b->inserts.end(), [](const Effect& e) { return e.type == FxType::Reverb; })) x.reverbDb = s.levelDb;
        c.tracks.push_back(x);
    }
    return c;
}

// ------------------------------------------------------------------------------------------------------------- La conversación

// El color de un mensaje se guarda por lo que dice, no como número: al cambiar de tema lo ya escrito tiene que seguir leyéndose.
static unsigned* const kTones[] = {&kText2, &kGreen, &kYellow, &kRed, &kVioletHi};

void App::producerSay(const std::string& text, unsigned color, std::vector<std::string> lines) {
    ProducerMsg m;
    m.id = ++producer_.lastId;
    m.text = text, m.lines = std::move(lines);
    for (size_t i = 0; i < std::size(kTones); ++i)
        if (color == *kTones[i]) m.tone = int(i) + 1;
    producer_.log.push_back(std::move(m));
    if (producer_.log.size() > 200) producer_.log.erase(producer_.log.begin());
    producer_.scrollDown = 2;
}

void App::producerQuestion(const std::string& text, std::vector<std::pair<std::string, std::function<void()>>> choices) {
    auto& P = producer_;
    P.waits = P.running;
    producerSay(text, kYellow);
    ProducerMsg& m = P.log.back();
    P.question = m.id;
    for (auto& [label, act] : choices) {
        m.options.push_back({label, "\x05" + std::to_string(m.id) + " " + std::to_string(m.acts.size())});
        m.acts.push_back(std::move(act));
    }
    showProducer_ = true;
}

bool App::producerAnswered(const std::string& said) {
    const auto m = std::find_if(producer_.log.begin(), producer_.log.end(), [&](const ProducerMsg& x) { return x.id == producer_.question; });
    if (!producer_.question || m == producer_.log.end()) return false;
    std::vector<std::string> labels;
    for (const lang::Option& o : m->options) labels.push_back(o.label);
    const int which = replies::choice(said, labels);
    if (which >= 0) producerChoose(m->id, which);
    return which >= 0;
}

// Lo contestado se hace como cualquier otra cosa que se le pide: con su tarjeta, su barra y su botón de deshacer.
void App::producerChoose(int id, int which) {
    auto& P = producer_;
    const auto m = std::find_if(P.log.begin(), P.log.end(), [&](const ProducerMsg& x) { return x.id == id; });
    if (m == P.log.end() || which < 0 || which >= int(m->acts.size()) || P.running || P.thinking) return;
    const std::string label = m->options[size_t(which)].label;
    const bool leave = which + 1 == int(m->acts.size());
    P.choice = std::move(m->acts[size_t(which)]);
    m->options.clear(), m->acts.clear(), m->height = 0;
    for (auto card = std::make_reverse_iterator(m); card != P.log.rend(); ++card)   // la tarjeta que se había quedado esperando
        if (card->text == kWaiting) {
            card->text = leave ? kProposal : "Me has contestado:", card->card = leave ? Card::Dropped : Card::Stopped, card->height = 0;
            break;
        }
    P.question = 0;
    producerDrop();
    if (leave) return P.choice(), producerSay("Vale, la dejo como está.", 0);
    producerPropose({{{kChoice, "", label}}, {}, {}}, label, "", {}, false, true);
}

App::ProducerMsg* App::producerCard() {
    for (auto it = producer_.log.rbegin(); it != producer_.log.rend(); ++it)
        if (it->id == producer_.card) return &*it;
    return nullptr;
}

void App::producerAsk(const std::string& asked) {
    if (asked.find_first_not_of(" \t\r\n") == std::string::npos) return;
    // Una letra pegada llega con barras (ver inputPhrase): vuelve a tener sus líneas.
    std::string request = asked;
    if (std::count(asked.begin(), asked.end(), '/') >= 2 && asked.find("://") == std::string::npos)
        for (const auto& [bar, line] : {std::pair<std::string, const char*>{" // ", "\n\n"}, {" / ", "\n"}})
            for (size_t p = 0; (p = request.find(bar, p)) != std::string::npos;) request.replace(p, bar.size(), line);
    ProducerMsg u;
    u.id = ++producer_.lastId;
    u.user = true;
    u.text = request;
    producer_.log.push_back(u);
    producer_.scrollDown = 2;
    if (producer_.running || producer_.thinking) {
        if (replies::stop(request)) return producerStop();
        if (replies::hush(request)) {
            if (engine_.playRequested()) pause();
            return producerSay("Vale.", kText2);
        }
        producer_.later.push_back(request);
        return producerSay("Me pongo con eso en cuanto acabe lo de antes.", kText2);
    }
    producerRules(request);
}

void App::producerRules(const std::string& request) {
    if (producerAnswered(request)) return;
    // Una duda antes de contestar: se responde, y la pregunta sigue con sus botones.
    if (producer_.question && replies::fearsLoss(request)) return producerSay("No se pierde nada. Lo que has grabado y deje de tener sitio se queda en su pista, callado, y con «deshaz» vuelve todo como estaba. ¿Qué hago?", 0);
    const int waiting = std::exchange(producer_.question, 0);   // habla de otra cosa
    if (producerFixAsked(request)) return;
    if (hasProject_ && !project_.song.empty()) songui::ready(*this);
    const lang::Reply r = producer_.talk.say(request, producerContext(), producer_.hasPending);
    if (waiting && r.plan.steps.empty() && (r.lost || r.vague || r.kind == lang::Reply::Kind::Plan)) producer_.question = waiting;   // no ha pedido nada: sigue en pie
    if (settings_.producerEngine == 1 && !platform::kIsWeb && (r.lost || !r.doubts.empty())) return producerAskModel(request, r);
    producerAnswer(r, request);
}

// Lo que se ha entendido: contestar, preguntar, proponer o hacer.
void App::producerAnswer(const lang::Reply& r, const std::string& request, bool fromModel) {
    auto& P = producer_;
    if (!r.fixes.empty())
        for (auto it = P.log.rbegin(); it != P.log.rend(); ++it)
            if (it->user) {
                for (const std::string& f : r.fixes) it->note += (it->note.empty() ? "" : "  ·  ") + f;
                it->height = 0;
                break;
            }
    if (r.kind == lang::Reply::Kind::Yes) return producerExecute();
    if (r.kind == lang::Reply::Kind::No) {
        producerDrop();
        if (!r.plan.reply.empty()) producerSay(r.plan.reply, 0);
        return producerLater();
    }
    if (r.instead) producerDrop();
    ProducerPlan plan = r.plan;
    if (const ProducerMsg* m = producerCard(); m && !plan.steps.empty() && plan.steps[0].command == "history.undo" && m->undoSteps > 1 && m->undoTop && m->undoTop == history_.topId())
        plan.steps[0].arg = std::to_string(m->undoSteps);   // «deshaz» deshace entero lo último que se hizo
    const std::vector<ProducerStep>& steps = plan.steps;
    std::vector<std::string> warnings = r.plan.problems;
    if (!steps.empty() && !r.doubts.empty()) warnings.insert(warnings.begin(), "No sé qué es " + list(r.doubts, " ni ") + ". Mira si es esto lo que querías.");
    if (!steps.empty()) {
        if (P.hasPending) {   // la de antes se queda sin hacer
            if (ProducerMsg* old = producerCard()) old->card = Card::Dropped, old->height = 0;
        }
        producerPropose(plan, request, plan.reply, warnings, fromModel, r.sure && !fromModel && (!settings_.producerConfirm || std::all_of(steps.begin(), steps.end(), harmless)));
        if (!r.others.empty() && P.hasPending) {
            producerSay("Si no era eso, ¿era algo de esto?", kText2);
            P.log.back().options = r.others;
        }
    } else if (!r.plan.reply.empty() || (!r.ask && !warnings.empty())) {
        producerSay(r.plan.reply.empty() ? warnings[0] : r.plan.reply, 0, std::vector<std::string>(warnings.begin() + (r.plan.reply.empty() ? 1 : 0), warnings.end()));
        if (r.ask) P.log.back().options = r.ask->options;
    }
    if (r.ask && !r.ask->text.empty()) {
        producerSay(r.ask->text, 0, steps.empty() ? warnings : std::vector<std::string>());
        P.log.back().options = r.ask->options;
    }
}

void App::producerPropose(const ProducerPlan& plan, const std::string& request, const std::string& text, std::vector<std::string> warnings, bool fromModel, bool now) {
    auto& P = producer_;
    ProducerMsg m;
    m.id = P.card = ++P.lastId;
    m.card = Card::Waiting;
    m.warnings = std::move(warnings);
    for (const ProducerStep& s : plan.steps)
        if (!choosing(s)) m.lines.push_back(s.text);
    m.text = !text.empty() ? text : now && m.lines.size() == 1 ? "" : kProposal;
    m.ticks.assign(m.lines.size(), 0);
    P.log.push_back(std::move(m));
    P.scrollDown = 2;
    P.pending = plan;
    P.pendingRequest = request;
    P.hasPending = true;
    P.pendingFromModel = fromModel;
    if (now) producerExecute();
}

void App::producerDrop() {
    if (!producer_.hasPending) return;
    producer_.hasPending = false;
    producer_.talk.dropped();
    if (ProducerMsg* m = producerCard()) m->card = Card::Dropped, m->height = 0;
}

// --------------------------------------------------------------------------------------------------------------------- Hacer

void App::producerExecute() {
    auto& P = producer_;
    if (!P.hasPending || P.running) return;
    P.hasPending = P.failed = P.missed = P.asked = P.waits = false;
    P.doing = -1;
    P.queue.clear();
    int line = 0, edits = 0;
    bool history = false;
    for (const ProducerStep& s : P.pending.steps) {
        P.queue.push_back({s, line});
        line += !choosing(s);
        edits += changes(s);
        history = history || starts(s.command, "history.") || s.command == "producer.undo_all";
    }
    // Varias cosas son un solo paso de deshacer. Una sola ya pone el suyo, y así no se queda nada abierto mientras tarda.
    P.grouped = hasProject_ && edits > 1 && !history;
    P.undoBefore = history_.undoCount();
    if (P.grouped) {
        P.label = shortText("Asistente: " + P.pendingRequest, 70);
        beginEdit(P.label);
        P.own = history_.topId();
        ++editGroup_;
    } else P.own = 0;
    P.running = true;
    if (ProducerMsg* m = producerCard()) m->card = Card::Running, m->height = 0;
    producerTick();
}

// Al pararse a medias, lo que queda ya no se hace. Salvo devolver el sonido a lo que se calló solo para exportar.
void App::producerHalt() {
    auto& P = producer_;
    const bool exporting = std::any_of(P.pending.steps.begin(), P.pending.steps.end(), [](const ProducerStep& s) { return s.command == "render.run"; });
    std::erase_if(P.queue, [&](const auto& q) { return !exporting || !(q.first.command == "track.select" || (oneOf(q.first, {"track.mute", "track.solo"}) && q.first.arg == "off")); });
    P.failed = true;
}

// Lo que estaba en marcha se ha cancelado o no ha salido. Si lo hacía el asistente, ahí se para: lo siguiente contaba con ello. Los
// arreglos de una escucha no dependen unos de otros: se sigue con los demás.
void App::producerMissed() {
    if (!producer_.running) return;
    producer_.missed = true;
    if (producer_.fixing.second >= 0) producerHalt();
}

// Cancela los trabajos largos que haya puesto en marcha.
void App::producerCancelJobs() {
    auto& P = producer_;
    const auto stop = [](bool on, const std::shared_ptr<std::atomic<bool>>& c) {
        if (on && c) c->store(true);
    };
    stop(P.autoRunning, P.cancel), stop(P.thinking, P.llmCancel), stop(master_.running, master_.cancel), stop(vocal_.running, vocal_.cancel), stop(vocal_.partsRunning, vocal_.partsCancel);
    stop(smart_.running, smart_.cancel), stop(bt_->changing, bt_->changeCancel);
    if (export_.running && export_.progress) export_.progress->cancel.store(true);
    if (songui::busy(*sg_)) songui::cancel(*this);
    for (Track& t : project_.tracks)
        for (Clip& c : t.clips) c.restore.pending = false;   // lo que se estaba limpiando se queda como estaba
}

void App::producerStop() {
    producerHalt();
    producer_.later.clear();
    producerCancelJobs();
    producerSay("Vale, lo dejo aquí.", kText2);
}

// Se cambia de canción. Lo que el asistente tuviera a medias era de la otra, salvo que la cambie uno de sus pasos.
void App::producerLeave() {
    auto& P = producer_;
    for (ProducerMsg& m : P.log) m.undoTop = 0, m.undoSteps = 0;   // esos pasos de deshacer ya no están
    P.talk.leave();
    if (P.stepping) {
        if (std::exchange(P.grouped, false)) editGroup_ = std::max(0, editGroup_ - 1);
        P.undoBefore = 0;
        return;
    }
    if (P.running || P.hasPending)
        if (ProducerMsg* m = producerCard()) {
            m->text = P.running ? "Se ha quedado a medias: has cambiado de canción." : m->text;
            m->card = P.running ? Card::Stopped : Card::Dropped, m->height = 0;
            std::replace(m->ticks.begin(), m->ticks.end(), char(3), char(2));   // lo que se estaba haciendo
        }
    if (P.running) producerCancelJobs(), P.talk.dropped();
    if (P.grouped) editGroup_ = std::max(0, editGroup_ - 1);
    P.queue.clear(), P.later.clear();
    P.running = P.grouped = P.hasPending = P.failed = P.missed = P.waits = false;
    P.doing = -1;
    P.question = 0, P.whole.clear();
    P.heard = 0, P.fixing = {0, 0}, P.before = nullptr;
}

void App::producerTick() {
    auto& P = producer_;
    if (!P.running) return;
    // Los pasos que van en segundo plano se esperan.
    const auto busy = [&] { return P.autoRunning || master_.running || export_.running || export_.waiting || vocal_.running || vocal_.partsRunning || smart_.running || bt_->changing || songui::busy(*sg_) || (restoring() && !P.failed); };
    const auto mark = [&](int line, char how) {
        if (ProducerMsg* m = producerCard(); m && line >= 0 && size_t(line) < m->ticks.size()) m->ticks[size_t(line)] = how, m->height = 0;
    };
    if (P.doing >= 0 && !busy()) mark(P.doing, P.waits ? 0 : P.failed || P.missed ? 2 : 1), P.doing = -1, P.missed = false;
    while (!P.queue.empty() && !busy()) {
        const auto [step, line] = P.queue.front();
        P.queue.erase(P.queue.begin());
        std::string result;
        P.stepping = true;
        const bool ok = step.command == kChoice ? std::exchange(P.choice, nullptr)(), true : runCommand(step.arg.empty() ? step.command : step.command + " " + step.arg, result), asks = ok && leaveThen_;
        P.stepping = false;
        P.asked = P.asked || asks;
        if (!choosing(step)) {
            mark(line, !ok ? 2 : asks || P.waits ? 0 : busy() ? 3 : P.missed ? 2 : 1);
            if (ok && busy()) P.doing = line;
        }
        if (!ok) {
            // Lo demás se hace igual, salvo que haya que publicar o guardar lo que no ha salido.
            if (P.fixing.second >= 0 && std::any_of(P.queue.begin(), P.queue.end(), [](const auto& q) { return oneOf(q.first, {"producer.auto", "project.save", "project.save_as"}) || starts(q.first.command, "render.") || starts(q.first.command, "master."); })) producerHalt();
            if (!result.empty() && std::string(".!?").find(result.back()) == std::string::npos) result += ".";
            producerSay(result.empty() ? "Eso no se ha podido hacer." : result, kYellow);
            if (oneOf(step, {"song.sing", "song.again", "song.voice"}) && !platform::kIsWeb && !songui::blocked(*this).empty()) P.log.back().options = {{"Mis voces", "abre mis voces"}, {"Entrenar mi voz", "entrena mi voz"}};
            continue;
        }
        if (step.command == "audio.analyze") producerSay(result, 0);   // aquí el resultado es la respuesta
        if (ProducerMsg* m = producerCard(); m && step.command == "history.undo" && line >= 0 && size_t(line) < m->lines.size() && result.rfind("Deshecho: ", 0) == 0) m->lines[size_t(line)] = result, m->height = 0;   // qué se ha deshecho
        if (opens(step)) P.focusInput = false, P.front = 0, P.inSong = hasProject_, ImGui::NavMoveRequestCancel();   // la ventana que se abre se queda delante
        P.scrollDown = 2;
    }
    if (!P.queue.empty() || busy()) return;
    ProducerMsg* m = producerCard();
    const bool any = !m || std::find(m->ticks.begin(), m->ticks.end(), 1) != m->ticks.end();
    if (P.grouped) {
        P.grouped = false;
        editGroup_ = std::max(0, editGroup_ - 1);
        if (any) endEdit();
        else if (history_.topId() == P.own) history_.cancelLast(project_), republish();   // no ha cambiado nada: que no quede el paso
    }
    P.running = false;
    const bool talked = !P.fixing.first && !P.pendingRequest.empty();   // lo que se ha hecho es lo que se venía hablando
    if (talked) any ? P.talk.done(history_.undoCount() > P.undoBefore ? history_.topId() : 0) : P.talk.dropped();
    if (m) {
        m->card = P.failed && !any ? Card::Stopped : Card::Done;
        if (P.waits) m->text = any ? "Hecho, menos lo que te pregunto debajo:" : kWaiting, m->card = any ? Card::Done : Card::Stopped;
        else if (P.asked) m->text = "Antes dime qué hago con los cambios que no has guardado:";
        else if (m->text == kProposal) m->text = any ? "Hecho:" : "No ha podido ser:";
        m->undoSteps = history_.undoCount() - std::min(history_.undoCount(), P.undoBefore);
        m->undoTop = m->undoSteps ? history_.topId() : 0;
        m->options = P.failed || !talked ? std::vector<lang::Option>() : P.talk.next();
        m->height = 0;
    }
    if (P.fixing.first) producerFixed();
    producerLater();
}

// Lo que se pidió mientras hacía otra cosa, de uno en uno.
void App::producerLater() {
    auto& P = producer_;
    if (P.running || P.thinking || P.hasPending || P.later.empty()) return;
    const std::string next = P.later.front();
    P.later.erase(P.later.begin());
    producerRules(next);
}

// Deshacer con un plan a medias lo para: lo que viniera detrás se haría ya fuera de su paso de deshacer.
void App::producerBreak() {
    auto& P = producer_;
    if (!P.running || !P.grouped || history_.topId() != P.own) return;   // lo último lo ha hecho la persona: solo se deshace eso
    producerHalt();
    P.later.clear();
    producerCancelJobs();
    P.grouped = false;
    editGroup_ = std::max(0, editGroup_ - 1);
    if (ProducerMsg* m = producerCard()) m->ticks.assign(m->ticks.size(), 0), m->text = "Lo has deshecho antes de que acabara.", m->height = 0;
    P.doing = -1;
}

// Con otra ventana recién abierta por lo que se ha pedido, lo que se sigue tecleando va a la conversación y no a los atajos de la canción.
bool App::producerTyped() {
    auto& P = producer_;
    const ImGuiIO& io = ImGui::GetIO();
    if (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsKeyPressed(ImGuiKey_Escape, false) || ImGui::IsKeyPressed(ImGuiKey_Tab, false) || io.WantTextInput) P.hands = false;
    if (!P.hands || !showProducer_ || io.KeyCtrl || io.KeyAlt || io.KeySuper || ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) return false;
    bool any = false;
    for (const ImWchar c : io.InputQueueCharacters) {
        if (c < 32 || (c == ' ' && P.input.empty())) continue;
        char t[5];
        P.input += ImTextCharToUtf8(t, c);
        any = true;
    }
    if (any) P.focusInput = true, phraseEnd();
    // Donde el cuadro no se queda con el teclado (un móvil o una tableta con teclado de verdad), Intro también lo envía.
    if (!any && (!P.input.empty() || P.hasPending) && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false))) any = P.sendInput = true;
    return any;
}

bool App::producerAutoStart(const std::string& preset, std::string& error) {
    if (!hasProject_) return error = "No hay ninguna canción abierta", false;
    if (producer_.autoRunning) return error = "Ya se está mezclando", false;
    if (preset != "none" && !findMasterPreset(preset)) return error = "No conozco ese destino: " + preset, false;
    syncPluginStates(*this);
    auto prep = std::make_shared<AutoMixPrep>(prepareAutoMix(project_));
    if (!prep->ok) return error = prep->error, false;
    // Cada pista suena sola, con sus efectos y el fader a 0 dB: se mide lo fuerte que va.
    const bool ok = producerMeasure("Mezclando", prep->planned, prep->measure, [this, prep, preset](const Measured& m) {
        std::map<std::string, double> lufs;
        for (const auto& [id, x] : m) lufs[id] = x.integratedLufs;
        finishAutoMix(*prep, lufs, &project_);
        beginEdit("Mezcla automática");
        const std::vector<std::string> kept = applyAutoMix(project_, *prep);
        endEdit();
        prep->notes.insert(prep->notes.end(), kept.begin(), kept.end());
        producerSay("Mezclada:", kGreen, prep->notes);
        if (preset == "none") return;
        std::string err;
        if (masteringStart(preset, err)) master_.tell = true;
        else producerSay("La mezcla está hecha, pero no he podido masterizar. " + err, kYellow);
    });
    if (!ok) error = "Las pistas están vacías: no hay nada que mezclar";
    return ok;
}

// ----------------------------------------------------------------------------------------- Un modelo de lenguaje en este ordenador

void App::producerAskModel(const std::string& request, const lang::Reply& rules) {
    LocalLlmConfig cfg;
    cfg.url = settings_.llmUrl;
    cfg.model = settings_.llmModel;
    LoopbackUrl u;
    std::string err;
    if (!parseLoopbackUrl(cfg.url, u, err)) {
        producerSay("El modelo de tu ordenador no se puede usar: " + err + ".", kYellow);
        return producerAnswer(rules, request);
    }
    // Lo único que sale hacia ese servidor, que está en este ordenador: instrucciones, estado de la canción (sin audio) y la frase.
    const ProducerContext ctx = producerContext();
    const std::string system = producerSystemPrompt(ctx);
    cfg.responseSchema = toolResponseSchema(ctx);
    producer_.thinking = true;
    producer_.thinkingSince = ImGui::GetTime();
    producer_.llmCancel = std::make_shared<std::atomic<bool>>(false);
    auto cancel = producer_.llmCancel;
    jobs_.submit("Preguntando al modelo de tu ordenador", [this, cfg, system, request, rules, cancel](Job& job) -> std::function<void()> {
        std::string reply, error;
        bool ok;
        {
            ProgressMirror mirror([&] {
                if (job.cancel.load()) cancel->store(true);
            });
            ok = localLlmChat(cfg, system, request, reply, error, cancel.get());
        }
        return [this, ok, reply, error, request, rules, cancel] {
            producer_.thinking = false;
            if (cancel->load()) return producerSay("Vale, no se lo pregunto.", kText2);
            if (!ok) {
                producerSay("El modelo de tu ordenador no contesta (" + error + "). Esto es lo que he entendido yo:", kYellow);
                return producerAnswer(rules, request);
            }
            // Se comprueba con la canción tal como está ahora: pudo cambiar mientras pensaba.
            lang::Reply r;
            r.plan = planFromModelText(reply, producerContext());
            if (r.plan.empty() && r.plan.reply.empty()) return producerAnswer(rules, request);
            producer_.talk.dropped();
            producerAnswer(r, request, true);
        };
    }, [this](const std::string&) { producer_.thinking = false; });
}

void App::producerTestModel() {
    LocalLlmConfig cfg;
    cfg.url = settings_.llmUrl;
    producer_.testing = true;
    producer_.llmStatus = "Probando " + cfg.url + "...";
    producer_.llmStatusColor = kText2;
    jobs_.submit("Probando el modelo de tu ordenador", [this, cfg](Job&) -> std::function<void()> {
        std::vector<std::string> models;
        std::string error;
        const bool ok = localLlmModels(cfg, models, error);
        return [this, ok, models, error] {
            producer_.testing = false;
            producer_.llmStatus = !ok ? error : models.empty() ? std::string("Conectado, pero no dice qué modelos tiene.") : "Conectado: " + std::to_string(models.size()) + (models.size() == 1 ? " modelo." : " modelos.");
            producer_.llmStatusColor = ok ? kGreen : kRed;
            if (!ok) return;
            producer_.models = models;
            if (settings_.llmModel.empty() && !models.empty()) {
                settings_.llmModel = models[0];
                std::string e;
                saveSettings(settings_, e);
            }
        };
    }, [this](const std::string& why) {
        producer_.testing = false;
        producer_.llmStatus = why;
        producer_.llmStatusColor = kRed;
    });
}

// ----------------------------------------------------------------------------------------------------------------- La ventana

namespace {

// La insignia del asistente: un orbe con la luz de la aplicación. Gira mientras trabaja.
void orb(ImDrawList* dl, ImVec2 c, float r, bool busy) {
    const auto& L = fx::light();
    const float br = std::max(L.brightness(), busy ? 0.6f : 0.0f), turn = busy && !L.cfg.reduceMotion ? float(std::fmod(ImGui::GetTime() * 0.55, 1.0)) * 6.2832f : 0.0f;
    const unsigned c0 = L.off() ? kViolet : L.colorAt(0.00f), c1 = L.off() ? kVioletHi : L.colorAt(0.20f);
    fx::additive(dl);
    fx::glowDot(dl, c, r * 2.1f, col(c0, 0.40f * br));
    fx::normal(dl);
    fx::gradientV(dl, ImVec2(c.x - r, c.y - r), ImVec2(c.x + r, c.y + r), mix(c1, 0xFFFFFF, 0.12f), mix(c0, 0x000000, 0.18f), r);
    if (busy) {
        dl->PathArcTo(c, r * 1.15f, turn, turn + 1.9f, 20);
        dl->PathStroke(col(mix(c1, 0xFFFFFF, 0.4f)), 0, r * 0.12f);
    }
    drawIcon(dl, Icon::Spark, c, r * 1.15f, col(0xFFFFFF));
}

// El texto con sus saltos de línea puestos en los espacios. ImGui también parte tras una coma, y deja "-0," arriba y "2 dB" abajo.
std::string folded(const std::string& t, float width) {
    std::string out;
    const float gap = ImGui::CalcTextSize(" ").x;
    float x = 0;
    for (size_t i = 0; i < t.size();) {
        const size_t j = std::min(t.find_first_of(" \n", i), t.size());
        const float w = ImGui::CalcTextSize(t.c_str() + i, t.c_str() + j).x;
        if (x > 0 && x + gap + w > width) out += '\n', x = 0;
        else if (x > 0) out += ' ', x += gap;
        out.append(t, i, j - i);
        x += w;
        if (j < t.size() && t[j] == '\n') out += '\n', x = 0;
        i = j + 1;
    }
    return out;
}

// Pastillas en las filas que hagan falta. Devuelve la que se pulsa, o -1.
int pills(const std::vector<lang::Option>& o, float width, float s) {
    int hit = -1;
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, (phone::touch() ? 18 : 14) * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(13 * s, (phone::touch() ? 10.5f : 6.0f) * s));
    const float left = ImGui::GetCursorScreenPos().x;
    for (size_t i = 0; i < o.size(); ++i) {
        const std::string label = fitText(o[i].label.c_str(), width - 28 * s);
        const float w = ImGui::CalcTextSize(label.c_str()).x + 26 * s;
        if (i && ImGui::GetItemRectMax().x + 8 * s + w <= left + width) ImGui::SameLine(0, 8 * s);
        else if (i) ImGui::SetCursorScreenPos(ImVec2(left, ImGui::GetCursorScreenPos().y));
        if (ImGui::Button((label + "##" + std::to_string(i)).c_str())) hit = int(i);
    }
    ImGui::PopStyleVar(2);
    return hit;
}

void paragraph(const std::string& t, unsigned c, float x, float width) {
    ImGui::SetCursorScreenPos(ImVec2(x, ImGui::GetCursorScreenPos().y));
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + width + 1);
    ImGui::PushStyleColor(ImGuiCol_Text, vec(c));
    ImGui::TextUnformatted(folded(t, width).c_str());
    ImGui::PopStyleColor();
    ImGui::PopTextWrapPos();
}

// Lo que ha encontrado al escuchar la canción: qué pasa, dónde (se pulsa y se oye desde ahí) y el botón que lo arregla.
void findings(App& app, App::ProducerMsg& m, float x, float w, float s, std::string& ask) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float ind = 22 * s, lh = ImGui::GetTextLineHeight();
    const bool here = app.hasProject_ && m.project == app.project_.id, last = here && m.id == app.producer_.heard, free = last && !app.producer_.running && !app.producer_.thinking;
    const auto fix = [&](int which) { ask = "\x04" + std::to_string(m.id) + " " + std::to_string(which); };
    const auto line = [&] {
        const float y = ImGui::GetCursorScreenPos().y + 4 * s;
        dl->AddLine(ImVec2(x, y), ImVec2(x + w, y), col(kBorder));
        ImGui::SetCursorScreenPos(ImVec2(x, y + 8 * s));
    };
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, (phone::touch() ? 18 : 14) * s);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(13 * s, (phone::touch() ? 11 : 6) * s));
    int left = 0;
    bool some = false;
    for (size_t i = 0; i < m.opinion.findings.size(); ++i) {
        const ear::Finding& f = m.opinion.findings[i];
        const bool done = app.producerDone(m, i);
        some = some || done;
        ImGui::PushID(int(i));
        line();
        const ImVec2 mark(x + 7 * s, ImGui::GetCursorScreenPos().y + lh * 0.5f);
        if (done) drawIcon(dl, Icon::Check, mark, 13 * s, col(kGreen));
        else dl->AddCircleFilled(mark, 4.5f * s, col(f.level == ear::Level::Bad ? kRed : f.level == ear::Level::Warn ? kYellow : kViolet));
        ImGui::PushFont(fonts().semibold);
        paragraph(f.title, done ? kText2 : kText, x + ind, w - ind);
        ImGui::PopFont();
        if (!done) {
            paragraph(f.why, kText2, x + ind, w - ind);
            float at = 0;   // los botones, seguidos mientras quepan
            const auto place = [&](float width) {
                if (at > 0 && at + 8 * s + width <= w - ind) ImGui::SameLine(0, 8 * s), at += 8 * s + width;
                else ImGui::SetCursorScreenPos(ImVec2(x + ind, ImGui::GetCursorScreenPos().y + (phone::touch() ? 4 : 2) * s)), at = width;
            };
            if (!f.steps.empty() && last) {
                ++left;
                const std::string label = fitText(f.fix.c_str(), w - ind - 28 * s);
                place(ImGui::CalcTextSize(label.c_str()).x + 26 * s);
                ImGui::PushStyleColor(ImGuiCol_Button, vec(mix(kPanelHi, kViolet, 0.32f)));
                ImGui::BeginDisabled(!free);
                if (ImGui::Button(label.c_str())) fix(int(i));
                ImGui::EndDisabled();
                ImGui::PopStyleColor();
            }
            for (size_t k = 0; k < f.where.size() && k < 4; ++k) {
                const int sec = int(f.where[k].from);
                char t[24];
                std::snprintf(t, sizeof t, "%d:%02d", sec / 60, sec % 60);
                const float tw = ImGui::CalcTextSize(t).x, bw = tw + 38 * s;
                place(bw);
                ImGui::PushID(int(k));
                ImGui::BeginDisabled(!here);
                if (ImGui::Button("##oir", ImVec2(bw, 0))) app.seek(int64_t(std::max(0.0, f.where[k].from - 0.5) * app.project_.sampleRate)), app.play();
                ImGui::SetItemTooltip("Oírlo desde aquí");
                const ImVec2 a = ImGui::GetItemRectMin(), b = ImGui::GetItemRectMax();
                drawIcon(dl, Icon::Play, ImVec2(a.x + 17 * s, (a.y + b.y) / 2), 10 * s, col(kText2));
                dl->AddText(ImVec2(a.x + 27 * s, (a.y + b.y - lh) / 2), col(kText2), t);
                ImGui::EndDisabled();
                ImGui::PopID();
            }
        }
        ImGui::PopID();
    }
    if (!m.opinion.good.empty()) {
        std::string t = "Está bien: ";
        for (size_t i = 0; i < m.opinion.good.size(); ++i) t += (i == 0 ? "" : i + 1 == m.opinion.good.size() ? " y " : ", ") + m.opinion.good[i];
        line();
        drawIcon(dl, Icon::Check, ImVec2(x + 7 * s, ImGui::GetCursorScreenPos().y + lh * 0.5f), 13 * s, col(kGreen));
        paragraph(t + ".", kText2, x + ind, w - ind);
    }
    ImGui::PopStyleVar(2);
    if (!last || (left < 2 && !some)) return;
    ImGui::Dummy(ImVec2(0, 2 * s));
    ImGui::SetCursorScreenPos(ImVec2(x, ImGui::GetCursorScreenPos().y));
    ImGui::BeginDisabled(!free);
    if (left >= 2) {
        if (primaryButton("Arreglar todo", ImVec2(150 * s, 32 * s))) fix(-1);
        ImGui::SetItemTooltip("Hace todos los arreglos y la vuelve a escuchar. Se deshace de una vez");
        if (some) ImGui::SameLine(0, 8 * s);
    }
    if (some && sideButton("Escuchar otra vez")) ask = "vuelve a escuchar la canción";
    ImGui::EndDisabled();
}

// Un mensaje: lo que pide la persona, a la derecha con el acento; lo demás, a la izquierda con su insignia. 'fresh': nadie ha hablado después.
void bubble(App& app, App::ProducerMsg& m, bool fresh, float s, std::string& ask) {
    auto& P = app.producer_;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float full = ImGui::GetContentRegionAvail().x, padX = 13 * s, padY = 9 * s, av = m.user ? 0.0f : 34 * s;
    const ImVec2 p = ImGui::GetCursorScreenPos();
    if (m.height > 0 && m.width == full && !ImGui::IsRectVisible(ImVec2(full, m.height))) return ImGui::Dummy(ImVec2(full, m.height));
    ImGui::PushID(m.id);
    const bool card = m.card != Card::None, gone = m.card == Card::Dropped, buttons = !m.options.empty() && (fresh || m.id == P.question) && !P.running, heard = !m.project.empty();
    const bool undoable = m.card == Card::Done && m.undoTop && m.undoTop == app.history_.topId() && !P.running;
    const float most = std::min((full - av) * (m.user ? 0.84f : 1.0f), 660 * s) - 2 * padX, ind = 22 * s;
    float w = ImGui::CalcTextSize(folded(m.text, most).c_str(), nullptr, false, most).x;
    for (const auto* v : {&m.lines, &m.warnings})
        for (const std::string& l : *v) w = std::max(w, ImGui::CalcTextSize(folded(l, most - ind).c_str(), nullptr, false, most - ind).x + ind);
    if (card || buttons) w = std::max(w, std::min(most, 260 * s));
    if (buttons || heard) w = most;
    w = std::ceil(w) + 1;
    const float x0 = m.user ? p.x + full - w - 2 * padX : p.x + av;

    dl->ChannelsSplit(2);
    dl->ChannelsSetCurrent(1);
    ImGui::SetCursorScreenPos(ImVec2(x0 + padX, p.y + padY));
    ImGui::BeginGroup();
    const auto say = [&](const std::string& t, unsigned c, float from) { paragraph(t, c, x0 + padX + from, most - from); };
    const unsigned tone = m.tone > 0 && m.tone <= int(std::size(kTones)) ? *kTones[m.tone - 1] : 0;
    if (!m.text.empty()) {
        std::string t = m.text;   // sin sus botones, «o prueba con esto:» se queda a medias
        if (const size_t at = t.rfind(", o prueba con esto:"); !buttons && at != std::string::npos) t = t.substr(0, at) + ".";
        say(t, m.user ? textOnAccent() : gone ? kTextOff : tone ? tone : kText, 0);
    }
    const float lh = ImGui::GetTextLineHeight();
    for (size_t i = 0; i < m.lines.size(); ++i) {
        const ImVec2 q = ImGui::GetCursorScreenPos();
        const ImVec2 mark(x0 + padX + 7 * s, q.y + lh * 0.5f);
        const char tick = i < m.ticks.size() ? m.ticks[i] : 0;
        if (tick == 1) drawIcon(dl, Icon::Check, mark, 13 * s, col(kGreen));
        else if (tick == 2) drawIcon(dl, Icon::Cross, mark, 12 * s, col(kRed));
        else if (tick == 3) {   // haciéndose
            const float turn = fx::light().cfg.reduceMotion ? 0.0f : float(std::fmod(ImGui::GetTime() * 4.0, 6.2831853));
            dl->PathArcTo(mark, 5 * s, turn, turn + 4.2f, 16);
            dl->PathStroke(col(kVioletHi), 0, 1.8f * s);
        }
        else dl->AddCircleFilled(mark, 2.6f * s, col(gone ? kTextOff : fx::light().off() ? kViolet : fx::light().colorAt(0.1f)));
        say(m.lines[i], gone ? kTextOff : card ? kText : kText2, ind);
    }
    if (!gone)
        for (const std::string& l : m.warnings) {
            drawIcon(dl, Icon::Warning, ImVec2(x0 + padX + 7 * s, ImGui::GetCursorScreenPos().y + lh * 0.5f), 13 * s, col(kYellow));
            say(l, kYellow, ind);
        }
    if (gone) say("No lo he hecho.", kTextOff, 0);
    if (heard) findings(app, m, x0 + padX, w, s, ask);
    const auto row = [&] {
        ImGui::Dummy(ImVec2(0, 2 * s));
        ImGui::SetCursorScreenPos(ImVec2(x0 + padX, ImGui::GetCursorScreenPos().y));
    };
    if (m.card == Card::Waiting && P.hasPending && P.card == m.id) {
        row();
        if (primaryButton("Hacerlo", ImVec2(118 * s, 32 * s))) ask = "\x01";
        ImGui::SetItemTooltip("También con Enter, o diciendo «sí»");
        ImGui::SameLine(0, 8 * s);
        if (ImGui::Button("No", ImVec2(64 * s, tap(32 * s)))) ask = "\x02";
        if (P.pendingFromModel && w > 420 * s) ImGui::SameLine(0, 12 * s), ImGui::AlignTextToFramePadding(), ImGui::TextDisabled("Lo propone el modelo de tu ordenador");
    }
    std::vector<lang::Option> o;
    if (undoable) o.push_back({"Deshacer", "\x03"});
    if (buttons) o.insert(o.end(), m.options.begin(), m.options.end());
    if (!o.empty()) {
        row();
        if (const int k = pills(o, w, s); k >= 0) ask = o[size_t(k)].request;
    }
    ImGui::EndGroup();
    const ImVec2 q0(x0, p.y), q1(x0 + w + 2 * padX, ImGui::GetItemRectMax().y + padY);
    dl->ChannelsSetCurrent(0);
    if (m.user) {
        fx::gradientV(dl, q0, q1, mix(kViolet, 0xFFFFFF, 0.10f), mix(kViolet, 0x000000, 0.12f), 12 * s);
    } else {
        orb(dl, ImVec2(p.x + 13 * s, p.y + 16 * s), 11 * s, m.card == Card::Running && P.running && P.card == m.id);
        const unsigned edge = m.card == Card::Waiting ? kViolet : m.card == Card::Done ? kGreen : tone;
        dl->AddRectFilled(q0, q1, col(kPanelHi, gone ? 0.5f : 1.0f), 12 * s);
        dl->AddRect(q0, q1, col(edge && !gone ? mix(kBorder, edge, 0.45f) : kBorder), 12 * s);
    }
    dl->ChannelsMerge();
    if (ImGui::IsMouseHoveringRect(q0, q1) && ImGui::IsMouseClicked(ImGuiMouseButton_Right) && ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows)) ImGui::OpenPopup("copiar");
    if (ImGui::BeginPopup("copiar")) {
        if (ImGui::MenuItem("Copiar el texto")) {
            std::string t = m.text;
            for (const std::string& l : m.lines) t += "\n· " + l;
            for (const ear::Finding& f : m.opinion.findings) t += "\n· " + f.title + ". " + f.why;
            ImGui::SetClipboardText(t.c_str());
        }
        ImGui::EndPopup();
    }
    float y = q1.y;
    if (!m.note.empty()) {   // lo que se ha leído en lugar de lo escrito
        const float nw = std::min(ImGui::CalcTextSize(m.note.c_str()).x, full);
        ImGui::SetCursorScreenPos(ImVec2(p.x + full - nw - 2 * s, y + 3 * s));
        ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + nw + 1);
        ImGui::TextDisabled("%s", m.note.c_str());
        ImGui::PopTextWrapPos();
        y = ImGui::GetItemRectMax().y;
    }
    ImGui::SetCursorScreenPos(p);
    m.width = full;
    m.height = y - p.y + 7 * s;
    ImGui::Dummy(ImVec2(full, m.height));
    ImGui::PopID();
}

// Cómo trabaja: preguntar antes o no, y el modelo de este ordenador si lo hay.
void options(App& app, float s) {
    auto& P = app.producer_;
    const auto save = [&] {
        std::string e;
        saveSettings(app.settings_, e);
    };
    ImGui::PushTextWrapPos(phone::on() ? 0.0f : 330 * s);
    if (ui::checkbox("Preguntarme antes de cambiar nada", &app.settings_.producerConfirm)) save();
    dimText("Sin esto, lo que entienda del todo lo hace al momento. Lo dudoso lo pregunta siempre, y todo se deshace.");
    if (!P.log.empty()) {
        ImGui::BeginDisabled(P.running || P.thinking);
        if (ImGui::Button("Borrar la conversación")) P.log.clear(), P.talk.forget(), P.hasPending = false, P.question = 0;
        ImGui::EndDisabled();
    }
    if (!platform::kIsWeb) {
        ImGui::Separator();
        bool model = app.settings_.producerEngine == 1;
        if (ui::checkbox("Ayudarse de un modelo de este ordenador", &model)) app.settings_.producerEngine = model, save();
        dimText("Solo si ya tienes uno (Ollama, llama.cpp, LM Studio). Se le pregunta lo que el asistente no entiende, y lo que proponga se confirma siempre. Recibe tu frase y los nombres de las pistas, nunca audio, y no sale nada a internet.");
        if (model) {
            ImGui::SetNextItemWidth(330 * s);
            if (inputText("##direccion", &app.settings_.llmUrl, "http://127.0.0.1:11434")) P.llmStatus.clear();
            if (ImGui::IsItemDeactivatedAfterEdit()) save();
            ImGui::SetNextItemWidth(230 * s);
            if (P.models.empty()) {
                inputText("##modelo", &app.settings_.llmModel, "Nombre del modelo");
                if (ImGui::IsItemDeactivatedAfterEdit()) save();
            } else if (beginCombo("##modelo", app.settings_.llmModel.c_str())) {
                for (const std::string& m : P.models)
                    if (ImGui::Selectable(m.c_str(), m == app.settings_.llmModel)) app.settings_.llmModel = m, save();
                ImGui::EndCombo();
            }
            ImGui::SameLine();
            ImGui::BeginDisabled(P.testing);
            if (ImGui::Button("Probar", ImVec2(-1, 0))) app.producerTestModel();
            ImGui::EndDisabled();
            if (!P.llmStatus.empty()) {
                ImGui::PushStyleColor(ImGuiCol_Text, vec(P.llmStatusColor ? P.llmStatusColor : kText2));
                ImGui::TextUnformatted(P.llmStatus.c_str());
                ImGui::PopStyleColor();
            }
        }
    }
    ImGui::PopTextWrapPos();
}

}  // namespace

void drawProducer(App& app) {
    auto& P = app.producer_;
    const float s = app.uiScale();
    if (!beginTool("SURGE PRODUCER###producer", &app.showProducer_, ImVec2(620 * s, 660 * s), Icon::Spark)) return ImGui::End();
    if (P.inSong != app.hasProject_) P.inSong = app.hasProject_, P.front = 3;
    // Con una pregunta o un menú delante no le quita el sitio: se cerraría.
    const bool asking = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup);
    if (P.front > 0 && !asking) --P.front, ImGui::SetWindowFocus(), P.focusInput = true;
    const float width = ImGui::GetContentRegionAvail().x;
    // En el teléfono, escribiendo, lo de arriba se quita: queda la conversación, y el cuadro encima del teclado.
    const bool ph = phone::on(), typing = ph && phone::state().in.keyboard > 0;
    bool listen = false;
    if (!typing) {   // cabecera
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 p = ImGui::GetCursorScreenPos();
        orb(dl, ImVec2(p.x + 21 * s, p.y + 21 * s), 17 * s, P.thinking || P.running);
        ImGui::SetCursorScreenPos(ImVec2(p.x + 50 * s, p.y + 3 * s));
        ImGui::PushFont(fonts().semibold);
        ImGui::TextUnformatted(app.hasProject_ ? "¿Qué hacemos con la canción?" : "¿Qué hacemos?");
        ImGui::PopFont();
        const bool wide = width >= 520 * s;
        const float bh = tap(32 * s), top = p.y + (phone::touch() ? 0 : 5) * s;
        const float listenW = !app.hasProject_ || ph ? 0.0f : wide ? buttonWidth("Escuchar la canción") + 26 * s : 32 * s;
        ImGui::SetCursorScreenPos(ImVec2(p.x + 50 * s, p.y + 22 * s));
        ImGui::TextDisabled("%s", fitText(ph ? "Nada sale de este teléfono." : platform::kIsWeb ? "Dímelo como te salga. No sale nada de este navegador." : "Dímelo como te salga. Todo se queda en tu ordenador.", width - 68 * s - bh - listenW).c_str());
        if (app.hasProject_ && !ph) {
            const ImVec2 q(p.x + width - bh - 8 * s - listenW, top);
            ImGui::SetCursorScreenPos(q);
            ImGui::BeginDisabled(P.running || P.thinking || app.project_.contentEnd() <= 0);
            if (ImGui::Button("##escuchar", ImVec2(listenW, bh))) listen = true;
            ImGui::SetItemTooltip("Oye la canción entera, te dice qué está bien y qué no, y lo arregla si quieres");
            ImGui::EndDisabled();
            drawIcon(dl, Icon::Wave, ImVec2(q.x + 16 * s, q.y + bh * 0.5f), 17 * s, col(P.running ? kTextOff : kVioletHi));
            if (wide) dl->AddText(ImVec2(q.x + 30 * s, q.y + bh * 0.5f - ImGui::GetTextLineHeight() / 2), col(P.running ? kTextOff : kText), "Escuchar la canción");
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x + width - bh, top));
        if (iconButton("##opciones", Icon::Gear, bh, false, false, "Cómo trabaja el asistente")) ImGui::OpenPopup("opciones");
        if (ImGui::BeginPopup("opciones")) {
            options(app, s);
            ImGui::EndPopup();
        }
        ImGui::SetCursorScreenPos(ImVec2(p.x, p.y + 48 * s));
    }

    // Lo que se escribe crece con el texto, hasta cinco líneas.
    const ImVec2 pad(14 * s, (phone::touch() ? 14.5f : 9.0f) * s);
    const float send = width < 420 * s ? 44 * s : 104 * s, inputW = width - send - 8 * s;
    const float textH = ImGui::CalcTextSize(P.input.empty() ? "A" : P.input.c_str(), nullptr, false, inputW - 2 * pad.x - 8 * s).y;
    const float inputH = std::clamp(textH, ImGui::GetTextLineHeight(), ImGui::GetTextLineHeight() * 5) + 2 * pad.y;
    const bool working = P.thinking || P.running;
    const bool hear = ph && !typing && !working && app.hasProject_ && app.project_.contentEnd() > 0;   // «Escuchar la canción», siempre al alcance del pulgar
    const float below = inputH + ImGui::GetStyle().ItemSpacing.y + (working ? ImGui::GetFrameHeightWithSpacing() : 0) + (hear ? 44 * s + ImGui::GetStyle().ItemSpacing.y : 0);

    std::string ask = listen ? "Escucha la canción y dime qué mejorarías" : "";
    ImGui::BeginChild("##conversacion", ImVec2(0, -below), ImGuiChildFlags_Borders);
    if (P.log.empty()) {
        ImGui::TextDisabled("Prueba con una de estas:");
        ImGui::Dummy(ImVec2(0, 2 * s));
        std::vector<lang::Option> o;
        for (const std::string& x : lang::examples(app.producerContext())) o.push_back({x, x});
        if (const int k = pills(o, ImGui::GetContentRegionAvail().x, s); k >= 0) ask = o[size_t(k)].request;
    }
    for (size_t i = 0; i < P.log.size(); ++i) bubble(app, P.log[i], i + 1 == P.log.size() || (i + 2 == P.log.size() && !P.log.back().user && P.log.back().options.empty()), s, ask);
    if (P.scrollDown > 0) ImGui::SetScrollHereY(1.0f), --P.scrollDown;
    ImGui::EndChild();

    if (working) {
        const auto jobs = app.jobs_.active();
        const std::string what = P.thinking ? "Preguntando al modelo" : !P.whole.empty() ? P.whole : !jobs.empty() ? jobs.front().label : "Trabajando";
        // Un trabajo por tramos lleva una sola barra: la del tramo de ahora, en su trozo. Puede haber otros trabajos en marcha que no son suyos.
        const auto mine = std::find_if(jobs.begin(), jobs.end(), [&](const auto& j) { return P.whole.empty() || starts(j.label, P.whole.substr(0, P.whole.find(' ')).c_str()); });
        const double now = mine == jobs.end() ? 0 : std::clamp(double(mine->progress), 0.0, 1.0);
        const double f = P.thinking ? -1 : !P.whole.empty() ? P.from + P.part * now : jobs.empty() ? -1 : now;
        char t[160];
        std::snprintf(t, sizeof t, f > 0.005 ? "%s · %.0f %%" : "%s...", shortText(what, 90).c_str(), f * 100);
        ImGui::ProgressBar(f > 0.005 ? float(f) : float(-ImGui::GetTime()), ImVec2(-(buttonWidth("Parar") + 8 * s), 0), t);
        ImGui::SameLine(0, 8 * s);
        if (ImGui::Button("Parar", ImVec2(-1, 0))) app.producerStop();
    }

    if (hear) {
        const ImVec2 q = ImGui::GetCursorScreenPos();
        const float tw = ImGui::CalcTextSize("Escuchar la canción y decirme qué falla").x;
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 14 * s);
        if (ImGui::Button("##oirla", ImVec2(-1, 44 * s))) ask = "Escucha la canción y dime qué mejorarías";
        ImGui::PopStyleVar();
        ImDrawList* const dl = ImGui::GetWindowDrawList();
        const float x = q.x + (width - tw - 26 * s) * 0.5f;
        drawIcon(dl, Icon::Wave, ImVec2(x + 8 * s, q.y + 22 * s), 18 * s, col(kVioletHi));
        dl->AddText(ImVec2(x + 26 * s, q.y + 22 * s - ImGui::GetTextLineHeight() * 0.5f), col(kText), "Escuchar la canción y decirme qué falla");
    }

    // Entrada
    if (P.focusInput && !asking && mayFocus()) ImGui::SetKeyboardFocusHere();   // en un móvil saldría el teclado sin pedirlo
    P.focusInput = P.focusInput && asking && mayFocus();
    bool space = false;
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, pad);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12 * s);
    const bool enter = inputPhrase("##peticion", &P.input, ImVec2(inputW, inputH), P.hasPending ? "Enter para hacerlo, o dime qué cambio" : width < 420 * s ? "Sube la voz, ponle eco..." : "Sube la voz, hazme un trap triste, ponle eco...", &space, true);
    ImGui::PopStyleVar(2);
    if (ImGui::IsItemActive()) P.hands = true;
    if (space) app.togglePlay();
    ImGui::SameLine(0, 8 * s);
    ImGui::BeginDisabled(P.input.empty() && !P.hasPending);
    const ImVec2 arrow = ImGui::GetCursorScreenPos();
    const bool click = primaryButton(ph ? "##enviar" : width < 420 * s ? "»##enviar" : P.input.empty() && P.hasPending ? "Hacerlo##enviar" : "Enviar##enviar", ImVec2(-1, inputH));
    ImGui::EndDisabled();
    if (ph) drawIcon(ImGui::GetWindowDrawList(), Icon::Up, ImVec2(arrow.x + ImGui::GetItemRectSize().x * 0.5f, arrow.y + inputH * 0.5f), 18 * s, col(textOnAccent(), P.input.empty() && !P.hasPending ? 0.4f : 1.0f));
    if (enter || click || std::exchange(P.sendInput, false)) {
        if (!P.input.empty()) ask = P.input, P.input.clear();
        else if (P.hasPending) ask = "\x01";
    }
    if (!ask.empty()) P.focusInput = true;
    if (ask == "\x01") app.producerExecute();
    else if (ask == "\x02") app.producerDrop();
    else if (ask == "\x03") app.producerAsk("deshaz");
    else if (!ask.empty() && ask[0] == '\x04') app.producerFix(std::atoi(ask.c_str() + 1), std::atoi(ask.c_str() + ask.find(' ')));
    else if (!ask.empty() && ask[0] == '\x05') app.producerChoose(std::atoi(ask.c_str() + 1), std::atoi(ask.c_str() + ask.find(' ')));
    else if (!ask.empty()) app.producerAsk(ask);
    ImGui::End();
}

}  // namespace surge
