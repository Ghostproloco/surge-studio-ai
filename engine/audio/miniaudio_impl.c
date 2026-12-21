/* Unidad de compilacion unica de miniaudio (dominio publico / MIT-0).
 * Solo se activan los decodificadores incluidos (WAV, FLAC, MP3) y los
 * backends de dispositivo del sistema. */
#define MINIAUDIO_IMPLEMENTATION
#define MA_NO_GENERATION
#include "miniaudio.h"
