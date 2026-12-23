// Grabacion: entrada, pista armada, tomas, metronomo y medicion de latencia.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/analysis/peak_cache.h"
#include "services/projects/project_io.h"
#include "services/util/failure.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#endif

namespace surge {

using namespace surge::theme;
using namespace surge::ui;

std::string App::webMicState() const {
#ifdef __EMSCRIPTEN__
    char* s = (char*)EM_ASM_PTR({
        var v = window.miniaudioCaptureState || "";
        return stringToNewUTF8(String(v));
    });
    std::string out = s ? s : "";
    free(s);
    return out;
#else
    return {};
#endif
}

std::string App::armedTrackId() const {
    for (auto& t : project_.tracks)
        if (t.armed) return t.id;
    return {};
}

void App::armTrack(const std::string& id, bool on) {
    if (on) {
        if (const Track* t = project_.findTrack(id); t && t->isInstrument()) {
            toast("Las pistas de instrumento graban notas desde el piano roll (\"Grabar notas\")", kYellow, 6);
            return;
        }
    }
    if (rec_.active) {
        toast("No se pueden armar ni desarmar pistas mientras se graba", kYellow, 3);
        return;
    }
    // Varias pistas armadas graban a la vez, cada una de su entrada (Inspector > Entrada).
    if (Track* t = project_.findTrack(id)) t->armed = on;
    // Armar no es una edicion del proyecto (no entra en el historial ni marca cambios).
    if (on && !settings_.inputEnabled) ensureInput();
}

float App::trackInputDb(const Track& t) const {
    int first = 0, count = 1;
    trackInputRoute(t, settings_.inputMode, engine_.inputChannels(), first, count);
    float db = -120.0f;
    for (int c = first; c < first + count && c < 16; ++c) db = std::max(db, inputChDb_[c]);
    return db;
}

void App::setPunchRange(int64_t in, int64_t out, bool enable) {
    if (in > out) std::swap(in, out);
    in = std::max<int64_t>(0, in);
    if (out - in < project_.sampleRate / 10) {
        toast("La región de pinchazo es demasiado corta", kYellow, 4);
        return;
    }
    beginEdit("Región de pinchazo");
    project_.punchIn = in;
    project_.punchOut = out;
    project_.punchEnabled = enable;
    endEdit();
}

// Se ha cortado el micrófono: unos auriculares que se desconectan, una llamada, otra app. Lo cantado hasta ahora vale; seguir «grabando»
// silencio, no. La próxima vez se vuelve a pedir.
void App::micLost() {
    if (!settings_.inputEnabled) return;
    settings_.inputEnabled = false;
    micDropped_ = true;
    if (!rec_.active) return;
    rec_.cut = "Se ha cortado el micrófono";
    engine_.pause();  // el cursor se queda ahí, para seguir desde donde se cortó
    animating_ = true;
}

void App::soundAgain() {
    if (rec_.active) rec_.cut = "La llamada ha cortado la grabación";
    applyAudioSettings();
}

bool App::ensureInput() {
    micDrop_ = 0;
    if (!settings_.inputEnabled) {
        settings_.inputEnabled = true;
        micDropped_ = false;
        applyAudioSettings();
    }
    if (!engine_.inputActive()) {
        auto st = engine_.stats();
        toast("No hay entrada de audio: " + (st.inputError.empty() ? std::string("revisa Audio y dispositivos") : st.inputError),
              kRed, 8);
        return false;
    }
    return true;
}

std::string App::latencyKey() const {
    auto st = engine_.stats();
    return st.deviceName + "|" + st.inputDeviceName + "|" + std::to_string(st.sampleRate) + "|" +
           std::to_string(st.bufferFrames);
}

int64_t App::latencyCompensation(bool& measured) const {
    measured = settings_.measuredLatency >= 0 && settings_.measuredLatencyKey == latencyKey();
    if (!settings_.compensateLatency || !measured) return 0;
    return settings_.measuredLatency;
}

void App::toggleRecord() {
    if (rec_.active) {
        stopTransport();  // recordTick cierra la toma en cuanto el motor se detiene
        return;
    }
    startRecording();
}

bool App::startRecording() {
    if (lat_.running) {
        toast("Espera a que termine la medición de latencia", kYellow, 3);
        return false;
    }
    if (!hasProject_) newUntitledProject();
    if (!ensureInput()) return false;
    if (platform::kIsWeb) {
        const std::string mic = webMicState();
        if (mic == "pending") {
            if (micWait_ == 0) toast("Permite el micrófono en el navegador y empiezo a grabar.", kYellow, 60), toasts_.back().tag = "permiso";
            micWait_ = ImGui::GetTime() + 60;
            return false;
        }
        micWait_ = 0;
        dropToasts("permiso");
        if (mic.rfind("error", 0) == 0) {
            toast(mic.find("NotFound") != std::string::npos ? "No encuentro ningún micrófono."
                  : mic.find("NotAllowed") != std::string::npos || mic.find("Permission") != std::string::npos
                      ? "El navegador tiene bloqueado el micrófono para esta página. Actívalo en los permisos de la página y vuelve a pulsar Grabar."
                      : "El navegador no ha podido abrir el micrófono. Cierra lo que lo esté usando y vuelve a pulsar Grabar.",
                  kRed, 12);
            settings_.inputEnabled = false;  // la proxima vez lo vuelve a pedir
            applyAudioSettings();
            return false;
        }
    }

    // Pistas: las armadas (de audio); si no hay, la seleccionada; si tampoco, una nueva.
    std::vector<std::string> tids;
    for (auto& t : project_.tracks)
        if (t.armed && !t.isInstrument()) tids.push_back(t.id);
    if (tids.empty() && project_.findTrack(selectedTrack_) && !project_.findTrack(selectedTrack_)->isInstrument())
        tids.push_back(selectedTrack_);
    if (tids.empty()) {
        beginEdit("Nueva pista de grabación");
        tids.push_back(edit::addTrack(project_, "Grabación", TrackRole::LeadVocal).id);
        endEdit();
    }
    for (auto& id : tids)
        if (Track* t = project_.findTrack(id)) t->armed = true;

    // Archivos de las tomas (nunca se borran: si se deshace, el archivo sigue en disco).
    fs::path dir;
    if (!projectDir().empty())
        dir = pathFromUtf8(projectDir()) / "Audio" / "Recordings";
    else
        dir = (settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(settings_.projectsDir)) /
              "Grabaciones";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string stamp = timestampForFilename();

    rec_ = RecordState();
    rec_.inCh = std::max(1, engine_.inputChannels());
    for (auto& id : tids) {
        const Track* track = project_.findTrack(id);
        if (!track) continue;
        RecordLane lane;
        lane.trackId = id;
        lane.trackName = track->name;
        trackInputRoute(*track, settings_.inputMode, rec_.inCh, lane.first, lane.channels);
        const std::string base = sanitizeFileName(track->name.empty() ? "Toma" : track->name);
        fs::path file = dir / pathFromUtf8(base + "_" + stamp + ".wav");
        for (int i = 2; fs::exists(file, ec); ++i)
            file = dir / pathFromUtf8(base + "_" + stamp + "_" + std::to_string(i) + ".wav");
        lane.file = std::make_unique<WavStreamWriter>();
        std::string err;
        if (!lane.file->open(file, lane.channels, project_.sampleRate, err)) {
            toast(err + ": " + pathToUtf8(file), kRed, 10);
            for (auto& l : rec_.lanes) {  // no se empieza a medias
                std::string e2;
                fs::path p = l.file->path();
                l.file->close(e2);
                fs::remove(p, ec);
            }
            rec_ = RecordState();
            return false;
        }
        rec_.lanes.push_back(std::move(lane));
    }
    if (rec_.lanes.empty()) return false;
    rec_.take.latency = latencyCompensation(rec_.latencyMeasured);
    rec_.take.loop = project_.loopEnabled && project_.loopEnd > project_.loopStart;
    rec_.take.loopStart = project_.loopStart;
    rec_.take.loopEnd = project_.loopEnd;
    rec_.take.punch = project_.punchEnabled && project_.punchOut > project_.punchIn;
    rec_.take.punchIn = project_.punchIn;
    rec_.take.punchOut = project_.punchOut;

    std::vector<float> stale;
    engine_.drainCapture(stale);
    engine_.setRecording(true);
    rec_.active = true;

    const bool wasPlaying = engine_.playRequested();
    if (!wasPlaying) {
        playStartPos_ = engine_.position();
        if (rec_.take.punch) {
            // Pinchazo: empieza unos compases antes (preroll) para entrar a tiempo; sin cuenta previa.
            const int64_t pre = int64_t(std::llround(project_.samplesPerBar() * settings_.preRollBars));
            engine_.seek(std::max<int64_t>(0, rec_.take.punchIn - pre));
            engine_.playWithCountIn(settings_.preRollBars > 0 || settings_.countInBars <= 0
                                        ? 0
                                        : int64_t(std::llround(project_.samplesPerBar() * settings_.countInBars)));
        } else {
            const int64_t countIn = settings_.countInBars > 0
                                        ? int64_t(std::llround(project_.samplesPerBar() * settings_.countInBars))
                                        : 0;
            engine_.playWithCountIn(countIn);
        }
    }
    // Parada automatica un pulso despues del pinchazo (con loop se graba vuelta tras vuelta).
    if (rec_.take.punch && !rec_.take.loop && engine_.position() < rec_.take.punchOut) rec_.stopAt = rec_.take.punchOut + int64_t(std::llround(project_.samplesPerBeat()));

    std::string names;
    for (auto& l : rec_.lanes) names += (names.empty() ? "" : ", ") + l.trackName;
    std::string msg = rec_.lanes.size() > 1 ? "Grabando " + std::to_string(rec_.lanes.size()) + " pistas: " + names
                                            : "Grabando en " + names;
    if (rec_.take.punch) msg = "Pinchazo " + formatBarsBeats(rec_.take.punchIn) + " - " + formatBarsBeats(rec_.take.punchOut) + ". " + msg;
    else if (settings_.countInBars > 0 && !wasPlaying) msg = "Cuenta previa... " + msg;
    toast(msg, kRed, 4);
    revealTrack_ = rec_.lanes.front().trackId;  // con muchas pistas, la que graba puede quedar fuera de la pantalla
    return true;
}

void App::recordTick() {
    // Parametros que siguen al proyecto (atomicos baratos).
    engine_.setMonitoring(settings_.monitorInput && engine_.inputActive(), settings_.monitorGainDb);
    if (hasProject_) {
        const int den = std::max(1, project_.timeSigDen);
        engine_.setMetronome(settings_.metronome, project_.bpm * den / 4.0, std::max(1, project_.timeSigNum),
                             settings_.metronomeGainDb);
    } else {
        engine_.setMetronome(false, 120.0, 4, settings_.metronomeGainDb);
    }

    // Medidores de entrada: por canal (pistas armadas) y el general de Ajustes.
    {
        float pk[16] = {};
        const int n = engine_.takeInputPeaksAll(pk, 16);
        const double now = ImGui::GetTime();
        const float dt = ImGui::GetIO().DeltaTime;
        for (int c = 0; c < 16; ++c) {
            const float db = c < n && pk[c] > 1e-6f ? 20.0f * std::log10(pk[c]) : -120.0f;
            inputChDb_[c] = std::max(db, inputChDb_[c] - 26.0f * dt);
        }
        const float l = pk[0], r = n > 1 ? pk[1] : pk[0];
        auto upd = [&](int ch, float lin) {
            const float db = lin > 1e-6f ? 20.0f * std::log10(lin) : -120.0f;
            inputMeter_.db[ch] = std::max(db, inputMeter_.db[ch] - 26.0f * dt);
            if (db >= inputMeter_.hold[ch] || now - inputMeter_.holdTime[ch] > 1.5) {
                inputMeter_.hold[ch] = db;
                inputMeter_.holdTime[ch] = now;
            }
        };
        upd(0, l);
        upd(1, r);
    }

    if (micWait_ > 0) {
        if (ImGui::GetTime() > micWait_) micWait_ = 0;
        else if (webMicState() != "pending") startRecording();
        animating_ = true;
    }
    if (punchBack_ && micWait_ <= 0) {   // la toma ya se la ha apuntado, o al final no se graba
        project_.punchIn = punchBack_->in, project_.punchOut = punchBack_->out, project_.punchEnabled = punchBack_->on;
        punchBack_.reset();
    }
    // En un teléfono no se deja abierto: gasta, enciende su aviso y con auriculares Bluetooth todo se oye peor. Unos segundos después de
    // grabar, por si se repite la toma enseguida.
    if (micDrop_ > 0) {
        if (rec_.active || lat_.running || settings_.monitorInput || !settings_.inputEnabled) {
            micDrop_ = 0;
        } else if (ImGui::GetTime() > micDrop_) {
            micDrop_ = 0;
            settings_.inputEnabled = false;
            micDropped_ = true;
            platform::webMicDrop();
        } else {
            animating_ = true;
        }
    }

    captureTick();
    if (rec_.active) {
        if (!rec_.noted && engine_.recordStartPosition() >= 0) {
            describeTake();
            rec_.noted = true;
            std::string err;
            recovery::writeTake(desk_.dir(), rec_.take, err);
            rec_.kept = std::chrono::steady_clock::now() - std::chrono::hours(1);  // en el navegador, la nota sale ya: sin ella nadie sabria de quien es el audio
        }
        if (platform::kIsWeb && std::chrono::steady_clock::now() - rec_.kept > std::chrono::seconds(20)) {
            rec_.kept = std::chrono::steady_clock::now();
            platform::persistStorage();
        }
        if (rec_.stopAt >= 0 && engine_.isPlaying() && !engine_.inCountIn() && engine_.position() >= rec_.stopAt)
            stopTransport();  // fin del pinchazo
        if (!engine_.playRequested() && !engine_.isPlaying()) finishRecording();
    }

    // Medicion de latencia.
    if (lat_.running) {
        engine_.drainCapture(lat_.cap);
        const bool timeout = ImGui::GetTime() - lat_.startedAt > 15.0;
        if (!engine_.latencyTestRunning() || timeout) {
            if (timeout) engine_.startLatencyTest(nullptr, 0);
            engine_.drainCapture(lat_.cap);
            lat_.running = false;
            lat_.has = true;
            if (timeout) {
                lat_.result = LatencyResult();
                lat_.result.message = "El dispositivo no proceso audio a tiempo (¿audio en pausa o sin permiso?).";
            } else {
                lat_.result = measureLatency(*lat_.sig, strongestChannel(lat_.cap, engine_.inputChannels()));
            }
            lat_.cap.clear();
            lat_.cap.shrink_to_fit();
            if (lat_.result.valid) {
                settings_.measuredLatency = lat_.result.frames;
                settings_.measuredLatencyKey = lat_.key;
                std::string err;
                saveSettings(settings_, err);
                platform::persistStorage();
                char b[160];
                std::snprintf(b, sizeof b, "Latencia medida: %.1f ms (%lld muestras)", lat_.result.ms,
                              (long long)lat_.result.frames);
                toast(b, kGreen, 6);
            } else {
                toast("Medición de latencia no válida: " + lat_.result.message, kYellow, 10);
            }
        }
    }
}

// Captura de las tomas: se reparte la entrada intercalada entre las pistas que graban.
void App::captureTick() {
    if (!rec_.active) return;
    engine_.drainCapture(rec_.scratch);
    const size_t inCh = size_t(std::max(1, rec_.inCh));
    const size_t frames = rec_.scratch.size() / inCh;
    if (!frames) return;
    for (auto& l : rec_.lanes) {
        const size_t before = l.data.size(), lc = size_t(l.channels);
        l.data.resize(before + frames * lc);
        for (size_t i = 0; i < frames; ++i)
            for (size_t c = 0; c < lc; ++c) l.data[before + i * lc + c] = rec_.scratch[i * inCh + size_t(l.first) + c];
        if (l.file && !l.writeFailed && !l.file->append(l.data.data() + before, frames)) {
            l.writeFailed = true;
            toast("No se puede escribir la toma de " + l.trackName + " en el disco (lleno o sin permiso). La grabación sigue en memoria.", kRed, 12);
        }
    }
    rec_.scratch.erase(rec_.scratch.begin(), rec_.scratch.begin() + long(frames * inCh));
}

void App::describeTake() {
    recovery::Take& t = rec_.take;
    t.start = engine_.recordStartPosition();
    t.project = projectFile_;
    t.song = project_.name;
    t.sampleRate = project_.sampleRate;
    t.lanes.clear();
    for (const RecordLane& l : rec_.lanes) t.lanes.push_back({l.trackId, l.trackName, l.file ? pathToUtf8(l.file->path()) : std::string(), 0});
}

App::Placed App::placeTakes(const recovery::Take& t, const std::vector<std::shared_ptr<MediaItem>>& items, const std::string& label) {
    Placed r;
    const int sr = project_.sampleRate;
    beginEdit(label);
    for (size_t i = 0; i < std::min(t.lanes.size(), items.size()); ++i) {
        if (!items[i]) continue;
        pool_.add(items[i]);
        const int64_t frames = items[i]->info.frames;
        auto segs = edit::recordSegments(t.start, t.latency, frames, t.loop, t.loopStart, t.loopEnd, t.loop ? sr / 5 : 1);
        if (segs.empty()) segs = edit::recordSegments(t.start, t.latency, frames, t.loop, t.loopStart, t.loopEnd, 1);
        if (t.punch) {
            // 10 ms de fundido cruzado a cada lado; lo que no llega a 0,1 s dentro de la region no cuenta.
            segs = edit::punchSegments(segs, t.punchIn, t.punchOut, sr / 100, sr / 10);
            if (segs.empty()) r.missedPunch = true;
        }
        if (segs.empty()) continue;
        const recovery::Take::Lane& lane = t.lanes[i];
        std::string track = lane.track;
        if (!project_.findTrack(track)) track = edit::addTrack(project_, lane.name, TrackRole::LeadVocal).id;  // la quitaron mientras se grababa
        const auto ids = t.punch ? edit::addPunchTakes(project_, track, *items[i], segs, lane.name, t.punchIn, t.punchOut)
                                 : edit::addRecordedTakes(project_, track, *items[i], segs, lane.name);
        if (ids.empty()) continue;
        ++r.tracks;
        if (ids.size() > 1) takeLanes_.insert(track);  // varias vueltas: carriles de tomas abiertos para el comping
        r.takes = std::max(r.takes, ids.size());
        for (auto& id : ids)
            if (const Clip* c = project_.findClip(id); c && !c->muted) {
                selectedClip_ = id;
                if (c->takeNo > 1 && ids.size() == 1) r.over = track;
            }
        selectedTrack_ = track;
    }
    multiSel_.clear();
    endEdit();
    return r;
}

void App::retryTake() {
    if (hasProject_ && takeLeft_.project == projectFile_ && takeLeft_.song == project_.name) return rescueTake(takeLeft_);
    offer("Esa toma es de «" + takeLeft_.song + "»: abre esa canción y vuelve a intentarlo.", {{"Volver a intentarlo", [this] { retryTake(); }}}, kYellow, 3600);
}

void App::rescueTake(recovery::Take t) {
    // Si la cancion es nueva puede ir a otra frecuencia: las posiciones van en muestras.
    if (t.sampleRate != project_.sampleRate) {
        const double k = double(project_.sampleRate) / t.sampleRate;
        for (int64_t* v : {&t.start, &t.latency, &t.loopStart, &t.loopEnd, &t.punchIn, &t.punchOut}) *v = std::llround(double(*v) * k);
        t.sampleRate = project_.sampleRate;
    }
    jobs_.submit("Recuperando la toma", [this, t](Job&) -> std::function<void()> {
        std::vector<std::shared_ptr<MediaItem>> items;
        std::string why;
        for (const recovery::Take::Lane& l : t.lanes) {
            auto item = std::make_shared<MediaItem>();
            const fs::path file = pathFromUtf8(l.file);
            item->id = newId();
            item->path = l.file;
            item->name = pathToUtf8(file.filename());
            item->buffer = decodeMedia(file, t.sampleRate, why, nullptr, &item->info);
            if (item->buffer) {
                item->info.sampleRate = t.sampleRate;
                item->info.frames = item->buffer->frames;
                item->peaks = std::make_shared<PeakCache>(item->buffer);
                item->stamp = fileStamp(file);
            }
            items.push_back(item->buffer ? item : nullptr);
        }
        return [this, t, items, why]() mutable {
            bool already = false;
            for (auto& i : items)
                if (i && pool_.findByPath(i->path)) i = nullptr, already = true;  // la copia automatica ya la tenia
            const Placed r = placeTakes(t, items, "Recuperar la toma");
            if (r.tracks) {
                double longest = 0;
                for (const auto& i : items)
                    if (i) longest = std::max(longest, double(i->info.frames) / t.sampleRate);
                char length[24];
                std::snprintf(length, sizeof length, "%d:%02d", int(longest) / 60, int(longest) % 60);
                offer(std::string("Toma recuperada: ") + length + ". Guarda la canción para que quede a salvo.", {{"Guardar", [this] { saveProject(); }}}, kGreen, 15);
                fitPending_ = true;
            } else if (!already) {
                takeLeft_ = t;
                offer("La toma está grabada, pero no se ha podido poner en la canción. " + why, {{"Volver a intentarlo", [this] { retryTake(); }}}, kRed, 3600);
                return;  // y su nota se queda
            }
            takeLeft_ = {};
            fromPending_ = true;  // lo apartado sobra en cuanto haya copia, o se guarde
            if (settings_.autosaveMinutes > 0 && autosaveTick(true)) recovery::clearTake(desk_.dir());
        };
    });
}

void App::finishRecording() {
    engine_.setRecording(false);
    if (!rec_.active) return;
    // Lo que quedase en la cola (el motor ya no anade nada).
    rec_.active = true;
    {
        std::vector<float> rest;
        engine_.drainCapture(rest);
        rec_.scratch.insert(rec_.scratch.end(), rest.begin(), rest.end());
        const size_t inCh = size_t(std::max(1, rec_.inCh));
        const size_t frames = rec_.scratch.size() / inCh;
        for (auto& l : rec_.lanes) {
            const size_t before = l.data.size(), lc = size_t(l.channels);
            l.data.resize(before + frames * lc);
            for (size_t i = 0; i < frames; ++i)
                for (size_t c = 0; c < lc; ++c) l.data[before + i * lc + c] = rec_.scratch[i * inCh + size_t(l.first) + c];
            if (l.file && !l.writeFailed && frames) l.writeFailed = !l.file->append(l.data.data() + before, frames);
        }
        rec_.scratch.clear();
    }
    rec_.active = false;
    republish();  // el bucle vuelve a ser el de la cancion, por si ha cambiado mientras tanto
    const uint64_t dropped = engine_.droppedCaptureFrames();
    const int sr = project_.sampleRate;
    std::vector<recovery::Take::Lane> left;  // lo que no cabe ahora en la memoria: esta en su WAV
    if (!rec_.noted) describeTake();  // tan corta que no dio tiempo a apuntarla
    const fs::path& notes = desk_.dir();

    std::vector<std::shared_ptr<MediaItem>> items(rec_.lanes.size());
    int64_t frames = 0;
    bool anyEmpty = false, any = false;
    for (size_t i = 0; i < rec_.lanes.size(); ++i) {
        RecordLane& l = rec_.lanes[i];
        std::string err;
        fs::path filePath = l.file ? l.file->path() : fs::path();
        if (l.file && !l.file->close(err)) toast(err, kRed, 12);
        const int64_t lf = int64_t(l.data.size()) / std::max(1, l.channels);
        frames = std::max(frames, lf);
        if (rec_.take.start < 0 || lf == 0) {
            std::error_code ec;
            if (!filePath.empty() && fs::file_size(filePath, ec) <= 64) fs::remove(filePath, ec);  // archivo vacio
            anyEmpty = true;
            continue;
        }
        auto buf = std::make_shared<AudioBuffer>();
        const std::string why = attempt([&] {
            if (l.channels == 1) {  // sin copiarla: una toma larga no cabe dos veces en un movil
                buf->sampleRate = sr;
                buf->frames = lf;
                buf->channels.push_back(std::move(l.data));
                return;
            }
            buf->allocate(l.channels, lf, sr);
            for (int64_t k = 0; k < lf; ++k)
                for (int c = 0; c < l.channels; ++c)
                    buf->channels[size_t(c)][size_t(k)] = l.data[size_t(k) * size_t(l.channels) + size_t(c)];
        });
        l.data = {};
        if (!why.empty()) {
            // Al soltar la captura queda justo el sitio que faltaba: se vuelve a leer de su archivo.
            keepSpareMemory();
            std::string again;
            const AudioBufferPtr whole = l.writeFailed ? nullptr : decodeMedia(filePath, sr, again);
            if (!whole) {
                left.push_back(rec_.take.lanes[i]);
                continue;
            }
            buf = std::make_shared<AudioBuffer>(*whole);
        }

        auto item = std::make_shared<MediaItem>();
        item->id = newId();
        item->path = pathToUtf8(filePath);
        item->name = pathToUtf8(filePath.filename());
        item->info.ok = true;
        item->info.sampleRate = sr;
        item->info.channels = l.channels;
        item->info.frames = lf;
        item->info.format = "wav";
        item->buffer = buf;
        item->peaks = std::make_shared<PeakCache>(buf);
        // El disco se lleno a mitad: aqui esta entera y alli, cortada. Se escribe otra vez; si no cabe, lo hara al guardar.
        if (l.writeFailed) item->pendingWrite = !writeWav(filePath, *buf, WavWriteOptions{WavFormat::Float32, false}, err);
        items[i] = item;
        any = true;
    }

    if (!left.empty()) {
        takeLeft_ = rec_.take;
        takeLeft_.lanes = std::move(left);
        std::string err;
        recovery::writeTake(notes, takeLeft_, err);
        offer("La toma de «" + takeLeft_.lanes[0].name + "» está grabada, pero ahora no cabe en la memoria. Cierra algo (otras pestañas o programas) y prueba otra vez.",
              {{"Volver a intentarlo", [this] { retryTake(); }}}, kRed, 3600);
    }
    if (!any) {
        if (takeLeft_.lanes.empty()) {
            toast("No se grabó nada (se detuvo antes de empezar)", kText2, 4);
            recovery::clearTake(notes);
        }
        rec_ = RecordState();
        return;
    }
    if (anyEmpty) toast("Alguna pista no recibió audio", kYellow, 6);
    const Placed done = placeTakes(rec_.take, items, items.size() > 1 ? "Grabar tomas (" + std::to_string(items.size()) + " pistas)" : "Grabar toma");
    // En la cancion ya esta, pero solo aqui dentro: hasta que haya copia, la nota de la toma se queda. En el navegador, hasta que confirme
    // que el audio ha entrado: puede no quedar sitio.
    const bool copied = settings_.autosaveMinutes > 0 && autosaveTick(true) && takeLeft_.lanes.empty();
    if (copied && !platform::kIsWeb) recovery::clearTake(notes);
    const int ticket = platform::persistStorage();
    if (copied && platform::kIsWeb) takeNoteTicket_ = ticket;
    if (platform::kIsWeb && phone::touch()) micDrop_ = ImGui::GetTime() + 8;

    const size_t placed = done.tracks, maxTakes = done.takes;
    if (placed == 0) {
        toast(done.missedPunch ? "La toma no llegó a la región de pinchazo: el archivo se guardó, pero no cambia nada "
                                 "del proyecto"
                               : "La toma era demasiado corta para crear un clip",
              kYellow, 10);
        rec_ = RecordState();
        return;
    }
    if (!rec_.cut.empty()) {
        const double at = double(rec_.take.start + frames) / sr;
        char when[24];
        std::snprintf(when, sizeof when, " en %d:%02d", int(at) / 60, int(at) % 60);
        offer(rec_.cut + (rec_.take.loop ? "" : when) + ". Lo que has cantado hasta ahí está en su pista. Para seguir, pulsa grabar.", {}, kYellow, 20);
        revealTrack_ = selectedTrack_;
        rec_ = RecordState();
        return;
    }
    std::string msg = (placed > 1 ? std::to_string(placed) + " pistas grabadas: " : std::string("Toma grabada: ")) +
                      formatTime(double(frames) / sr);
    if (rec_.take.punch) msg += " (pinchazo " + formatBarsBeats(rec_.take.punchIn) + " - " + formatBarsBeats(rec_.take.punchOut) + ")";
    if (maxTakes > 1) msg += " - " + std::to_string(maxTakes) + " tomas (una por vuelta del bucle)";
    std::vector<std::pair<std::string, std::function<void()>>> more;
    if (!done.over.empty()) {
        msg += ". Suena esta; la de antes sigue en sus tomas";
        if (!takeLanes_.count(done.over)) more = {{"Ver las tomas", [this, id = done.over] { takeLanes_.insert(id); }}};
    }
    unsigned tone = kGreen;
    if (rec_.latencyMeasured && settings_.compensateLatency) {
        char b[64];
        std::snprintf(b, sizeof b, ". Latencia compensada: %.0f ms", 1000.0 * double(rec_.take.latency) / sr);
        msg += b;
    } else if (rec_.latencyMeasured) {
        msg += ". Compensación de latencia desactivada", tone = kYellow;
    } else if (!std::exchange(latencyTold_, true)) {
        msg += ". Si suena tarde respecto a la música, mide la latencia una vez en Audio y dispositivos", tone = kYellow;
    }
    offer(msg + ".", more, tone, tone == kGreen && more.empty() ? 6 : 10);
    if (dropped > 0) {
        const double secs = double(dropped) / sr;
        char t[64];
        std::snprintf(t, sizeof t, secs < 0.1 ? "Faltan %.0f ms" : "Faltan %.1f s", secs < 0.1 ? secs * 1000 : secs);
        std::string text = t;
        std::replace(text.begin(), text.end(), '.', ',');
        toast(text + " de la grabación: el ordenador iba muy cargado. Ese trozo está en silencio y lo demás, en su sitio.", kRed, 15);
    }
    rec_ = RecordState();
}

void App::startLatencyMeasurement() {
    if (rec_.active || lat_.running) return;
    if (!ensureInput()) return;
    if (platform::kIsWeb && webMicState() != "ok") {
        toast("Permite el uso del micrófono en el navegador y vuelve a intentarlo", kYellow, 8);
        return;
    }
    if (engine_.playRequested()) engine_.pause();
    const int sr = engine_.stats().sampleRate > 0 ? engine_.stats().sampleRate : project_.sampleRate;
    lat_.prevSig = lat_.sig;
    lat_.sig = std::make_shared<LatencyTestSignal>(makeLatencyTestSignal(sr));
    lat_.cap.clear();
    std::vector<float> stale;
    engine_.drainCapture(stale);
    lat_.key = latencyKey();
    lat_.has = false;
    lat_.running = true;
    lat_.startedAt = ImGui::GetTime();
    engine_.startLatencyTest(&lat_.sig->signal, lat_.sig->maxLatency + sr / 10);
}

// ---------------------------------------------------------------------------
// Seccion "Entrada y grabacion" del dialogo de audio
// ---------------------------------------------------------------------------

void App::drawRecordingSection() {
    const float s = uiScale();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Entrada y grabación");
    ImGui::PopFont();
    if (audioAtMic_ > 0) --audioAtMic_, ImGui::SetScrollHereY(0);  // el primer fotograma aún no sabe lo que mide la ventana
    bool en = settings_.inputEnabled;
    if (ui::checkbox("Activar entrada de audio", &en)) {
        settings_.inputEnabled = en;
        applyAudioSettings();
    }
    ImGui::SameLine();
    helpMarker(platform::kIsWeb ? "El navegador pedirá permiso para usar el micrófono. El audio no sale de este "
                                  "dispositivo: se guarda solo en este navegador."
                                : "Abre la entrada junto con la salida (modo dúplex). El audio grabado se guarda solo "
                                  "en este equipo.");
    if (!settings_.inputEnabled) {
        ImGui::TextDisabled("Actívala para grabar, oírte y medir la latencia.");
        return;
    }

    static std::vector<std::string> ins;
    static bool listed = false;
    if (!platform::kIsWeb) {
        if (!listed || ImGui::IsWindowAppearing()) {
            ins = engine_.inputDevices();
            listed = true;
        }
        ImGui::TextUnformatted("Entrada");
        labelGap(170);
        ImGui::SetNextItemWidth(-1);
        if (ui::beginCombo("##in", settings_.inputDevice.empty() ? "Predeterminada del sistema"
                                                                     : settings_.inputDevice.c_str())) {
            bool changed = false;
            if (ImGui::Selectable("Predeterminada del sistema", settings_.inputDevice.empty())) {
                settings_.inputDevice.clear();
                changed = true;
            }
            for (auto& o : ins)
                if (ImGui::Selectable(o.c_str(), o == settings_.inputDevice)) {
                    settings_.inputDevice = o;
                    changed = true;
                }
            ImGui::EndCombo();
            if (changed) applyAudioSettings();
        }
    } else {
        const std::string mic = webMicState();
        ImGui::TextUnformatted("Micrófono");
        labelGap(170);
        if (mic == "ok")
            ImGui::TextColored(vec(kGreen), settings_.cleanMic ? "Permitido (quitando ruido y eco)" : "Permitido (sin cancelación de eco ni control automático)");
        else if (mic == "pending")
            ImGui::TextColored(vec(kYellow), "Esperando permiso del navegador...");
        else if (mic.rfind("error", 0) == 0)
            ImGui::TextColored(vec(kRed), "Denegado o no disponible: %s", mic.c_str() + std::min<size_t>(mic.size(), 7));
        else
            ImGui::TextDisabled("Sin abrir");
    }
    auto st = engine_.stats();
    if (!st.inputRunning) {
        ImGui::TextColored(vec(kRed), "Entrada no disponible: %s",
                           st.inputError.empty() ? "pulsa Aplicar o revisa el dispositivo" : st.inputError.c_str());
    }

    ImGui::TextUnformatted("Canales");
    labelGap(170);
    int mode = settings_.inputMode;
    bool modeChanged = ui::radio("Mono (entrada 1)", &mode, 1);
    ui::sameLineIfFits(ui::markWidth("Mono (entrada 2)"));
    modeChanged |= ui::radio("Mono (entrada 2)", &mode, 2);
    ui::sameLineIfFits(ui::markWidth("Estéreo"));
    modeChanged |= ui::radio("Estéreo", &mode, 0);
    if (modeChanged && !rec_.active) settings_.inputMode = mode;

    ImGui::TextUnformatted("Nivel de entrada");
    labelGap(170);
    levelBar(ImVec2(std::min(ImGui::GetContentRegionAvail().x - 90 * s, 320 * s), 14 * s), inputMeter_.db[0], inputMeter_.db[1], inputMeter_.hold[0], inputMeter_.hold[1]);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", formatDb(std::max(inputMeter_.hold[0], inputMeter_.hold[1])).c_str());

    if (platform::kIsWeb) {
        if (ui::checkbox("Quitar ruido y eco al grabar", &settings_.cleanMic)) {
            platform::webMicCleanup(settings_.cleanMic);
            applyAudioSettings();
        }
        ImGui::SameLine();
        helpMarker("Lo hace el navegador, y la voz entra filtrada: suena peor. Sirve en un sitio con mucho ruido o si grabas sin auriculares.");
    }
    ui::checkbox("Monitorizar la entrada", &settings_.monitorInput);
    ImGui::SameLine();
    helpMarker("Se oye la entrada por la salida, con la latencia del sistema. Usa auriculares: con altavoces se "
               "acopla. Si tu interfaz tiene monitorización directa, es mejor dejar esto apagado.");
    if (settings_.monitorInput) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140 * s);
        ui::sliderFloat("##mong", &settings_.monitorGainDb, -40.0f, 6.0f, "%.0f dB");
    }

    ImGui::Separator();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Metrónomo");
    ImGui::PopFont();
    ui::checkbox("Al reproducir y grabar", &settings_.metronome);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140 * s);
    ui::sliderFloat("##metg", &settings_.metronomeGainDb, -40.0f, 6.0f, "%.0f dB");
    ImGui::TextUnformatted("Cuenta previa al grabar");
    labelGap(170);
    ui::radio("Ninguna", &settings_.countInBars, 0);
    ui::sameLineIfFits(ui::markWidth("1 compás"));
    ui::radio("1 compás", &settings_.countInBars, 1);
    ui::sameLineIfFits(ui::markWidth("2 compases"));
    ui::radio("2 compases", &settings_.countInBars, 2);
    ImGui::TextDisabled("El metrónomo no se graba ni se exporta.");

    ImGui::Separator();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Latencia de ida y vuelta");
    ImGui::PopFont();
    const int sr = st.sampleRate > 0 ? st.sampleRate : 48000;
    char b[200];
    const bool sameCfg = settings_.measuredLatency >= 0 && settings_.measuredLatencyKey == latencyKey();
    if (sameCfg) {
        std::snprintf(b, sizeof b, "Medida: %.1f ms (%lld muestras) con la configuración actual",
                      1000.0 * double(settings_.measuredLatency) / sr, (long long)settings_.measuredLatency);
        ImGui::TextColored(vec(kGreen), "%s", b);
    } else if (settings_.measuredLatency >= 0) {
        ImGui::TextColored(vec(kYellow), "La medida guardada es de otra configuración (dispositivo o búfer): vuelve a medir.");
    } else {
        ImGui::TextColored(vec(kYellow), "Sin medir: las tomas no se compensan.");
    }
    if (st.running) {
        std::snprintf(b, sizeof b, "Estimación del sistema (no medida): salida %.1f ms + entrada %.1f ms",
                      st.reportedOutputLatencyMs, st.reportedInputLatencyMs);
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", b);
        ImGui::PopTextWrapPos();
    }
    ui::checkbox("Compensar la latencia medida al grabar", &settings_.compensateLatency);
    ImGui::TextWrapped("Para medir: une con un cable la salida y la entrada de la interfaz, o acerca el micrófono al "
                       "altavoz con volumen moderado. Sonarán cinco chasquidos de ruido (unos 2,5 s).");
    ImGui::BeginDisabled(lat_.running || rec_.active || !st.inputRunning);
    if (ImGui::Button(lat_.running ? "Midiendo..." : "Medir latencia", ImVec2(160 * s, 0))) startLatencyMeasurement();
    ImGui::EndDisabled();
    if (lat_.has) {
        const auto& r = lat_.result;
        if (r.valid) {
            std::snprintf(b, sizeof b, "Resultado: %.2f ms (%lld muestras), %d/%d ráfagas, correlación mínima %.2f%s",
                          r.ms, (long long)r.frames, r.burstsFound, r.burstsTotal, r.minCorrelation,
                          r.inverted ? ", polaridad invertida" : "");
            ImGui::TextColored(vec(kGreen), "%s", b);
        } else {
            ImGui::PushTextWrapPos(0);
            ImGui::TextColored(vec(kYellow), "%s", r.message.c_str());
            ImGui::PopTextWrapPos();
        }
    }
}

}  // namespace surge
