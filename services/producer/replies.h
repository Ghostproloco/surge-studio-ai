#pragma once
// Respuestas cortas a lo que el asistente está haciendo o acaba de contar: que pare, que se calle, y cuáles de los fallos que ha encontrado
// quiere arreglados. Todo lo demás lo entiende language.*.
#include <string>
#include <vector>

#include "services/producer/ear.h"

namespace surge::replies {

// «para», «para ya porfa», «no, espera», «cancélalo»: que deje lo que está haciendo.
bool fearsLoss(const std::string& request);   // "¿se va a perder lo que he grabado?", antes de contestar a una pregunta
bool leavesVoice(const std::string& request);   // "sube todo un tono pero la voz no": entonces no hay que preguntar por ella
bool stop(const std::string& request);
// «cállate», «para la música», «pausa»: que deje de sonar.
bool hush(const std::string& request);
// A una pregunta con botones: cuál ha dicho («sí», «la primera», «déjala como está»), o -1. El último es el de no hacer nada.
int choice(const std::string& said, const std::vector<std::string>& labels);
// «arréglalo porfa», «lo primero», «los dos primeros», «lo del ruido», «todo menos masterizar», «sí, pero el brillo no»: cuáles de la lista.
// Vacío: no habla de ella. 'answering': es lo primero que se dice después de leerla, y entonces un «sí» es «arréglalo todo».
std::vector<size_t> pick(const std::string& request, const std::vector<ear::Finding>& list, bool answering);

}  // namespace surge::replies
