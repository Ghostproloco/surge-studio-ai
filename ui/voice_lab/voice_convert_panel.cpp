// Voice Lab, pestaña "Convertir": qué se convierte, con qué estilo y en qué tono, con una prueba de unos segundos
// para elegir de oído antes de hacer la toma entera. El trabajo lo hace el motor local (services/voice/voice_engine).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>

#include "engine/audio/media_decoder.h"
#include "services/export/wav_writer.h"
#include "services/projects/project_io.h"
#include "services/util/paths.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace surge::theme;
using namespace surge::ui;
using json = nlohmann::json;

namespace {

constexpr double kTrialSeconds = 8.0;

// Tramo del clip, sin ganancia ni fundidos (los conserva el clip nuevo).
AudioBuffer cut(const AudioBuffer& src, int64_t offset, int64_t length, int sampleRate) {
    AudioBuffer out;
    offset = std::clamp<int64_t>(offset, 0, src.frames);
    length = std::clamp<int64_t>(length, 0, src.frames - offset);
    out.allocate(int(src.channels.size()), length, sampleRate);
    for (size_t c = 0; c < src.channels.size(); ++c)
        std::copy(src.channels[c].begin() + offset, src.channels[c].begin() + offset + length, out.channels[c].begin());
    return out;
}

// Donde mas se canta: la ventana de 'want' muestras con mas energia (mirada cada cuarto de segundo).
int64_t busiest(const AudioBuffer& b, int64_t offset, int64_t length, int64_t want, int sampleRate) {
    if (length <= want) return offset;
    const int64_t hop = std::max<int64_t>(1, sampleRate / 4);
    std::vector<double> e;
    for (int64_t p = 0; p + hop <= length; p += hop) {
        double sum = 0;
        for (int64_t i = 0; i < hop; i += 4) {
            const float x = b.channel(0)[offset + p + i];
            sum += double(x) * x;
        }
        e.push_back(std::sqrt(sum));
    }
    const size_t n = size_t(want / hop);
    size_t best = 0;
    double run = 0, top = -1;
    for (size_t i = 0; i < e.size(); ++i) {
        run += e[i];
        if (i >= n) run -= e[i - n];
        if (i + 1 >= n && run > top) {
            top = run;
            best = i + 1 - n;
        }
    }
    return offset + int64_t(best) * hop;
}

std::string takesKey(const std::vector<App::VoiceTake>& takes, const voice::VoiceCard& card) {
    std::string k = card.path + "|" + std::to_string(card.range().mid);
    for (const auto& t : takes) k += "|" + t.clipId + ":" + std::to_string(t.offset) + ":" + std::to_string(t.length);
    return k;
}

}  // namespace

std::vector<App::VoiceTake> App::voiceTakes() const {
    std::vector<VoiceTake> out;
    auto add = [&](const Clip& c) {
        if (c.midi) return;
        auto item = pool_.get(c.mediaId);
        if (!item || !item->buffer) return;
        const int64_t len = std::min<int64_t>(c.length, item->buffer->frames - c.offset);
        if (len > 0) out.push_back({c.id, c.name, item->buffer, c.offset, len});
    };
    // De una voz ya convertida se vuelve a su toma original: probar otro estilo no convierte dos veces.
    auto original = [&](const Clip& c) -> const Clip& {
        const auto it = vl_.madeFrom.find(c.id);
        const Clip* o = it == vl_.madeFrom.end() ? nullptr : project_.findClip(it->second);
        return o ? *o : c;
    };
    const Clip* sel = project_.findClip(selectedClip_);
    if (vl_.scope == 0) {
        if (sel) add(original(*sel));
        return out;
    }
    const Track* t = nullptr;
    if (sel) {
        const int ti = edit::trackIndexOfClip(project_, sel->id);
        if (ti >= 0) t = &project_.tracks[size_t(ti)];
    } else {
        t = project_.findTrack(selectedTrack_);
    }
    if (t)
        for (const Clip& c : t->clips)
            if (!c.muted) add(original(c));  // las tomas que no suenan no se convierten
    std::sort(out.begin(), out.end(), [&](const VoiceTake& a, const VoiceTake& b) {
        return project_.findClip(a.clipId)->start < project_.findClip(b.clipId)->start;
    });
    return out;
}

voice::ConvertParams App::voiceParams() const {
    voice::ConvertParams p = vl_.params;
    for (const auto& c : vl_.voices) {
        if (c.path != vl_.model) continue;
        p.model = c.path;
        p.index = c.surgevoice ? std::string() : c.index;
        p.embeddedIndex = c.surgevoice && c.hasIndex();
        if (!c.rangeFromModel() && c.range().known()) p.voiceRange = voice::rangeToJson(c.range());
    }
    return p;
}

void App::voiceReadPitch() {
    const auto takes = voiceTakes();
    const voice::VoiceCard* card = voiceui::current(*this);
    if (takes.empty() || vl_.pitchBusy || !card) return;
    vl_.pitchBusy = true;
    vl_.pitchFor = takesKey(takes, *card);
    const voice::VoiceRange range = card->range();
    jobs_.submit("Escuchando el tono de la toma", [=, this](Job& job) -> std::function<void()> {
        // Con unos segundos de cada clip basta para saber en qué registro está.
        std::vector<double> notes;
        double left = 60;
        for (const auto& t : takes) {
            if (left <= 0 || job.cancel.load()) break;
            const int sr = t.buffer->sampleRate;
            const int64_t want = int64_t(std::min(left, 20.0) * sr);
            const int64_t from = busiest(*t.buffer, t.offset, t.length, want, sr);
            const int64_t len = std::min(want, t.offset + t.length - from);
            const auto sung = voice::sungNotes(*t.buffer, from, len);
            notes.insert(notes.end(), sung.begin(), sung.end());
            left -= double(len) / sr;
        }
        const voice::PitchReport rep = voice::reportPitch(std::move(notes), range);
        job.progress.store(1.0);
        return [this, rep]() {
            vl_.pitchBusy = false;
            vl_.pitch = rep;
        };
    }, [this](const std::string&) { vl_.pitchBusy = false; });
}

void App::voiceTry() {
    voiceEnsurePaths();
    const auto takes = voiceTakes();
    if (takes.empty() || vl_.trying || vl_.converting || !voiceui::convertBlocked(*this).empty()) return;
    stopPreview();
    // Desde el cursor si esta dentro del clip; si no, donde mas se canta.
    const int sr = project_.sampleRate;
    const int64_t want = int64_t(kTrialSeconds * sr);
    VoiceTake take = takes.front();
    int64_t from = -1;
    for (const auto& t : takes) {
        const Clip* c = project_.findClip(t.clipId);
        const int64_t at = engine_.position() - c->start;
        if (at > 0 && at < t.length - sr) {
            take = t;
            from = t.offset + std::min(at, std::max<int64_t>(0, t.length - want));
            break;
        }
    }
    vl_.trying = true;
    vl_.trials.clear();
    vl_.trialOn = -1;
    vl_.lastError.clear();
    vl_.trialFor = vl_.model;
    vl_.prog = std::make_shared<VoiceProgress>();
    vl_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vl_.prog;
    auto cancel = vl_.cancel;
    const voice::Paths paths = vl_.paths;
    const voice::ConvertParams base = voiceParams();
    std::vector<VoiceLab::Trial> trials;
    trials.push_back({"Original", "", base, 0, nullptr});
    if (!voice::matchPreset(base)) trials.push_back({"A tu medida", "", base, 0, nullptr});
    for (const auto& v : voice::voicePresets()) {
        voice::ConvertParams p = base;
        voice::applyPreset(v, p);
        trials.push_back({v.label, "", p, 0, nullptr});
    }
    const voice::ComputePrefs compute = voiceCompute();
    jobs_.submit("Probando la voz", [=, this](Job& job) mutable -> std::function<void()> {
        std::error_code e;
        fs::create_directories(paths.tmp, e);
        // Las pruebas de antes ya no hacen falta.
        for (auto& f : fs::directory_iterator(paths.tmp, e))
            if (pathToUtf8(f.path().filename()).rfind("prueba_", 0) == 0) {
                std::error_code e2;
                fs::remove(f.path(), e2);
            }
        const int64_t start = from >= 0 ? from : busiest(*take.buffer, take.offset, take.length, want, sr);
        const AudioBuffer part = cut(*take.buffer, start, std::min(want, take.offset + take.length - start), sr);
        const std::string id = newId();
        std::string err;
        WavWriteOptions wo;
        wo.format = WavFormat::Float32;
        std::vector<voice::ConvertItem> items;
        for (size_t i = 0; i < trials.size(); ++i) {
            trials[i].file = pathToUtf8(paths.tmp / ("prueba_" + id + "_" + std::to_string(i) + ".wav"));
            if (i > 0) items.push_back({trials[0].file, trials[i].file, &trials[i].params});
        }
        voice::WorkerResult r;
        if (!writeWav(pathFromUtf8(trials[0].file), part, wo, err)) {
            r.error = "No se pudo preparar el audio: " + err;
        } else {
            json req = voice::makeBatchRequest(paths, base, items, sr);
            voice::applyCompute(req, compute, false);
            r = voice::runWorker(paths, voiceui::processRunner(), "convert", req,
                                 [&](const voice::WorkerEvent& ev) {
                                     if (ev.event == "notice") postNotice(ev.message);
                                     if (ev.event != "progress") return;
                                     std::lock_guard<std::mutex> lk(prog->m);
                                     prog->text = ev.stage;
                                     prog->frac = ev.value;
                                     job.progress.store(ev.value);
                                     if (job.cancel.load()) cancel->store(true);
                                 },
                                 cancel.get());
        }
        std::vector<voice::Converted> got;
        if (r.ok && (!voice::parseConverted(r.result, got) || got.size() + 1 != trials.size())) {
            r.ok = false;
            r.error = "El motor no devolvió todas las pruebas";
        }
        if (r.ok)
            for (size_t i = 0; i < trials.size(); ++i) {
                if (i > 0) trials[i].transpose = got[i - 1].transpose;
                trials[i].audio = decodeMedia(pathFromUtf8(trials[i].file), sr, err);
            }
        return [this, r, trials]() {
            vl_.trying = false;
            if (!r.ok) {
                vl_.lastError = r.cancelled ? "" : r.error;
                return;
            }
            vl_.trials = trials;
            voiceTryListen(1);
        };
    }, [this](const std::string& why) { vl_.trying = false, vl_.lastError = why; });
}

void App::voiceTryListen(int index) {
    if (index < 0 || index >= int(vl_.trials.size()) || !vl_.trials[size_t(index)].audio) {
        engine_.setPreviewLoop(false);
        stopPreview();
        vl_.trialOn = -1;
        return;
    }
    const auto& t = vl_.trials[size_t(index)];
    const bool keep = vl_.trialOn >= 0 && engine_.previewActive();  // mismo punto de la frase en la otra version
    previewPath_ = t.file;
    previewKeep_.push_back(t.audio);
    while (previewKeep_.size() > 3) previewKeep_.erase(previewKeep_.begin());
    engine_.setPreviewLoop(true);
    engine_.setPreview(t.audio.get(), keep);
    vl_.trialOn = index;
}

void App::voiceStartConvert() {
    voiceEnsurePaths();
    if (vl_.converting || vl_.installing || vl_.trying) return;
    const auto takes = voiceTakes();
    if (takes.empty()) {
        toast(vl_.scope == 0 ? "Selecciona en la Playlist el clip de voz que quieres convertir" : "Esa pista no tiene audio para convertir",
              kYellow, 6);
        return;
    }
    const std::string blocked = voiceui::convertBlocked(*this);
    if (!blocked.empty()) {
        toast(blocked, kYellow, 6);
        return;
    }
    if (vl_.trialOn >= 0) voiceTryListen(-1);
    const int ti = edit::trackIndexOfClip(project_, takes.front().clipId);
    const std::string trackName = ti >= 0 ? project_.tracks[size_t(ti)].name : "Voz";
    const voice::VoiceCard* card = voiceui::current(*this);
    const std::string voiceName = card ? card->name : pathToUtf8(pathFromUtf8(vl_.model).stem());

    const fs::path dir = !projectDir().empty()
                             ? pathFromUtf8(projectDir()) / "Audio" / "Converted"
                             : (settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(settings_.projectsDir)) /
                                   "Conversiones";
    std::error_code ec;
    fs::create_directories(dir, ec);
    if (ec) {
        toast("No se pudo crear la carpeta " + pathToUtf8(dir) + ": " + ec.message(), kRed, 10);
        return;
    }
    vl_.converting = true;
    vl_.lastError.clear();
    vl_.prog = std::make_shared<VoiceProgress>();
    vl_.cancel = std::make_shared<std::atomic<bool>>(false);
    auto prog = vl_.prog;
    auto cancel = vl_.cancel;
    const voice::Paths paths = vl_.paths;
    const voice::ConvertParams params = voiceParams();
    const int sr = project_.sampleRate;
    const std::string newTrackName = voiceName + " · " + trackName;  // delante, lo que la distingue de la original
    const voice::ComputePrefs compute = voiceCompute();

    jobs_.submit("Convirtiendo voz", [=, this](Job& job) -> std::function<void()> {
        std::vector<fs::path> ins, outs;
        std::error_code e;
        auto clean = [&]() {
            for (auto& f : ins) fs::remove(f, e);
        };
        auto fail = [&](const std::string& msg) -> std::function<void()> {
            clean();
            for (auto& f : outs) fs::remove(f, e);  // nada a medias
            return [this, msg]() {
                vl_.converting = false;
                vl_.lastError = msg == "Cancelado" ? "" : msg;
                toast(msg == "Cancelado" ? "Conversión cancelada" : "La conversión ha fallado: " + msg, msg == "Cancelado" ? kText2 : kRed, 8);
            };
        };
        // 1. Audio de cada clip, tal como suena (con su restauracion y su afinacion).
        fs::create_directories(paths.tmp, e);
        std::string err;
        WavWriteOptions wo;
        wo.format = WavFormat::Float32;
        std::vector<voice::ConvertItem> items;
        for (const auto& t : takes) {
            ins.push_back(paths.tmp / ("entrada_" + newId() + ".wav"));
            if (!writeWav(ins.back(), cut(*t.buffer, t.offset, t.length, sr), wo, err)) return fail("No se pudo preparar el audio: " + err);
            outs.push_back(uniquePath(dir / pathFromUtf8(sanitizeFileName(voice::convertedFileName(t.name, voiceName, 0)))));
            std::ofstream(outs.back()).put(' ');  // reserva el nombre: dos clips pueden llamarse igual
            items.push_back({pathToUtf8(ins.back()), pathToUtf8(outs.back())});
        }
        // 2. Conversion en el motor.
        json creq = voice::makeBatchRequest(paths, params, items, sr);
        voice::applyCompute(creq, compute, false);
        auto r = voice::runWorker(paths, voiceui::processRunner(), "convert", creq,
                                  [&](const voice::WorkerEvent& ev) {
                                      if (ev.event == "notice") postNotice(ev.message);
                                      if (ev.event != "progress") return;
                                      std::lock_guard<std::mutex> lk(prog->m);
                                      prog->text = ev.stage;
                                      prog->frac = ev.value * 0.97;
                                      job.progress.store(prog->frac);
                                      if (job.cancel.load()) cancel->store(true);
                                  },
                                  cancel.get());
        clean();
        if (!r.ok) return fail(r.cancelled ? "Cancelado" : r.error);
        std::vector<voice::Converted> got;
        if (!voice::parseConverted(r.result, got) || got.size() != takes.size()) return fail("El motor no devolvió todos los clips");
        // 3. Cargar los resultados.
        {
            std::lock_guard<std::mutex> lk(prog->m);
            prog->text = "Cargando el resultado";
        }
        std::vector<std::shared_ptr<MediaItem>> media;
        for (const auto& f : outs) {
            auto m = std::make_shared<MediaItem>();
            m->id = newId();
            m->path = pathToUtf8(f);
            m->name = pathToUtf8(f.filename());
            m->buffer = decodeMedia(f, sr, err, nullptr, &m->info);
            if (!m->buffer) return fail("No se pudo leer el archivo convertido: " + err);
            m->peaks = std::make_shared<PeakCache>(m->buffer);
            media.push_back(m);
        }
        job.progress.store(1.0);
        const json res = r.result;
        return [=, this]() {
            vl_.converting = false;
            for (const auto& m : media) pool_.add(m);
            const int srcTi = edit::trackIndexOfClip(project_, takes.front().clipId);
            const std::string srcTrack = srcTi >= 0 ? project_.tracks[size_t(srcTi)].id : std::string();
            std::string track, lastClip;
            beginEdit("Convertir voz");
            for (size_t i = 0; i < takes.size(); ++i) {
                auto placed = edit::addConvertedVoice(project_, takes[i].clipId, *media[i], newTrackName, true, track);
                if (placed.trackId.empty()) continue;
                track = placed.trackId;
                lastClip = placed.clipId;
                // La conversion anterior de esta toma se calla: si no, sonarian las dos.
                if (Track* old = project_.findTrack(vl_.abConverted); old && old->id != track)
                    for (const Clip& c : old->clips)
                        if (const auto it = vl_.madeFrom.find(c.id); it != vl_.madeFrom.end() && it->second == takes[i].clipId) old->mute = true;
                vl_.madeFrom[placed.clipId] = takes[i].clipId;
            }
            endEdit();
            platform::persistStorage();
            if (track.empty()) {
                toast("El clip original ya no existe; la voz convertida está en " + media.front()->path, kYellow, 12);
                return;
            }
            vl_.abOriginal = srcTrack;
            vl_.abConverted = track;
            selectedTrack_ = track;
            selectedClip_ = lastClip;
            multiSel_.clear();
            const double secs = res.value("seconds", 0.0), inSecs = res.value("input_seconds", 0.0);
            const int st = int(std::lround(got.front().transpose));
            char b[260];
            std::snprintf(b, sizeof b, "Voz convertida: %.1f s de audio en %.1f s (%s)%s. La original queda en silencio: usa A/B para comparar.",
                          inSecs, secs, res.value("device", std::string("cpu")) == "cuda" ? "GPU" : "CPU",
                          st == 0 ? "" : (std::string(", ") + (st > 0 ? "+" : "") + std::to_string(st) + " semitonos").c_str());
            toast(b, kGreen, 10);
            double peak = 0;
            for (const auto& g : got) peak = std::max(peak, g.peak);
            if (peak > 1.0)
                toast("La voz convertida pasa de 0 dBFS (pico " + formatDb(float(20 * std::log10(peak))) + "): baja la ganancia del clip o el fader.",
                      kYellow, 10);
        };
    }, [this](const std::string& why) { vl_.converting = false, vl_.lastError = why; });
}

void App::voiceToggleAB() {
    if (!project_.findTrack(vl_.abOriginal) || !project_.findTrack(vl_.abConverted)) {
        toast("Convierte primero un clip para comparar", kText2, 4);
        return;
    }
    beginEdit("Comparar A/B");
    Track* a = project_.findTrack(vl_.abOriginal);
    Track* b = project_.findTrack(vl_.abConverted);
    const bool hearOriginal = a->mute;
    a->mute = !hearOriginal;
    b->mute = hearOriginal;
    endEdit();
    toast(hearOriginal ? "A/B: suena la voz ORIGINAL" : "A/B: suena la voz CONVERTIDA", kCyan, 3);
}

namespace voiceui {

std::string convertBlocked(App& app) {
    const auto& vl = app.vl_;
    const voice::VoiceCard* c = current(app);
    if (vl.installing) return "Se está instalando el motor de voz";
    if (!vl.install.installed) return "Falta instalar el motor de voz";
    if (vl.install.outdated) return "Hay que actualizar el motor de voz";
    if (!c) return "Elige una voz";
    if (!c->error().empty()) return "Esa voz no se puede usar: " + c->error();
    if (!c->rights.complete()) return "Falta decir de quién es la voz";
    if (app.voiceTrainingNow()) return "Hay un entrenamiento en marcha: pausa para convertir";
    if (!vl.manner.model.empty()) return "Estoy mirando cómo canta una voz: es un momento";
    return {};
}

// Dibujo de la onda de una prueba, con lo ya sonado en color.
static void miniWave(ImDrawList* dl, const AudioBuffer& b, ImVec2 a, ImVec2 z, float done, unsigned color) {
    const int n = std::max(8, int((z.x - a.x) / 3));
    const float mid = (a.y + z.y) * 0.5f, h = (z.y - a.y) * 0.5f;
    const float* x = b.channel(0);
    float top = 0.02f;
    std::vector<float> v(size_t(n), 0.0f);
    for (int i = 0; i < n; ++i) {
        const int64_t f0 = b.frames * i / n, f1 = b.frames * (i + 1) / n;
        for (int64_t k = f0; k < f1; k += 8) v[size_t(i)] = std::max(v[size_t(i)], std::abs(x[k]));
        top = std::max(top, v[size_t(i)]);
    }
    for (int i = 0; i < n; ++i) {
        const float px = a.x + (z.x - a.x) * (float(i) + 0.5f) / float(n), hh = std::max(1.0f, h * v[size_t(i)] / top);
        dl->AddLine(ImVec2(px, mid - hh), ImVec2(px, mid + hh), col(float(i) / float(n) < done ? color : kText2, float(i) / float(n) < done ? 0.95f : 0.45f), 1.6f);
    }
}

static void trialRow(App& app, int i) {
    auto& vl = app.vl_;
    const float s = app.uiScale(), h = 40 * s, w = ImGui::GetContentRegionAvail().x;
    const auto& t = vl.trials[size_t(i)];
    const bool on = vl.trialOn == i && app.engine_.previewActive();
    ImGui::PushID(i);
    const ImVec2 a = ImGui::GetCursorScreenPos(), b(a.x + w, a.y + h);
    ImGui::SetNextItemAllowOverlap();
    if (ImGui::InvisibleButton("##fila", ImVec2(w, h))) app.voiceTryListen(on ? -1 : i);
    const float hv = fx::hoverOf(ImGui::GetItemID());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, on ? col(kViolet, 0.20f) : col(kText, 0.04f + 0.04f * hv), 9 * s);
    drawIcon(dl, on ? Icon::Pause : Icon::Play, ImVec2(a.x + 20 * s, a.y + h * 0.5f), 15 * s, col(on ? kVioletHi : kText));
    ImGui::PushFont(fonts().semibold);
    dl->AddText(ImVec2(a.x + 38 * s, a.y + (h - ImGui::GetTextLineHeight()) * 0.5f), col(kText), t.label.c_str());
    ImGui::PopFont();
    const float bw = i > 0 ? 92 * s : 0, x0 = a.x + 138 * s, x1 = b.x - bw - 14 * s;
    if (x1 - x0 > 60 * s)
        miniWave(dl, *t.audio, ImVec2(x0, a.y + 7 * s), ImVec2(x1, b.y - 7 * s), on ? float(app.engine_.previewProgress()) : 0.0f,
                 i == 0 ? kCyan : kVioletHi);
    if (i > 0) {
        ImGui::SetCursorScreenPos(ImVec2(b.x - bw - 5 * s, a.y + 6 * s));
        const voice::VoicePreset *mine = voice::matchPreset(vl.params), *its = voice::matchPreset(t.params);
        const bool chosen = mine && mine == its;
        ImGui::BeginDisabled(chosen);
        if (ImGui::Button(chosen ? "Elegido" : "Elegir", ImVec2(bw, h - 12 * s))) {
            if (its) voice::applyPreset(*its, vl.params);
        }
        ImGui::EndDisabled();
    }
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(ImVec2(w, h));
    ImGui::PopID();
}

static void keySection(App& app, voice::VoiceCard* card) {
    auto& vl = app.vl_;
    auto& p = vl.params;
    const float s = app.uiScale();
    title("Tono");
    const char* modes[] = {"Automático", "Automático fino", "A mano"};
    const voice::KeyMode keys[] = {voice::KeyMode::Octaves, voice::KeyMode::Semitones, voice::KeyMode::Manual};
    int mode = p.key == voice::KeyMode::Octaves ? 0 : p.key == voice::KeyMode::Semitones ? 1 : 2;
    if (segmented("tono", &mode, modes, 3)) p.key = keys[mode];
    if (p.key == voice::KeyMode::Octaves)
        dimText("Mueve la toma de octava en octava: sigues en la tonalidad de la canción.");
    else if (p.key == voice::KeyMode::Semitones)
        dimText("Semitono a semitono, para voz hablada o a capela: puede cambiar la tonalidad.");
    else {
        int st = int(std::lround(p.transpose));
        ImGui::SetNextItemWidth(-1);
        if (ui::sliderInt("##semitonos", &st, -24, 24, st == 0 ? "Sin cambiar" : "%+d semitonos")) p.transpose = st;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) p.transpose = 0;
        ImGui::SetItemTooltip("+12 es una octava arriba y -12 una octava abajo. Clic derecho: sin cambiar.");
    }
    if (!card) return;
    // El registro de la toma se mira solo, una vez por voz y clip.
    const auto takes = app.voiceTakes();
    const std::string key = takes.empty() ? std::string() : takesKey(takes, *card);
    if (!key.empty() && key != vl.pitchFor && !vl.pitchBusy && card->info.is_object()) app.voiceReadPitch();
    if (vl.pitchBusy)
        ImGui::TextDisabled("Escuchando en qué tono está la toma...");
    else if (key == vl.pitchFor && !key.empty())
        note(kText2, voice::explainKey(vl.pitch, p.key, p.transpose));
    if (card->info.is_object() && !card->rangeFromModel()) {
        ImGui::Spacing();
        ImGui::TextUnformatted("¿Cómo es la voz del modelo?");
        const char* regs[] = {"No lo sé", "Grave", "Media", "Aguda"};
        const char* names[] = {"", "grave", "media", "aguda"};
        int r = 0;
        for (int i = 1; i < 4; ++i)
            if (card->registerName == names[i]) r = i;
        if (segmented("registro", &r, regs, 4, std::min(ImGui::GetContentRegionAvail().x, 420 * s))) {
            voice::VoiceCard next = *card;
            next.registerName = names[r];
            app.voiceSaveCard(next);
        }
        if (r == 0) dimText("Este modelo no lo dice. Con ese dato el tono automático acierta.");
    }
}

static void fineSection(App& app, voice::VoiceCard* card) {
    auto& p = app.vl_.params;
    const float s = app.uiScale(), lw = app.narrowScreen() ? 0.0f : 190 * s;
    auto slider = [&](const char* name, const char* tip, double* v, float lo, float hi, const char* fmt, double def) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted(name);
        if (lw > 0) ImGui::SameLine(lw);
        ImGui::SetNextItemWidth(-1);
        ImGui::PushID(name);
        float f = float(*v);
        if (ui::sliderFloat("##v", &f, lo, hi, fmt)) *v = f;
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) *v = def;
        ImGui::SetItemTooltip("%s\nClic derecho: valor normal.", tip);
        ImGui::PopID();
    };
    ui::checkbox("Cuidar la naturalidad", &p.natural);
    ImGui::SetItemTooltip("Iguala el nivel antes de analizar, mantiene tus consonantes y respiraciones y sigue la fuerza de cada sílaba.\n"
                          "Sin esto queda la conversión RVC de siempre.");
    if (p.natural) {
        slider("Consonantes de tu toma", "Más alto: s, t, k y respiraciones se quedan como las dijiste.", &p.consonants, 0, 1, "%.2f", 0.5);
        slider("Fuerza de cada sílaba", "Más alto: la voz sube y baja con la tuya.", &p.syllables, 0, 1, "%.2f", 0.5);
        slider("Aire", "Más bajo: voz más firme. Más alto: más aire y más variación.", &p.noise, 0, 1, "%.2f", voice::ConvertParams().noise);
    }
    ImGui::BeginDisabled(!card || !card->hasIndex());
    slider("Parecido con el índice", "Acerca el timbre al de las grabaciones de entrenamiento. Demasiado alto arrastra sus defectos.", &p.indexRate, 0, 1,
           "%.2f", 0.5);
    ImGui::EndDisabled();
    slider("Proteger lo que no lleva nota", "Más bajo: más protección en consonantes y respiraciones. 0,50 = apagado.", &p.protect, 0, 0.5f,
           p.protect >= 0.495 ? "Apagado" : "%.2f", 0.33);
    slider("Volumen del modelo", "0: sigue el volumen de tu toma. 1: el que genere el modelo.", &p.rmsMix, 0, 1, "%.2f", 0.25);
    const int speakers = card && card->info.is_object() ? card->info.value("speakers", 1) : 1;
    if (speakers > 1) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Voz dentro del modelo");
        if (lw > 0) ImGui::SameLine(lw);
        ImGui::SetNextItemWidth(-1);
        ui::sliderInt("##voz", &p.speaker, 0, speakers - 1);
        ImGui::SetItemTooltip("Casi todos los modelos usan solo la 0. Clic derecho: volver a la 0.");
        if (ImGui::IsItemClicked(ImGuiMouseButton_Right)) p.speaker = 0;
    }
    if (card && !card->surgevoice) {
        ImGui::AlignTextToFramePadding();
        ImGui::TextUnformatted("Índice");
        if (lw > 0) ImGui::SameLine(lw);
        ImGui::SetNextItemWidth(-1);
        const std::string cur = card->index.empty() ? "Sin índice" : pathToUtf8(pathFromUtf8(card->index).filename());
        if (ui::beginCombo("##indice", cur.c_str())) {
            std::string pick = card->index;
            if (ImGui::Selectable("Sin índice", card->index.empty())) pick.clear();
            std::error_code ec;
            for (auto& f : fs::directory_iterator(pathFromUtf8(card->path).parent_path(), ec)) {
                if (f.path().extension() != ".index") continue;
                const std::string file = pathToUtf8(f.path());
                if (ImGui::Selectable(pathToUtf8(f.path().filename()).c_str(), file == card->index)) pick = file;
            }
            ImGui::EndCombo();
            if (pick != card->index) {
                voice::VoiceCard next = *card;
                next.index = pick;
                app.voiceSaveCard(next);
            }
        }
    }
}

// Qué se convierte, con qué estilo y en qué tono.
static void settingsColumn(App& app, const std::vector<App::VoiceTake>& takes) {
    auto& vl = app.vl_;
    const float s = app.uiScale();
    voicePicker(app);
    voice::VoiceCard* card = current(app);
    ImGui::Spacing();
    title("Qué quieres convertir");
    const char* scopes[] = {"El clip elegido", "La pista entera"};
    segmented("que", &vl.scope, scopes, 2);
    double secs = 0;
    for (const auto& t : takes) secs += double(t.length) / std::max(1, app.project_.sampleRate);
    if (takes.empty())
        ImGui::TextDisabled(vl.scope == 0 ? "Elige en la Playlist el clip con la voz." : "Elige en la Playlist la pista con la voz.");
    else if (vl.scope == 0)
        ImGui::TextDisabled("%s   %s", fitText(takes.front().name.c_str(), ImGui::GetContentRegionAvail().x * 0.7f).c_str(), formatTime(secs).c_str());
    else if (takes.size() == 1)
        ImGui::TextDisabled("Un clip, %s de voz.", formatTime(secs).c_str());
    else
        dimText("%d clips, %s de voz. Todos con el mismo tono, en una pista nueva.", int(takes.size()), formatTime(secs).c_str());
    if (secs == 0 || secs > 20) dimText("Tiene que ser la voz sola. Si lleva música, sepárala antes: clic derecho en el clip, «Separar pistas».");
    ImGui::Spacing();

    title("Estilo");
    const voice::VoicePreset* now = voice::matchPreset(vl.params);
    const auto& presets = voice::voicePresets();
    const Icon icons[] = {Icon::Spark, Icon::Mic, Icon::Wave, Icon::Undo};
    const float gap = 8 * s, avail = ImGui::GetContentRegionAvail().x;
    const int cols = avail < 860 * s ? 2 : 4;
    const ImVec2 tile((avail - gap * float(cols - 1)) / float(cols), 74 * s);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(gap, gap));
    for (size_t i = 0; i < presets.size(); ++i) {
        if (i % size_t(cols)) ImGui::SameLine();
        if (optionTile(presets[i].id, icons[i], presets[i].label, presets[i].tip, now == &presets[i], tile)) voice::applyPreset(presets[i], vl.params);
    }
    ImGui::PopStyleVar();
    if (!now) dimText("Ajustes a tu medida. Elige un estilo para volver a sus valores.");
    ImGui::Spacing();
    keySection(app, card);
    ImGui::Spacing();
    if (ImGui::CollapsingHeader("Ajustes finos")) fineSection(app, card);
    ImGui::Spacing();
}

// Probar, convertir y comparar.
static void actionsColumn(App& app, const std::vector<App::VoiceTake>& takes) {
    auto& vl = app.vl_;
    const float s = app.uiScale();
    const voice::VoiceCard* card = current(app);
    if (vl.converting || vl.trying) {
        std::string text;
        double frac = 0;
        if (vl.prog) {
            std::lock_guard<std::mutex> lk(vl.prog->m);
            text = vl.prog->text;
            frac = vl.prog->frac;
        }
        progress(text.empty() ? (vl.trying ? "Preparando la prueba" : "Convirtiendo") : text, frac);
        if (ImGui::Button("Cancelar") && vl.cancel) vl.cancel->store(true);
    } else {
        std::string why = convertBlocked(app);
        const bool rights = card && card->error().empty() && !card->rights.complete();
        if (why.empty() && takes.empty()) why = vl.scope == 0 ? "Elige un clip de voz en la Playlist" : "Elige una pista con voz en la Playlist";
        const float avail = ImGui::GetContentRegionAvail().x, gap = 8 * s;
        const bool stack = avail < 420 * s;
        const float bw = stack ? avail : (avail - gap) * 0.5f;
        if (app.voiceEngineMissing()) {
            if (primaryButton(vl.install.outdated ? "Actualizar el motor de voz" : "Instalar el motor de voz", ImVec2(stack ? avail : std::min(avail, 260 * s), 36 * s))) app.voiceAskInstall("convertir");
            dimText("Es la parte que cambia la voz. Se baja una sola vez y todo se hace en tu ordenador.");
        } else {
            ImGui::BeginDisabled(!why.empty() && !(rights && !takes.empty()));
            if (primaryButton(vl.scope == 0 ? "Convertir el clip###convertir" : "Convertir la pista###convertir", ImVec2(bw, 36 * s))) {
                if (rights)
                    app.voiceAskRights(card->path, true);
                else
                    app.voiceStartConvert();
            }
            ImGui::EndDisabled();
            if (!stack) ImGui::SameLine(0, gap);
            ImGui::BeginDisabled(!why.empty());
            if (ImGui::Button(stack || bw > 200 * s ? "Probar 8 s de cada estilo" : "Probar 8 s", ImVec2(bw, 36 * s))) app.voiceTry();
            ImGui::EndDisabled();
            ImGui::SetItemTooltip("Convierte un trozo corto con cada estilo para que elijas de oído. Empieza en el cursor o donde más se canta.");
            if (!why.empty()) ImGui::TextDisabled("%s", why.c_str());
        }
    }
    if (!vl.lastError.empty() && !vl.converting && !vl.trying) note(kRed, vl.lastError);

    if (!vl.trials.empty() && vl.trialFor == vl.model && !vl.trying) {
        ImGui::Spacing();
        title("Elige de oído");
        dimText("Toca para cambiar de versión sin que pare la frase.");
        for (int i = 0; i < int(vl.trials.size()); ++i) trialRow(app, i);
    }

    const Track* a = app.project_.findTrack(vl.abOriginal);
    const Track* b = app.project_.findTrack(vl.abConverted);
    if (a && b) {
        ImGui::Spacing();
        title("Comparar en la canción");
        int side = !a->mute && b->mute ? 0 : 1;
        const int before = side;
        const char* sides[] = {"Original", "Convertida"};
        if (segmented("ab", &side, sides, 2) && side != before) app.voiceToggleAB();
        ImGui::TextDisabled("%s", fitText((a->name + "  /  " + b->name).c_str(), ImGui::GetContentRegionAvail().x).c_str());
    }
}

void convertTab(App& app) {
    const float s = app.uiScale(), w = ImGui::GetContentRegionAvail().x;
    const auto takes = app.voiceTakes();
    if (w < 900 * s) {
        settingsColumn(app, takes);
        actionsColumn(app, takes);
        return;
    }
    // Ventana ancha: ajustes a la izquierda y lo que se escucha a la derecha, sin bajar.
    ImGui::BeginChild("##ajustes", ImVec2(w * 0.55f, 0));
    settingsColumn(app, takes);
    ImGui::EndChild();
    ImGui::SameLine(0, 16 * s);
    ImGui::BeginChild("##escucha");
    actionsColumn(app, takes);
    ImGui::EndChild();
}

}  // namespace voiceui
}  // namespace surge
