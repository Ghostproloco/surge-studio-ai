"""SURGE STUDIO AI - motor de musica (RICJURAM STUDIOS).

Uso: python -I music_worker.py <orden> <peticion.json>
Ordenes: check (que hay instalado), get (bajar la IA) y make (hacer musica).
Escribe una linea JSON por evento en la salida estandar, igual que voice_worker.py:
  {"event": "progress", "stage": "...", "value": 0..1}
  {"event": "result", ...}
  {"event": "error", "message": "..."}
Solo usa la red «get», y solo para bajar los archivos oficiales, fijados por su huella SHA-256. La musica y las bases
nunca salen del ordenador."""
import json
import os
import sys
import traceback

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import voice_worker as worker  # noqa: E402  (los eventos, la tarjeta, la prioridad y pararse si SURGE se cierra: lo mismo en los dos motores)

from surge_music.commands import COMMANDS  # noqa: E402  (solo biblioteca estandar: no retrasa el arranque)

NO_ROOM = "No hay memoria bastante para esta música. Cierra otros programas, pídela más corta o usa el modelo normal."


def explain(e):
    from surge_voice.autobase import no_memory

    text = str(e).strip().split("\n")[0][:400]
    if no_memory(e) or "out of memory" in text.lower():
        return NO_ROOM
    return text if text and isinstance(e, (ValueError, OSError)) else "El motor de música ha fallado: " + (text or type(e).__name__)


def main(argv):
    if len(argv) != 3 or argv[1] not in COMMANDS:
        worker.emit(event="error", message="Uso: music_worker.py <%s> <peticion.json>" % "|".join(COMMANDS))
        return 2
    worker.watch_app()
    if argv[1] != "check":
        worker.yield_cpu()
    try:
        with open(argv[2], encoding="utf-8") as f:
            req = json.load(f)
        COMMANDS[argv[1]](worker, req)
        return 0
    except Exception as e:  # noqa: BLE001  (lo que sea se cuenta en una frase; el detalle va aparte)
        worker.emit(event="error", message=explain(e), detail=traceback.format_exc()[-1500:])
        return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv))
