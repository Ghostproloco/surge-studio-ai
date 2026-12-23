/* Unidad de compilacion unica de miniaudio (dominio publico / MIT-0).
 * Solo se activan los decodificadores incluidos (WAV, FLAC, MP3) y los
 * backends de dispositivo del sistema. */
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_GENERATION
/* Los MP3, en coma flotante: de fabrica se redondean a 16 bits y se recorta lo que pasa del tope, y casi todos los MP3 fuertes se pasan. */
#define MA_DR_MP3_FLOAT_OUTPUT
#include "miniaudio.h"
