// «Que suene más natural», «suena a robot», «pule la voz con la IA»: la voz que ha cantado SURGE, repasada por la IA de música (services/song/song_polish.h).
//
// Con una voz grabada por la persona esto no pinta nada: ahí manda lo de siempre, que es el autotune o decirle de dónde viene (language_mix.cpp).
#include <algorithm>

#include "services/producer/language_internal.h"

namespace surge::lang {

using Polish = ProducerContext::Polish;

bool Reader::polish(Clause& c) {
    const ProducerTrack* const t = ctx_.sung.empty() || ctx_.web ? nullptr : track(ctx_.sung);
    if (!t || c.question || c.first(Kind::Fx) || c.verb({Do::Record, Do::Export, Do::Save, Do::Open, Do::Write}) || c.any({"letra", "acordes", "mezcla", "master"})) return false;
    const auto which = [&](const std::function<bool(const Token&)>& is) { return std::any_of(c.t.begin(), c.t.end(), is); };
    const bool robot = which([](const Token& x) { return x.kind == Kind::Tone && x.val == "robot"; }), sings = c.verb({Do::Sing});   // «que cante más natural», y no «que la cante otra vez»
    if (robot && ((t->fx && !lacksFx(t->id, "tune")) || (!lately().empty() && lately().back().what == "tune"))) return false;   // lleva autotune puesto en la pista: es eso
    // De quién habla: de esa voz, o de nadie en concreto. «Un piano más natural» no es esto.
    bool named = false, whole = false;
    for (const Hit& h : hits(c)) {
        if (!h.all && std::find(h.ids.begin(), h.ids.end(), t->id) == h.ids.end()) return false;
        (h.all ? whole : named) = true;
    }
    if (!named && !robot && c.size() > 8) return false;
    const auto want = [&](const char* arg, const char* text) {
        c.done(), c.see(0, c.size());
        if (!named && !lately().empty() && !lately().back().ids.empty() && lately().back().ids[0] != t->id) unsure();   // se venía hablando de otra pista: por si acaso
        step("song.polish", arg, text);
        act(Act::Kind::Music, {}, 0, "song.polish");
        return true;
    };
    const auto verb = [&](const char* root) { return which([&](const Token& x) { return x.verb != Do::None && x.w.rfind(root, 0) == 0; }); };
    const bool ai = c.any({"ia", "inteligencia artificial"}), polishes = verb("pul") || verb("repas") || ((named || ai) && c.has("un repaso")), again = c.any({"otra vez", "de nuevo", "otra pasada", "otro repaso"}),
               still = !lately().empty() && lately().back().what == "song.polish";   // se venía hablando de esto
    if (ctx_.polish != Polish::None) {   // cuál suena, y otra pasada
        if (c.any({"voz de antes", "voz original", "sin el repaso"}) || (polishes && c.any({"sin", "antes de"})) || (c.verb({Do::Remove, Do::Off, Do::Undo}) && (c.has("repaso") || (ai && named)))) return want("antes", "Que suene la voz de antes, sin repasar");
        if (c.any({"repasada", "pulida", "voz de la ia"})) return want("repasada", "Que suene la voz repasada por la IA");
        if (again && (polishes || still || c.any({"pasada", "repaso"}))) return want("otra", "Que la IA repase la voz otra vez");
    }
    // «Repásala», «pule la voz», «que la IA mejore la voz». «Pule la canción» es de toda la mezcla.
    bool asks = !sings && ((polishes && (named || ai || (!whole && c.size() <= 4))) || (ai && named && c.verb({Do::Fix, Do::Clean, Do::Share, Do::Add})) || (again && still && c.size() <= 4));
    const bool wish = which([](const Token& x) { return x.wish; }), tells = !wish && c.verb({Do::Sound}), no = c.any({"no", "nada", "poco", "menos"});
    const bool natural = c.any({"natural", "naturales", "naturalidad", "humana", "humano"}) || which([](const Token& x) { return x.w.rfind("humaniz", 0) == 0; }) || (!sings && (c.any({"a persona", "una persona", "persona de verdad"}) || (named && c.any({"real", "realista", "de verdad", "organica", "creible"})))),
               fake = (c.any({"artificial", "sintetica", "falsa", "a maquina", "una maquina", "a plastico", "de plastico", "loquendo", "siri", "alexa", "gps", "a ia", "a una ia"}) && !c.has("inteligencia")) ||
                      (ctx_.polish == Polish::None && c.any({"metalica", "metalico", "digital"}));
    // «Ahora suena más natural» y «ya no suena a robot» no piden nada: lo celebran.
    if (tells && (natural ? !no : (fake || robot) && c.has("no"))) return c.done(), c.see(0, c.size()), say("Me alegro. ¿Qué más hacemos?"), true;
    // «Más natural», «que suene humana», «no suena natural»; «suena artificial», «es muy robótica». Pedir voz de robot es otra cosa, y «que suene de verdad», sin más, es de la música.
    if (natural) asks = asks || tells || wish || no || c.any({"mas", "parezca"}) || c.verb({Do::Make, Do::Add}) || (named && c.size() > 2);
    if (fake) asks = asks || (wish ? no : !c.has("no") && (tells || named || c.any({"menos", "parece", "lo"})));
    if (robot) asks = asks || (!c.verb({Do::Add, Do::Convert}) && (no || (!wish && !c.verb({Do::Make, Do::Want}) && (c.any({"es", "esta", "parece"}) || which([](const Token& x) { return x.verb != Do::None && (x.verb != Do::Sing || x.clitic.empty()); })))));
    if (!asks) return false;
    if (ctx_.polish == Polish::Off) return want("repasada", "Que suene la voz repasada por la IA, que ya está hecha");
    if (ctx_.polish == Polish::None) return want("", "Que la IA repase la voz para que suene más natural: misma melodía, misma letra y misma voz");
    c.done(), c.see(0, c.size());
    ask("Esa voz ya va repasada por la IA. Puedo pedirle otra pasada, que cada vez sale un poco distinta, o cantarla otra vez.",
        {{"Otra pasada", "repasa la voz otra vez"}, {"Que la cante otra vez", "cántala otra vez"}, {"Volver a la de antes", "la voz sin repasar"}});
    return true;
}

}  // namespace surge::lang
