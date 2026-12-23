#pragma once
// Controles propios dibujados con ImDrawList: iconos vectoriales
// originales, fader, potenciometro de panorama y medidor de nivel.

#include <string>

#include "imgui.h"

namespace surge::ui {

enum class Icon {
    Play, Pause, Stop, Record, ToStart, Back, Forward, Loop, Metronome, Undo, Redo,
    Save, Export, Folder, File, Plus, Mic, Wave, Spark, Search, Gear, Up, Trash, Scissors,
    Copy, Mixer, Playlist, Monitor, Warning, Check, Cross, Keys, Download,
    Stretch, Repeat, Pencil, Down, Share
};

void drawIcon(ImDrawList* dl, Icon icon, ImVec2 center, float size, ImU32 color);

// Con el dedo, lo que se pulsa mide al menos 44. 'px' es su medida para el ratón, que es la que se queda en el ordenador.
float tap(float px);
// Los de ImGui en el ordenador. Con el dedo, más grandes y con el texto en varias líneas si no cabe en una.
bool checkbox(const char* label, bool* v);
bool radio(const char* label, int* v, int value);
bool radio(const char* label, bool on);
bool smallButton(const char* label);
// El nombre que va a la izquierda de un campo, a su altura. En el ordenador, donde estaba.
void alignLabel();
// El nombre de un campo de ImGui (InputText, InputInt...), que va a su derecha. En el teléfono se escribe encima.
const char* titled(const char* label);
// Tras un deslizador que no se escribe. Clic derecho: su valor de partida. Con el dedo, al tocarlo: a pasos cortos, y ese valor.
bool fineTune(float* v, float lo, float hi, float def, bool log, const std::string& text);
bool colorSquare(const char* label, unsigned* rgb);  // elegir un color
// Con el dedo, las filas de una lista de Selectable miden 44. Vale hasta que acaba el bloque.
struct TallRows {
    TallRows();
    ~TallRows();
    TallRows(const TallRows&) = delete;
    TallRows& operator=(const TallRows&) = delete;
};
std::string noKeys(std::string text);  // con el dedo, sin los «(Ctrl+Z...)» que llevan los avisos
const char* keys(const char* shortcut);  // el atajo de una opción de un menú. Con el dedo no hay teclas: nada
bool moreButton(const char* id);  // tres puntos: con el dedo, lo que con el ratón es el clic derecho

// Boton cuadrado con icono. 'active' lo pinta resaltado; 'disabled' lo atenua
// y no responde (con 'tooltip' explicando el motivo).
bool iconButton(const char* id, Icon icon, float size, bool active = false, bool disabled = false,
                const char* tooltip = nullptr, unsigned activeColor = 0);  // 0 = el acento

// Accion principal de una ventana o un dialogo (una por ventana). size.x < 0: todo el ancho.
bool primaryButton(const char* label, ImVec2 size = ImVec2(0, 0));
bool sideButton(const char* label, float width = 0);  // uno normal, del alto del principal, para ponerlos juntos
// Las medidas normales de un menu, aunque se abra desde un sitio apretado (una tira del mezclador). Vale hasta que acaba el bloque.
struct MenuStyle {
    MenuStyle();
    ~MenuStyle();
    MenuStyle(const MenuStyle&) = delete;
    MenuStyle& operator=(const MenuStyle&) = delete;
};
void dimText(const char* fmt, ...) IM_FMTARGS(1);  // en gris y bajando de linea si no cabe
void menuTooltip(const char* text);  // lo que hace una opcion de un menu, al lado: encima taparia las demas
// Sigue en la misma linea si cabe algo de ese ancho; si no, en la siguiente.
// Se puede poner el cursor en un campo sin que lo pidan: con el dedo saldria el teclado y taparia media pantalla.
bool mayFocus();
void sameLineIfFits(float width);
float buttonWidth(const char* label);
float markWidth(const char* label);  // lo que ocupan checkbox y radio

// Ventana de herramienta: la primera vez se abre centrada en la zona de trabajo y en cascada; titulo centrado,
// icono a la izquierda y barra de titulo mas alta. Sustituye a SetNextWindowSize + Begin.
bool beginTool(const char* name, bool* open, ImVec2 size, Icon icon, ImGuiWindowFlags flags = 0);
// Igual, para las que en el ordenador van acopladas: si las pestañas no caben, las de detrás se quedan con su icono. En el teléfono, a pantalla completa.
bool beginPanel(const char* name, bool* open, Icon icon, ImGuiWindowFlags flags = 0);
// Las que flotan por encima de la canción (las de beginTool sin acoplar, Exportar y Audio): Escape cierra la que tiene el teclado, si no se
// está escribiendo ni arrastrando ni hay un menú abierto.
bool toolHasKeys();  // el teclado lo tiene una de ellas
void keysTick();     // al acabar cada fotograma. ImGui suelta lo que hubiera nada más pulsar Escape: aquí se guarda cómo estaba
bool keysBusy();     // al acabar el anterior se escribía, se arrastraba algo o había un menú abierto

// Boton de texto pequeno tipo "chip" (M, S, ...).
bool chipButton(const char* label, bool active, unsigned activeColor, ImVec2 size, const char* tooltip = nullptr);

// Elegir una de varias opciones en una sola pastilla: "El clip | La pista entera". width 0 = todo el ancho.
bool segmented(const char* id, int* value, const char* const items[], int count, float width = 0);
// Tarjeta para elegir: icono, titulo y una frase. Se ilumina la elegida.
bool optionTile(const char* id, Icon icon, const char* title, const char* text, bool selected, ImVec2 size);
// Pastilla informativa pequena ("Grave", "40 kHz"). Se dibuja en la linea actual.
void tag(const char* text, unsigned color = 0);
// Como ImGui::SliderFloat, pero el valor es una barra desde 'rest' (su punto de reposo) y el numero se lee entero.
// El deslizador de siempre con otra cara: el valor se lee aunque el tirador pase por encima.
bool sliderFloat(const char* label, float* v, float lo, float hi, const char* fmt = "%.3f", ImGuiSliderFlags flags = 0);
bool sliderInt(const char* label, int* v, int lo, int hi, const char* fmt = "%d", ImGuiSliderFlags flags = 0);
bool barSlider(const char* label, float* value, float lo, float hi, float rest, const char* format, ImGuiSliderFlags flags = 0);

// Fader vertical en dB (-inf..+6). Devuelve true mientras cambia.
// 'started' se pone a true en el fotograma en que empieza el arrastre.
bool faderDb(const char* id, float* db, ImVec2 size, bool* started = nullptr);
float faderPosFromDb(float db);
float faderDbFromPos(float pos);

// Potenciometro de panorama -1..1. Doble clic = centro.
bool panKnob(const char* id, float* pan, float diameter, bool* started = nullptr);

// Medidor estereo vertical con retencion de pico (valores en dBFS).
void levelMeter(ImVec2 size, float dbL, float dbR, float holdL, float holdR, bool clip);
void levelBar(ImVec2 size, float dbL, float dbR, float holdL, float holdR);  // tumbado: se llena de izquierda a derecha

void helpMarker(const char* text);  // "(?)": al pasar el ratón, el texto. Con el dedo, al tocarlo

// Caja de texto de varias lineas sobre un std::string. 'hint' se ve mientras esta vacia (admite un salto de linea).
bool inputMultiline(const char* id, std::string* text, ImVec2 size, const char* hint = nullptr);
// Para una frase o un parrafo: parte las lineas sola por las palabras (el texto no lleva saltos). true al pulsar Enter.
// Con 'space' es una caja de pedir cosas: tras Enter se queda lista para la siguiente frase, y el espacio con la caja vacia no
// se escribe sino que se avisa ahi (es el de reproducir y parar). Con 'bars', un texto pegado de varias lineas conserva las suyas
// como " / ", y una en blanco como " // ": así cabe una letra.
bool inputPhrase(const char* id, std::string* text, ImVec2 size, const char* hint = nullptr, bool* space = nullptr, bool bars = false);
void phraseEnd();   // la siguiente casilla de esas que se active lleva el cursor al final de lo que ya tiene

// Caja de una linea sobre un std::string.
bool inputText(const char* id, std::string* text, const char* hint = nullptr);
// Anillo de avance con luz: 'value' 0..1, y el porcentaje en el centro. Con -1 da vueltas: aun no se sabe cuanto falta.
void progressRing(ImDrawList* dl, ImVec2 center, float radius, float thickness, double value);

// Texto que termina en "..." si no cabe en 'width' (con la letra actual).
std::string fitText(const char* text, float width);
// Sin los caracteres que la letra del programa no tiene (emojis de los titulos de internet), que saldrian como "?".
std::string printable(const std::string& text);
// Ruta que empieza por ".../" si no cabe: se ve siempre el final, que es la carpeta en la que estas.
std::string fitPath(const std::string& path, float width);
// Desplegable con un galon pequeno y el valor recortado con "...". Mismo uso que ImGui::BeginCombo / EndCombo.
bool beginCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0);
bool combo(const char* label, int* value, const char* const items[], int count);
void pendingBadge(const char* text);  // etiqueta "pendiente" para funciones no implementadas
std::string formatDb(float db);

}  // namespace surge::ui
