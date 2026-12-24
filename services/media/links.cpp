#include "services/media/links.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace surge::links {

using json = nlohmann::json;

namespace {

std::string text(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string();
}

double number(const json& j, const char* key, double otherwise = 0) {
    const auto it = j.find(key);
    return it != j.end() && it->is_number() ? it->get<double>() : otherwise;
}

bool flag(const json& j, const char* key, bool otherwise = false) {
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() ? it->get<bool>() : otherwise;
}

std::vector<std::string> texts(const json& j, const char* key) {
    std::vector<std::string> out;
    const auto it = j.find(key);
    if (it != j.end() && it->is_array())
        for (const auto& v : *it)
            if (v.is_string()) out.push_back(v.get<std::string>());
    return out;
}

// Un decimal, con coma.
std::string decimal(double v) {
    char b[32];
    std::snprintf(b, sizeof b, v < 100 ? "%.1f" : "%.0f", v);
    std::string s = b;
    std::replace(s.begin(), s.end(), '.', ',');
    return s;
}

}  // namespace

Link* List::find(const std::string& id) {
    for (auto& l : links)
        if (l.id == id) return &l;
    return nullptr;
}

void List::remove(const std::string& id) {
    links.erase(std::remove_if(links.begin(), links.end(), [&](const Link& l) { return l.id == id; }), links.end());
}

bool List::apply(const json& e, const std::string& batch) {
    if (!e.is_object()) return false;
    const std::string event = text(e, "event");
    if (event == "progress") {
        stage = text(e, "stage");
        value = std::clamp(number(e, "value"), 0.0, 1.0);
        eta = number(e, "eta", -1);
        return true;
    }
    if (event == "links") {
        if (batch.empty() || !e.contains("links") || !e["links"].is_array()) return false;  // los que ya estaban en la lista
        for (const auto& j : e["links"]) {
            if (!j.is_object()) continue;
            const std::string key = text(j, "key"), url = text(j, "url");
            const bool have = std::any_of(links.begin(), links.end(), [&](const Link& l) { return l.key == key; });
            if (url.empty() || have) {
                ++repeated;
                continue;
            }
            Link l;
            l.id = batch + ":" + text(j, "id");
            l.key = key;
            l.url = url;
            l.site = text(j, "site");
            links.push_back(std::move(l));
        }
        if (e.contains("repeated") && e["repeated"].is_array()) repeated += int(e["repeated"].size());
        if (e.contains("rejected") && e["rejected"].is_array())
            for (const auto& j : e["rejected"])
                if (j.is_object()) refused.push_back({text(j, "text"), text(j, "message")});
        return true;
    }
    if (event != "item") return false;
    Link* l = find(batch.empty() ? text(e, "id") : batch + ":" + text(e, "id"));
    if (!l) return false;
    const std::string s = text(e, "state");
    auto describe = [&] {
        if (const std::string t = text(e, "title"); !t.empty()) l->title = t;
        if (const std::string t = text(e, "channel"); !t.empty()) l->channel = t;
        if (const double v = number(e, "seconds"); v > 0) l->seconds = v;
        l->openLicense = flag(e, "open_license", l->openLicense);
        if (e.contains("warnings")) l->warnings = texts(e, "warnings");
    };
    if (s == "info") {
        describe();
        l->videos.clear();
        if (e.contains("items") && e["items"].is_array())
            for (const auto& j : e["items"]) {
                if (!j.is_object()) continue;
                Video v;
                v.url = text(j, "url");
                v.title = text(j, "title");
                v.reason = text(j, "reason");
                v.seconds = number(j, "seconds");
                v.available = flag(j, "available", true) && !v.url.empty();
                v.chosen = v.available;
                l->videos.push_back(std::move(v));
            }
        // Mirar es solo eso; si el mismo aviso llega al empezar a bajar, sigue bajando.
        if (l->state == State::Looking) l->state = State::Ready;
    } else if (s == "later") {
        l->state = State::Ready;
        l->message = text(e, "message");
    } else if (s == "downloading") {
        l->state = State::Downloading;
        l->value = std::clamp(number(e, "value"), 0.0, 1.0);
        l->mb = number(e, "mb");
        l->mbTotal = number(e, "mb_total");
        l->speed = number(e, "speed");
        l->eta = number(e, "eta", -1);
    } else if (s == "decoding") {
        l->state = State::Converting;
        l->value = std::clamp(number(e, "value"), 0.0, 1.0);
    } else if (s == "done") {
        describe();
        l->state = State::Done;
        l->value = 1;
        l->message.clear();
        l->retry.clear();
        l->path = text(e, "path");
        l->original = text(e, "original");
        l->sampleRate = int(number(e, "sample_rate"));
        l->channels = int(number(e, "channels"));
        l->peak = number(e, "peak");
    } else if (s == "error" || s == "cancelled") {
        l->state = s == "error" ? State::Failed : State::Cancelled;
        l->value = 0;
        l->message = text(e, "message");
        l->retry = text(e, "retry");
    } else {
        return false;
    }
    return true;
}

void List::stop(Link& l, const std::string& why, bool cancelled) {
    l.state = cancelled ? State::Cancelled : State::Failed;
    l.message = cancelled ? std::string() : why;
    l.retry = "now";
    l.value = 0;
}

void List::finishLook(const std::string& batch, const std::string& why, bool cancelled) {
    // Mirar sin éxito no impide bajar: puede que solo haya fallado pedir los datos.
    for (auto& l : links)
        if (l.state == State::Looking && l.id.rfind(batch + ":", 0) == 0) stop(l, why, cancelled);
}

void List::finishGet(const std::string& why, bool cancelled) {
    for (auto& l : links)
        if (l.state == State::Waiting || l.state == State::Downloading || l.state == State::Converting) stop(l, why, cancelled);
    stage.clear();
    value = 0;
    eta = -1;
}

int List::takeChosen(const std::string& listId) {
    const Link* list = find(listId);
    if (!list) return 0;
    std::vector<Link> fresh;
    for (const Video& v : list->videos) {
        if (!v.chosen || !v.available) continue;
        const bool have = std::any_of(links.begin(), links.end(), [&](const Link& l) { return l.url == v.url; });
        if (have) {
            ++repeated;
            continue;
        }
        Link l;
        l.id = "v" + std::to_string(++next_);
        l.key = v.url;
        l.url = v.url;
        l.site = list->site;
        l.title = v.title;
        l.channel = list->channel;
        l.seconds = v.seconds;
        l.state = State::Ready;
        fresh.push_back(std::move(l));
    }
    const auto at = std::find_if(links.begin(), links.end(), [&](const Link& l) { return l.id == listId; });
    links.insert(links.erase(at), fresh.begin(), fresh.end());
    return int(fresh.size());
}

std::vector<std::string> List::pending() const {
    std::vector<std::string> out;
    for (const auto& l : links)
        if (l.pending()) out.push_back(l.id);
    return out;
}

json List::kept() const {
    json out = json::array();
    for (const auto& l : links)
        if (l.pending() || (l.busy() && l.state != State::Looking)) out.push_back({{"url", l.url}, {"key", l.key}, {"site", l.site}, {"title", l.title}, {"seconds", l.seconds}});
        else if (l.isList() || l.state == State::Looking) out.push_back({{"url", l.url}, {"look", true}});   // aún no se sabe qué hay dentro
    return out;
}

void List::restore(const json& saved) {
    if (!saved.is_array()) return;
    for (const auto& j : saved) {
        Link l;
        l.url = j.is_string() ? j.get<std::string>() : text(j, "url");
        if (l.url.empty() || (j.is_object() && flag(j, "look", false))) continue;
        l.key = text(j, "key");
        if (l.key.empty()) l.key = l.url;
        if (std::any_of(links.begin(), links.end(), [&](const Link& o) { return o.key == l.key; })) continue;
        l.id = "g" + std::to_string(++next_);
        l.site = text(j, "site"), l.title = text(j, "title"), l.seconds = number(j, "seconds");
        l.state = State::Ready;
        links.push_back(std::move(l));
    }
}

int List::count(State s) const {
    return int(std::count_if(links.begin(), links.end(), [&](const Link& l) { return l.state == s; }));
}

double List::seconds() const {
    double t = 0;
    for (const auto& l : links)
        if (!l.isList()) t += l.seconds;
    return t;
}

json rightsJson(const Rights& r) {
    static const char* names[] = {"own", "written_permission", "open_license"};
    if (!r.ok()) return nullptr;
    return {{"basis", names[r.basis]}, {"confirmed", true}};
}

json List::request(const std::vector<std::string>& ids, const Rights& rights, const std::string& folder, int maxMinutes,
                   const std::string& cancelFile) {
    json items = json::array();
    for (const auto& id : ids) {
        Link* l = find(id);
        if (!l || !l->pending()) continue;
        json j = {{"id", l->id}, {"url", l->url}, {"rights", rightsJson(rights)}};
        if (!l->title.empty()) j["title"] = l->title;
        items.push_back(std::move(j));
        l->state = State::Waiting;
        l->value = 0;
        l->message.clear();
    }
    return {{"links", items}, {"out_dir", folder}, {"max_minutes", maxMinutes}, {"cancel_file", cancelFile}};
}

Tools parseTools(const json& r) {
    Tools t;
    if (!r.is_object()) return t;
    t.known = true;
    t.ready = flag(r, "ready");
    t.stale = flag(r, "stale");
    t.message = text(r, "message");
    t.installArgs = texts(r, "install_args");
    if (r.contains("update") && r["update"].is_object()) {
        const json& u = r["update"];
        t.update = flag(u, "available");
        t.updateMb = number(u, "mb");
        t.updateArgs = texts(u, "args");
        t.rollbackArgs = texts(u, "rollback_args");
    }
    return t;
}

std::string mmss(double seconds) {
    const long s = std::lround(std::max(0.0, seconds));
    char b[32];
    if (s >= 3600)
        std::snprintf(b, sizeof b, "%ld:%02ld:%02ld", s / 3600, s / 60 % 60, s % 60);
    else
        std::snprintf(b, sizeof b, "%ld:%02ld", s / 60, s % 60);
    return b;
}

std::string roughTime(double seconds) {
    if (seconds < 0) return {};
    if (seconds < 20) return "unos segundos";
    if (seconds < 90) return std::to_string(std::lround(seconds / 10) * 10) + " s";
    const long m = std::lround(seconds / 60);
    if (m < 60) return std::to_string(m) + " min";
    const long h = m / 60, rest = m % 60 / 5 * 5;
    if (h >= 24) return std::to_string(h / 24) + (h / 24 == 1 ? " día " : " días ") + std::to_string(h % 24) + " h";
    return std::to_string(h) + " h" + (rest ? " " + std::to_string(rest) + " min" : "");
}

std::string stateText(const Link& l) {
    switch (l.state) {
        case State::Looking: return "Mirando...";
        case State::Waiting: return "En espera";
        case State::Converting: return "Convirtiendo...";
        case State::Cancelled: return "Cancelado";
        case State::Failed: return l.message.empty() ? "No se ha podido bajar" : l.message;
        case State::Downloading: {
            std::string s = "Bajando " + decimal(l.mb) + (l.mbTotal > 0 ? " de " + decimal(l.mbTotal) : "") + " MB";
            if (l.speed > 0) s += " · " + decimal(l.speed) + " MB/s";
            if (l.eta >= 0) s += " · faltan " + roughTime(l.eta);
            return s;
        }
        case State::Ready: {
            if (l.isList()) return "Lista de " + std::to_string(l.videos.size()) + " vídeos: elige cuáles";
            std::string s = l.seconds > 0 ? mmss(l.seconds) : std::string();
            if (!l.channel.empty()) s += (s.empty() ? "" : " · ") + l.channel;
            return s.empty() ? l.site : s;
        }
        case State::Done: {
            std::string s = "Listo · " + mmss(l.seconds);
            if (l.sampleRate > 0) {
                std::string khz = decimal(l.sampleRate / 1000.0);
                if (khz.size() > 2 && khz.compare(khz.size() - 2, 2, ",0") == 0) khz.resize(khz.size() - 2);
                s += " · " + khz + " kHz " + (l.channels == 1 ? "mono" : "estéreo");
            }
            return s;
        }
    }
    return {};
}

}  // namespace surge::links
