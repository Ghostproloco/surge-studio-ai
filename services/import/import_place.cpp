#include "services/import/import_place.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "dsp/pitch/pitch.h"
#include "engine/timeline/clip_grid.h"
#include "engine/timeline/clip_stretch.h"
#include "engine/timeline/edit_time.h"
#include "services/import/import_plan.h"

namespace surge::import {

namespace {

bool sung(TrackRole r) {
    return r == TrackRole::LeadVocal || r == TrackRole::SecondVocal || r == TrackRole::Doubles || r == TrackRole::Harmonies || r == TrackRole::Adlibs;
}

bool sameSong(const std::vector<Ready>& items) {
    std::vector<double> seconds;
    for (const Ready& r : items)
        if (r.media && r.media->buffer) seconds.push_back(r.media->buffer->durationSeconds());
    return sameLength(seconds);
}

// Los dos al mismo tempo, contando el doble y la mitad como iguales.
bool sameBeat(double a, double b) { return std::fabs(edit::tempoRatio(a, b) - 1) < 0.01; }

bool projectKey(const std::string& name, int& key, bool& minor) {
    for (int k = 0; k < 12; ++k)
        for (bool m : {false, true})
            if (analysis::projectKeyName(k, m) == name) {
                key = k;
                minor = m;
                return true;
            }
    return false;
}

}  // namespace

analysis::TempoResult withNamedTempo(const analysis::TempoResult& measured, double inName) {
    if (inName <= 0) return measured;
    analysis::TempoResult r = measured;
    // Si lo medido no va con el nombre, tampoco vale su primer compas.
    if (!measured.ok || !sameBeat(measured.bpmRaw > 0 ? measured.bpmRaw : measured.bpm, inName)) r = {};
    r.ok = true;
    r.bpm = r.bpmRaw = inName;
    r.confidence = 1;
    return r;
}

// Quién sabe más: 0 la instrumental entera, 1 los demás instrumentos, 2 las voces. Solo se pregunta a los siguientes si ninguno de antes lo sabe.
static int rank(const Ready& r, bool tempo) {
    if (sung(r.role)) return 2;
    return r.role == TrackRole::Instrumental || (tempo && r.role == TrackRole::Drums) ? 0 : 1;
}
template <class Knows>
static std::vector<const Ready*> experts(const std::vector<Ready>& items, bool tempo, Knows knows) {
    for (int k = 0; k < 3; ++k) {
        std::vector<const Ready*> v;
        for (const Ready& r : items)
            if (rank(r, tempo) == k && knows(r)) v.push_back(&r);
        // La voz con sus dobles es la misma voz: cuenta como una, y habla la principal.
        if (k == 2 && !v.empty()) return {*std::min_element(v.begin(), v.end(), [](const Ready* a, const Ready* b) { return (a->role != TrackRole::LeadVocal) < (b->role != TrackRole::LeadVocal); })};
        if (!v.empty()) return v;
    }
    return {};
}

analysis::TempoResult groupTempo(const std::vector<Ready>& items) {
    const std::vector<const Ready*> who = experts(items, true, [](const Ready& r) { return sure(r.tempo); });
    analysis::TempoResult best;
    if (sameSong(items)) {
        for (const Ready* r : who)
            if (r->tempo.confidence > best.confidence) best = r->tempo;
        return best;
    }
    float most = 0;
    for (const Ready* r : who) {
        float votes = 0;
        for (const Ready* o : who)
            if (sameBeat(o->tempo.bpm, r->tempo.bpm)) votes += o->tempo.confidence;
        if (votes > most + 1e-4f) {
            most = votes;
            best = r->tempo;
        }
    }
    return best;
}

bool groupKey(const std::vector<Ready>& items, int& key, bool& minor) {
    const std::vector<const Ready*> who = experts(items, false, [](const Ready& r) { return r.keyKnown && r.role != TrackRole::Drums; });
    int most = 0;
    for (const Ready* r : who) {
        int votes = 0;
        for (const Ready* o : who)
            if (semitonesBetween(o->key, o->minor, r->key, r->minor) == 0) ++votes;
        if (votes > most) {
            most = votes;
            key = r->key;
            minor = r->minor;
        }
    }
    return most > 0;
}

int semitonesBetween(int fromKey, bool fromMinor, int toKey, bool toMinor) {
    const int a = fromKey + (fromMinor ? 3 : 0), b = toKey + (toMinor ? 3 : 0);  // la mayor con las mismas notas
    int d = ((b - a) % 12 + 12) % 12;
    return d > 6 ? d - 12 : d;
}

Placed place(Project& p, const std::vector<Ready>& items, const Plan& plan) {
    Placed out;
    std::vector<const Ready*> list;
    for (const Ready& r : items)
        if (r.media && r.media->buffer && r.media->buffer->frames > 0) list.push_back(&r);
    if (list.empty()) return out;

    int64_t at = plan.at;
    if (plan.tempo == Follow::SongToAudio && plan.bpm > 0) {
        at = int64_t(std::llround(double(at) * p.bpm / plan.bpm));  // soltado en el compas 5: con el tempo nuevo, tambien
        if (p.contentEnd() > 0) edit::scaleTempo(p, plan.bpm);
        p.bpm = p.heardBpm = plan.bpm;
    }
    if (!plan.songKey.empty()) p.key = p.heardKey = plan.songKey;
    int songKey = 0;
    bool songMinor = false;
    const bool haveKey = projectKey(p.key, songKey, songMinor);

    const bool together = plan.layout == Layout::Tracks && sameSong(items);
    const analysis::TempoResult group = groupTempo(items);
    const auto singer = std::find_if(list.begin(), list.end(), [](const Ready* r) { return r->role == TrackRole::LeadVocal && r->keyKnown; });
    const double beat = p.samplesPerBeat() * (4.0 / std::max(1, p.timeSigDen)), bar = p.samplesPerBar();
    const int hop = pitch::hopFor(p.sampleRate);

    std::string row = plan.trackId;
    if (plan.layout == Layout::OneAfterAnother) {
        const Track* t = p.findTrack(row);
        if (!t || t->isInstrument()) row = edit::addTrack(p, list[0]->name, list[0]->role).id;
        out.tracks.push_back(row);
    }
    int64_t next = at, shift = 0;
    bool shifted = false;
    for (const Ready* r : list) {
        const std::string tid = plan.layout == Layout::Tracks ? edit::addTrack(p, r->name, r->role).id : row;
        if (plan.layout == Layout::Tracks) out.tracks.push_back(tid);
        const std::string cid = edit::addClip(p, tid, *r->media, plan.layout == Layout::Tracks ? at : next);
        Clip* c = p.findClip(cid);
        if (!c) continue;
        out.clips.push_back(cid);

        // Las pistas de una cancion comparten la medida; los bucles, cada uno la suya.
        const analysis::TempoResult& t = together ? group : r->tempo;
        edit::StretchSettings s;
        s.mode = sung(r->role) ? 1 : 0;
        const double seconds = r->media->buffer->durationSeconds();
        if (plan.tempo != Follow::Nothing) {
            // Aunque la cancion coja el tempo de lo importado, entre bucles sueltos puede haber alguno a otro.
            if (sure(t)) s.ratio = edit::tempoRatio(t.bpm, p.bpm);
            else if (seconds >= 6) ++out.unsure;  // un golpe suelto no tiene tempo que ajustar
            if (std::fabs(s.ratio - 1) * seconds < 0.005) s.ratio = 1;  // ni se nota: mejor sin tocar
        }
        // Los dobles y los coros suben o bajan con su voz: medidos por su cuenta podrían salir en otro tono.
        const Ready* const tone = singer != list.end() && sung(r->role) && (together || r->role != TrackRole::LeadVocal) ? *singer : r;
        if (plan.matchKey && haveKey && tone->keyKnown && r->role != TrackRole::Drums)
            s.semitones = semitonesBetween(tone->key, tone->minor, songKey, songMinor);
        if ((s.ratio != 1 || s.semitones != 0) && edit::stretchClip(*c, s, r->media->buffer->frames, hop)) {
            out.fitted += s.ratio != 1;
            out.tuned += s.semitones != 0;
        }
        if (plan.tempo != Follow::Nothing && sure(t)) {
            if (!together || !shifted)
                shift = edit::alignToGrid(c->start, c->start, t.firstDownbeat * p.sampleRate * s.ratio, beat, bar, p.sampleRate);
            shifted = true;
            c->start = std::max<int64_t>(0, c->start + shift);
        }
        if (plan.layout == Layout::OneAfterAnother)
            next = plan.tempo == Follow::Nothing || !sure(t) ? c->end() : c->start + edit::repeatPeriod(c->length, beat, bar, beat);
    }
    for (const std::string& id : out.tracks)
        if (Track* t = p.findTrack(id))
            std::stable_sort(t->clips.begin(), t->clips.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
    return out;
}

}  // namespace surge::import
