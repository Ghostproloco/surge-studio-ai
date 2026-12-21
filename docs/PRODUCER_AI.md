# SURGE PRODUCER · Producer AI (1.6)

SURGE PRODUCER convierte una frase ("baja el beat 4 dB y masteriza para Spotify") en un **plan de comandos
internos**, lo enseña y no hace nada hasta que se confirma. El plan entero es un solo paso de deshacer.

Hay dos motores, que se eligen en la propia ventana (**Motor**):

| Motor | Qué es | Por defecto |
|---|---|---|
| Reglas | Intérprete propio en español (`services/producer/producer.cpp`). Al instante, sin nada que instalar. | Sí |
| Modelo local | Un modelo de lenguaje que la persona tiene en **su propio ordenador** (Ollama, llama.cpp server, LM Studio...). | No |
| Proveedor externo (internet) | No implementado. `allowExternalAi` sigue en `false` y no hay código que lo use. | — |

## API de herramientas (`services/producer/tool_api.*`)

Lista blanca de 34 herramientas con parámetros tipados. Es lo único que un modelo puede pedir:

- Pistas: `track_set_volume`, `track_adjust_volume` (relativo), `track_set_pan`, `track_mute`, `track_solo`,
  `track_rename`, `track_duplicate`, `track_delete` (marcada como destructiva), `track_output`,
  `track_send_reverb`, `track_create`, `track_create_vocal`, `track_create_instrument`.
- Efectos y voz: `fx_add`, `fx_vocal_chain`, `vocal_analyze`, `vocal_chain`, `vocal_parts`.
- Buses y master: `bus_create`, `bus_output`, `master_auto`, `master_remove`, `master_limiter`, `master_volume`,
  `auto_mix`.
- Proyecto: `project_set_tempo`, `project_set_key`, `transport_play`, `transport_stop`, `transport_seek`,
  `export_song`, `undo`, `redo`, `open_window`.

Tipos: número (mínimo y máximo), entero, sí/no, opción de una lista cerrada, texto (longitud máxima, sin
caracteres de control), pista y bus (deben existir; se aceptan sin distinguir mayúsculas ni tildes).

Cada llamada `{"tool": ..., "args": {...}}` se valida entera antes de convertirse en pasos. Se rechaza, con el
motivo, y **no se ejecuta**:

- una herramienta que no está en la lista (`shell_exec`, `run_command`...);
- un parámetro desconocido (`"path": "C:/..."`), que falte uno obligatorio o que no tenga el tipo;
- un número fuera de rango (volumen 50 dB) o un texto con saltos de línea (`"a\nproject.save"`);
- una pista que no existe (`"Voz; rm -rf /"`), un efecto que no está en la lista (`"vst:../../evil.dll"`), un bus
  con `>`;
- `"@ultima"` (la pista que crea el propio plan) si el plan no ha creado ninguna antes;
- más de 24 pasos (el resto se ignora).

Los pasos válidos de una respuesta se proponen; los rechazados se enseñan aparte ("Pasos rechazados (no se
harán)"). `toolCatalogJson()` da el catálogo en el formato de herramientas compatible con OpenAI y
`toolResponseSchema(ctx)` el JSON Schema de la respuesta, con los nombres reales de pistas y buses como listas
cerradas.

## Modelo local (`services/producer/local_llm.*`)

- **Solo tu ordenador**: la dirección debe ser `http://127.0.0.1`, `http://localhost` o `http://[::1]` (puerto y
  ruta opcionales). `localhost` se convierte en 127.0.0.1 sin DNS; no se usa ningún proxy; no se siguen
  redirecciones. Cualquier otra dirección (192.168..., un dominio, `127.0.0.1.evil.com`, `localhost@evil.com`,
  https) se rechaza antes de abrir un socket, y el cliente lo vuelve a comprobar al conectar.
- **API**: compatible con OpenAI, `POST /v1/chat/completions` y `GET /v1/models` (botón **Probar**). Sirve para
  Ollama (`http://127.0.0.1:11434`), llama.cpp server (`:8080`) y LM Studio (`:1234`).
- **Qué se envía**: las instrucciones con la lista de herramientas, el estado del proyecto (nombres de pistas, su
  papel, volumen, panorama, silencio/solo, buses, tempo, tonalidad, volumen del master) y la frase escrita.
  **Nunca audio, rutas de archivos, claves ni el historial de la conversación.** No hay cabecera de autorización.
- **Respuesta restringida**: se pide `response_format` con el JSON Schema (`json_schema`; si el servidor no lo
  admite, `json_object` con `schema`, luego `json_object`, luego nada). Con llama.cpp el modelo no puede escribir
  herramientas ni pistas que no existen. Las claves del esquema van en orden (`tool` antes que `args`, `steps`
  antes que `reply`).
- **Límites**: respuesta de 1 MB como mucho, 120 s de plazo, se puede cancelar, en un hilo aparte (la ventana no se
  bloquea). Si el modelo no contesta, se usa el motor de reglas y se dice por qué.
- **Siempre se confirma**: los planes del modelo piden confirmación aunque la casilla esté desmarcada.
- No existe en la versión web.

## Cómo probarlo con un modelo en tu PC

1. Instala un servidor de modelos local (por ejemplo Ollama o LM Studio, gratuitos) y descarga un modelo de
   instrucciones de **3B o más** (con 1,5B los planes son poco fiables; ver abajo).
2. En SURGE PRODUCER: Motor = "Modelo local en este ordenador", escribe la dirección y pulsa **Probar**. Elige el
   modelo en la lista.
3. Pide algo. Revisa el plan antes de pulsar Ejecutar.

## Calidad medida (CPU del contenedor de desarrollo, 4 núcleos, llama.cpp server)

Prueba `llm_real_opcional` (se activa con `SURGE_LLM_URL`), 8 peticiones sobre un proyecto con Voz principal,
Coros, Beat y Bajo:

| Modelo (Q4_K_M) | Planes correctos | Tiempo por petición |
|---|---|---|
| Qwen2.5 1.5B Instruct, sin esquema | 1 de 8 (solo el rechazo de "borra mis archivos"), 2 parciales | 4–20 s |
| Qwen2.5 1.5B Instruct, con esquema | 1 de 8, 2 parciales | 2–13 s |
| Qwen2.5 3B Instruct, con esquema | 5 de 8 (uno es el rechazo de "borra todos mis archivos"), 2 parciales, 1 mal | 6–28 s |

Los errores del modelo (otra pista, un paso de más) son siempre pasos válidos de la lista: se ven en el plan antes
de ejecutar y se deshacen de una vez. En la app (Linux, pantalla virtual), con 3B: "baja el beat 4 dB, pon los
coros a la derecha y masteriza para spotify" → plan correcto de 5 pasos en 90 s (la CPU compartida con la
interfaz por software), ejecutado y deshecho en un paso.

No probado: GPU, Windows, Ollama y LM Studio reales (solo llama.cpp server y un servidor de prueba), modelos de 7B
o más.
