// Atajos globales frente a campos de texto (1.0.1): Ctrl+Z escribiendo es del texto; Ctrl+Alt+Z del proyecto.
#include "test_framework.h"
#include "ui/command_search.h"
#include "ui/key_move.h"
#include "ui/shortcut_policy.h"
#include "ui/song_end.h"

using namespace surge;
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
    // «abrir» y «ver» valen para cualquier ventana, y ganan a «Abrir un proyecto» con el resto como nombre.
    const std::vector<CommandText> windows = {{"project.open", "Abrir un proyecto ('ultimo': el último que se guardó)", "[ultimo]"}, {"song.open", "Canción desde la letra: tu letra, el estilo y la voz entrenada que la canta", "[estilo] (y debajo, la letra)"}, {"view.mixer", "Mostrar el mezclador", ""}};
    CHECK(windows[size_t(searchCommands("abrir canción desde la letra", windows).front().index)].name == "song.open");
    CHECK(windows[size_t(searchCommands("ver mezclador", windows).front().index)].name == "view.mixer");
    CHECK(windows[size_t(searchCommands("abrir proyecto", windows).front().index)].name == "project.open");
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

// ---- Quien tiene el teclado ----
TEST(atajos_con_algo_delante_no_tocan_la_cancion) {
    CHECK(songGetsKeys({}) && songGetsSpace({}));
    for (bool KeyFocus::*what : {&KeyFocus::typing, &KeyFocus::question, &KeyFocus::search, &KeyFocus::menu, &KeyFocus::tool, &KeyFocus::after}) {
        KeyFocus f;
        f.*what = true;
        CHECK(!songGetsKeys(f));
    }
    // El buscador, aunque su cuadro se quede un instante sin el teclado: ni las letras ni el espacio de «mi voz».
    KeyFocus f;
    f.search = true;
    CHECK(!songGetsKeys(f) && !songGetsSpace(f));
    // Con una ventana de herramienta delante se puede seguir escuchando.
    f = {};
    f.tool = true;
    CHECK(songGetsSpace(f));
}

// ---- El valor que falta ----
namespace {
std::string intro(const CommandText& c, const std::string& typed = "") {  // lo que hace Intro
    const auto v = commandValues(c, typed);
    return v.empty() ? "" : v.front().line;
}
}  // namespace

TEST(buscador_intro_sin_valor_usa_el_de_por_defecto) {
    const CommandText master{"master.auto", "Masterizar la canción: streaming, apple, loud o podcast (por defecto streaming)", "streaming|apple|loud|podcast"};
    CHECK((defaultValue(master)) == (std::string("streaming")));
    CHECK((intro(master)) == (std::string("master.auto")));
    CHECK((commandValues(master, "").front().text) == (std::string("streaming")));
    CHECK((commandValues(master, "").size()) == (size_t(4)));  // y no dos veces el de siempre
    CHECK((intro(master, "strea")) == (std::string("master.auto streaming")));
    CHECK((intro(master, "loud")) == (std::string("master.auto loud")));
    CHECK((intro(master, "radio")) == (std::string("master.auto radio")));  // la orden dirá qué vale; en silencio, no
    const CommandText silences{"edit.strip_silence", "Quitar los silencios de los clips seleccionados (umbral en dBFS opcional)", "dB"};
    CHECK((intro(silences)) == (std::string("edit.strip_silence")));
    CHECK((intro(silences, " -40 ")) == (std::string("edit.strip_silence -40")));
    const CommandText breaths{"edit.breaths", "Bajar las respiraciones (dB negativos, por defecto -10) o quitarlas ('quitar')", "dB|quitar"};
    CHECK((defaultValue(breaths)) == (std::string("-10")));
    CHECK((intro(breaths)) == (std::string("edit.breaths")));
    CHECK((intro({"track.create", "Crear pista de audio", "nombre, opcional"})) == (std::string("track.create")));
    CHECK((intro({"history.undo", "Deshacer", "[veces]"})) == (std::string("history.undo")));
}

TEST(buscador_un_valor_que_hace_falta_se_pide) {
    const CommandText volume{"track.set_volume", "Volumen de pista (dB)", "dB"};
    CHECK(!valueOptional(volume) && commandValues(volume, "").empty() && commandValues(volume, "  ").empty());
    CHECK((intro(volume, "-3")) == (std::string("track.set_volume -3")));
    // «opcional» en la pista no la convierte en un texto: «tempo hola» sigue sin valer.
    CHECK(searchCommands("ajustar hola", {{"clip.fit_tempo", "Ajustar el clip al tempo", "bpm, opcional"}}).empty());
    CHECK((searchCommands("ajustar 95", {{"clip.fit_tempo", "Ajustar el clip al tempo", "bpm, opcional"}}).front().value) == (std::string("95")));
}

TEST(atajos_de_las_ventanas) {
    CHECK((std::string(commandShortcut("view.playlist"))) == (std::string("F5")));
    CHECK((std::string(commandShortcut("view.pianoroll"))) == (std::string("F7")));
    CHECK((std::string(commandShortcut("view.mixer"))) == (std::string("F9")));
}

// ---- El final de la canción ----
namespace {
// Reproduce desde 'at' (segundos) hasta que para solo; -1 si en 60 s no para. 'sounds' es hasta cuándo suena algo.
double stopsAt(double at, double end, double sounds, bool looping = false, bool recording = false) {
    SongEnd e;
    for (double t = at; t < at + 60; t += 0.02)
        if (e.step({true, looping, recording, int64_t(t * 48000), int64_t(end * 48000), t < sounds ? -20.0f : -90.0f, 0.02})) return t;
    return -1;
}
}  // namespace

TEST(la_reproduccion_para_al_acabar_la_cancion) {
    CHECK_NEAR(stopsAt(0, 5, 5), 5 + SongEnd::kQuiet, 0.1);
    CHECK_NEAR(stopsAt(4, 5, 8), 8 + SongEnd::kQuiet, 0.1);   // espera a que se apague la reverb
    CHECK_NEAR(stopsAt(0, 5, 1), 5 + SongEnd::kQuiet, 0.1);   // un silencio en medio no la para
    CHECK_NEAR(stopsAt(0, 5, 1000), 5 + SongEnd::kMost, 0.1); // algo que no se apaga nunca
}

TEST(la_reproduccion_no_para_grabando_ni_en_bucle_ni_mas_alla_del_final) {
    CHECK((stopsAt(0, 5, 5, true)) == (-1.0));
    CHECK((stopsAt(0, 5, 5, false, true)) == (-1.0));
    CHECK((stopsAt(6, 5, 5)) == (-1.0));  // se le ha dado a reproducir después del final
    CHECK((stopsAt(0, 0, 0)) == (-1.0));  // una canción vacía, con el metrónomo
    // Al volver a darle, empieza de nuevo la cuenta.
    SongEnd e;
    CHECK(!e.step({true, false, false, 10, 20, -90, 1}) && e.step({true, false, false, 30, 20, -90, 1}));
    CHECK(!e.step({false, false, false, 10, 20, -90, 1}) && !e.step({true, false, false, 30, 20, -90, 1}));
}

// ---- La tonalidad ----
TEST(cambiar_la_tonalidad_sabe_que_se_ha_quedado_atras) {
    Project p;
    p.key = "Am";
    const std::string bass = edit::addInstrumentTrack(p, "Bajo", InstrumentType::Bass808).id, kit = edit::addInstrumentTrack(p, "Batería", InstrumentType::Kit).id;
    CHECK(!keyMove(p, "Gm").any());  // sin notas no hay nada que mover
    p.findClip(edit::addMidiClip(p, kit, 0, 4000))->notes.push_back({0, 100, 36, 100});
    CHECK(!keyMove(p, "Gm").any());  // y la batería no tiene tono
    p.findClip(edit::addMidiClip(p, bass, 0, 4000))->notes.push_back({0, 100, 40, 100});
    KeyMove m = keyMove(p, "Gm");
    CHECK(m.any() && m.notes && !m.tune && m.semitones == 2 && m.sameMode());
    CHECK(keyMove(p, "Ebm").semitones == 6 && keyMove(p, "Em").semitones == 5 && keyMove(p, "Dm").semitones == -5 && keyMove(p, "Bm").semitones == -2);
    CHECK(!keyMove(p, "Am").any() && !keyMove(p, "").any());  // la misma, o no se sabía
    CHECK(!keyMove(p, "G").sameMode() && keyMove(p, "G").semitones == 2);
    p.key.clear();
    CHECK(!keyMove(p, "Gm").any());
    // Un autotune que corrige a otra tonalidad, sí; uno al semitono más cercano, no.
    p.key = "Am";
    const std::string voice = edit::addTrack(p, "Voz", TrackRole::LeadVocal).id;
    edit::addEffect(p.findTrack(voice)->inserts, FxType::Tune);
    auto& tune = p.findTrack(voice)->inserts[0].params;
    tune[size_t(fxp::TuneKey)] = 7, tune[size_t(fxp::TuneScale)] = float(int(surge::pitch::Scale::Minor));
    CHECK(keyMove(p, "Gm").tune && keyMove(p, "").tune && !keyMove(p, "").semitones);
    m = keyMove(p, "Am");  // ya decía esa: la música está en su sitio y el autotune no
    CHECK(m.tune && !m.semitones && m.tuneKey == 7 && m.tuneScale == surge::pitch::Scale::Minor);
    tune[size_t(fxp::TuneKey)] = 9;
    CHECK(!keyMove(p, "Gm").tune);
    tune[size_t(fxp::TuneKey)] = 7, tune[size_t(fxp::TuneScale)] = float(int(surge::pitch::Scale::Chromatic));
    CHECK(!keyMove(p, "Gm").tune);
}

// Un nombre, Intro, y seguir escribiendo: esas letras no cortan ni callan nada. Al parar, los atajos vuelven.
TEST(atajos_despues_de_un_intro) {
    ui::AfterEnter a;
    CHECK(!a.step(0, true, false, true, false));    // escribiendo en el campo: eso ya lo sabe quien pregunta por el campo
    CHECK(!a.step(1, false, false, true, false));   // ha salido sin Intro: es un atajo
    CHECK(!a.step(2, true, true, false, false));    // Intro
    CHECK(a.step(2.5, false, false, true, false) && a.step(3.4, false, false, true, false) && a.step(4.3, false, false, true, false));   // sigue escribiendo
    CHECK(!a.step(4.4, false, false, false, false));
    CHECK(!a.step(5.4, false, false, true, false));   // ha parado
    CHECK(!a.step(6, true, true, false, false) && !a.step(6.2, false, false, false, true) && !a.step(6.3, false, false, true, false));   // con el raton ha ido a otra cosa
    CHECK(!a.step(7, true, true, false, false) && !a.step(8.3, false, false, true, false));   // tarda en pulsar: un atajo
}

TEST(buscador_el_valor_escrito_detras_ya_esta_elegido) {
    const std::vector<CommandText> all = {{"view.appearance", "Mostrar Apariencia y luces: temas, colores, luces RGB y respuesta al clic", ""}, {"view.theme", "Cambiar el tema: oscuro, claro o de alto contraste", "oscuro|claro|carbon|contraste"}, {"fx.add", "Añadir un efecto SURGE a la pista seleccionada", "eq|delay|reverb [-1: poco, 2: mucho]"}, {"view.mixer", "Abrir el mezclador", ""}};
    const auto first = [&](const char* q) { const auto r = searchCommands(q, all); return r.empty() ? std::string() : all[size_t(r[0].index)].name + "/" + r[0].value; };
    CHECK(first("tema claro") == "view.theme/claro");
    CHECK(first("añadir efecto delay") == "fx.add/delay");
    CHECK(first("ver mezclador") == "view.mixer/");
    const std::vector<CommandText> save = {{"preset.save_fx", "Guardar el efecto seleccionado como preajuste", "nombre"}, {"project.save", "Guardar el proyecto", ""}, {"project.save_as", "Guardar como: la canción con otro nombre (la de antes se queda)", "nombre, opcional"}};
    CHECK(save[size_t(searchCommands("guardar como", save).front().index)].name == "project.save_as");
    CHECK(save[size_t(searchCommands("guardar", save).front().index)].name == "project.save");
    for (const CommandHit& h : searchCommands("ver mezcl", all)) CHECK(all[size_t(h.index)].name == "view.mixer");
}

TEST(tonalidad_con_audios_ofrece_moverlos) {
    Project p;
    p.key = "Am";
    Track t;
    t.role = TrackRole::Other;
    Clip c;
    c.mediaId = "guitarra", c.length = 48000;
    t.clips.push_back(c);
    p.tracks.push_back(t);
    CHECK(keyMove(p, "Bm").any() && keyMove(p, "Bm").semitones == -2);
    CHECK(!keyMove(p, "").any());   // no se sabía en cuál estaba: solo se está diciendo
    p.heardKey = "Bm";   // la había puesto el programa al oírla: se ofrece, sin darlo por hecho
    CHECK(keyMove(p, "Bm").any() && keyMove(p, "Bm").heard);
    p.heardKey = "C";    // de do mayor a la menor son las mismas notas: se está corrigiendo
    CHECK(!keyMove(p, "C").any());
    p.heardKey.clear();
    p.tracks[0].role = TrackRole::Drums;
    CHECK(!keyMove(p, "Bm").any());
}
