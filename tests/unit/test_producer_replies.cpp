#include <cstdio>

#include "services/producer/replies.h"
#include "test_framework.h"

using namespace surge;

namespace {
std::vector<ear::Finding> heard() {
    const auto f = [](const char* code, const char* title, const char* fix) {
        ear::Finding x;
        x.code = code, x.title = title, x.fix = fix;
        x.steps = {{"x", "", fix}};
        return x;
    };
    return {f("masked", "Cuesta entender la voz", "Subir la voz 6 dB"), f("noise", "Hay ruido de fondo en «Voz»", "Quitarle el ruido a «Voz»"), f("lift", "El estribillo no levanta", "Subir el estribillo 3 dB"),
            f("dark", "Suena apagada", "Darle brillo"), f("loud", "Falta masterizarla", "Masterizarla para Spotify")};
}
std::string show(const std::vector<size_t>& v) {
    std::string s;
    for (const size_t i : v) s += std::to_string(i + 1);
    return s;
}
}  // namespace

TEST(respuestas_cuales_arreglar) {
    struct Case {
        const char* said;
        const char* want;      // los números de la lista; "": no habla de ella
        bool answering = true;
    };
    const Case cases[] = {
        {"arréglalo", "12345", false}, {"arreglalo porfa", "12345", false}, {"arreglala porfavor", "12345", false}, {"arreglame todo", "12345", false}, {"arregla todo eso", "12345", false}, {"arregla las 5 cosas", "12345", false},
        {"arregla los tres", "12345", false}, {"arregla todo lo que dijiste", "12345", false}, {"arregla lo que has encontrado", "12345", false}, {"pues arreglala", "12345", false}, {"corrigelo porfa", "12345", false},
        {"arréglame la canción", "12345", false}, {"si arreglalo porfa", "12345", false}, {"arregla lo que este mal", "12345", false},
        {"si", "12345"}, {"dale", "12345"}, {"hazlo tu", "12345"}, {"si hazlo todo", "12345"}, {"venga vale", "12345"}, {"dale arreglalo", "12345"},
        {"arregla lo primero", "1", false}, {"arregla la primera", "1", false}, {"lo segundo", "2"}, {"arregla los dos primeros", "12", false}, {"las primeras dos", "12"}, {"la ultima", "5"}, {"el 1 y el 3", "13"}, {"1 y 4", "14"},
        {"arregla el ruido", "2", false}, {"arregla solo lo del ruido", "2", false}, {"lo del ruido nomas", "2"}, {"arregla el estribillo", "3", false}, {"solo masterizala", "5"}, {"arregla lo del brillo y el ruido", "24", false},
        {"arregla todo menos lo de masterizar", "1234", false}, {"todo menos el brillo", "1235"}, {"si pero lo del brillo no", "1235"}, {"arréglalo todo sin masterizar", "1234", false}, {"todo pero no masterices", "1234"}, {"el ruido no", "1345"},
        {"si, pero solo lo primero", "1"},
        // Esto es otra cosa.
        {"no", ""}, {"sube la voz", ""}, {"por que", ""}, {"arregla la guitarra", "", false}, {"arregla el piano", ""}, {"que es eso", ""}, {"esta bien asi", ""}, {"si", "", false}, {"todo", "", false}, {"arregla lo septimo", ""}, {"baja el beat 3", ""},
        {"hazme un beat", ""}, {"arregla el 9", ""}, {"", ""}, {"gracias", ""}, {"y la guitarra", ""},
    };
    const auto list = heard();
    for (const Case& c : cases) {
        const std::string got = show(replies::pick(c.said, list, c.answering));
        if (got != c.want) std::printf("  «%s»: %s, y es %s\n", c.said, got.empty() ? "nada" : got.c_str(), *c.want ? c.want : "nada");
        CHECK(got == c.want);
    }
}

TEST(respuestas_parar_y_callar) {
    for (const char* t : {"para", "para para", "para porfa", "para ya", "no", "no espera", "no dejalo asi", "cancelar", "cancélalo", "stop", "espera un momento", "ya no", "no quiero eso", "¡para!", "detente ya", "no no no"}) {
        if (!replies::stop(t)) std::printf("  «%s» tenía que parar\n", t);
        CHECK(replies::stop(t));
    }
    for (const char* t : {"para la voz ponle eco", "deja solo la voz", "si", "ya", "para el estribillo", "no me gusta la guitarra", "sube la voz", "espera al estribillo", "para la musica", ""}) {
        if (replies::stop(t)) std::printf("  «%s» no era parar\n", t);
        CHECK(!replies::stop(t));
    }
    for (const char* t : {"callate", "cállate ya", "para la musica", "pausa", "silencio", "para la cancion", "quita la musica"}) CHECK(replies::hush(t));
    for (const char* t : {"para", "baja la musica", "pon la musica", "silencia la voz", "quita la voz", ""}) CHECK(!replies::hush(t));
}

TEST(producer_la_duda_de_perder_lo_grabado) {
    for (const char* x : {"¿se va a perder lo que he grabado?", "se pierde mi voz?", "pero se borra lo que grabé", "voy a perder las tomas?", "¿pierdo algo?", "y se borra lo grabado?"}) CHECK(replies::fearsLoss(x));
    for (const char* x : {"sí, cámbiala", "borra la voz", "vale", "no", "borra la última toma", "quiero otra toma"}) CHECK(!replies::fearsLoss(x));
}

TEST(producer_deja_la_voz_como_esta) {
    for (const char* x : {"sube todo un tono pero la voz no", "sube la base un tono y la voz la dejas igual", "todo un semitono más abajo menos mi voz", "baja la música, no me toques la voz"}) CHECK(replies::leavesVoice(x));
    for (const char* x : {"sube la base un tono", "sube un tono la voz", "baja la voz, no se oye el beat", "la voz un tono más abajo"}) CHECK(!replies::leavesVoice(x));
}
