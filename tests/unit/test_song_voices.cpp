// Las voces de una canción en el proyecto: lo que la canción ya no canta calla, lo que nadie ha tocado sigue sonando y lo que ha puesto la persona se queda.
// Cada «cantada» es un audio que vale lo mismo en todas sus muestras donde canta: así se sabe cuál suena en cada momento.
#include <algorithm>
#include <cmath>

#include "engine/timeline/edit_time.h"
#include "services/projects/project_io.h"
#include "services/song/song_internal.h"
#include "song_letras.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;
using namespace surge::song;
using namespace surgetest;

namespace {

const char* const kAna = "/voces/Ana.surgevoice";
const char* const kBeto = "/voces/Beto.surgevoice";
using Spans = std::vector<std::pair<double, double>>;   // segundos

struct Studio {
    Project p;
    MediaPool pool;

    explicit Studio(const SongRequest& q) {
        const Song s = song::compose(q);
        CHECK(s.ok);
        beat::BuildOptions o;
        o.balance = o.master = false;
        p = beat::build(s.beat, o).project;
        ApplyResult r;
        std::string error;
        CHECK(song::apply(p, s, {}, r, error));
    }
    explicit Studio(const std::string& style, const std::string& more = {}) : Studio(request(style, more)) {}
    static SongRequest request(const std::string& style, const std::string& more = {}) {
        for (const auto& l : songtest::letras())
            if (style == l.key) {
                SongRequest q = requestFrom(l.text, l.style + more, 1);
                q.voice = {l.low, l.mid, l.high};
                return q;
            }
        return {};
    }
    Song song() const {
        Song s;
        CHECK(currentSong(p, s));
        return s;
    }
    std::shared_ptr<MediaItem> audio(int64_t frames, const std::function<float(double)>& at) {
        auto b = std::make_shared<AudioBuffer>();
        b->allocate(1, std::max<int64_t>(1, frames), p.sampleRate);
        for (int64_t i = 0; i < b->frames; ++i) b->channels[0][size_t(i)] = at(double(i) / p.sampleRate);
        const auto m = mediaFrom(b, "voz.wav");
        pool.add(m);
        return m;
    }
    // Canta 'lines' (vacío: todas) con esa voz.
    PlaceResult sing(Song s, const std::vector<std::string>& lines, float value, const std::string& voice = kAna) {
        voice::VoiceCard c;
        c.path = voice, c.name = "yo", c.rights = {"own", "", "2026-12-22", "", "", true};
        SingOptions o;
        o.outDir = "/salida";
        o.lines = lines;
        SingJob job;
        std::string error;
        CHECK(makeSingJob(s, c, o, job, error));
        std::vector<SungFile> files;
        for (const SingOutput& x : job.outputs) {
            const auto part = std::find_if(s.parts.begin(), s.parts.end(), [&](const VoicePart& v) { return v.id == x.part; });
            files.push_back({x.part, audio(int64_t(job.seconds * p.sampleRate), [&](double t) {
                                 for (const SungLine& l : part->lines)
                                     if (!l.empty() && (lines.empty() || std::count(lines.begin(), lines.end(), l.id)) && t + job.origin >= s.secondsOf(l.start()) && t + job.origin < s.secondsOf(l.end())) return value;
                                 return 0.0f;
                             })});
        }
        PlaceResult r;
        CHECK(placeVoices(p, s, job, files, {}, r, error));
        return r;
    }
    // Lo que hace la ventana al cambiar la canción.
    void change(const std::function<void(SongRequest&)>& f) {
        const Song was = song();
        SongRequest q = was.request;
        f(q);
        Song next = recompose(q, was);
        CHECK(next.ok);
        moveSung(p, was, next);
        ApplyResult r;
        std::string error;
        CHECK(song::apply(p, next, {}, r, error));
    }
    const Track* track(const std::string& part) const {
        for (const auto& [n, id] : p.song.tracks)
            if (n == part) return p.findTrack(id);
        return nullptr;
    }
    // Dónde suena 'value' en esa pista.
    Spans heard(const Track& t, float value) const {
        const int64_t step = p.sampleRate / 200;
        std::vector<char> on(size_t(p.contentEnd() / step + 2), 0);
        for (const Clip& c : t.clips) {
            const auto m = c.muted || c.midi ? nullptr : pool.get(c.mediaId);
            for (int64_t at = m ? (c.start + step - 1) / step * step : INT64_MAX; at < c.end(); at += step)
                if (const int64_t i = at - c.start + c.offset; i >= 0 && i < m->buffer->frames && std::fabs(m->buffer->channels[0][size_t(i)] - value) < 0.05f) on[size_t(at / step)] = 1;
        }
        Spans out;
        for (size_t i = 0; i < on.size(); ++i) {
            if (!on[i]) continue;
            const size_t from = i;
            while (i < on.size() && on[i]) ++i;
            out.push_back({double(from) / 200, double(i) / 200});
        }
        return out;
    }
    double leftover(float value) const {   // de las voces que la canción ya no usa
        const Song s = song();
        double sum = 0;
        for (const auto& [part, id] : p.song.tracks)
            if (const Track* t = p.findTrack(id); t && std::none_of(s.parts.begin(), s.parts.end(), [&, part = part](const VoicePart& v) { return v.id == part; }))
                for (const auto& [a, b] : heard(*t, value)) sum += b - a;
        return sum;
    }
    // Los adornos que se dan por cantados y no suenan en su sitio.
    int silentAdlibs() const {
        const Song s = song();
        const std::vector<std::string> left = pendingLines(s, kAna);
        const Track* const t = track("adornos");
        Spans h;
        for (const float v : {1.0f, 2.0f})
            if (t)
                for (const auto& x : heard(*t, v)) h.push_back(x);
        int n = 0;
        for (const VoicePart& v : s.parts)
            for (const SungLine& l : v.id == "adornos" ? v.lines : std::vector<SungLine>()) {
                if (std::count(left.begin(), left.end(), l.id)) continue;
                const double a = s.secondsOf(l.start()), b = s.secondsOf(l.end());
                double on = 0;
                for (const auto& [x, y] : h) on += std::max(0.0, std::min(y, b) - std::max(x, a));
                n += !l.empty() && on < 0.5 * (b - a);
            }
        return n;
    }
};
double total(const Spans& v) {
    double s = 0;
    for (const auto& [a, b] : v) s += b - a;
    return s;
}
void noChoirs(SongRequest& q) { q.doubles = q.harmonies = q.adlibs = 0; }

}  // namespace

TEST(cancion_sin_coros_los_calla) {
    for (const char* style : {"reggaeton", "boombap", "pop"}) {
        Studio s(style, " con muchos coros");
        s.sing(s.song(), {}, 1);
        const Studio sung = s;
        // Se quitan los coros y se canta lo que falta: ni un trocito al final de los versos.
        s.change(noChoirs);
        s.sing(s.song(), pendingLines(s.song(), kAna), 2);
        CHECK(pendingLines(s.song(), kAna).empty());
        CHECK_NEAR(0.0, s.leftover(1), 0.02);
        // Con otro verso quitado antes de volver a cantar.
        s = sung;
        s.change(noChoirs);
        const int row = s.song().find("v1-1")->line.source;
        s.change([&](SongRequest& q) {
            const std::string line = lyricLine(q.lyrics, row);
            q.lyrics.erase(q.lyrics.find(line), line.size() + 1);
        });
        s.sing(s.song(), pendingLines(s.song(), kAna), 2);
        CHECK_NEAR(0.0, s.leftover(1), 0.02);
        // Con la voz principal borrada, que hace que falten todos.
        s = sung;
        edit::removeTrack(s.p, s.track("principal")->id);
        s.change(noChoirs);
        CHECK(pendingLines(s.song(), kAna).size() + 1 >= pendingLines(s.song(), kBeto).size());   // menos lo que cantan los coros solos
        s.sing(s.song(), {}, 2);
        CHECK_NEAR(0.0, s.leftover(1), 0.02);
    }
}

TEST(cancion_los_adornos_que_nadie_toca_siguen) {
    // Un «(dímelo)» al final de un verso y un eco en el siguiente: al irse el eco, el primero se queda.
    SongRequest q = Studio::request("reggaeton");
    std::string text;
    int n = 0;
    for (const std::string& row : rowsOf(q.lyrics)) text += row + (!row.empty() && row[0] != '[' && row.find('(') == std::string::npos && ++n % 2 == 1 && n > 2 ? " (dímelo)\n" : "\n");
    q.lyrics = text;
    q.adlibs = 2;
    Studio s(q);
    s.sing(s.song(), {}, 1);
    CHECK(s.silentAdlibs() == 0);
    s.change(noChoirs);
    s.sing(s.song(), pendingLines(s.song(), kAna), 2);
    CHECK(s.silentAdlibs() == 0);
    // Dos adornos en el mismo verso, y se quita otro.
    SongRequest two = requestFrom("[Verso]\nSe me fue la tarde esperando un mensaje\nLa ciudad se apaga y me quedo en el viaje\nTengo las maletas (mira) detrás de la puerta (ey)\nTengo la memoria todavía despierta\n\n"
                                  "[Coro]\nVuelve (ven) conmigo esta noche (ey)\nVuelve que se acaba el tiempo\nVuelve (ven) conmigo esta noche (ey)\nQue sin ti no me sostengo\n", "pop", 3);
    two.voice = {165, 233, 392};
    Studio d(two);
    d.sing(d.song(), {}, 1);
    CHECK(d.silentAdlibs() == 0);
    d.change([](SongRequest& r) { r.lyrics.erase(r.lyrics.find("Se me fue"), std::string("Se me fue la tarde esperando un mensaje\n").size()); });
    CHECK(d.silentAdlibs() == 0);
}

TEST(cancion_de_antes_sabe_quien_canta_cada_verso) {
    // Guardada cuando cada verso no llevaba apuntada su voz.
    Studio s("trap");
    s.sing(s.song(), {}, 1);
    Song old = s.song();
    for (VoicePart& v : old.parts)
        for (SungLine& l : v.lines)
            if (const size_t at = l.sung.find('@'); at != std::string::npos) l.sung.erase(at, 9);
    store(s.p, old);
    const size_t all = pendingLines(s.song(), kBeto).size();
    CHECK(all > 5 && pendingLines(s.song(), kAna).empty());
    Song now = s.song();
    CHECK(anotherTake(now, "v1-2"));
    s.sing(now, {"v1-2"}, 2, kBeto);
    CHECK(pendingLines(s.song(), kAna).size() == 1);
    CHECK(pendingLines(s.song(), kBeto).size() == all - 1);
}

TEST(cancion_meter_compases_no_da_versos_por_perdidos) {
    Studio s("pop");
    s.sing(s.song(), {}, 1);
    const Song cur = s.song();
    const double bar = s.p.samplesPerBar();
    for (size_t i = 1; i < cur.sections.size(); ++i) {
        const int64_t a = s.p.song.start + std::llround(cur.sections[i].firstBar * bar), b = a + std::llround(cur.sections[i].bars * bar);
        for (const bool cut : {false, true}) {
            Studio t = s;
            cut ? edit::deleteTime(t.p, a, b) : edit::insertTime(t.p, a, std::llround(4 * bar));
            CHECK(pendingLines(t.song(), kAna).size() <= (cut ? 1u : 0u));
        }
    }
}

TEST(cancion_lo_grabado_encima_se_queda) {
    Studio s("trap");
    s.sing(s.song(), {}, 1);
    const std::string lead = s.track("principal")->id;
    const Song cur = s.song();
    const auto record = [&](double at, double seconds) {
        const auto m = s.audio(int64_t(seconds * s.p.sampleRate), [](double) { return 7.0f; });
        edit::addRecordedTakes(s.p, lead, *m, edit::recordSegments(int64_t(at * s.p.sampleRate), 0, m->buffer->frames, false, 0, 0, 1), "Voz principal");
    };
    record(0.5, 2);   // un saludo en la entrada
    const SungLine& l = *cur.find("v1-2");
    record(cur.secondsOf(l.start()), cur.secondsOf(l.end()) - cur.secondsOf(l.start()));   // y un verso, encima
    const PlaceResult r = s.sing(s.song(), {}, 2, kBeto);
    CHECK_NEAR(2.0, total(s.heard(*s.p.findTrack(lead), 7)), 0.03);    // el saludo suena
    const auto& clips = s.p.findTrack(lead)->clips;
    CHECK(std::count_if(clips.begin(), clips.end(), [&](const Clip& c) { return c.muted && s.pool.get(c.mediaId)->buffer->channels[0][10] == 7.0f; }) >= 1);   // y el verso sigue ahí, callado
    CHECK(r.tell.size() == 1);
    CHECK(total(s.heard(*s.p.findTrack(lead), 1)) == 0.0);   // la voz de antes, no

    // Qué audios son del programa se guarda con la canción.
    const auto dir = tempDir("voces_de_quien");
    std::string error;
    Project back;
    std::vector<MediaRef> media;
    CHECK(saveProjectFile(dir / "a.surge", s.p, s.pool, error) && loadProjectFile(dir / "a.surge", back, media, error));
    CHECK(!back.song.media.empty() && back.song == s.p.song);
}

TEST(cancion_los_dobles_borrados_no_vuelven) {
    Studio s("trap", " con muchos coros");
    s.sing(s.song(), {}, 1);
    const auto tracks = s.p.song.tracks;
    for (const auto& [part, id] : tracks)
        if (part != "principal") edit::removeTrack(s.p, id);
    Song now = s.song();
    CHECK(anotherTake(now, "c1-2"));
    s.sing(now, {"c1-2"}, 2);
    CHECK(!s.track("doble-izq") && !s.track("doble-der"));
    CHECK(total(s.heard(*s.track("principal"), 2)) > 0.5);
    s.sing(s.song(), {}, 3);   // entera otra vez, sí
    CHECK(s.track("doble-izq") != nullptr);
}

TEST(cancion_sobre_una_base_fuerte_se_oye_la_voz) {
    SongRequest q = requestFrom("[Coro]\ndejé la luz prendida en los andenes\ny una guitarra para tus razones", "pop con muchos coros", 3);
    q.voice = {165, 233, 392};
    const Song s = song::compose(q);
    std::vector<SungFile> files;
    for (const VoicePart& v : s.parts) {
        auto b = std::make_shared<AudioBuffer>();
        b->allocate(1, int64_t(s.seconds() * 48000), 48000);
        double phase = 0;
        for (const SungLine& l : v.lines)
            for (const auto& y : l.notes)
                for (const SungNote& n : y)
                    for (int64_t i = int64_t(s.secondsOf(n.start) * 48000), a = i, e = std::min(b->frames, int64_t(s.secondsOf(n.end()) * 48000)); i < e; ++i) {
                        phase += 2 * 3.14159265358979 * 440 * std::pow(2.0, (n.pitch - 69) / 12.0) / 48000;
                        double x = 0;
                        for (int h = 1; h <= 10; ++h) x += std::sin(phase * h) / h;
                        b->channels[0][size_t(i)] = float(0.115 * std::min({1.0, double(i - a) / 400, double(e - i) / 400}) * x);
                    }
        files.push_back({v.id, mediaFrom(b, v.id + ".wav")});
    }
    const std::vector<VoiceMix> normal = planVoices(s, files, -20), loud = planVoices(s, files, -9);
    CHECK(normal.size() == loud.size() && normal.size() > 2 && normal[0].musicDb == 0);
    CHECK(loud[0].musicDb < -4 && loud[0].volumeDb <= 6.001f);
    CHECK_NEAR(double(normal[0].volumeDb) + 11, double(loud[0].volumeDb - loud[0].musicDb), 0.1);   // tan por encima de la música como siempre
    for (size_t i = 1; i < loud.size(); ++i) CHECK_NEAR(double(normal[i].volumeDb - normal[0].volumeDb), double(loud[i].volumeDb - loud[0].volumeDb), 0.1);   // y los coros, a la misma distancia

    // En el proyecto baja la música. Si es la del programa es su mezcla, y no hay nada que contar; si es de la persona, se dice.
    for (const bool own : {true, false}) {
        Studio t(q);
        if (!own) {
            const auto tape = std::make_shared<AudioBuffer>();
            tape->allocate(2, 48000 * 4, 48000);
            const auto m = mediaFrom(tape, "Mi base.wav");
            t.pool.add(m);
            edit::addClip(t.p, edit::addTrack(t.p, "Mi base", TrackRole::Instrumental).id, *m, 0);
        }
        SingJob job;
        std::string error;
        voice::VoiceCard c;
        c.path = kAna, c.name = "yo", c.rights = {"own", "", "2026-12-22", "", "", true};
        SingOptions o;
        o.outDir = "/salida";
        Song now = t.song();
        CHECK(makeSingJob(now, c, o, job, error));
        std::map<std::string, float> was;
        for (const Track& x : t.p.tracks) was[x.id] = x.volumeDb;
        PlaceResult r;
        CHECK(placeVoices(t.p, now, job, files, loud, r, error));
        for (const Track& x : t.p.tracks)
            if (was.count(x.id) && x.id != t.p.song.melodyId) CHECK_NEAR(double(was[x.id] + loud[0].musicDb), double(x.volumeDb), 0.01);
        CHECK(own ? r.tell.empty() : r.tell.size() == 1 && r.tell[0].find("La música estaba muy fuerte") != std::string::npos);
    }
}

TEST(cancion_la_instrumental_borrada_no_vuelve) {
    Studio s("reggaeton");
    beat::BeatRequest q;
    CHECK(beat::currentRequest(s.p, q));
    const auto tracks = s.p.beat.tracks;
    CHECK(tracks.size() > 3);
    for (size_t i = 0; i + 1 < tracks.size(); ++i) edit::removeTrack(s.p, tracks[i].second);
    CHECK(beat::currentRequest(s.p, q));    // queda una: sigue siendo la suya
    edit::removeTrack(s.p, tracks.back().second);
    CHECK(!beat::currentRequest(s.p, q));
}

TEST(cancion_acordes_y_repeticiones_de_la_letra) {
    const auto verses = [](const std::string& text) {
        size_t n = 0;
        for (const auto& s : readLyrics(text).sections) n += s.lines.size();
        return n;
    };
    for (const char* text : {"[Verso]\nAm        F\nTe quiero de verdad\nC         G7\nY no sé si volverás", "[Verso]\nLAm       FA\nTe quiero de verdad\nDO        SOL7\nY no sé si volverás",
                             "[Verso]\nLam       Fa\nTe quiero de verdad\nDo        Sol\nY no sé si volverás"})
        CHECK(verses(text) == 2);
    CHECK(verses("[Coro]\nLa la la la\nSi si si\nTe quiero de verdad") == 3);   // eso se canta
    CHECK(verses("[Coro]\nDo re mi fa sol\nTe quiero de verdad") == 2);

    // «Arreglar» un verso largo que se repite repite las dos mitades.
    for (const char* mark : {" (x2)", " x2", " (bis)"}) {
        const std::string text = std::string("[Verso]\nLa madrugada me encuentra despierto pensando en todo lo que nunca te dije") + mark + "\nNada más";
        const Song s = song::compose(requestFrom(text, "trap a 150", 3));
        const auto fix = std::find_if(s.notices.begin(), s.notices.end(), [](const Notice& n) { return !n.fix.empty(); });
        CHECK(fix != s.notices.end());
        if (fix == s.notices.end()) continue;
        const std::vector<std::string> rows = rowsOf(fix->fix);
        CHECK(rows.size() == 4 && rows[0] == rows[2] && rows[1] == rows[3] && rows[0] != rows[1]);
    }
}

TEST(tomas_pinchadas_sin_astillas) {
    const int sr = 48000;
    Project p;
    p.sampleRate = sr;
    const auto media = [&](double s) { return mediaFrom(sine(1, int64_t(s * sr), sr, 220, 0.2f), "t.wav"); };
    const std::string t = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    edit::addRecordedTakes(p, t, *media(20), edit::recordSegments(0, 0, 20 * sr, false, 0, 0, 1), "Voz");
    std::string last;
    for (int k = 0; k < 3; ++k) last = edit::addPunchTakes(p, t, *media(6), edit::punchSegments(edit::recordSegments(4 * sr, 0, 6 * sr, false, 0, 0, 1), 5 * sr, 8 * sr, sr / 100, sr / 10), "Voz", 5 * sr, 8 * sr)[0];
    const std::vector<std::string> takes = edit::takeAlternatives(p, last);
    CHECK(takes.size() == 4);   // la larga y los tres pinchazos
    for (const std::string& id : takes) {
        CHECK(p.findClip(id)->length > 2 * sr);
        Project q = p;
        edit::chooseTake(q, id);
        int64_t on = 0;
        for (const Clip& c : q.findTrack(t)->clips)
            if (!c.muted) on += std::max<int64_t>(0, std::min<int64_t>(c.end(), 8 * sr) - std::max<int64_t>(c.start, 5 * sr));
        CHECK(on >= 3 * sr - sr / 50);
    }
}
