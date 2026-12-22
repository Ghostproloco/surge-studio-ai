#include "services/midi/smf.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <fstream>
#include <map>
#include <utility>

#include "engine/timeline/midi_edit.h"
#include "services/util/paths.h"

namespace surge::smf {

namespace {

struct Reader {
    const uint8_t* p;
    size_t n, i = 0;
    bool ok = true;
    uint8_t u8() {
        if (i >= n) {
            ok = false;
            return 0;
        }
        return p[i++];
    }
    uint32_t be(int bytes) {
        uint32_t v = 0;
        for (int k = 0; k < bytes; ++k) v = (v << 8) | u8();
        return v;
    }
    uint32_t vlq() {
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            const uint8_t b = u8();
            v = (v << 7) | (b & 0x7F);
            if (!(b & 0x80)) return v;
        }
        ok = false;  // mas de 4 bytes: no valido
        return 0;
    }
    void skip(size_t k) {
        if (k > n - i) {
            ok = false;
            i = n;
        } else {
            i += k;
        }
    }
};

void putBe(std::vector<uint8_t>& o, uint32_t v, int bytes) {
    for (int k = bytes - 1; k >= 0; --k) o.push_back(uint8_t((v >> (8 * k)) & 0xFF));
}
void putVlq(std::vector<uint8_t>& o, uint32_t v) {
    uint8_t buf[5];
    int k = 0;
    buf[k++] = uint8_t(v & 0x7F);
    while ((v >>= 7) > 0) buf[k++] = uint8_t(0x80 | (v & 0x7F));
    while (k > 0) o.push_back(buf[--k]);
}

}  // namespace

bool read(const std::vector<uint8_t>& data, File& out, std::string& error) {
    out = File{};
    Reader r{data.data(), data.size()};
    auto fail = [&](const std::string& m) {
        error = m;
        return false;
    };
    if (data.size() < 14 || std::string(reinterpret_cast<const char*>(data.data()), 4) != "MThd")
        return fail("No es un archivo MIDI (falta la cabecera MThd)");
    r.skip(4);
    const uint32_t hlen = r.be(4);
    if (hlen < 6) return fail("Cabecera MIDI no válida");
    const int format = int(r.be(2));
    const int ntrk = int(r.be(2));
    const uint32_t div = r.be(2);
    r.skip(hlen - 6);
    if (!r.ok) return fail("Archivo MIDI cortado");
    if (format < 0 || format > 2) return fail("Formato MIDI desconocido (" + std::to_string(format) + ")");
    if (format == 2) return fail("Los archivos MIDI de formato 2 (patrones independientes) no se pueden importar");
    if (div & 0x8000) return fail("Los archivos MIDI con tiempo SMPTE no se pueden importar");
    if (div == 0) return fail("Resolución MIDI no válida");
    out.format = format;
    out.ppq = int(div);

    for (int t = 0; t < ntrk && r.i + 8 <= r.n; ++t) {
        const std::string id(reinterpret_cast<const char*>(r.p + r.i), 4);
        r.skip(4);
        const uint32_t len = r.be(4);
        if (!r.ok || len > r.n - r.i) return fail("Pista MIDI cortada");
        if (id != "MTrk") {  // trozo desconocido: se salta
            r.skip(len);
            --t;
            continue;
        }
        Reader tr{r.p + r.i, len};
        r.skip(len);
        Track track;
        // Notas abiertas por canal y altura (en orden: la primera en abrirse se cierra antes).
        std::map<int, std::deque<Note>> open;
        int64_t tick = 0;
        uint8_t status = 0;
        bool ended = false;
        std::string lyric;       // letra a la espera de su nota (la que empieza en ese mismo pulso)
        int64_t lyricTick = -1;
        while (tr.ok && tr.i < tr.n && !ended) {
            tick += tr.vlq();
            uint8_t b = tr.u8();
            if (!tr.ok) break;
            if (b < 0x80) {  // estado en curso (running status)
                if (status == 0) return fail("Evento MIDI sin estado");
                --tr.i;
                b = status;
            }
            if (b == 0xFF) {  // meta
                const uint8_t type = tr.u8();
                const uint32_t ml = tr.vlq();
                if (!tr.ok || ml > tr.n - tr.i) return fail("Evento meta cortado");
                const uint8_t* d = tr.p + tr.i;
                if (type == 0x03 && track.name.empty()) track.name.assign(reinterpret_cast<const char*>(d), ml);
                if (type == 0x51 && ml == 3) {
                    const uint32_t us = (uint32_t(d[0]) << 16) | (uint32_t(d[1]) << 8) | d[2];
                    if (us > 0) out.tempos.push_back({tick, 60000000.0 / double(us)});
                }
                if (type == 0x58 && ml >= 2 && tick == 0) {
                    out.tsNum = std::clamp(int(d[0]), 1, 32);
                    out.tsDen = std::clamp(1 << std::min<int>(d[1], 5), 1, 32);
                }
                if (type == 0x2F) ended = true;
                if (type == 0x05 && ml > 0 && ml < 256) {
                    lyric.assign(reinterpret_cast<const char*>(d), ml);
                    // El estandar separa palabras con espacios y lineas con saltos: aqui sobran.
                    while (!lyric.empty() && uint8_t(lyric.back()) <= ' ') lyric.pop_back();
                    lyricTick = tick;
                }
                tr.skip(ml);
                status = 0;  // los meta y sysex anulan el estado en curso
                continue;
            }
            if (b == 0xF0 || b == 0xF7) {  // sysex
                const uint32_t sl = tr.vlq();
                tr.skip(sl);
                status = 0;
                continue;
            }
            if (b >= 0xF0) return fail("Evento de sistema no válido en un archivo MIDI");
            status = b;
            const int kind = b & 0xF0, ch = b & 0x0F;
            const int nData = (kind == 0xC0 || kind == 0xD0) ? 1 : 2;
            const uint8_t d1 = tr.u8();
            const uint8_t d2 = nData == 2 ? tr.u8() : 0;
            if (!tr.ok) break;
            if ((d1 | d2) & 0x80) return fail("Dato MIDI no válido");
            const int key = ch * 128 + d1;
            if (kind == 0x90 && d2 > 0) {
                Note nt;
                nt.tick = tick;
                nt.pitch = d1;
                nt.velocity = d2;
                nt.channel = ch;
                if (lyricTick == tick) nt.text = std::exchange(lyric, {}), lyricTick = -1;
                open[key].push_back(nt);
            } else if (kind == 0x80 || kind == 0x90) {
                auto it = open.find(key);
                if (it != open.end() && !it->second.empty()) {
                    Note nt = it->second.front();
                    it->second.pop_front();
                    nt.lenTicks = tick - nt.tick;
                    if (nt.lenTicks > 0) track.notes.push_back(nt);
                }
            }
        }
        if (!tr.ok) return fail("Pista MIDI dañada");
        // Notas sin final: terminan con la pista.
        for (auto& [k, q] : open)
            for (Note nt : q) {
                nt.lenTicks = tick - nt.tick;
                if (nt.lenTicks > 0) track.notes.push_back(nt);
            }
        std::stable_sort(track.notes.begin(), track.notes.end(),
                         [](const Note& a, const Note& b) { return a.tick < b.tick; });
        out.tracks.push_back(std::move(track));
    }
    std::stable_sort(out.tempos.begin(), out.tempos.end(), [](const Tempo& a, const Tempo& b) { return a.tick < b.tick; });
    for (auto& tp : out.tempos) tp.bpm = std::clamp(tp.bpm, 20.0, 999.0);
    return true;
}

bool readFile(const std::string& pathUtf8, File& out, std::string& error) {
    std::ifstream f(pathFromUtf8(pathUtf8), std::ios::binary);
    if (!f) {
        error = "No se pudo abrir el archivo MIDI";
        return false;
    }
    std::vector<uint8_t> data((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (data.size() > 64u * 1024u * 1024u) {
        error = "El archivo MIDI es demasiado grande";
        return false;
    }
    return read(data, out, error);
}

std::vector<uint8_t> write(const File& f) {
    std::vector<uint8_t> o;
    const int ppq = std::clamp(f.ppq, 24, 0x7FFF);
    o.insert(o.end(), {'M', 'T', 'h', 'd'});
    putBe(o, 6, 4);
    putBe(o, 1, 2);
    putBe(o, uint32_t(f.tracks.size() + 1), 2);
    putBe(o, uint32_t(ppq), 2);

    auto chunk = [&](const std::vector<uint8_t>& body) {
        o.insert(o.end(), {'M', 'T', 'r', 'k'});
        putBe(o, uint32_t(body.size()), 4);
        o.insert(o.end(), body.begin(), body.end());
    };
    // Pista 0: compas y tempo.
    {
        std::vector<uint8_t> b;
        putVlq(b, 0);
        b.insert(b.end(), {0xFF, 0x58, 0x04});
        int dd = 0;
        while ((1 << dd) < f.tsDen && dd < 5) ++dd;
        b.insert(b.end(), {uint8_t(std::clamp(f.tsNum, 1, 32)), uint8_t(dd), 24, 8});
        std::vector<Tempo> tempos = f.tempos;
        if (tempos.empty()) tempos.push_back({0, 120.0});
        int64_t last = 0;
        for (const Tempo& t : tempos) {
            putVlq(b, uint32_t(std::max<int64_t>(0, t.tick - last)));
            last = std::max(last, t.tick);
            const uint32_t us = uint32_t(std::lround(60000000.0 / std::clamp(t.bpm, 20.0, 999.0)));
            b.insert(b.end(), {0xFF, 0x51, 0x03, uint8_t(us >> 16), uint8_t(us >> 8), uint8_t(us)});
        }
        putVlq(b, 0);
        b.insert(b.end(), {0xFF, 0x2F, 0x00});
        chunk(b);
    }
    for (const Track& t : f.tracks) {
        struct Ev {
            int64_t tick;
            int order;  // las notas-off antes que las notas-on en el mismo pulso
            uint8_t s, d1, d2;
            const std::string* text = nullptr;  // letra: va justo antes de su nota
        };
        std::vector<Ev> ev;
        for (const Note& n : t.notes) {
            const uint8_t ch = uint8_t(std::clamp(n.channel, 0, 15));
            const uint8_t p = uint8_t(std::clamp(n.pitch, 0, 127));
            ev.push_back({std::max<int64_t>(0, n.tick), 1, uint8_t(0x90 | ch), p, uint8_t(std::clamp(n.velocity, 1, 127)), n.text.empty() ? nullptr : &n.text});
            ev.push_back({std::max<int64_t>(0, n.tick) + std::max<int64_t>(1, n.lenTicks), 0, uint8_t(0x80 | ch), p, 64});
        }
        std::stable_sort(ev.begin(), ev.end(), [](const Ev& a, const Ev& b) {
            return a.tick != b.tick ? a.tick < b.tick : a.order < b.order;
        });
        std::vector<uint8_t> b;
        if (!t.name.empty()) {
            putVlq(b, 0);
            b.insert(b.end(), {0xFF, 0x03});
            const std::string nm = t.name.substr(0, 127);
            putVlq(b, uint32_t(nm.size()));
            b.insert(b.end(), nm.begin(), nm.end());
        }
        int64_t last = 0;
        for (const Ev& e : ev) {
            putVlq(b, uint32_t(std::min<int64_t>(0x0FFFFFFF, e.tick - last)));
            last = e.tick;
            if (e.text) {
                b.insert(b.end(), {0xFF, 0x05});
                putVlq(b, uint32_t(std::min<size_t>(e.text->size(), 255)));
                b.insert(b.end(), e.text->begin(), e.text->begin() + long(std::min<size_t>(e.text->size(), 255)));
                putVlq(b, 0);
            }
            b.insert(b.end(), {e.s, e.d1, e.d2});
        }
        putVlq(b, 0);
        b.insert(b.end(), {0xFF, 0x2F, 0x00});
        chunk(b);
    }
    return o;
}

bool writeFile(const std::string& pathUtf8, const File& f, std::string& error) {
    const auto data = write(f);
    std::ofstream o(pathFromUtf8(pathUtf8), std::ios::binary | std::ios::trunc);
    if (!o) {
        error = "No se pudo crear el archivo MIDI";
        return false;
    }
    o.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
    if (!o) {
        error = "No se pudo escribir el archivo MIDI";
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------

std::vector<std::string> importToProject(const File& f, Project& p, int64_t at, const std::string& baseName) {
    std::vector<std::string> ids;
    const double spb = p.samplesPerBeat();
    const double spt = spb / double(std::max(1, f.ppq));
    const double bar = p.samplesPerBar();
    // Grupos (pista, canal) con notas.
    for (size_t ti = 0; ti < f.tracks.size(); ++ti) {
        const Track& st = f.tracks[ti];
        bool chans[16] = {};
        for (const Note& n : st.notes) chans[std::clamp(n.channel, 0, 15)] = true;
        int nch = 0;
        for (bool c : chans) nch += c ? 1 : 0;
        for (int ch = 0; ch < 16; ++ch) {
            if (!chans[ch]) continue;
            int64_t firstTick = INT64_MAX, lastTick = 0;
            for (const Note& n : st.notes)
                if (n.channel == ch) {
                    firstTick = std::min(firstTick, n.tick);
                    lastTick = std::max(lastTick, n.tick + n.lenTicks);
                }
            std::string name = st.name.empty() ? baseName : st.name;
            if (name.empty()) name = "MIDI";
            if (nch > 1 || ch == 9) name += ch == 9 ? " (percusion)" : " (canal " + std::to_string(ch + 1) + ")";
            // El canal 10 (percusion General MIDI) suena con SURGE Drums.
            surge::Track& tr = edit::addInstrumentTrack(p, name, ch == 9 ? InstrumentType::Drums : InstrumentType::Synth);
            const std::string tid = tr.id;
            // El clip empieza en el compas de la primera nota.
            const int64_t firstBar = int64_t(std::floor(double(firstTick) * spt / bar));
            const int64_t origin = std::max<int64_t>(0, at);
            const int64_t cStart = origin + int64_t(std::llround(double(firstBar) * bar));
            const int64_t endAbs = origin + int64_t(std::llround(double(lastTick) * spt));
            const int64_t len = std::max<int64_t>(int64_t(bar), int64_t(std::ceil(double(endAbs - cStart) / bar)) * int64_t(bar));
            const std::string cid = edit::addMidiClip(p, tid, cStart, std::max<int64_t>(1, len), name);
            Clip* c = p.findClip(cid);
            if (!c) continue;
            c->offset = cStart - origin;  // origen del clip = 'at': las notas guardan su tiempo del archivo
            for (const Note& n : st.notes) {
                if (n.channel != ch) continue;
                MidiNote mn;
                mn.start = int64_t(std::llround(double(n.tick) * spt));
                mn.length = std::max<int64_t>(midi::kMinNoteLength, int64_t(std::llround(double(n.lenTicks) * spt)));
                mn.pitch = n.pitch;
                mn.velocity = n.velocity;
                mn.text = n.text;
                midi::addNote(*c, mn);
            }
            midi::fitClipToNotes(*c, len);
            ids.push_back(tid);
        }
    }
    return ids;
}

static void addTrackNotes(File& f, const std::string& name, const std::vector<midi::AbsNote>& notes, int64_t base,
                          double tps, int channel = 0) {
    Track st;
    st.name = name;
    for (const auto& n : notes) {
        Note sn;
        sn.tick = int64_t(std::llround(double(n.start - base) * tps));
        sn.lenTicks = std::max<int64_t>(1, int64_t(std::llround(double(n.end - n.start) * tps)));
        sn.pitch = n.pitch;
        sn.velocity = n.velocity;
        sn.channel = channel;
        sn.text = n.text;
        if (sn.tick >= 0) st.notes.push_back(std::move(sn));
    }
    std::stable_sort(st.notes.begin(), st.notes.end(), [](const Note& a, const Note& b) { return a.tick < b.tick; });
    f.tracks.push_back(std::move(st));
}

File exportFromProject(const Project& p, const std::vector<std::string>& trackIds) {
    File f;
    f.ppq = 960;
    f.tsNum = p.timeSigNum;
    f.tsDen = p.timeSigDen;
    f.tempos.push_back({0, p.bpm});
    const double tps = double(f.ppq) / p.samplesPerBeat();
    for (const auto& t : p.tracks) {
        if (!t.isInstrument()) continue;
        if (!trackIds.empty() && std::find(trackIds.begin(), trackIds.end(), t.id) == trackIds.end()) continue;
        std::vector<midi::AbsNote> all;
        for (const Clip& c : t.clips) {
            if (!c.midi || c.muted) continue;
            const auto v = midi::audibleNotes(c);
            all.insert(all.end(), v.begin(), v.end());
        }
        // Las baterias salen por el canal 10 (percusion General MIDI), como lo esperan otros programas.
        addTrackNotes(f, t.name, all, 0, tps, isDrumMap(t.instrument.type) ? 9 : 0);
    }
    return f;
}

File exportClip(const Project& p, const std::string& clipId) {
    File f;
    f.ppq = 960;
    f.tsNum = p.timeSigNum;
    f.tsDen = p.timeSigDen;
    f.tempos.push_back({0, p.bpm});
    const surge::Track* owner = nullptr;
    for (const surge::Track& t : p.tracks)
        for (const surge::Clip& k : t.clips)
            if (k.id == clipId) owner = &t;
    const Clip* c = p.findClip(clipId);
    if (!c || !c->midi) return f;
    const int ch = owner && isDrumMap(owner->instrument.type) ? 9 : 0;
    addTrackNotes(f, c->name, midi::audibleNotes(*c), c->start, double(f.ppq) / p.samplesPerBeat(), ch);
    return f;
}

}  // namespace surge::smf
