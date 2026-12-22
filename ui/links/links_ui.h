#pragma once
// Audio desde enlaces: piezas que comparten su ventana y «Entrenar una voz».
#include <functional>
#include <string>

#include "services/media/links.h"
#include "ui/app.h"

namespace surge::linksui {

// Aviso de uso, siempre a la vista.
void notice(App& app);
// Tarjeta para instalar las herramientas la primera vez. true si ya están listas.
bool toolsReady(App& app);
// Caja para pegar enlaces y su botón.
void pasteBox(App& app, App::LinksUi& lk);
// Lo que se pegó y no sirve, y los repetidos.
void remarks(const links::List& l);

// Fila de un audio: dibuja el fondo, el botón redondo, el título y su estado. 'buttons' pinta a la derecha, en un hueco de
// 'room' píxeles. Devuelve la altura usada.
struct Row {
    std::string id, title, line, tip;
    std::string audio;       // archivo que se puede oír ("" = todavía no)
    double bar = -1;         // 0..1; -1 = sin barra
    bool busy = false, waiting = false, bad = false, warn = false, done = false;
};
void row(App& app, const Row& r, float room, const std::function<void(float size)>& buttons);
Row rowOf(const links::Link& l);
// Vídeos de una lista, para marcar los que se quieren.
void videoPicker(App& app, App::LinksUi& lk, links::Link& l);

// Pregunta si se actualiza la herramienta de descarga, cuando hace falta.
void updateWindow(App& app);

void window(App& app);

}  // namespace surge::linksui
