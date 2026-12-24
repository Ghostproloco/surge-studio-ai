// Ventana «Audio desde enlaces»: pegar, elegir, bajar en WAV o MP3, y llevarlo a la canción o a entrenar una voz.
// Baja el trabajador de Python (surge_voice/links.py) con lo que la persona declara; aquí no se visita ninguna web.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

#include "engine/audio/media_decoder.h"
#include "imgui.h"
#include "services/export/mp3_writer.h"
#include "services/settings/settings.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/links/links_ui.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace ui;
using namespace theme;
using json = nlohmann::json;
using links::State;

// ---- Trabajos ----

static voice::WorkerResult askWorker(const voice::Paths& paths, const char* command, const json& req, const std::atomic<bool>* cancel,
                                     int timeoutMs) {
    return voice::runWorker(paths, voiceui::processRunner(), command, req, nullptr, cancel, timeoutMs);
}

std::string App::linksFolder() const {
    return settings_.linksFolder.empty() ? pathToUtf8(defaultDocumentsDirectory() / "Audio de enlaces") : settings_.linksFolder;
}

void App::linksCheck(bool online) {
    if (lt_.checking || lt_.installing || platform::kIsWeb) return;
    voiceEnsurePaths();
    std::error_code e;
    if (!fs::exists(voice::envPython(vl_.paths), e)) {  // sin entorno no hay a quién preguntar: faltan seguro
        lt_.now = links::Tools();
        lt_.now.known = true;
        return;
    }
    lt_.checking = true;
    const voice::Paths paths = vl_.paths;
    jobs_.submit("Mirando las herramientas de enlaces", [this, paths, online](Job& job) -> std::function<void()> {
        const auto r = askWorker(paths, "links-check", {{"online", online}}, &job.cancel, 90 * 1000);
        job.progress.store(1.0);
        links::Tools t = links::parseTools(r.result);
        if (!r.ok) t.known = true, t.message = r.error;
        return [this, t, online]() {
            lt_.checking = false;
            lt_.now = t;
            if (!online) return;
            lt_.askUpdate = t.update;
            if (!t.update) toast(t.ready ? "Ya tienes la última versión de la herramienta de descarga." : t.message, kText2, 6);
        };
    }, [this](const std::string& why) {
        lt_.checking = false;
        lt_.now.known = true;
        lt_.now.message = why;
    });
}

void App::linksInstall(bool update) {
    if (vl_.installing) return void(toast("Se está instalando el motor de voz: espera a que acabe.", kYellow, 6));   // van en el mismo Python
    if (lt_.checking || lt_.installing || lk_.getting || va_.links.getting || platform::kIsWeb) return;
    voiceEnsurePaths();
    lt_.installing = true;
    lt_.error.clear();
    lt_.prog = std::make_shared<VoiceProgress>();
    const auto prog = lt_.prog;
    const voice::Paths paths = vl_.paths;
    const voice::PythonFound known = vl_.python;
    const links::Tools now = lt_.now;
    jobs_.submit(update ? "Actualizando la descarga de enlaces" : "Instalando la descarga de enlaces",
                 [this, prog, paths, known, now, update](Job& job) -> std::function<void()> {
        auto say = [&](const std::string& text, double v) {
            std::lock_guard<std::mutex> lk(prog->m);
            prog->text = text;
            prog->frac = v;
            job.progress.store(v);
        };
        const voice::LineSink line = [&](const std::string& l) {
            std::lock_guard<std::mutex> lk(prog->m);
            prog->line = l;
        };
        const auto runner = voiceui::processRunner();
        std::string err;
        links::Tools t = now;
        bool ok = true;
        if (!update) {
            say("Preparando el entorno de Python", 0.05);
            const voice::PythonFound py = known.ok ? known : voice::findPython(runner, voiceEngineDirectory().parent_path());
            ok = voice::ensureEnv(paths, py, runner, line, &job.cancel, err);
            if (ok) {
                const auto r = askWorker(paths, "links-check", json::object(), &job.cancel, 90 * 1000);
                t = links::parseTools(r.result);
                ok = r.ok;
                err = r.error;
            }
        }
        if (ok && (update || !t.ready)) {
            say("Bajando las herramientas", 0.2);
            ok = voice::runEnvPython(paths, runner, update ? now.updateArgs : t.installArgs, line, &job.cancel, err);
            if (!ok && err != "Cancelado") err = "No se han podido instalar. " + err;
        }
        if (ok) {
            say("Comprobando que funcionan", 0.9);
            auto check = [&] { return links::parseTools(askWorker(paths, "links-check", {{"selftest", true}}, &job.cancel, 3 * 60 * 1000).result); };
            t = check();
            if (!t.ready && update && !now.rollbackArgs.empty()) {  // la versión nueva no va aquí: se deja la de antes
                say("La nueva no funciona en este equipo: vuelvo a la anterior", 0.95);
                voice::runEnvPython(paths, runner, now.rollbackArgs, line, nullptr, err);
                t = check();
                err = "La versión nueva no funciona en este equipo. Se ha dejado la anterior.";
                ok = false;
            } else if (!t.ready) {
                ok = false;
                err = t.message.empty() ? "Las herramientas no responden." : t.message;
            }
        }
        job.progress.store(1.0);
        return [this, ok, err, t]() {
            lt_.installing = false;
            voiceRefreshInstall();   // va en el mismo Python: si hubo que hacerlo de nuevo, el motor de voz se ha ido con él
            if (t.known) lt_.now = t;
            lt_.error = ok || err == "Cancelado" ? std::string() : err;
            if (ok) toast("Listo: ya puedes traer audio desde enlaces.", kGreen, 6);
        };
    }, [this](const std::string& why) { lt_.installing = false, lt_.error = why; });
}

void App::linksLook(LinksUi& lk) {
    const size_t from = lk.text.find_first_not_of(" \t\r\n");
    if (from == std::string::npos || !lt_.now.ready) return;
    const std::string text = lk.text, batch = "p" + std::to_string(++lk.batch);
    lk.text.clear();
    lk.list.refused.clear();
    lk.list.repeated = 0;
    if (lk.list.count(State::Done) > 0) lk.rights.confirmed = false;  // cada tanda se declara
    ++lk.looking;
    const voice::Paths paths = vl_.paths;
    const auto inbox = lk.inbox;
    LinksUi* const self = &lk;  // vive lo mismo que la aplicación
    jobs_.submit("Mirando los enlaces", [=, this](Job& job) -> std::function<void()> {
        const auto r = voice::runWorker(paths, voiceui::processRunner(), "links-info", {{"text", text}},
                                        [&](const voice::WorkerEvent& ev) {
                                            if (ev.event == "progress") return void(job.progress.store(ev.value));
                                            std::lock_guard<std::mutex> lk(inbox->m);
                                            inbox->events.emplace_back(batch, ev.data);
                                        },
                                        &job.cancel, 0);
        job.progress.store(1.0);
        return [this, self, r, batch, inbox]() {
            if (self->inbox != inbox) return;   // se ha cambiado de voz mientras tanto
            linksTick(*self);  // lo último que haya llegado, antes de cerrar la tanda
            --self->looking;
            self->list.finishLook(batch, r.error, r.cancelled);
            if (!r.ok && !r.cancelled) self->error = r.error;
        };
    }, [self, batch, inbox](const std::string& why) {
        if (self->inbox != inbox) return;
        self->looking = std::max(0, self->looking - 1);
        self->list.finishLook(batch, why, false);
        self->error = why;
    });
}

void App::linksGet(LinksUi& lk, const std::vector<std::string>& ids) {
    if (lk.getting || ids.empty() || !lk.rights.ok() || !lt_.now.ready) return;
    const std::string stop = pathToUtf8(vl_.paths.tmp / ("enlaces_" + newId() + ".parar"));
    const json req = lk.list.request(ids, lk.rights, linksFolder(), settings_.linksMaxMinutes, stop);
    if (req["links"].empty()) return;
    lk.getting = true;
    lk.stopFile = stop;
    lk.stopAt = -1;
    lk.kill = std::make_shared<std::atomic<bool>>(false);
    lk.error.clear();
    const voice::Paths paths = vl_.paths;
    const auto inbox = lk.inbox;
    const auto kill = lk.kill;
    LinksUi* const self = &lk;
    jobs_.submit("Bajando audio de enlaces", [=, this](Job& job) -> std::function<void()> {
        const auto r = voice::runWorker(paths, voiceui::processRunner(), "links-get", req,
                                        [&](const voice::WorkerEvent& ev) {
                                            if (ev.event == "progress") job.progress.store(ev.value);
                                            // Cancelar desde la barra de tareas: por las buenas, para no dejar restos.
                                            if (job.cancel.load()) std::ofstream(pathFromUtf8(stop)).flush();
                                            std::lock_guard<std::mutex> lk(inbox->m);
                                            inbox->events.emplace_back(std::string(), ev.data);
                                        },
                                        kill.get(), 0);
        std::error_code e;
        fs::remove(pathFromUtf8(stop), e);
        job.progress.store(1.0);
        return [this, self, r]() {
            linksTick(*self);
            self->getting = false;
            self->stopAt = -1;
            self->list.finishGet(r.error, r.cancelled);
            if (!r.ok && !r.cancelled) self->error = r.error;
            const int n = r.ok ? r.result.value("done", 0) : 0;
            if (n > 0) toast(n == 1 ? "Audio bajado" : std::to_string(n) + " audios bajados", kGreen, 6);
        };
    }, [self](const std::string& why) {
        self->getting = false;
        self->stopAt = -1;
        self->list.finishGet(why, false);
        self->error = why;
    });
}

// id vacío = todo. El trabajador recoge sus restos y para; si no contesta en unos segundos, se cierra a la fuerza.
void App::linksCancel(LinksUi& lk, const std::string& id) {
    if (!lk.getting || lk.stopFile.empty()) return;
    if (id.empty()) {
        std::ofstream(pathFromUtf8(lk.stopFile), std::ios::trunc).flush();
        lk.stopAt = ImGui::GetTime();
    } else if (lk.stopAt < 0) {
        std::ofstream(pathFromUtf8(lk.stopFile), std::ios::app) << id << "\n";
        lk.gone.insert(id);
    }
}

void App::linksToMp3(LinksUi& lk, const std::string& id) {
    const links::Link* l = lk.list.find(id);
    if (!l || l->path.empty() || lk.toMp3.count(id)) return;
    lk.toMp3.insert(id);
    const std::string wav = l->path, title = l->title;
    const int rate = l->sampleRate;
    LinksUi* const self = &lk;
    jobs_.submit("Pasando a MP3", [=, this](Job& job) -> std::function<void()> {
        std::string err;
        const fs::path from = pathFromUtf8(wav);
        fs::path to = from;
        to.replace_extension(".mp3");
        std::error_code e;
        for (int n = 2; fs::exists(to, e); ++n) to = from.parent_path() / pathFromUtf8(pathToUtf8(from.stem()) + " (" + std::to_string(n) + ").mp3");
        const auto buf = decodeMedia(from, rate, err);
        Mp3Options opt;
        opt.title = title;
        const bool ok = buf && writeMp3(to, *buf, opt, err);
        if (ok) fs::remove(from, e);  // el original sigue ahí: el WAV se puede volver a sacar sin bajarlo otra vez
        job.progress.store(1.0);
        return [this, self, id, ok, err, to]() {
            self->toMp3.erase(id);
            if (links::Link* l = self->list.find(id); l && ok) l->mp3 = pathToUtf8(to), l->path.clear();
            if (!ok) toast("No se ha podido hacer el MP3: " + err + " El WAV está en la carpeta.", kYellow, 8);
        };
    }, [self, id](const std::string&) { self->toMp3.erase(id); });
}

void App::linksTick(LinksUi& lk) {
    std::vector<std::pair<std::string, json>> events;
    {
        std::lock_guard<std::mutex> hold(lk.inbox->m);
        events.swap(lk.inbox->events);
    }
    for (const auto& [batch, ev] : events) {
        if (!lk.list.apply(ev, batch)) continue;
        if (ev.value("event", "") == "item" && ev.value("state", "") == "done" && lk.wantMp3) linksToMp3(lk, ev.value("id", ""));
    }
    if (lk.stopAt >= 0 && ImGui::GetTime() - lk.stopAt > 4 && lk.kill) lk.kill->store(true);
    for (auto it = lk.gone.begin(); it != lk.gone.end();) {
        const links::Link* l = lk.list.find(*it);
        if (l && l->busy()) { ++it; continue; }
        if (l && l->state == State::Cancelled) lk.list.remove(*it);
        it = lk.gone.erase(it);
    }
}

void App::linksTake(LinksUi& lk) {
    if (lk.take.empty()) return;
    if (lk.take[0] == '-') lk.list.remove(lk.take.substr(1));
    else lk.list.takeChosen(lk.take);
    lk.take.clear();
}

namespace linksui {

using voiceui::note;

// En la misma línea, pegado a la derecha.
static void alignRight(float width) {
    ImGui::SameLine();
    const float room = ImGui::GetContentRegionAvail().x - width;
    if (room > 0) ImGui::SetCursorPosX(ImGui::GetCursorPosX() + room);
}

void notice(App& app) {
    const float s = app.uiScale(), pad = 11 * s, w = ImGui::GetContentRegionAvail().x;
    static const char* kText1 = "Solo vídeos tuyos o con permiso.";
    static const char* kMore =
        "YouTube no deja descargar vídeos con otros programas, salvo que lo autoricen por escrito YouTube y, si toca, quien tiene "
        "los derechos. Si el vídeo es tuyo, también puedes bajarlo en YouTube Studio (Contenido, los tres puntos del vídeo, "
        "Descargar) y añadirlo aquí como archivo.";
    const float tw = w - 2 * pad - 24 * s, lh = ImGui::GetTextLineHeight();
    const float h = 2 * pad + lh + 4 * s + ImGui::CalcTextSize(kMore, nullptr, false, tw).y;
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, col(kYellow, 0.07f), 10 * s);
    dl->AddRect(a, b, col(kYellow, 0.28f), 10 * s);
    drawIcon(dl, Icon::Warning, ImVec2(a.x + pad + 7 * s, a.y + pad + lh * 0.5f), 15 * s, col(kYellow));
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(a.x + pad + 24 * s, a.y + pad), col(kText), kText1);
    ImGui::PopFont();
    dl->AddText(ImGui::GetFont(), ImGui::GetFontSize(), ImVec2(a.x + pad + 24 * s, a.y + pad + lh + 4 * s), col(kText2), kMore, nullptr, tw);
    ImGui::Dummy(ImVec2(w, h));
}

bool toolsReady(App& app) {
    auto& lt = app.lt_;
    const float s = app.uiScale();
    if (!lt.now.known && !lt.checking && !lt.installing) app.linksCheck();
    if (lt.now.ready && !lt.installing) return true;
    if (lt.installing && lt.prog) {
        std::lock_guard<std::mutex> g(lt.prog->m);
        voiceui::progress(lt.prog->text, lt.prog->frac, lt.prog->line);
        return false;
    }
    if (!lt.now.known) {
        ImGui::TextDisabled("Mirando si están las herramientas...");
        return false;
    }
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Falta un paso, solo la primera vez");
    ImGui::PopFont();
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted("Para traer audio desde enlaces hacen falta unas herramientas gratuitas (yt-dlp, Deno y PyAV). Se bajan unos 91 MB de "
                           "la web oficial de Python y ocupan 240 MB. Tu audio no se envía a ningún sitio.");
    ImGui::PopTextWrapPos();
    if (!lt.error.empty()) note(kRed, lt.error);
    ImGui::Spacing();
    if (primaryButton("Instalar las herramientas", ImVec2(240 * s, 34 * s))) app.linksInstall(false);
    return false;
}

void pasteBox(App& app, App::LinksUi& lk) {
    const float s = app.uiScale(), gap = 8 * s, bw = 132 * s, h = 74 * s;
    const bool narrow = ImGui::GetContentRegionAvail().x < 420 * s;
    const float w = narrow ? -FLT_MIN : ImGui::GetContentRegionAvail().x - bw - gap;
    inputMultiline("##enlaces", &lk.text, ImVec2(w, h), "Pega aquí uno o varios enlaces:\nvídeos sueltos o listas, uno por línea.");
    const bool typed = lk.text.find_first_not_of(" \t\r\n") != std::string::npos;
    if (!narrow) ImGui::SameLine(0, gap);
    ImGui::BeginGroup();
    const float bh = narrow ? 32 * s : (h - gap) * 0.5f;
    if (primaryButton("Pegar enlaces", ImVec2(bw, bh))) {
        if (const char* clip = ImGui::GetClipboardText(); clip && *clip) {
            lk.text += (lk.text.empty() ? "" : "\n") + std::string(clip);
            app.linksLook(lk);
        } else {
            app.toast("No hay ningún enlace copiado.", kYellow, 4);
        }
    }
    if (narrow) ImGui::SameLine(0, gap);
    ImGui::BeginDisabled(!typed);
    if (ImGui::Button("Añadir", ImVec2(bw, bh))) app.linksLook(lk);
    ImGui::EndDisabled();
    ImGui::EndGroup();
}

void remarks(const links::List& l) {
    if (l.repeated > 0)
        ImGui::TextDisabled("%s", l.repeated == 1 ? "Había un enlace repetido: sale una sola vez." : ("Había " + std::to_string(l.repeated) + " enlaces repetidos: salen una sola vez.").c_str());
    for (const auto& r : l.refused) note(kYellow, (r.text.empty() ? "" : "«" + r.text + "»: ") + r.why);
}

Row rowOf(const links::Link& l) {
    Row r;
    r.id = l.id;
    r.title = l.title.empty() ? l.url : printable(l.title);
    r.line = links::stateText(l);
    r.audio = !l.path.empty() ? l.path : l.mp3;
    r.busy = l.busy() && l.state != State::Waiting;
    r.waiting = l.state == State::Waiting;
    r.bad = l.state == State::Failed;
    r.done = l.state == State::Done;
    if (l.state == State::Downloading || l.state == State::Converting) r.bar = l.state == State::Converting ? 1.0 : l.value;
    r.tip = l.url;
    for (const auto& w : l.warnings) r.tip += "\n" + w;
    r.warn = r.done && !l.warnings.empty();  // dañado, en silencio, más corto de lo que decía la web...
    if (r.warn) r.line = links::mmss(l.seconds) + " · " + l.warnings[0];
    return r;
}

void row(App& app, const Row& r, float room, const std::function<void(float)>& buttons) {
    const float s = app.uiScale(), h = 50 * s, w = ImGui::GetContentRegionAvail().x, round = 10 * s;
    ImGui::PushID(r.id.c_str());
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    const bool hovered = ImGui::IsMouseHoveringRect(a, b) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool on = !r.audio.empty() && app.previewPath_ == r.audio && app.engine_.previewActive();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, on ? col(kViolet, 0.18f) : col(kText, hovered ? 0.065f : 0.04f), round);
    // Botón redondo: oír, o el estado mientras no se puede.
    const float d = 30 * s;
    const ImVec2 c(a.x + 11 * s + d * 0.5f, a.y + h * 0.5f);
    if (!r.audio.empty()) {
        ImGui::SetCursorScreenPos(ImVec2(c.x - d * 0.5f, c.y - d * 0.5f));
        if (ImGui::InvisibleButton("##oir", ImVec2(d, d))) on ? app.stopPreview() : app.previewFile(r.audio);
        const float hv = fx::hoverOf(ImGui::GetItemID());
        ImGui::SetItemTooltip("%s", on ? "Parar" : "Oír");
        dl->AddCircleFilled(c, d * 0.5f, col(kViolet, 0.22f + 0.4f * hv + (on ? 0.3f : 0.0f)));
        drawIcon(dl, on ? Icon::Stop : Icon::Play, c, 14 * s, col(kText));
    } else if (r.busy) {
        const float t = app.reducedMotion() ? 0.0f : float(std::fmod(ImGui::GetTime() * 5.0, 6.2831853));
        dl->PathArcTo(c, d * 0.32f, t, t + 4.2f, 24);
        dl->PathStroke(col(kVioletHi), 0, 2.4f * s);
    } else if (r.waiting) {
        for (int i = -1; i <= 1; ++i) dl->AddCircleFilled(ImVec2(c.x + i * 6 * s, c.y), 1.8f * s, col(kTextOff));
    } else {
        drawIcon(dl, r.bad ? Icon::Warning : Icon::Wave, c, 18 * s, col(r.bad ? kYellow : kText2));
    }
    const float x = a.x + 22 * s + d, tw = b.x - x - room - 14 * s, lh = ImGui::GetTextLineHeight();
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(x, a.y + 7 * s), col(kText), fitText(r.title.c_str(), tw).c_str());
    ImGui::PopFont();
    dl->AddText(ImVec2(x, a.y + 9 * s + lh), col(r.bad || r.warn ? kYellow : r.done ? kGreen : kText2), fitText(r.line.c_str(), tw).c_str());
    if (tw > 0) {
        ImGui::SetCursorScreenPos(ImVec2(x, a.y));
        ImGui::Dummy(ImVec2(tw, h));  // sin identificador: no se ilumina, porque no se pulsa
        const std::string tip = (r.bad ? r.line + (r.tip.empty() ? "" : "\n") : std::string()) + r.tip;
        if (!tip.empty() && ImGui::BeginItemTooltip()) {
            ImGui::PushTextWrapPos(460 * s);
            ImGui::TextUnformatted(tip.c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    if (r.bar >= 0) {
        const float y = b.y - 5 * s, x1 = b.x - 12 * s;
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x1, y + 3 * s), col(kText, 0.10f), 2 * s);
        const float e = x + (x1 - x) * float(r.bar);
        if (e > x + 3 * s) dl->AddRectFilledMultiColor(ImVec2(x, y), ImVec2(e, y + 3 * s), col(kViolet), col(kCyan), col(kCyan), col(kViolet));
    }
    const float bh = 28 * s;
    ImGui::SetCursorScreenPos(ImVec2(b.x - room - 9 * s, a.y + (h - bh) * 0.5f));
    ImGui::BeginGroup();
    buttons(bh);
    ImGui::EndGroup();
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
}

void videoPicker(App& app, App::LinksUi& lk, links::Link& l) {
    const float s = app.uiScale();
    int n = 0, can = 0;
    for (const auto& v : l.videos) can += v.available, n += v.available && v.chosen;
    ImGui::PushID(l.id.c_str());
    ImGui::Indent(20 * s);
    if (ui::smallButton(n == can ? "Ninguno" : "Todos"))
        for (auto& v : l.videos) v.chosen = v.available && n != can;
    ImGui::SameLine();
    ImGui::TextDisabled("%d de %d elegidos", n, int(l.videos.size()));
    const float rows = std::min(7.0f, float(l.videos.size()));
    if (ImGui::BeginChild("##videos", ImVec2(0, rows * ImGui::GetFrameHeightWithSpacing() + 8 * s), ImGuiChildFlags_Borders)) {
        for (size_t i = 0; i < l.videos.size(); ++i) {
            auto& v = l.videos[i];
            ImGui::PushID(int(i));
            ImGui::BeginDisabled(!v.available);
            ui::checkbox("##si", &v.chosen);
            ImGui::SameLine();
            const std::string right = v.available ? (v.seconds > 0 ? links::mmss(v.seconds) : std::string()) : v.reason;
            const float rw = ImGui::CalcTextSize(right.c_str()).x;
            ImGui::TextUnformatted(fitText(printable(v.title).c_str(), ImGui::GetContentRegionAvail().x - rw - 14 * s).c_str());
            alignRight(rw);
            ImGui::TextDisabled("%s", right.c_str());
            ImGui::EndDisabled();
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
    ImGui::BeginDisabled(n == 0);
    const std::string add = n == 1 ? "Añadir el elegido" : "Añadir los " + std::to_string(n) + " elegidos";
    if (ImGui::Button(add.c_str())) lk.take = l.id;
    ImGui::EndDisabled();
    ImGui::Unindent(20 * s);
    ImGui::PopID();
}

static void linkRow(App& app, links::Link& l) {
    auto& lk = app.lk_;
    const float s = app.uiScale();
    Row r = rowOf(l);
    if (lk.toMp3.count(l.id)) r.line = "Pasando a MP3...", r.busy = true, r.audio.clear();
    else if (!l.mp3.empty()) r.line += " · MP3";
    const bool done = l.state == State::Done && !lk.toMp3.count(l.id), retry = l.state == State::Failed && l.retry != "no" && !lk.getting;
    const float room = (done ? 34 * s * 3 + 98 * s : retry ? 104 * s + 34 * s : 34 * s);
    const std::string file = r.audio;
    row(app, r, room, [&](float bh) {
        if (done) {
            if (ImGui::Button("A la canción", ImVec2(98 * s, bh))) app.onDropFiles({file});
            ImGui::SetItemTooltip("Lo pone en una pista nueva, donde está el cursor.");
            ImGui::SameLine(0, 6 * s);
            if (iconButton("voz", Icon::Mic, bh, false, false, "Usarlo para entrenar una voz")) app.voiceAutoAddLinks({&l});
            ImGui::SameLine(0, 6 * s);
            if (iconButton("carpeta", Icon::Folder, bh, false, false, "Abrir la carpeta")) platform::revealInFileManager(file);
            ImGui::SameLine(0, 6 * s);
        } else if (retry) {
            if (l.retry == "update") {
                if (ImGui::Button("Actualizar", ImVec2(98 * s, bh))) app.linksCheck(true);
                ImGui::SetItemTooltip("La web ha cambiado: hace falta una versión nueva de la herramienta de descarga.");
            } else if (ImGui::Button("Reintentar", ImVec2(98 * s, bh))) {
                if (lk.rights.ok()) app.linksGet(lk, {l.id});
                else app.toast("Primero di abajo por qué puedes usar ese audio.", kYellow, 5);
            }
            ImGui::SameLine(0, 6 * s);
        }
        const bool running = l.state == State::Waiting || l.state == State::Downloading || l.state == State::Converting;
        if (iconButton("quitar", Icon::Cross, bh, false, l.state == State::Looking, running ? "Cancelar este" : "Quitar de la lista. Los archivos no se borran."))
            running ? app.linksCancel(lk, l.id) : void(lk.take = "-" + l.id);
    });
    if (l.isList()) videoPicker(app, lk, l);
}

static void rightsAndFormat(App& app) {
    auto& lk = app.lk_;
    const float s = app.uiScale();
    auto save = [&] {
        std::string err;
        saveSettings(app.settings_, err);
    };
    voiceui::title("¿Por qué puedes usarlo?");
    const char* why[] = {"Es mío", "Tengo permiso por escrito", "Su licencia lo permite"};
    segmented("motivo", &lk.rights.basis, why, 3);
    ui::checkbox("Confirmo que es verdad. Se guarda junto al audio.", &lk.rights.confirmed);
    ImGui::Spacing();
    std::string noMp3;
    const bool mp3 = mp3Available(&noMp3);
    const char* formats[] = {"WAV", "MP3"};
    int f = app.settings_.linksMp3 && mp3 ? 1 : 0;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted("Formato");
    ImGui::SameLine();
    ImGui::BeginDisabled(!mp3);
    if (segmented("formato", &f, formats, 2, 150 * s)) app.settings_.linksMp3 = f == 1, save();
    ImGui::EndDisabled();
    if (!mp3) ImGui::SetItemTooltip("%s", noMp3.c_str());
    ImGui::SameLine(0, 18 * s);
    ImGui::AlignTextToFramePadding();
    ImGui::TextDisabled("Carpeta");
    ImGui::SameLine();
    const std::string folder = app.linksFolder();
    const float cw = 82 * s;
    ImGui::TextUnformatted(fitPath(folder, ImGui::GetContentRegionAvail().x - cw - 10 * s).c_str());
    ImGui::SetItemTooltip("%s", folder.c_str());
    alignRight(cw);
    if (ImGui::Button("Cambiar", ImVec2(cw, 0))) {
        const auto res = platform::pickFolder("Carpeta para el audio de los enlaces", folder);
        if (res.accepted && !res.paths.empty()) app.settings_.linksFolder = res.paths[0], save();
        if (!res.available) app.toast("No hay ventana para elegir carpeta en este sistema.", kYellow, 5);
    }
}

void window(App& app) {
    auto& lk = app.lk_;
    const float s = app.uiScale();
    if (!beginTool("Audio desde enlaces###enlaces", &app.showLinks_, ImVec2(760 * s, 680 * s), Icon::Download)) {
        ImGui::End();
        return;
    }
    if (platform::kIsWeb) {
        note(kText2, "Esto funciona en la app de escritorio: el navegador no deja bajar audio de otras webs.");
        ImGui::End();
        return;
    }
    notice(app);
    ImGui::Spacing();
    if (!toolsReady(app)) {
        ImGui::End();
        return;
    }
    pasteBox(app, lk);
    remarks(lk.list);
    if (!lk.error.empty()) note(kRed, lk.error);
    ImGui::Spacing();
    const auto ids = lk.list.pending();
    const float foot = lk.list.links.empty() ? 0 : (lk.footH > 0 ? lk.footH : 170 * s) + 14 * s;
    if (ImGui::BeginChild("##lista", ImVec2(0, std::max(90 * s, ImGui::GetContentRegionAvail().y - foot)))) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 6 * s));
        for (auto& l : lk.list.links) linkRow(app, l);
        ImGui::PopStyleVar();
        if (lk.list.links.empty() && !lk.looking) {
            const ImVec2 a = ImGui::GetCursorScreenPos(), z = ImGui::GetContentRegionAvail();
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const char* t = "Aquí aparecerán los vídeos, con su título y lo que duran.";
            const float tw = ImGui::CalcTextSize(t).x;
            drawIcon(dl, Icon::Wave, ImVec2(a.x + z.x * 0.5f, a.y + z.y * 0.38f), 34 * s, col(kTextOff));
            dl->AddText(ImVec2(a.x + (z.x - tw) * 0.5f, a.y + z.y * 0.38f + 32 * s), col(kText2), t);
        }
    }
    ImGui::EndChild();
    if (!lk.list.links.empty()) {
        ImGui::Spacing();
        ImGui::BeginGroup();
        if (!lk.getting && !ids.empty()) rightsAndFormat(app), ImGui::Spacing();
        const float bh = 38 * s;
        if (lk.getting) {
            std::string t = lk.list.stage.empty() ? "Empezando..." : lk.list.stage;
            if (lk.list.eta >= 0) t += " · faltan " + links::roughTime(lk.list.eta);
            voiceui::progress(t, lk.list.value);
            if (ImGui::Button(lk.stopAt >= 0 ? "Parando..." : "Cancelar todo")) app.linksCancel(lk, {});
        } else {
            const bool ready = !ids.empty() && lk.rights.ok();
            const std::string what = app.settings_.linksMp3 && mp3Available() ? "MP3" : "WAV";
            if (!ids.empty()) {
                const std::string label = "Bajar " + std::string(ids.size() == 1 ? "" : std::to_string(ids.size()) + " ") + "en " + what;
                ImGui::BeginDisabled(!ready);
                if (primaryButton(label.c_str(), ImVec2(-FLT_MIN, bh))) {
                    lk.wantMp3 = what == "MP3";
                    app.linksGet(lk, ids);
                }
                ImGui::EndDisabled();
                if (!ready && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled)) ImGui::SetTooltip("Antes di por qué puedes usarlo y confírmalo.");
            }
            // Lo ya bajado, todo de una vez: a entrenar una voz o a la canción.
            std::vector<const links::Link*> have;
            for (const links::Link& l : lk.list.links)
                if (l.state == State::Done && !lk.toMp3.count(l.id)) have.push_back(&l);
            if (have.size() > 1 || (ids.empty() && !have.empty())) {
                const std::string n = have.size() == 1 ? "" : " con los " + std::to_string(have.size());
                const float w = (ImGui::GetContentRegionAvail().x - 8 * s) * 0.5f;
                const std::string train = "Entrenar una voz" + n;
                if (ids.empty() ? primaryButton(train.c_str(), ImVec2(w, bh)) : ImGui::Button(train.c_str(), ImVec2(w, bh))) {
                    app.voiceAutoAddLinks(have);
                    app.showLinks_ = false;
                }
                ImGui::SetItemTooltip("Junta todo lo bajado para entrenar una voz: limpia la música o el ruido y aprende sola.");
                ImGui::SameLine(0, 8 * s);
                if (ImGui::Button(have.size() == 1 ? "Llevarlo a la canción" : "Llevarlos a la canción", ImVec2(w, bh))) {
                    std::vector<std::string> files;
                    for (const links::Link* l : have) files.push_back(l->path.empty() ? l->mp3 : l->path);
                    app.onDropFiles(files);
                    app.showLinks_ = false;
                }
                ImGui::SetItemTooltip("Cada audio en una pista nueva.");
            }
        }
        ImGui::EndGroup();
        lk.footH = ImGui::GetItemRectSize().y;
    }
    // Cambios en la lista, cuando ya no se está recorriendo.
    app.linksTake(lk);
    updateWindow(app);
    ImGui::End();
}

void updateWindow(App& app) {
    const float s = app.uiScale();
    if (app.lt_.askUpdate) ImGui::OpenPopup("Actualizar la herramienta de descarga"), app.lt_.askUpdate = false;
    if (ImGui::BeginPopupModal("Actualizar la herramienta de descarga", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        char mb[32];
        std::snprintf(mb, sizeof mb, "%.1f", app.lt_.now.updateMb);
        std::string size = mb;
        std::replace(size.begin(), size.end(), '.', ',');
        ImGui::PushTextWrapPos(420 * s);
        ImGui::Text("Hay una versión nueva. Son %s MB de la web oficial de Python. Si no funciona en este equipo, vuelvo sola a la de ahora.", size.c_str());
        ImGui::PopTextWrapPos();
        ImGui::Spacing();
        if (primaryButton("Actualizar", ImVec2(130 * s, 0))) {
            app.linksInstall(true);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (sideButton("Ahora no", 110 * s)) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

}  // namespace linksui
}  // namespace surge
