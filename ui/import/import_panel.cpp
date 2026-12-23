#include "ui/import/import_panel.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <thread>
#include <utility>

#include "dsp/analysis/tempo_key.h"
#include "engine/audio/media_decoder.h"
#include "engine/timeline/clip_grid.h"
#include "imgui.h"
#include "services/import/convert_media.h"
#include "services/import/import_place.h"
#include "services/import/import_plan.h"
#include "services/media/links.h"
#include "services/midi/smf.h"
#include "services/lyrics/lyrics.h"
#include "services/projects/project_io.h"
#include "services/song/song.h"
#include "services/util/failure.h"
#include "services/util/zip_reader.h"
#include "ui/app.h"
#include "ui/components/widgets.h"
#include "ui/fx/fx.h"
#include "ui/heavy.h"
#include "ui/mobile/phone.h"
#include "ui/platform/file_dialogs.h"
#include "ui/theme/theme.h"
#include "ui/timeline/clip_tools.h"
#include "ui/voice_lab/voice_ui.h"

namespace surge {

using namespace ui;
using namespace theme;

namespace importui {
namespace {

using import::Follow;
using import::Found;
using import::Kind;
using import::Layout;

constexpr int kBars = 56;  // de la onda en miniatura

enum class State {
    Waiting,
    Opening,
    Ready,
    Failed,
    Tools  // hacen falta las herramientas de enlaces para este formato
};

struct Row {
    Found file;
    State state = State::Waiting;
    std::shared_ptr<DecodeProgress> progress;
    std::string why;  // por que no se ha podido abrir
    std::shared_ptr<MediaItem> item;
    std::shared_ptr<smf::File> midi;
    std::string words;  // si es una letra, su texto
    std::string path;   // donde esta el audio en disco
    bool made = false;  // ese archivo lo ha hecho el programa (sale de un ZIP o se ha convertido)
    std::vector<float> bars;
    std::string name;
    TrackRole role = TrackRole::Other;
    bool use = true;
    bool measured = false;
    analysis::TempoResult tempo;
    bool keyKnown = false, minor = false;
    int key = 0;

    bool usable() const { return state != State::Failed && state != State::Tools; }
    bool busy() const { return state == State::Waiting || state == State::Opening; }
};

struct Box {
    std::vector<Row> rows;
    std::vector<std::string> problems;
    int skipped = 0;
    bool direct = false;     // un archivo suelto: sin ventana
    bool scanning = false;   // recorriendo carpetas o el ZIP
    bool dead = false;       // descartado: solo se espera a que acaben sus trabajos
    bool wanted = false;     // se ha pulsado Importar y falta acabar de abrir
    bool focus = true;
    int running = 0;
    bool measuring = false;
    std::string trackId;
    int64_t at = 0;
    bool dropped = false;    // se solto en un punto de la Playlist
    fs::path work;           // carpeta de lo que sale de un ZIP o se convierte
    std::set<std::string> zips;
    int layout = 0, where = 0, tempo = 2;
    bool touchedWhere = false, touchedTempo = false, matchKey = false;
    float footH = 0;
};
using BoxPtr = std::shared_ptr<Box>;
std::vector<BoxPtr> g_boxes;

std::string count(size_t n, const char* one, const char* many) { return std::to_string(n) + " " + (n == 1 ? one : many); }

std::string bpmText(double v) {
    char b[32];
    std::snprintf(b, sizeof b, std::fabs(v - std::round(v)) < 0.05 ? "%.0f BPM" : "%.1f BPM", v);
    std::string s = b;
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

// ---------------------------------------------------------------- Archivos

// Lo ha traido la pagina y nadie mas lo usa: o pasa al proyecto o se quita.
bool arrived(const std::string& path) { return platform::kIsWeb && path.rfind(platform::kArrivals, 0) == 0; }

void dropArrival(const std::string& path) {
    if (!arrived(path)) return;
    std::error_code ec;
    fs::remove(pathFromUtf8(path), ec);
    fs::remove(pathFromUtf8(path).parent_path(), ec);  // cada uno llega en su carpeta
}

bool sameContent(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (!fs::exists(b, ec) || fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    std::vector<char> p(1 << 18), q(1 << 18);
    while (x && y) {
        x.read(p.data(), std::streamsize(p.size()));
        y.read(q.data(), std::streamsize(q.size()));
        if (x.gcount() != y.gcount() || std::memcmp(p.data(), q.data(), size_t(x.gcount())) != 0) return false;
    }
    return x.eof() && y.eof();
}

// La carpeta de un proyecto soltada en la pagina: pasa entera a los proyectos, con sus audios. Un .surge suelto se queda como esta.
std::string adopt(const App& app, const std::string& file) {
    const fs::path dir = pathFromUtf8(file).parent_path();
    if (!arrived(file) || pathToUtf8(dir.parent_path()) + "/" == platform::kArrivals) return file;
    std::error_code ec;
    const fs::path home = pathFromUtf8(app.settings_.projectsDir);
    fs::create_directories(home, ec);
    const fs::path to = uniquePath(home / dir.filename());
    fs::rename(dir, to, ec);
    if (ec) return file;
    fs::path song = to / pathFromUtf8(file).filename();
    if (to.filename() != dir.filename()) {  // ya habia una: esta es «Canción (2)», y asi se tiene que ver en la lista
        const fs::path named = to / pathFromUtf8(pathToUtf8(to.filename()) + ".surge");
        fs::rename(song, named, ec);
        if (!ec) song = named;
    }
    return pathToUtf8(song);
}

// Donde se quedan los audios que salen de un ZIP o se han convertido.
fs::path folder(const App& app) {
    if (!app.projectDir().empty()) return pathFromUtf8(app.projectDir()) / "Audio" / "Importados";
    return (app.settings_.projectsDir.empty() ? defaultDocumentsDirectory() : pathFromUtf8(app.settings_.projectsDir)) / "Grabaciones" / "Importados";
}

constexpr const char* kWork = ".importando-";

// Restos de un cierre inesperado. De hoy no: puede ser de otra ventana del programa.
void sweep(const fs::path& dir) {
    std::error_code ec;
    for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
        std::error_code e;
        if (pathToUtf8(it->path().filename()).rfind(kWork, 0) != 0) continue;
        const auto age = fs::file_time_type::clock::now() - fs::last_write_time(it->path(), e);
        if (!e && age > std::chrono::hours(24)) fs::remove_all(it->path(), e);
    }
}

struct Opened {
    std::shared_ptr<MediaItem> item;
    std::shared_ptr<smf::File> midi;
    std::vector<float> bars;
    std::string path, error;
    bool made = false, tools = false;
};

// Lo que necesita un hilo para abrir un archivo sin tocar la aplicacion.
struct Opener {
    int rate = 48000;
    fs::path work;
    bool tools = false;
    voice::Paths paths;

    Opened operator()(const Found& f, DecodeProgress& prog) const {
        Opened o;
        std::error_code ec;
        fs::path src = pathFromUtf8(f.path);
        const std::string safe = sanitizeFileName(f.name);
        auto drop = [&](const fs::path& p) {
            std::error_code e;
            fs::remove(p, e);
        };
        if (f.zipped || f.kind == Kind::Convert) {
            fs::create_directories(work, ec);
            if (ec) {
                o.error = "No se puede escribir en la carpeta de grabaciones: " + ec.message();
                return o;
            }
        }
        if (f.zipped) {
            const fs::path out = work / pathFromUtf8(safe);
            if (!zipExtract(src, f.entry, out, o.error, &prog.cancel)) return o;
            src = out;
            o.made = true;
        } else if (arrived(f.path)) {
            o.made = true;
        }
        if (f.kind == Kind::Midi) {
            auto m = std::make_shared<smf::File>();
            const bool good = smf::readFile(pathToUtf8(src), *m, o.error);
            if (o.made) drop(src);
            o.made = false;
            size_t notes = 0;
            for (const auto& t : m->tracks) notes += t.notes.size();
            if (good && notes == 0) o.error = "No tiene notas";
            else if (good) o.midi = m;
            return o;
        }
        if (f.kind == Kind::Convert) {
            fs::path wav = work / pathFromUtf8(pathToUtf8(pathFromUtf8(safe).stem()) + ".wav");
            std::string why;
            bool good = import::systemConverter() && import::convertToWav(src, wav, why, &prog.fraction, &prog.cancel);
            if (!good && !prog.cancel.load()) {
                if (tools) {
                    const auto r = voice::runWorker(paths, voiceui::processRunner(), "media-decode", {{"in", pathToUtf8(src)}, {"out", pathToUtf8(wav)}}, nullptr, &prog.cancel, 0);
                    good = r.ok;
                    why = r.error;
                    if (good) wav = pathFromUtf8(r.result.value("path", pathToUtf8(wav)));
                } else {
                    o.tools = true;
                }
            }
            if (o.made) drop(src);
            o.made = false;
            if (!good) {
                o.error = why;
                return o;
            }
            src = wav;
            o.made = true;
        }
        MediaInfo info;
        auto buf = decodeMedia(src, rate, o.error, &prog, &info);
        if (buf && buf->frames <= 0) {
            o.error = "No tiene sonido";
            buf = nullptr;
        }
        if (!buf) {
            if (o.made) drop(src);
            o.made = false;
            return o;
        }
        o.item = std::make_shared<MediaItem>();
        o.item->id = newId();
        o.item->path = o.path = pathToUtf8(src);
        o.item->name = o.made ? pathToUtf8(src.filename()) : f.name;
        o.item->info = info;
        o.item->buffer = buf;
        o.item->stamp = fileStamp(src);
        const auto peaks = std::make_shared<PeakCache>(buf);
        o.item->peaks = peaks;
        o.bars.resize(kBars);
        for (int i = 0; i < kBars; ++i)
            for (int c = 0; c < buf->numChannels(); ++c) {
                float lo = 0, hi = 0;
                peaks->range(c, buf->frames * i / kBars, buf->frames * (i + 1) / kBars, lo, hi);
                o.bars[size_t(i)] = std::max({o.bars[size_t(i)], -lo, hi});
            }
        return o;
    }
};

// Lo que ha hecho el programa sale de la carpeta de trabajo y se queda con las grabaciones del proyecto.
void keep(const App& app, Row& r) {
    if (!r.made || !r.item) return;
    std::error_code ec;
    fs::create_directories(folder(app), ec);
    const fs::path from = pathFromUtf8(r.path);
    fs::path to = folder(app) / from.filename();
    r.made = false;
    if (sameContent(from, to)) {  // otra vez el mismo audio: vale el que ya esta
        fs::remove(from, ec);
        r.path = pathToUtf8(to);
        if (const auto had = app.pool_.findByPath(r.path); had && had->buffer && !had->missing) {
            r.item = had;
            return;
        }
    } else {
        to = uniquePath(to);
        fs::rename(from, to, ec);
        if (ec) {  // el proyecto ha cambiado de disco
            ec.clear();
            fs::copy_file(from, to, ec);
            if (ec) return;  // se queda donde esta, que tambien vale
        }
    }
    r.path = r.item->path = pathToUtf8(to);
    r.item->name = pathToUtf8(to.filename());
    r.item->stamp = fileStamp(to);
}

void discard(Box& b) {
    b.dead = true;
    for (Row& r : b.rows)
        if (r.progress) r.progress->cancel.store(true);
}

// ---------------------------------------------------------------- Tempo y tono

// Solo el principio: ni el tempo ni el tono miran mas alla de los tres primeros minutos.
std::shared_ptr<AudioBuffer> monoOf(const AudioBuffer& b) {
    const auto out = std::make_shared<AudioBuffer>();
    out->allocate(1, std::min<int64_t>(b.frames, int64_t(b.sampleRate) * 181), b.sampleRate);
    std::vector<float>& m = out->channels[0];
    const float k = 1.0f / float(std::max(1, b.numChannels()));
    for (const auto& ch : b.channels)
        for (size_t i = 0; i < m.size(); ++i) m[i] += ch[i] * k;
    return out;
}

using Measured = remote::Heard;

void note(Row& r, const Measured& m) {
    r.measured = true;
    r.tempo = import::withNamedTempo(m.tempo, import::tempoInName(r.file.name, m.tempo.ok ? m.tempo.bpm : 0));
    if (import::keyInName(r.file.name, r.key, r.minor)) {
        r.keyKnown = true;
    } else if (m.key.ok && m.key.confidence >= import::kSureKey) {
        r.keyKnown = true;
        r.key = m.key.key;
        r.minor = m.key.minor;
    }
}

void remember(const Row& r) {
    if (r.item && r.tempo.ok) clips::rememberTempo(r.item->id, r.tempo);
}

std::vector<import::Ready> ready(const Box& b) {
    std::vector<import::Ready> out;
    for (const Row& r : b.rows)
        if (r.use && r.item) out.push_back({r.item, r.name, r.role, r.tempo, r.keyKnown, r.key, r.minor});
    return out;
}

bool sameSong(const Box& b) {
    std::vector<double> sec;
    for (const Row& r : b.rows)
        if (r.use && r.item) sec.push_back(r.item->buffer->durationSeconds());
    return import::sameLength(sec);
}

// El tempo de lo elegido: el del audio o, si no se le oye, el que traigan los MIDI.
analysis::TempoResult tempoOf(const Box& b) {
    auto t = import::groupTempo(ready(b));
    if (!t.ok)
        for (const Row& r : b.rows)
            if (r.use && r.midi && !r.midi->tempos.empty() && r.midi->firstBpm() >= 40 && r.midi->firstBpm() <= 250) {
                t.ok = true;
                t.bpm = t.bpmRaw = r.midi->firstBpm();
                t.confidence = 1;
                break;
            }
    return t;
}

// Que conviene medir ahora: lo que lleva el ritmo primero. En las pistas de una misma cancion basta con unas pocas.
int nextToMeasure(const Box& b) {
    auto turn = [](TrackRole r) {
        switch (r) {
            case TrackRole::Drums: return 0;
            case TrackRole::Instrumental: return 1;
            case TrackRole::Other: return 2;
            case TrackRole::Bass: return 3;
            default: return 4;
        }
    };
    int best = -1, melodic = 0;
    bool haveKey = false;
    for (size_t i = 0; i < b.rows.size(); ++i) {
        const Row& r = b.rows[i];
        if (r.busy()) return -1;
        if (!r.use || !r.item) continue;
        if (r.measured) {
            melodic += r.role != TrackRole::Drums;
            haveKey = haveKey || r.keyKnown;
        } else if (best < 0 || turn(r.role) < turn(b.rows[size_t(best)].role)) {
            best = int(i);
        }
    }
    if (best >= 0 && sameSong(b) && import::sure(import::groupTempo(ready(b))) && (haveKey || melodic >= 3)) return -1;
    return best;
}

// ---------------------------------------------------------------- Colocar

std::string cutText(double seconds) {
    char b[64];
    std::snprintf(b, sizeof b, seconds < 10 ? "le faltan %.1f s del final" : "le faltan %.0f s del final", seconds);
    std::string t = b;
    std::replace(t.begin(), t.end(), '.', ',');
    return t;
}

int64_t barStart(const App& app, int64_t at) {
    const double bar = app.project_.samplesPerBar();
    return int64_t(std::llround(std::floor(double(at) / bar + 1e-6) * bar));
}

// Un archivo suelto que ya esta en la cancion: con su tempo se ofrece lo que hace falta, y nada mas.
void lookAtTempo(App& app, const std::string& clipId, const Row& r, bool first) {
    const auto item = r.item;
    const bool voice = r.role == TrackRole::LeadVocal || r.role == TrackRole::SecondVocal || r.role == TrackRole::Doubles || r.role == TrackRole::Harmonies || r.role == TrackRole::Adlibs;
    if (voice && import::tempoInName(r.file.name) <= 0) return;  // a una voz sola no se le oye un tempo de fiar
    const std::string session = app.project_.id;
    // Si no se puede medir, el clip se queda como esta: ya ha entrado.
    heavy::tempo(app, "Midiendo el tempo de " + r.file.name, monoOf(*item->buffer), r.role != TrackRole::Drums, [&app, row = r, clipId, first, session](const Measured& m) mutable {
        note(row, m);
        if (app.project_.id != session || !row.tempo.ok) return;
        remember(row);
        const Clip* c = app.project_.findClip(clipId);
        if (!c || !c->stretch.empty() || c->mediaId != row.item->id) return;  // ya se ha ido o se ha cambiado a mano
        size_t others = 0;
        for (const Track& t : app.project_.tracks) others += t.clips.size();
        const Project& P = app.project_;
        const bool same = std::fabs(edit::tempoRatio(row.tempo.bpm, P.bpm) - 1) < 0.0005;
        if (!import::sure(row.tempo)) {
            // Se oye algo, pero no claro. En una cancion nueva se pregunta; en una empezada no se molesta.
            if (first && others == 1 && !same)
                app.offer("«" + row.file.name + "» parece ir a " + bpmText(row.tempo.bpm) + ", pero no se oye claro.",
                          {{"Poner la canción a " + bpmText(row.tempo.bpm), [&app, row, clipId] {
                                analysis::TempoResult yes = row.tempo;
                                yes.confidence = 1;  // lo ha dicho la persona
                                clips::rememberTempo(row.item->id, yes);
                                clips::adoptTempo(app, clipId);
                            }}},
                          kYellow);
            return;
        }
        if (first && others == 1) {
            const std::string key = P.key.empty() && row.keyKnown ? analysis::projectKeyName(row.key, row.minor) : std::string();
            if (!same || !key.empty()) clips::adoptTempo(app, clipId, key, true);
            return;
        }
        if (same) return;
        app.offer("«" + row.file.name + "» va a " + bpmText(row.tempo.bpm) + " y la canción, a " + bpmText(P.bpm) + ".",
                  {{"Ajustar el audio a " + bpmText(P.bpm), [&app, clipId] { clips::fitTempo(app, std::vector<std::string>{clipId}); }},
                   {"Poner la canción a " + bpmText(row.tempo.bpm), [&app, clipId] { clips::adoptTempo(app, clipId); }}},
                  kVioletHi);
    }, [](const std::string&) {});
}

void placeOne(App& app, Box& b) {
    Row& r = b.rows[0];
    app.backupSoon();
    if (r.midi) {
        app.importMidi(*r.midi, r.name, b.at);
        return;
    }
    keep(app, r);
    if (!app.pool_.get(r.item->id)) app.pool_.add(r.item);
    const bool first = app.project_.contentEnd() == 0;
    app.beginEdit("Importar " + r.file.name);
    std::string tid = b.trackId;
    // Sobre un Sampler: el audio pasa a ser su muestra. Sobre otro instrumento: pista nueva.
    if (Track* t = app.project_.findTrack(tid); t && t->isInstrument()) {
        if (t->instrument.type == InstrumentType::Sampler) {
            t->instrument.sampleMediaId = r.item->id;
            app.selectedTrack_ = tid;
            app.selectedClip_.clear();
            app.endEdit();
            app.toast("Muestra del Sampler: " + r.file.name, kGreen, 4);
            return;
        }
        tid.clear();
    }
    if (tid.empty() || !app.project_.findTrack(tid)) tid = edit::addTrack(app.project_, r.name, r.role).id;
    const std::string cid = edit::addClip(app.project_, tid, *r.item, b.at);
    app.selectedTrack_ = app.revealTrack_ = tid;
    app.selectClip(cid, false);
    app.endEdit();
    if (const double cut = r.item->info.cutSeconds; cut > 0) app.toast("Importado: " + r.file.name + ". El archivo está cortado: " + cutText(cut) + ".", kYellow, 10);
    else app.toast("Importado: " + r.file.name + " (" + formatTime(r.item->buffer->durationSeconds()) + ")", kGreen, 3);
    lookAtTempo(app, cid, r, first);
}

void placeAll(App& app, Box& b) {
    import::Plan plan;
    const auto t = tempoOf(b);
    const auto items = ready(b);
    plan.layout = b.layout == 1 ? Layout::OneAfterAnother : Layout::Tracks;
    plan.trackId = b.layout == 1 ? b.trackId : std::string();
    plan.at = b.where == 0 ? 0 : b.at;
    if (import::sure(t)) plan.tempo = b.tempo == 0 ? Follow::SongToAudio : b.tempo == 1 ? Follow::AudioToSong : Follow::Nothing;
    plan.bpm = t.bpm;
    plan.matchKey = b.matchKey;
    int key = 0;
    bool minor = false;
    if (plan.tempo == Follow::SongToAudio && app.project_.key.empty() && import::groupKey(items, key, minor)) plan.songKey = analysis::projectKeyName(key, minor);

    size_t n = items.size();
    std::string lyricsFrom;
    std::vector<std::string> out;  // los que no se han podido abrir
    const double was = app.project_.bpm;
    app.backupSoon();
    for (Row& r : b.rows) {
        if (r.use && r.midi) ++n;
        if (r.state == State::Failed) out.push_back(r.file.name);
        if (!r.use || !r.item) continue;
        keep(app, r);
        if (!app.pool_.get(r.item->id)) app.pool_.add(r.item);
    }
    app.beginEdit("Importar " + count(n, "archivo", "archivos"));
    if (items.empty() && plan.tempo == Follow::SongToAudio) app.project_.bpm = plan.bpm;  // solo MIDI
    const auto placed = import::place(app.project_, ready(b), plan);
    std::vector<std::string> tracks = placed.tracks;
    const int64_t bar = barStart(app, int64_t(std::llround(double(plan.at) * was / app.project_.bpm)));  // el mismo compas, si cambia el tempo
    for (Row& r : b.rows)
        if (r.use && r.midi)
            for (const std::string& id : smf::importToProject(*r.midi, app.project_, bar, r.name)) tracks.push_back(id);
    for (Row& r : b.rows)
        if (r.use && !r.words.empty()) {
            app.project_.lyrics = lyrics::parse(r.words, app.project_.sampleRate);
            lyricsFrom = r.file.name;
        }
    if (!tracks.empty()) app.selectedTrack_ = app.revealTrack_ = tracks.front();
    if (!placed.clips.empty()) app.setClipSelection(placed.clips);
    app.endEdit();
    std::string text = tracks.empty() ? std::string() : "Importado: " + count(n, "archivo", "archivos") + " en " + count(tracks.size(), "pista", "pistas");
    if (!lyricsFrom.empty()) text += (text.empty() ? "" : ". ") + std::string("La letra es la de «") + lyricsFrom + "»";
    if (plan.tempo == Follow::SongToAudio) text += ". La canción va a " + bpmText(app.project_.bpm) + (plan.songKey.empty() ? "" : " y en " + plan.songKey);
    if (placed.fitted) text += ". " + count(size_t(placed.fitted), "audio ajustado", "audios ajustados") + " a " + bpmText(app.project_.bpm);
    if (placed.unsure) text += ". " + count(size_t(placed.unsure), "sin ritmo claro sigue a su velocidad", "sin ritmo claro siguen a su velocidad");
    if (!out.empty()) {
        text += ". " + (out.size() == 1 ? std::string("No ha entrado ") : "No han entrado " + std::to_string(out.size()) + ": ");
        for (size_t i = 0; i < std::min<size_t>(out.size(), 3); ++i) text += (i ? ", «" : "«") + out[i] + "»";
        if (out.size() > 3) text += " y " + std::to_string(out.size() - 3) + " más";
    }
    app.toast(text + ".", out.empty() ? kGreen : kYellow, !out.empty() ? 14 : placed.unsure || placed.fitted ? 8 : 5);
}

// ---------------------------------------------------------------- Abrir

void finish(App& app, Box& b, size_t i, Opened o) {
    Row& r = b.rows[i];
    r.progress.reset();
    r.path = o.path;
    r.made = o.made;
    r.item = o.item;
    r.midi = o.midi;
    r.bars = std::move(o.bars);
    r.why = o.error;
    r.state = o.item || o.midi ? State::Ready : o.tools ? State::Tools : State::Failed;
    if (r.midi) {
        r.measured = true;
        r.use = true;
    }
    if (r.state == State::Failed) r.use = false;
    if (!b.direct || b.dead) return;
    if (r.state == State::Ready) {
        placeOne(app, b);
        discard(b);
    } else if (r.state == State::Tools) {
        b.direct = false;  // hay que explicar algo e instalar: con la ventana
    } else {
        app.toast("No se pudo importar " + r.file.name + ": " + r.why, kRed, 8);
        discard(b);
    }
}

void launch(App& app, const BoxPtr& b, size_t i) {
    Row& r = b->rows[i];
    // Ya esta en el proyecto y el archivo no ha cambiado: el mismo audio.
    if (!r.file.zipped && r.file.kind == Kind::Audio)
        if (const auto had = app.pool_.findByPath(r.file.path); had && had->buffer && !had->missing && had->stamp == fileStamp(pathFromUtf8(r.file.path))) {
            Opened o;
            o.item = had;
            o.path = had->path;
            if (had->peaks) {
                o.bars.resize(kBars);
                for (int k = 0; k < kBars; ++k) {
                    float lo = 0, hi = 0;
                    had->peaks->range(0, had->buffer->frames * k / kBars, had->buffer->frames * (k + 1) / kBars, lo, hi);
                    o.bars[size_t(k)] = std::max(-lo, hi);
                }
            }
            return finish(app, *b, i, std::move(o));
        }
    r.state = State::Opening;
    r.progress = std::make_shared<DecodeProgress>();
    Opener open;
    open.rate = app.project_.sampleRate;
    open.tools = app.lt_.now.known && app.lt_.now.ready;
    open.paths = app.vl_.paths;
    if (r.file.zipped || r.file.kind == Kind::Convert) {
        if (b->work.empty()) {
            sweep(folder(app));
            b->work = folder(app) / pathFromUtf8(kWork + newId());
        }
        open.work = b->work / std::to_string(i);  // dos archivos del ZIP se pueden llamar igual
    }
    ++b->running;
    app.jobs_.submit((b->direct ? "Importando " : "Abriendo ") + r.file.name, [&app, b, i, open, file = r.file, prog = r.progress](Job& job) -> std::function<void()> {
        auto o = std::make_shared<Opened>();
        {
            ProgressMirror mirror([&] {
                job.progress.store(prog->fraction.load() * 0.95);
                if (job.cancel.load()) prog->cancel.store(true);
            });
            // Lo que falle aqui se cuenta como cualquier otro archivo que no se deja abrir.
            if (std::string why = attempt([&] { *o = open(file, *prog); }); !why.empty()) *o = Opened(), o->error = std::move(why);
        }
        return [&app, b, i, o] {
            --b->running;
            if (!b->dead) finish(app, *b, i, std::move(*o));
        };
    });
}

void measureNext(App& app, const BoxPtr& b) {
    if (b->measuring) return;
    const int i = nextToMeasure(*b);
    if (i < 0) return;
    b->measuring = true;
    ++b->running;
    const Row& r = b->rows[size_t(i)];
    const auto done = [b, i](const Measured& m) {
        --b->running;
        b->measuring = false;
        note(b->rows[size_t(i)], m);
        remember(b->rows[size_t(i)]);
    };
    heavy::tempo(app, "Midiendo el tempo de " + r.file.name, monoOf(*r.item->buffer), r.role != TrackRole::Drums, done, [done](const std::string&) { done({}); });  // sin medida se importa igual
}

// Propuesta segun lo que hay; lo que la persona ha tocado no se cambia.
void suggest(const App& app, Box& b) {
    const bool empty = app.project_.contentEnd() == 0, same = sameSong(b);
    const auto t = tempoOf(b);
    if (!b.touchedWhere) b.where = empty || same ? 0 : 1;
    if (!b.touchedTempo) {
        double longest = 0;
        for (const Row& r : b.rows)
            if (r.use && r.item) longest = std::max(longest, r.item->buffer->durationSeconds());
        b.tempo = !import::sure(t) ? 2 : empty ? 0 : longest < 60 ? 1 : 2;
    }
}

void pump(App& app, const BoxPtr& b) {
    const int limit = platform::kIsWeb ? 1 : std::clamp(int(std::thread::hardware_concurrency()) / 2, 1, 3);
    for (size_t i = 0; i < b->rows.size() && !b->dead; ++i) {
        Row& r = b->rows[i];
        if (r.state == State::Tools && !platform::kIsWeb) {
            if (!app.lt_.now.known && !app.lt_.checking) app.linksCheck();
            if (app.lt_.now.known && app.lt_.now.ready) r.state = State::Waiting;
        }
        if (r.state != State::Waiting) continue;
        if (r.file.kind == Kind::Convert && !import::systemConverter()) {
            if (platform::kIsWeb) {
                Opened o;
                o.error = "Este navegador no puede abrir este tipo de archivo";
                finish(app, *b, i, std::move(o));
                continue;
            }
            if (!app.lt_.now.known) {
                if (!app.lt_.checking) app.linksCheck();
                continue;
            }
            if (!app.lt_.now.ready) {
                Opened o;
                o.tools = true;
                finish(app, *b, i, std::move(o));
                continue;
            }
        }
        if (b->running < limit) launch(app, b, i);
    }
    if (b->dead || b->direct) return;
    measureNext(app, b);
    suggest(app, *b);
}

Box* shownBox();

// Una letra entre los audios: sale en la lista como lo demas. Si ya hay otra, o no parece una letra, hay que marcarla.
Row lyricsRow(const App& app, const Found& f, bool first) {
    Row r;
    std::string bytes;
    r.state = State::Failed;
    r.use = false;
    std::error_code ec;
    if (fs::file_size(pathFromUtf8(f.path), ec) > 2u * 1024 * 1024 || ec || !readFileToString(pathFromUtf8(f.path), bytes, r.why)) r.why = "No se ha podido leer la letra";
    else if (std::string text = song::decodeLyricsFile(bytes); lyrics::parse(text, 48000).empty()) r.why = "No tiene texto";
    else {
        r.state = State::Ready;
        r.use = first && app.project_.lyrics.empty() && import::looksLikeLyrics(f.name, text);
        r.words = std::move(text);
    }
    return r;
}

// Los audios que le faltan a la cancion vuelven a su sitio si vienen entre estos. Devuelve cuantos.
size_t relink(App& app, std::vector<Found>& files) {
    size_t n = 0, left = 0;
    for (const auto& [id, m] : app.pool_.items()) {
        if (!m->missing || m->derived) continue;
        const auto it = std::find_if(files.begin(), files.end(), [&](const Found& f) { return f.kind == Kind::Audio && !f.zipped && (import::sameName(f.name, m->path) || import::sameName(f.name, m->name)); });
        if (it == files.end()) {
            ++left;
            continue;
        }
        fs::path at = pathFromUtf8(it->path);
        if (arrived(it->path)) {
            std::error_code ec;
            fs::create_directories(folder(app), ec);
            const fs::path to = uniquePath(folder(app) / at.filename());
            fs::rename(at, to, ec);
            if (!ec) at = to;
        }
        m->path = pathToUtf8(at);
        app.loadMedia(m);
        files.erase(it);
        ++n;
    }
    if (!n) return 0;
    app.dirty_ = true;
    app.backupSoon();
    app.dropToasts("faltan");
    app.toast((n == 1 ? std::string("El audio que faltaba ya está en su sitio.") : count(n, "", "audios que faltaban ya están en su sitio.")) +
                  (left ? " Todavía " + (left == 1 ? std::string("falta uno.") : "faltan " + std::to_string(left) + ".") : ""), left ? kYellow : kGreen, 8);
    return n;
}

// Lo encontrado pasa a la cancion o a la ventana.
void take(App& app, import::Scan scan, const std::string& trackId, int64_t at, bool dropped) {
    if (!scan.project.empty()) {
        std::vector<std::string> all{scan.project};
        for (const Found& f : scan.files) all.push_back(f.path);
        // Uno danado que ha traido la pagina: a su sitio antes de ofrecer su copia, que si no se perderia al salir.
        Project damaged;
        std::vector<MediaRef> refs;
        std::string why;
        if (import::kindOf(scan.project) != Kind::Zip && !loadProjectFile(pathFromUtf8(scan.project), damaged, refs, why)) scan.project = adopt(app, scan.project);
        if (import::kindOf(scan.project) == Kind::Zip) app.openProjectZip(scan.project);
        else if (app.readableProject(scan.project))
            app.leaveProject([&app, all, file = scan.project, files = std::move(scan.files)]() mutable {
                if (app.openProject(adopt(app, file)) && !files.empty()) relink(app, files);
                dropArrivals(all);
            }, [all] { dropArrivals(all); });
        else dropArrivals(all);
        return;
    }
    if (!app.hasProject_ && !scan.files.empty()) app.newUntitledProject();
    if (scan.files.empty()) {
        for (const auto& p : scan.problems) app.toast(p, kYellow, 8);
        if (scan.problems.empty()) app.toast("Ahí no hay ningún audio, MIDI ni letra que se pueda abrir", kYellow, 6);
        return;
    }
    if (relink(app, scan.files) && scan.files.empty()) return;
    if (scan.files.size() == 1 && scan.problems.empty() && scan.files[0].kind == Kind::Lyrics && !shownBox()) {
        app.lyricsImportFile(scan.files[0].path);
        dropArrival(scan.files[0].path);
        return;
    }
    if (at < 0) at = app.snapPosition(app.engine_.position());
    BoxPtr box;
    for (const auto& b : g_boxes)
        if (!b->direct && !b->dead && !b->wanted) box = b;  // la ventana ya esta abierta: se suman
    const bool fresh = !box;
    if (fresh) {
        box = std::make_shared<Box>();
        box->direct = scan.files.size() == 1 && scan.problems.empty();
        box->trackId = trackId;
        box->at = at;
        box->dropped = dropped;
        g_boxes.push_back(box);
    }
    if (box->direct && scan.skipped == 0) {
        const Track* t = app.project_.findTrack(trackId);
        if (t && t->isInstrument() && scan.files[0].kind == Kind::Midi) box->trackId.clear();
    }
    for (auto& p : scan.problems) box->problems.push_back(std::move(p));
    box->skipped += scan.skipped;
    std::set<std::string> have;
    for (const Row& r : box->rows) have.insert(r.file.path + "|" + r.file.entry.name);
    for (auto& f : scan.files) {
        if (f.zipped) box->zips.insert(f.path);
        if (!have.insert(f.path + "|" + f.entry.name).second) continue;
        Row r;
        if (f.kind == Kind::Lyrics) r = lyricsRow(app, f, std::none_of(box->rows.begin(), box->rows.end(), [](const Row& x) { return !x.words.empty(); }));
        r.role = import::roleFor(f.name);
        r.file = std::move(f);
        box->rows.push_back(std::move(r));
    }
    // Los nombres salen de comparar los archivos entre si (lo que se repite en todos sobra).
    std::vector<std::string> files;
    for (const Row& r : box->rows) files.push_back(r.file.name);
    const auto names = import::trackNames(files);
    for (size_t i = 0; i < names.size(); ++i) box->rows[i].name = names[i];
    box->focus = true;
}

// ---------------------------------------------------------------- Ventana

Box* shownBox() {
    for (const auto& b : g_boxes)
        if (!b->direct && !b->dead) return b.get();
    return nullptr;
}

void listen(App& app, const Row& r) {
    if (app.previewPath_ == r.path && app.engine_.previewActive()) {
        app.stopPreview();
        return;
    }
    const int out = app.engine_.isRunning() ? app.engine_.stats().sampleRate : app.project_.sampleRate;
    if (out != r.item->buffer->sampleRate) {
        app.previewFile(r.path);
        return;
    }
    app.previewPath_ = r.path;
    // El hilo de audio puede seguir un instante con el anterior: los ultimos no se sueltan todavia.
    static std::vector<AudioBufferPtr> heard;
    heard.push_back(r.item->buffer);
    app.engine_.setPreviewLoop(false);  // lo ultimo que se oyo pudo ser un bucle
    app.engine_.setPreview(r.item->buffer.get());
    if (heard.size() > 3) heard.erase(heard.begin());
}

void bars(ImDrawList* dl, const Row& r, ImVec2 a, ImVec2 b, float s) {
    const float mid = (a.y + b.y) * 0.5f, half = (b.y - a.y) * 0.5f, step = (b.x - a.x) / float(kBars);
    float top = 0.05f;
    for (const float v : r.bars) top = std::max(top, v);
    for (int i = 0; i < kBars; ++i) {
        const float v = i < int(r.bars.size()) ? r.bars[size_t(i)] / top : 0, h = std::max(0.8f * s, v * half);
        const float x = a.x + step * float(i);
        dl->AddRectFilled(ImVec2(x, mid - h), ImVec2(x + std::max(1.0f, step - 1 * s), mid + h), col(mix(kViolet, kCyan, float(i) / kBars), r.use ? 0.85f : 0.3f), 1 * s);
    }
}

// Boton redondo para oirlo, o en que esta.
void rowButton(App& app, Row& r, ImVec2 c, float s) {
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float d = 28 * s;
    if (r.state == State::Ready && r.item) {
        const bool on = app.previewPath_ == r.path && app.engine_.previewActive();
        ImGui::SetCursorScreenPos(ImVec2(c.x - d * 0.5f, c.y - d * 0.5f));
        if (ImGui::InvisibleButton("##oir", ImVec2(d, d))) listen(app, r);
        const float hv = fx::hoverOf(ImGui::GetItemID());
        ImGui::SetItemTooltip("%s", on ? "Parar" : "Oír");
        dl->AddCircleFilled(c, d * 0.5f, col(kViolet, 0.20f + 0.4f * hv + (on ? 0.3f : 0.0f)));
        drawIcon(dl, on ? Icon::Stop : Icon::Play, c, 13 * s, col(kText));
    } else if (r.state == State::Opening) {
        const double f = r.progress ? r.progress->fraction.load() : 0;
        if (f > 0.001) {
            dl->AddCircle(c, d * 0.36f, col(kText, 0.12f), 28, 2.4f * s);
            dl->PathArcTo(c, d * 0.36f, -1.5707963f, -1.5707963f + 6.2831853f * float(f), 28);
        } else {
            const float t = app.reducedMotion() ? 0.0f : float(std::fmod(ImGui::GetTime() * 5.0, 6.2831853));
            dl->PathArcTo(c, d * 0.36f, t, t + 4.2f, 24);
        }
        dl->PathStroke(col(kVioletHi), 0, 2.4f * s);
    } else if (r.state == State::Waiting) {
        for (int i = -1; i <= 1; ++i) dl->AddCircleFilled(ImVec2(c.x + float(i) * 6 * s, c.y), 1.8f * s, col(kTextOff));
    } else {
        const bool words = !r.words.empty();
        drawIcon(dl, r.midi ? Icon::Keys : words ? Icon::File : Icon::Warning, c, 17 * s, col(r.midi || words ? kCyan : kYellow));
    }
}

std::string detail(const App& app, const Row& r) {
    if (r.state == State::Failed) return r.why.empty() ? "No se ha podido abrir" : r.why;
    if (r.state == State::Tools) return "Hace falta un paso más para este formato (mira abajo)";
    std::string t = r.file.name;
    if (!r.words.empty()) return "Letra · " + count(size_t(std::count_if(r.words.begin(), r.words.end(), [](char c) { return c == '\n'; })) + 1, "línea", "líneas") +
                                 (app.project_.lyrics.empty() ? "" : " · cambiaría la que ya tiene la canción") + " · " + t;
    if (r.item) {
        const auto& i = r.item->info;
        char khz[24];
        std::snprintf(khz, sizeof khz, i.sampleRate % 1000 ? "%.1f kHz" : "%.0f kHz", i.sampleRate / 1000.0);
        std::string k = khz;
        std::replace(k.begin(), k.end(), '.', ',');
        t += " · " + links::mmss(r.item->buffer->durationSeconds()) + " · " + k + (i.channels == 1 ? " mono" : i.channels == 2 ? " estéreo" : " " + std::to_string(i.channels) + " canales");
        if (i.cutSeconds > 0) t = "Está cortado: " + cutText(i.cutSeconds) + " · " + t;
    } else if (r.midi) {
        size_t n = 0, k = 0;
        for (const auto& m : r.midi->tracks) n += m.notes.size(), k += !m.notes.empty();
        t += " · " + count(n, "nota", "notas") + " en " + count(k, "pista", "pistas");
    }
    return t;
}

// En el teléfono, el tipo de pista va debajo: así el nombre se lee entero.
float rowHeight(float s) { return (phone::on() ? 100 : phone::touch() ? 56 : 46) * s; }

void rowUi(App& app, Box& b, size_t i, const analysis::TempoResult& group, bool same) {
    Row& r = b.rows[i];
    const bool ph = phone::on();
    const float s = app.uiScale(), h = ph ? 50 * s : rowHeight(s), w = ImGui::GetContentRegionAvail().x, lh = ImGui::GetTextLineHeight();
    const bool narrow = w < 560 * s;
    ImGui::PushID(int(i));
    const ImVec2 a = ImGui::GetCursorScreenPos(), e(a.x + w, a.y + h), all(e.x, a.y + rowHeight(s));
    const bool hovered = ImGui::IsMouseHoveringRect(a, all) && ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
    const bool bad = r.state == State::Failed || r.state == State::Tools, on = r.use && !bad;
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, all, col(kText, hovered ? 0.07f : on ? 0.045f : 0.02f), 9 * s);

    const float fh = ImGui::GetFrameHeight();
    ImGui::SetCursorScreenPos(ImVec2(a.x + 9 * s, a.y + (h - fh) * 0.5f));
    ImGui::BeginDisabled(bad || b.wanted);
    bool use = r.use && !bad;
    if (ui::checkbox("##usar", &use)) r.use = use;
    ImGui::EndDisabled();
    float x = a.x + 9 * s + fh + 8 * s;
    rowButton(app, r, ImVec2(x + 14 * s, a.y + h * 0.5f), s);
    x += 36 * s;
    if (!narrow) {
        if (!r.bars.empty()) bars(dl, r, ImVec2(x, a.y + 9 * s), ImVec2(x + 96 * s, e.y - 9 * s), s);
        x += 108 * s;
    }
    // A la derecha: el tipo de pista y, a su lado, lo medido.
    float right = e.x - 9 * s;
    if (!bad && !r.midi && r.words.empty()) {
        const float cw = ph ? e.x - x - 9 * s : narrow ? 112 * s : 142 * s;
        if (!ph) right -= cw;
        ImGui::SetCursorScreenPos(ph ? ImVec2(x, e.y - 1 * s) : ImVec2(right, a.y + (h - fh) * 0.5f));
        ImGui::SetNextItemWidth(cw);
        ImGui::BeginDisabled(!r.use || b.wanted);
        if (beginCombo("##tipo", trackRoleName(r.role))) {
            for (int k = 0; k <= int(TrackRole::Other); ++k)
                if (ImGui::Selectable(trackRoleName(TrackRole(k)), int(r.role) == k)) r.role = TrackRole(k);
            ImGui::EndCombo();
        }
        ImGui::EndDisabled();
        if (!ph) right -= 8 * s;
    }
    if (!narrow && r.item && on) {
        auto put = [&](const std::string& t, unsigned c) {
            right -= ImGui::CalcTextSize(t.c_str()).x + 14 * s;
            ImGui::SetCursorScreenPos(ImVec2(right, a.y + (h - lh - 4 * s) * 0.5f));
            tag(t.c_str(), c);
            right -= 6 * s;
        };
        if (r.keyKnown) put(analysis::projectKeyName(r.key, r.minor), kCyan);
        if (import::sure(r.tempo) && !(same && import::sure(group))) put(bpmText(r.tempo.bpm), kVioletHi);
    }
    const float tw = right - x - 6 * s;
    if (tw > 20 * s) {
        ImGui::PushFont(fonts().semibold);
        dl->AddText(ImVec2(x, a.y + 6 * s), col(on ? kText : kText2), fitText(bad ? r.file.name.c_str() : r.name.c_str(), tw).c_str());
        ImGui::PopFont();
        const std::string line = detail(app, r);
        const bool warn = bad || (r.item && r.item->info.cutSeconds > 0);
        dl->AddText(ImVec2(x, a.y + 8 * s + lh), col(warn ? kYellow : kText2), fitText(line.c_str(), tw).c_str());
        ImGui::SetCursorScreenPos(ImVec2(x, a.y));
        ImGui::Dummy(ImVec2(tw, h));  // sin identificador: no se ilumina, porque no se pulsa
        if (ImGui::BeginItemTooltip()) {
            ImGui::PushTextWrapPos(460 * s);
            ImGui::TextUnformatted((r.file.name + (bad ? "\n" + line : "") + (r.file.from.empty() ? "" : "\nDe " + r.file.from)).c_str());
            ImGui::PopTextWrapPos();
            ImGui::EndTooltip();
        }
    }
    ImGui::SetCursorScreenPos(a);
    ImGui::Dummy(ImVec2(w, rowHeight(s)));
    ImGui::PopID();
}

void header(App& app, const Box& b, const analysis::TempoResult& t, bool same) {
    const float s = app.uiScale();
    size_t audio = 0, midi = 0, busy = 0, bad = 0, noRoom = 0;
    bool words = false;
    double longest = 0;
    std::string names;
    for (const Row& r : b.rows) {
        busy += r.busy();
        if (r.state == State::Failed) {
            ++bad;
            noRoom += r.why.rfind("No cabe", 0) == 0;
            names += (names.empty() ? "" : "\n") + r.file.name + ": " + r.why;
        }
        if (!r.use || !r.usable()) continue;
        if (!r.words.empty()) {
            words = true;
            continue;
        }
        r.midi || r.file.kind == Kind::Midi ? ++midi : ++audio;
        if (r.item) longest = std::max(longest, r.item->buffer->durationSeconds());
    }
    std::string text;
    if (b.scanning) text = "Mirando qué hay dentro...";
    else if (same && audio > 1) text = count(audio, "pista", "pistas") + " de una misma canción · " + links::mmss(longest);
    else {
        if (audio) text = count(audio, "audio", "audios");
        if (midi) text += (text.empty() ? "" : words ? ", " : " y ") + std::to_string(midi) + " MIDI";
        if (words) text += text.empty() ? "Una letra" : " y la letra";
        if (text.empty()) text = "Nada elegido";
    }
    // En el teléfono, lo demás va debajo del título, y el botón a la derecha de las dos líneas.
    const bool ph = phone::on(), pick = b.rows.size() > 1;
    const float bw = 84 * s;
    bool below = ph;
    const auto beside = [&](float gap) {
        if (!std::exchange(below, false)) ImGui::SameLine(0, gap * s);
    };
    if (ph) ImGui::BeginGroup(), ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - (pick ? bw + 10 * s : 0));
    ImGui::PushFont(fonts().semibold);
    ImGui::TextUnformatted(text.c_str());
    ImGui::PopFont();
    if (bad) {
        beside(10);
        tag((noRoom == bad ? count(bad, "no cabe", "no caben") : count(bad, "no se ha podido abrir", "no se han podido abrir")).c_str(), kYellow);
        ImGui::SetItemTooltip("%s", names.c_str());
    }
    if (import::sure(t)) {
        beside(10);
        tag(bpmText(t.bpm).c_str(), kVioletHi);
    }
    int key = 0;
    bool minor = false;
    if (import::groupKey(ready(b), key, minor)) {
        beside(6);
        tag(analysis::projectKeyName(key, minor).c_str(), kCyan);
        ImGui::SetItemTooltip("Tonalidad que suena en estos audios");
    }
    if (busy) {
        beside(10);
        ImGui::TextDisabled("abriendo %d de %d", int(b.rows.size() - busy) + 1, int(b.rows.size()));
    } else if (b.measuring) {
        beside(10);
        ImGui::TextDisabled("midiendo el tempo...");
    }
    if (ph) ImGui::PopTextWrapPos(), ImGui::EndGroup();
    if (pick) {
        const char* l = "Todos";
        bool all = true;
        for (const Row& r : b.rows) all = all && (r.use || !r.usable());
        if (all) l = "Ninguno";
        ImGui::SameLine(0, 10 * s);
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - bw));
        if (ImGui::Button(l, ImVec2(bw, 0)))
            for (Row& r : const_cast<Box&>(b).rows)
                if (r.usable()) r.use = !all;
    }
}

void toolsNote(App& app, const Box& b) {
    const float s = app.uiScale();
    size_t n = 0;
    for (const Row& r : b.rows) n += r.state == State::Tools;
    if (!n || platform::kIsWeb) return;
    if (app.lt_.installing && app.lt_.prog) {
        std::lock_guard<std::mutex> g(app.lt_.prog->m);
        voiceui::progress(app.lt_.prog->text, app.lt_.prog->frac, app.lt_.prog->line);
        return;
    }
    ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 170 * s);
    ImGui::TextColored(vec(kYellow), "%s", (count(n, "archivo es de un tipo", "archivos son de un tipo") + " que SURGE no abre solo (M4A, OGG, vídeo). Con unas herramientas gratuitas sí: son 89 MB y se instalan una sola vez.").c_str());
    ImGui::PopTextWrapPos();
    if (!app.lt_.error.empty()) voiceui::note(kRed, app.lt_.error);
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - 150 * s);
    if (ImGui::Button("Instalarlas", ImVec2(150 * s, 32 * s))) app.linksInstall(false);
}

void options(App& app, Box& b, const analysis::TempoResult& t) {
    const float s = app.uiScale(), label = 84 * s;
    const Project& P = app.project_;
    auto line = [&](const char* name) {
        if (!phone::on()) ImGui::AlignTextToFramePadding();
        ImGui::TextDisabled("%s", name);
        if (!phone::on()) ImGui::SameLine(label + ImGui::GetStyle().WindowPadding.x);
    };
    size_t audio = 0;
    for (const Row& r : b.rows) audio += r.use && r.usable() && r.file.kind != Kind::Midi && r.words.empty();
    ImGui::BeginDisabled(b.wanted);
    if (audio > 1) {
        const Track* into = P.findTrack(b.trackId);
        const std::string row = into && !into->isInstrument() ? "Uno detrás de otro en «" + into->name + "»" : "Uno detrás de otro en una pista";
        const char* items[] = {"Cada uno en su pista", row.c_str()};
        line("Colocar");
        segmented("colocar", &b.layout, items, 2);
    }
    {
        const double bar = P.samplesPerBar();
        char here[64];
        std::snprintf(here, sizeof here, "%s (compás %d)", b.dropped ? "Donde los he soltado" : "En el cursor", int(double(b.at) / bar + 1e-6) + 1);
        const char* items[] = {"En el compás 1", here};
        line("Empiezan");
        if (b.at <= 0) {
            ImGui::TextUnformatted("En el compás 1");
        } else if (segmented("donde", &b.where, items, 2)) {
            b.touchedWhere = true;
        }
    }
    line("Tempo");
    const bool measuring = b.measuring || std::any_of(b.rows.begin(), b.rows.end(), [](const Row& r) { return r.busy(); });
    const bool same = import::sure(t) && std::fabs(edit::tempoRatio(t.bpm, P.bpm) - 1) < 0.0005;
    bool allSame = same;
    for (const Row& r : b.rows)
        if (r.use && r.item && import::sure(r.tempo) && std::fabs(edit::tempoRatio(r.tempo.bpm, P.bpm) - 1) >= 0.0005) allSame = false;
    if (!import::sure(t)) {
        ImGui::TextUnformatted(measuring ? "Midiendo..." : "No se oye un ritmo claro: van a su velocidad.");
    } else if (allSame) {
        ImGui::Text("Ya van a %s, como la canción.", bpmText(P.bpm).c_str());
    } else {
        const std::string song = "La canción, a " + bpmText(t.bpm), sound = "Los audios, a " + bpmText(P.bpm);
        const char* items[] = {song.c_str(), sound.c_str(), "No tocar nada"};
        if (segmented("tempo", &b.tempo, items, 3)) b.touchedTempo = true;
        if (ImGui::IsItemHovered()) ImGui::SetTooltip("Al ajustar los audios se estiran sin cambiar de tono. El archivo original no se toca.");
    }
    int key = 0;
    bool minor = false;
    const auto items = ready(b);
    if (!P.key.empty() && import::groupKey(items, key, minor)) {
        bool other = false;
        for (int k = 0; k < 24; ++k)
            if (analysis::projectKeyName(k % 12, k >= 12) == P.key)
                for (const auto& r : items) other = other || (r.keyKnown && r.role != TrackRole::Drums && import::semitonesBetween(r.key, r.minor, k % 12, k >= 12) != 0);
        if (other) {
            line("Tono");
            ui::checkbox(("Subir o bajar lo melódico a la tonalidad de la canción (" + P.key + ")").c_str(), &b.matchKey);
        } else {
            b.matchKey = false;
        }
    }
    ImGui::EndDisabled();
}

// Todo lo elegido esta abierto y, si hace falta el tempo, medido.
bool settled(const Box& b) {
    for (const Row& r : b.rows)
        if (r.use && r.busy()) return false;
    if (b.tempo == 2 && b.touchedTempo) return true;  // ha dicho que no lo quiere
    return !b.measuring && nextToMeasure(b) < 0;
}

void windowUi(App& app, Box& b) {
    const float s = app.uiScale();
    bool open = true;
    if (b.focus) {
        ImGui::SetNextWindowFocus();
        b.focus = false;
    }
    if (!beginTool("Importar###importar", &open, ImVec2(820 * s, 640 * s), Icon::Download, ImGuiWindowFlags_NoDocking)) {
        ImGui::End();
        if (!open) discard(b);
        return;
    }
    const bool same = sameSong(b);
    const auto t = tempoOf(b);
    header(app, b, t, same);
    ImGui::Spacing();
    const float foot = (b.footH > 0 ? b.footH : 190 * s) + ImGui::GetStyle().ItemSpacing.y * 2;
    if (ImGui::BeginChild("##lista", ImVec2(0, std::max(110 * s, ImGui::GetContentRegionAvail().y - foot)))) {
        ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8 * s, 5 * s));
        ImGuiListClipper clip;
        clip.Begin(int(b.rows.size()), rowHeight(s) + 5 * s);
        while (clip.Step())
            for (int i = clip.DisplayStart; i < clip.DisplayEnd; ++i) rowUi(app, b, size_t(i), t, same);
        ImGui::PopStyleVar();
        for (const auto& p : b.problems) voiceui::note(kYellow, noKeys(p));
        if (b.skipped) ImGui::TextDisabled("%s", (count(size_t(b.skipped), "archivo de otro tipo que no se importa.", "archivos de otro tipo que no se importan.")).c_str());
    }
    ImGui::EndChild();
    ImGui::Spacing();
    ImGui::BeginGroup();
    toolsNote(app, b);
    options(app, b, t);
    ImGui::Spacing();
    size_t n = 0;
    double bytes = 0;
    for (const Row& r : b.rows) {
        n += r.use && r.usable();
        if (r.use && r.item) bytes += double(r.item->buffer->frames) * r.item->buffer->numChannels() * 4;
    }
    const float bh = tap(38 * s);
    if (ImGui::Button("Cancelar", ImVec2(120 * s, bh))) open = false;
    ImGui::SameLine(0, 10 * s);
    if (bytes > (platform::kIsWeb ? 0.6e9 : 3e9)) {
        ImGui::AlignTextToFramePadding();
        char gb[96];
        std::snprintf(gb, sizeof gb, platform::kIsWeb ? "Ocupan %.1f GB de los 2 que deja el navegador." : "Ocupan %.1f GB de memoria.", bytes / 1e9);
        std::string m = gb;
        std::replace(m.begin(), m.end() - 1, '.', ',');
        ImGui::TextColored(vec(kYellow), "%s", m.c_str());
        ImGui::SameLine(0, 10 * s);
    }
    const bool focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && !ImGui::GetIO().WantTextInput;
    if (b.wanted) {
        size_t left = 0;
        for (const Row& r : b.rows) left += r.use && r.busy();
        const double f = n ? 1.0 - double(left) / double(n) : 1.0;
        voiceui::progress(left ? "Abriendo: faltan " + std::to_string(left) : "Midiendo el tempo...", f);
    } else {
        ImGui::BeginDisabled(n == 0);
        const std::string label = n == 0 ? std::string("Elige qué importar") : "Importar " + count(n, "archivo", "archivos");
        if (primaryButton(label.c_str(), ImVec2(-FLT_MIN, bh)) || (n && focused && (ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false)))) b.wanted = true;
        ImGui::EndDisabled();
    }
    ImGui::EndGroup();
    b.footH = ImGui::GetItemRectSize().y;
    if (focused && ImGui::IsKeyPressed(ImGuiKey_Escape, false) && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopup)) open = false;
    ImGui::End();
    if (!open) discard(b);
}

}  // namespace

void start(App& app, const std::vector<std::string>& paths, const std::string& trackId, int64_t at, bool dropped) {
    if (paths.empty()) return;
    // Una carpeta o un ZIP pueden tardar en recorrerse; los archivos sueltos, no.
    bool slow = false;
    for (const std::string& p : paths) {
        std::error_code ec;
        slow = slow || import::kindOf(p) == Kind::Zip || fs::is_directory(pathFromUtf8(p), ec);
    }
    if (!slow) return take(app, import::scan(paths), trackId, at, dropped);
    const std::string session = app.project_.id;
    app.jobs_.submit("Mirando qué hay dentro", [&app, paths, trackId, at, dropped, session](Job& job) -> std::function<void()> {
        auto scan = std::make_shared<import::Scan>(import::scan(paths, &job.cancel));
        if (job.cancel.load()) return {};
        return [&app, scan, trackId, at, dropped, session] {
            if (app.project_.id == session) take(app, std::move(*scan), trackId, at, dropped);
        };
    });
}

void tick(App& app) {
    for (size_t k = 0; k < g_boxes.size();) {
        const BoxPtr b = g_boxes[k];
        if (!b->dead) pump(app, b);
        if (!b->dead && b->wanted && settled(*b)) {
            if (std::any_of(b->rows.begin(), b->rows.end(), [](const Row& r) { return r.use && (r.item || r.midi || !r.words.empty()); })) {
                placeAll(app, *b);
                discard(*b);
            } else {
                b->wanted = false;
            }
        }
        if (b->dead && b->running == 0) {
            std::error_code ec;
            if (!b->work.empty()) fs::remove_all(b->work, ec);
            // En el navegador el ZIP es una copia nuestra: ya no hace falta y ocupa sitio.
            if (platform::kIsWeb) {
                for (const std::string& z : b->zips) dropArrival(z);
                for (const Row& r : b->rows) dropArrival(r.file.path);
                platform::persistStorage();
            }
            g_boxes.erase(g_boxes.begin() + std::ptrdiff_t(k));
            continue;
        }
        ++k;
    }
}

void window(App& app) {
    if (Box* b = shownBox()) {
        const std::string playing = app.previewPath_;
        windowUi(app, *b);
        if (b->dead && !playing.empty())
            for (const Row& r : b->rows)
                if (r.path == playing) app.stopPreview();
    }
}

bool open() { return shownBox() != nullptr; }

void reset() {
    for (const auto& b : g_boxes) discard(*b);
}

void dropArrivals(const std::vector<std::string>& paths) {
    const std::string root = platform::kArrivals;
    std::error_code ec;
    for (const std::string& p : paths)
        if (arrived(p)) fs::remove_all(pathFromUtf8(p.substr(0, p.find('/', root.size()))), ec);  // cada cosa llega en su carpeta
}

}  // namespace importui
}  // namespace surge
