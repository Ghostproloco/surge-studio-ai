// Pruebas de las letras: LRC, texto plano, linea actual y guardado en el proyecto.
#include "services/lyrics/lyrics.h"
#include "services/projects/project_io.h"
#include "test_framework.h"
#include "test_helpers.h"

using namespace surge;

TEST(letras_lee_lrc_con_varias_marcas_y_datos) {
    const int sr = 48000;
    std::string title;
    const std::string lrc =
        "\xEF\xBB\xBF[ti:Mi cancion]\r\n[ar:Yo]\r\n[00:12.50]Primera linea\r\n[01:02.05][00:30]Estribillo\r\n"
        "\r\n[00:20.123] Segunda [con corchetes]\r\n";
    auto l = lyrics::parse(lrc, sr, &title);
    CHECK(title == "Mi cancion");
    CHECK(l.size() == 4);
    if (l.size() != 4) return;
    CHECK(l[0].time == 600000 && l[0].text == "Primera linea");
    CHECK(l[1].time == int64_t(20.123 * sr + 0.5) && l[1].text == "Segunda [con corchetes]");
    CHECK(l[2].time == 30 * sr && l[2].text == "Estribillo");
    CHECK(l[3].time == int64_t(62.05 * sr + 0.5) && l[3].text == "Estribillo");
    // Ida y vuelta.
    auto again = lyrics::parse(lyrics::toLrc(l, sr, "Mi cancion"), sr, &title);
    CHECK(again.size() == 4);
    for (size_t i = 0; i < again.size() && i < l.size(); ++i) {
        CHECK(again[i].text == l[i].text);
        CHECK(std::llabs(again[i].time - l[i].time) <= sr / 100);  // centesimas
    }
    CHECK(lyrics::formatTime(int64_t(62.05 * sr), sr) == "[01:02.05]");
    CHECK(lyrics::formatTime(int64_t(3725.0 * sr), sr) == "[62:05.00]");
    // [offset:+500]: la letra sale medio segundo antes.
    auto off = lyrics::parse("[offset:+500]\n[00:10.00]Hola\n", sr);
    CHECK(off.size() == 1 && off[0].time == int64_t(9.5 * sr));
}

TEST(letras_con_marcas_imposibles_no_rompen_nada) {
    const std::string big(400, '9');
    const auto a = lyrics::parse("[" + big + ":10.00]hola\n[00:12.00]adios\n", 48000);
    CHECK((a.size()) == (size_t(2)));
    for (const char* t : {"[offset:]\n[00:01.00]a", "[offset:hola]\n[00:01.00]a", "[:]\n[00:]b", "[00:61.00]c", "[", "[]", "[00:00.0000]d"}) lyrics::parse(t, 48000);
}

TEST(letras_texto_plano_y_linea_actual) {
    const int sr = 44100;
    auto l = lyrics::parse("\n\nUno\nDos\n\nTres\n\n", sr);
    CHECK(l.size() == 4);  // la linea vacia entre estrofas se conserva
    if (l.size() != 4) return;
    CHECK(l[0].text == "Uno" && l[0].time == -1);
    CHECK(l[2].text.empty());
    CHECK(lyrics::lineAt(l, 1000) == -1);
    CHECK(lyrics::toText(l) == "Uno\nDos\n\nTres\n");
    l[0].time = sr * 1;
    l[1].time = sr * 3;
    CHECK(lyrics::lineAt(l, sr / 2) == -1);
    CHECK(lyrics::lineAt(l, sr * 1) == 0);
    CHECK(lyrics::lineAt(l, sr * 2) == 0);
    CHECK(lyrics::lineAt(l, sr * 10) == 1);  // las lineas sin tiempo no cuentan
    CHECK(lyrics::nextWithText(l, 2) == 3);
    CHECK(lyrics::nextWithText(l, 4) == -1);
    // Mezcla de lineas con y sin tiempo: se conserva el orden escrito.
    auto mix = lyrics::parse("[00:05.00]A\nB\n[00:01.00]C\n", sr);
    CHECK(mix.size() == 3 && mix[0].text == "A" && mix[1].time == -1 && mix[2].text == "C");
    // Corchetes que no son marcas se quedan en el texto.
    auto br = lyrics::parse("[Coro] la la\n", sr);
    CHECK(br.size() == 1 && br[0].text == "[Coro] la la" && br[0].time == -1);
}

TEST(letras_se_guardan_en_el_proyecto) {
    Project p;
    p.sampleRate = 48000;
    p.lyrics = {{48000, "Hola"}, {-1, ""}, {96000, "Que tal [bis]"}};
    MediaPool pool;
    const fs::path dir = fs::temp_directory_path();
    Project q;
    std::vector<MediaRef> refs;
    std::string err;
    CHECK(deserializeProject(serializeProject(p, pool, dir), dir, q, refs, err));
    CHECK(q.lyrics == p.lyrics);
    Project e;
    CHECK(deserializeProject(serializeProject(e, pool, dir), dir, q, refs, err));
    CHECK(q.lyrics.empty());
}
