// Grabacion: entrada, pista armada, tomas, metronomo y medicion de latencia.
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "dsp/analysis/peak_cache.h"
#include "services/projects/project_io.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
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
        toast("No se puede cambiar la pista armada mientras se graba", kYellow, 3);
        return;
    }
    for (auto& t : project_.tracks) t.armed = on && t.id == id;
    // Armar no es una edicion del proyecto (no entra en el historial ni marca cambios).
    if (on && !settings_.inputEnabled) ensureInput();
}

bool App::ensureInput() {
    if (!settings_.inputEnabled) {
        settings_.inputEnabled = true;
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
        toast("Espera a que termine la medicion de latencia", kYellow, 3);
        return false;
    }
    if (!hasProject_) newUntitledProject();
    if (!ensureInput()) return false;
    if (platform::kIsWeb) {
        const std::string mic = webMicState();
        if (mic == "pending") {
            toast("Permite el uso del microfono en el navegador y vuelve a pulsar Grabar", kYellow, 8);
            return false;
        }
        if (mic.rfind("error", 0) == 0) {
            toast("El navegador no deja usar el microfono (" + mic.substr(std::min<size_t>(mic.size(), 7)) +
                      "). Revisa los permisos del sitio.",
                  kRed, 10);
            return false;
        }
    }

    // Pista: la armada; si no hay, la seleccionada; si tampoco, una nueva.
    std::string tid = armedTrackId();
    if (tid.empty() && project_.findTrack(selectedTrack_) && !project_.findTrack(selectedTrack_)->isInstrument())
        tid = selectedTrack_;
    if (tid.empty()) {
        beginEdit("Nueva pista de grabacion");
        tid = edit::addTrack(project_, "Grabacion", TrackRole::LeadVocal).id;
        endEdit();
    }
    for (auto& t : project_.tracks) t.armed = t.id == tid;
    const Track* track = project_.findTrack(tid);
    if (!track) return false;

    // Archivo de la toma (nunca se borra: si se deshace, el archivo sigue en disco).
    fs::path dir;
    if (!projectDir().empty())
        dir = pathFromUtf8(projectDir()) / "Audio" / "Recordings";
    else
        dir = (settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(settings_.projectsDir)) /
              "Grabaciones";
    std::error_code ec;
    fs::create_directories(dir, ec);
    const std::string base = sanitizeFileName(track->name.empty() ? "Toma" : track->name);
    fs::path file = dir / pathFromUtf8(base + "_" + timestampForFilename() + ".wav");
    for (int i = 2; fs::exists(file, ec); ++i)
        file = dir / pathFromUtf8(base + "_" + timestampForFilename() + "_" + std::to_string(i) + ".wav");

    rec_ = RecordState();
    rec_.mode = settings_.inputMode;
    rec_.channels = rec_.mode == 0 ? 2 : 1;
    rec_.trackId = tid;
    rec_.trackName = track->name;
    rec_.file = std::make_unique<WavStreamWriter>();
    std::string err;
    if (!rec_.file->open(file, rec_.channels, project_.sampleRate, err)) {
        toast(err + ": " + pathToUtf8(file), kRed, 10);
        rec_ = RecordState();
        return false;
    }
    rec_.latency = latencyCompensation(rec_.latencyMeasured);

    std::vector<float> stale;
    engine_.drainCapture(stale);
    engine_.setRecording(true);
    rec_.active = true;

    if (!engine_.playRequested()) {
        playStartPos_ = engine_.position();
        rec_.loop = project_.loopEnabled && project_.loopEnd > project_.loopStart;
        rec_.loopStart = project_.loopStart;
        rec_.loopEnd = project_.loopEnd;
        const int64_t countIn =
            settings_.countInBars > 0 ? int64_t(std::llround(project_.samplesPerBar() * settings_.countInBars)) : 0;
        engine_.playWithCountIn(countIn);
    } else {
        // Pinchazo durante la reproduccion: el loop activo tambien reparte tomas.
        rec_.loop = project_.loopEnabled && project_.loopEnd > project_.loopStart;
        rec_.loopStart = project_.loopStart;
        rec_.loopEnd = project_.loopEnd;
    }
    toast(settings_.countInBars > 0 && !engine_.isPlaying() ? "Cuenta previa... luego graba en " + track->name
                                                              : "Grabando en " + track->name,
          kRed, 3);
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

    // Medidor de entrada.
    {
        float l = 0, r = 0;
        engine_.takeInputPeaks(l, r);
        const double now = ImGui::GetTime();
        const float dt = ImGui::GetIO().DeltaTime;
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

    // Captura de la toma.
    if (rec_.active) {
        rec_.scratch.clear();
        engine_.drainCapture(rec_.scratch);
        const size_t frames = rec_.scratch.size() / 2;
        if (frames) {
            const size_t before = rec_.data.size();
            if (rec_.channels == 2) {
                rec_.data.insert(rec_.data.end(), rec_.scratch.begin(), rec_.scratch.begin() + long(frames * 2));
            } else {
                const size_t c = rec_.mode == 2 ? 1 : 0;
                rec_.data.resize(before + frames);
                for (size_t i = 0; i < frames; ++i) rec_.data[before + i] = rec_.scratch[2 * i + c];
            }
            if (rec_.file && !rec_.writeFailed && !rec_.file->append(rec_.data.data() + before, frames)) {
                rec_.writeFailed = true;
                toast("No se puede escribir la toma en el disco (lleno o sin permiso). La grabacion sigue en memoria.",
                      kRed, 12);
            }
        }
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
                lat_.result = measureLatency(*lat_.sig, strongestChannel(lat_.cap));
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
                toast("Medicion de latencia no valida: " + lat_.result.message, kYellow, 10);
            }
        }
    }
}

void App::finishRecording() {
    engine_.setRecording(false);
    rec_.scratch.clear();
    engine_.drainCapture(rec_.scratch);  // lo que quedase (el motor ya no anade nada)
    rec_.active = false;
    const int64_t startPos = engine_.recordStartPosition();
    const uint64_t dropped = engine_.droppedCaptureFrames();
    std::string err;
    fs::path filePath = rec_.file ? rec_.file->path() : fs::path();
    if (rec_.file && !rec_.file->close(err)) toast(err, kRed, 12);
    const int64_t frames = int64_t(rec_.data.size()) / std::max(1, rec_.channels);
    if (startPos < 0 || frames == 0) {
        std::error_code ec;
        if (!filePath.empty() && fs::file_size(filePath, ec) <= 64) fs::remove(filePath, ec);  // archivo vacio
        toast("No se grabo nada (se detuvo antes de empezar)", kText2, 4);
        rec_ = RecordState();
        return;
    }

    auto buf = std::make_shared<AudioBuffer>();
    buf->allocate(rec_.channels, frames, project_.sampleRate);
    for (int64_t i = 0; i < frames; ++i)
        for (int c = 0; c < rec_.channels; ++c)
            buf->channels[size_t(c)][size_t(i)] = rec_.data[size_t(i) * size_t(rec_.channels) + size_t(c)];
    rec_.data.clear();
    rec_.data.shrink_to_fit();

    const int sr = project_.sampleRate;
    auto segs = edit::recordSegments(startPos, rec_.latency, frames, rec_.loop, rec_.loopStart, rec_.loopEnd,
                                     rec_.loop ? sr / 5 : 1);
    if (segs.empty()) segs = edit::recordSegments(startPos, rec_.latency, frames, rec_.loop, rec_.loopStart, rec_.loopEnd, 1);

    auto item = std::make_shared<MediaItem>();
    item->id = newId();
    item->path = pathToUtf8(filePath);
    item->name = pathToUtf8(filePath.filename());
    item->info.ok = true;
    item->info.sampleRate = sr;
    item->info.channels = rec_.channels;
    item->info.frames = frames;
    item->info.format = "wav";
    item->buffer = buf;
    item->peaks = std::make_shared<PeakCache>(buf);
    pool_.add(item);

    if (segs.empty() || !project_.findTrack(rec_.trackId)) {
        toast("Toma guardada en " + item->path + ", pero era demasiado corta para crear un clip", kYellow, 10);
        rec_ = RecordState();
        return;
    }
    beginEdit("Grabar toma");
    auto ids = edit::addRecordedTakes(project_, rec_.trackId, *item, segs, rec_.trackName);
    for (auto& id : ids)
        if (const Clip* c = project_.findClip(id); c && !c->muted) selectedClip_ = id;
    selectedTrack_ = rec_.trackId;
    multiSel_.clear();
    endEdit();
    platform::persistStorage();

    std::string msg = "Toma grabada: " + formatTime(double(frames) / sr);
    if (ids.size() > 1) msg += " - " + std::to_string(ids.size()) + " tomas (una por vuelta del loop)";
    char b[96];
    if (rec_.latencyMeasured && settings_.compensateLatency) {
        std::snprintf(b, sizeof b, ". Latencia compensada: %.1f ms (medida)", 1000.0 * double(rec_.latency) / sr);
        msg += b;
        toast(msg, kGreen, 6);
    } else if (rec_.latencyMeasured) {
        toast(msg + ". Compensacion de latencia desactivada.", kYellow, 8);
    } else {
        toast(msg + ". Sin compensar latencia: midela en Audio y dispositivos para que la toma quede en su sitio.",
              kYellow, 10);
    }
    if (dropped > 0)
        toast("Se perdieron " + std::to_string(dropped) + " muestras de entrada (el sistema iba muy cargado)", kRed, 12);
    rec_ = RecordState();
}

void App::startLatencyMeasurement() {
    if (rec_.active || lat_.running) return;
    if (!ensureInput()) return;
    if (platform::kIsWeb && webMicState() != "ok") {
        toast("Permite el uso del microfono en el navegador y vuelve a intentarlo", kYellow, 8);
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
    ImGui::TextUnformatted("Entrada y grabacion");
    ImGui::PopFont();
    bool en = settings_.inputEnabled;
    if (ImGui::Checkbox("Activar entrada de audio", &en)) {
        settings_.inputEnabled = en;
        applyAudioSettings();
    }
    ImGui::SameLine();
    helpMarker(platform::kIsWeb ? "El navegador pedira permiso para usar el microfono. El audio no sale de este "
                                  "dispositivo: se guarda solo en este navegador."
                                : "Abre la entrada junto con la salida (modo duplex). El audio grabado se guarda solo "
                                  "en este equipo.");
    if (!settings_.inputEnabled) {
        ImGui::TextDisabled("Activala para grabar, monitorizar y medir la latencia.");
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
        if (ImGui::BeginCombo("##in", settings_.inputDevice.empty() ? "Predeterminada del sistema"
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
        ImGui::TextUnformatted("Microfono");
        labelGap(170);
        if (mic == "ok")
            ImGui::TextColored(vec(kGreen), "Permitido (sin cancelacion de eco ni control automatico)");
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
    bool modeChanged = ImGui::RadioButton("Mono (entrada 1)", &mode, 1);
    ImGui::SameLine();
    modeChanged |= ImGui::RadioButton("Mono (entrada 2)", &mode, 2);
    ImGui::SameLine();
    modeChanged |= ImGui::RadioButton("Estereo", &mode, 0);
    if (modeChanged && !rec_.active) settings_.inputMode = mode;

    ImGui::TextUnformatted("Nivel de entrada");
    labelGap(170);
    levelMeter(ImVec2(std::min(ImGui::GetContentRegionAvail().x, 320 * s), 14 * s), inputMeter_.db[0], inputMeter_.db[1],
               inputMeter_.hold[0], inputMeter_.hold[1], inputMeter_.hold[0] > -0.1f || inputMeter_.hold[1] > -0.1f);
    ImGui::SameLine();
    ImGui::TextDisabled("%s", formatDb(std::max(inputMeter_.hold[0], inputMeter_.hold[1])).c_str());

    ImGui::Checkbox("Monitorizar la entrada", &settings_.monitorInput);
    ImGui::SameLine();
    helpMarker("Se oye la entrada por la salida, con la latencia del sistema. Usa auriculares: con altavoces se "
               "acopla. Si tu interfaz tiene monitorizacion directa, es mejor dejar esto apagado.");
    if (settings_.monitorInput) {
        ImGui::SameLine();
        ImGui::SetNextItemWidth(140 * s);
        ImGui::SliderFloat("##mong", &settings_.monitorGainDb, -40.0f, 6.0f, "%.0f dB");
    }

    ImGui::Separator();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Metronomo");
    ImGui::PopFont();
    ImGui::Checkbox("Al reproducir y grabar", &settings_.metronome);
    ImGui::SameLine();
    ImGui::SetNextItemWidth(140 * s);
    ImGui::SliderFloat("##metg", &settings_.metronomeGainDb, -40.0f, 6.0f, "%.0f dB");
    ImGui::TextUnformatted("Cuenta previa al grabar");
    labelGap(170);
    ImGui::RadioButton("Ninguna", &settings_.countInBars, 0);
    ImGui::SameLine();
    ImGui::RadioButton("1 compas", &settings_.countInBars, 1);
    ImGui::SameLine();
    ImGui::RadioButton("2 compases", &settings_.countInBars, 2);
    ImGui::TextDisabled("El metronomo no se graba ni se exporta.");

    ImGui::Separator();
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted("Latencia de ida y vuelta");
    ImGui::PopFont();
    const int sr = st.sampleRate > 0 ? st.sampleRate : 48000;
    char b[200];
    const bool sameCfg = settings_.measuredLatency >= 0 && settings_.measuredLatencyKey == latencyKey();
    if (sameCfg) {
        std::snprintf(b, sizeof b, "Medida: %.1f ms (%lld muestras) con la configuracion actual",
                      1000.0 * double(settings_.measuredLatency) / sr, (long long)settings_.measuredLatency);
        ImGui::TextColored(vec(kGreen), "%s", b);
    } else if (settings_.measuredLatency >= 0) {
        ImGui::TextColored(vec(kYellow), "La medida guardada es de otra configuracion (dispositivo o bufer): vuelve a medir.");
    } else {
        ImGui::TextColored(vec(kYellow), "Sin medir: las tomas no se compensan.");
    }
    if (st.running) {
        std::snprintf(b, sizeof b, "Estimacion del sistema (no medida): salida %.1f ms + entrada %.1f ms",
                      st.reportedOutputLatencyMs, st.reportedInputLatencyMs);
        ImGui::PushTextWrapPos(0);
        ImGui::TextDisabled("%s", b);
        ImGui::PopTextWrapPos();
    }
    ImGui::Checkbox("Compensar la latencia medida al grabar", &settings_.compensateLatency);
    ImGui::TextWrapped("Para medir: une con un cable la salida y la entrada de la interfaz, o acerca el microfono al "
                       "altavoz con volumen moderado. Sonaran cinco chasquidos de ruido (unos 2,5 s).");
    ImGui::BeginDisabled(lat_.running || rec_.active || !st.inputRunning);
    if (ImGui::Button(lat_.running ? "Midiendo..." : "Medir latencia", ImVec2(160 * s, 0))) startLatencyMeasurement();
    ImGui::EndDisabled();
    if (lat_.has) {
        const auto& r = lat_.result;
        if (r.valid) {
            std::snprintf(b, sizeof b, "Resultado: %.2f ms (%lld muestras), %d/%d rafagas, correlacion minima %.2f%s",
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
