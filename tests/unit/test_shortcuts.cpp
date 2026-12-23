// Atajos globales frente a campos de texto (1.0.1): Ctrl+Z escribiendo es del texto; Ctrl+Alt+Z del proyecto.
#include "test_framework.h"
#include "ui/command_search.h"
#include "ui/shortcut_policy.h"

using namespace surge::ui;

namespace {
KeyState ks(bool text, bool ctrl, bool shift, bool alt, bool z, bool y) { return KeyState{text, ctrl, shift, alt, z, y}; }
}  // namespace

TEST(atajos_ctrl_z_sin_texto_deshace_el_proyecto) {
    CHECK(historyShortcut(ks(false, true, false, false, true, false)) == HistoryAction::Undo);
    CHECK(historyShortcut(ks(false, true, false, false, false, true)) == HistoryAction::Redo);
    CHECK(historyShortcut(ks(false, true, true, false, true, false)) == HistoryAction::Redo);
}

TEST(atajos_ctrl_z_escribiendo_es_del_texto) {
    CHECK(historyShortcut(ks(true, true, false, false, true, false)) == HistoryAction::None);
    CHECK(historyShortcut(ks(true, true, false, false, false, true)) == HistoryAction::None);
    CHECK(historyShortcut(ks(true, true, true, false, true, false)) == HistoryAction::None);
}

TEST(atajos_ctrl_alt_z_deshace_siempre_el_proyecto) {
    for (bool text : {false, true}) {
        CHECK(historyShortcut(ks(text, true, false, true, true, false)) == HistoryAction::Undo);
        CHECK(historyShortcut(ks(text, true, false, true, false, true)) == HistoryAction::Redo);
        CHECK(historyShortcut(ks(text, true, true, true, true, false)) == HistoryAction::Redo);
    }
}

TEST(atajos_sin_ctrl_no_hacen_nada) {
    CHECK(historyShortcut(ks(false, false, false, false, true, false)) == HistoryAction::None);
    CHECK(historyShortcut(ks(false, false, false, true, true, false)) == HistoryAction::None);
    CHECK(historyShortcut(ks(true, false, true, true, false, true)) == HistoryAction::None);
}

TEST(atajos_guardar) {
    CHECK(saveShortcut(true, false, false, true));
    CHECK(!saveShortcut(true, true, false, true));   // Ctrl+Mayus+S: no
    CHECK(!saveShortcut(true, false, true, true));   // Ctrl+Alt+S (AltGr): no
    CHECK(!saveShortcut(false, false, false, true));
}

// ---- Buscador de ordenes (Ctrl+K) ----
namespace {
const std::vector<CommandText> kOrders = {
    {"project.set_tempo", "Cambiar tempo", "bpm"},
    {"track.create", "Crear pista de audio", "nombre"},
    {"track.set_volume", "Volumen de pista (dB)", "dB"},
    {"mixer.master_volume", "Volumen master (dB)", "dB"},
    {"clip.fade", "Fundidos del clip (ms entrada, ms salida)", "ms ms"},
    {"fx.add", "Anadir un efecto SURGE a la pista seleccionada", "eq|compressor|reverb"},
    {"view.stems", "Mostrar Separar pistas (voz, bateria, bajo y otros con IA local) con el clip seleccionado", ""},
    {"history.undo", "Deshacer", ""},
    {"bus.create", "Crear un bus", "nombre"},
    {"track.create_vocal", "Crear pista vocal", ""},
    {"clip.delete", "Borrar los clips elegidos", ""},
    {"track.delete", "Quitar la pista elegida, con todo lo que tiene", ""},
    {"time.delete", "Quitar de la canción la zona de bucle, en todas las pistas, y cerrar el hueco", ""},
    {"clip.split", "Dividir clip en el cursor", ""},
    {"edit.trim_start", "Recortar el principio de los clips hasta su primer golpe", ""},
    {"view.tune", "Mostrar SURGE TUNE (afinación nota a nota) con el clip seleccionado", ""},
    {"section.create", "Empezar una parte de la canción en el cursor: intro, verso, estribillo...", "nombre"},
};
std::string first(const std::string& q) {
    const auto r = searchCommands(q, kOrders);
    return r.empty() ? "" : kOrders[size_t(r.front().index)].name + "=" + r.front().value;
}
}  // namespace

TEST(buscador_encuentra_por_palabras_sin_tildes_ni_orden) {
    CHECK((first("deshac")) == (std::string("history.undo=")));
    CHECK((first("a\xC3\xB1" "adir efecto")) == (std::string("fx.add=")));  // con enye
    CHECK((first("pista audio crear")) == (std::string("track.create=")));
    CHECK((first("separar")) == (std::string("view.stems=")));
    CHECK((first("master volumen")) == (std::string("mixer.master_volume=")));
    CHECK((first("Crear pista vocal")) == (std::string("track.create_vocal=")));  // y no un bus que se llame "pista vocal"
    CHECK((first("crear bus Coros")) == (std::string("bus.create=Coros")));
    CHECK(searchCommands("xilofono", kOrders).empty());
}

TEST(buscador_entiende_el_valor_del_final) {
    CHECK((first("volumen de pista -3")) == (std::string("track.set_volume=-3")));
    CHECK((first("tempo 96.5")) == (std::string("project.set_tempo=96.5")));
    CHECK((first("fundidos 10 250")) == (std::string("clip.fade=10 250")));
    CHECK((first("crear pista Mi voz")) == (std::string("track.create=Mi voz")));  // el nombre, tal como se escribe
    CHECK(searchCommands("tempo hola", kOrders).empty());                        // un tempo es un numero
    CHECK(searchCommands("deshacer 3", kOrders).empty());                        // no admite valor
}

TEST(buscador_identificador_exacto_y_recientes) {
    CHECK((first("track.set_volume  -6 ")) == (std::string("track.set_volume=-6")));
    CHECK((first("Track.Create Coro 2")) == (std::string("track.create=Coro 2")));
    CHECK((first("view.s")) == (std::string("view.stems=")));
    const auto all = searchCommands("", kOrders, {"clip.fade", "ya.no.existe"});
    CHECK((all.size()) == (kOrders.size()));
    CHECK((kOrders[size_t(all.front().index)].name) == (std::string("clip.fade")));
}

TEST(buscador_opciones_para_elegir) {
    CHECK((commandOptions("eq|compressor|reverb").size()) == (size_t(3)));
    CHECK((commandOptions("[wav|mp3v0]").back()) == (std::string("mp3v0")));
    CHECK(commandOptions("nombre").empty());
    CHECK(commandOptions("Bombo|ninguna").empty());  // un ejemplo, no una lista cerrada
    CHECK(commandOptions("dB|quitar").empty());
    CHECK((commandOptions("eq|reverb|tune [-1: poco, 2: mucho]")) == (std::vector<std::string>{"eq", "reverb", "tune"}));   // lo que va detrás es de regalo
    CHECK(commandOptions("[veces]").empty() && commandOptions("[ultimo]").empty());   // con Intro basta
    CHECK((std::string(commandShortcut("project.save"))) == (std::string("Ctrl+S")));
    CHECK((std::string(commandShortcut("fx.add"))) == (std::string("")));
}

TEST(buscador_entiende_como_habla_la_gente) {
    CHECK((first("borrar")) == (std::string("clip.delete=")));  // y no la pista entera, ni un trozo de toda la canción
    CHECK((first("eliminar")) == (std::string("clip.delete=")));
    CHECK((first("eliminar pista")) == (std::string("track.delete=")));
    CHECK((first("borrar compases")) == (std::string("time.delete=")));
    CHECK((first("cortar")) == (std::string("clip.split=")));
    CHECK((first("afinar")) == (std::string("view.tune=")));
    CHECK((first("marcador")) == (std::string("section.create=")));
    CHECK((first("reverb")) == (std::string("fx.add=")));
}
