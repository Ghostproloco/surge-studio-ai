#pragma once
// Un fallo inesperado contado en palabras. Con el programa en marcha nada debe acabar en un cierre: se dice que ha pasado y se
// sigue por donde se pueda.

#include <functional>
#include <stdexcept>
#include <string>

namespace surge {

// Un motivo que ya es una frase entera para la persona: attempt() lo devuelve tal cual.
struct Told : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// Hace 'work' y devuelve "" si ha ido bien; si salta una excepcion, por que ("No hay memoria suficiente."...). Es una frase
// entera, para poner detras de otra.
std::string attempt(const std::function<void()>& work);

// Aparta un poco de memoria para los apuros. El dia que no quede, se suelta sola: con ella se puede avisar y guardar. Se vuelve
// a llamar despues de cada fallo para apartarla otra vez.
void keepSpareMemory();

}  // namespace surge
