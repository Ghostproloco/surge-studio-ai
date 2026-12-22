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

analysis::TempoResult groupTempo(const std::vector<Ready>& items) {
    analysis::TempoResult best;
    if (sameSong(items)) {
        for (const Ready& r : items)
            if (r.tempo.ok && r.tempo.confidence > best.confidence) best = r.tempo;
        return sure(best) ? best : analysis::TempoResult{};
    }
    float most = 0;
    for (const Ready& r : items) {
        if (!sure(r.tempo)) continue;
        float votes = 0;
        for (const Ready& o : items)
            if (sure(o.tempo) && sameBeat(o.tempo.bpm, r.tempo.bpm)) votes += o.tempo.confidence;
        if (votes > most + 1e-4f) {
            most = votes;
            best = r.tempo;
        }
    }
    return best;
}

bool groupKey(const std::vector<Ready>& items, int& key, bool& minor) {
    int most = 0;
    for (const Ready& r : items) {
        if (!r.keyKnown || r.role == TrackRole::Drums) continue;
        int votes = 0;
        for (const Ready& o : items)
            if (o.keyKnown && o.role != TrackRole::Drums && semitonesBetween(o.key, o.minor, r.key, r.minor) == 0) ++votes;
        if (votes > most) {
            most = votes;
            key = r.key;
            minor = r.minor;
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
        p.bpm = plan.bpm;
    }
    if (!plan.songKey.empty()) p.key = plan.songKey;
    int songKey = 0;
    bool songMinor = false;
    const bool haveKey = projectKey(p.key, songKey, songMinor);

    const bool together = plan.layout == Layout::Tracks && sameSong(items);
    const analysis::TempoResult group = groupTempo(items);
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
        if (plan.matchKey && haveKey && r->keyKnown && r->role != TrackRole::Drums)
            s.semitones = semitonesBetween(r->key, r->minor, songKey, songMinor);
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
