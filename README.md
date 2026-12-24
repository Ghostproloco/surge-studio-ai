# SURGE STUDIO AI

**Tu estudio. Tu voz. Tu sonido.**

Programa para hacer canciones: grabar, crear instrumentales, cantar con tu voz entrenada, mezclar y masterizar. Hecho por
**RICJURAM STUDIOS**. Publicada: la **1.14**. Lo que aún no está aparece marcado como **PENDIENTE**: no hay botones de
adorno ni resultados simulados. Lo que falta por probar está en `KNOWN_ISSUES.md`.

## Qué hace

**Música**
- **Crear una instrumental** con una frase («trap oscuro a 140 en fa menor con campanas»): 13 géneros, cada instrumento en su pista con sus notas,
  mezclada y masterizada. Después se le piden cambios. Todo calculado por SURGE: ni muestras ni bucles de nadie. (`docs/SONGS.md`)
- **IA de música** (PC). Una red neuronal inventa la instrumental con el tempo, el tono y las partes que pides, o toca la que ha compuesto SURGE, con
  sonido de producción y en tu equipo. Se instala aparte. (`docs/MUSIC_AI.md`)
- **Canción desde la letra**: le pones la letra y hace la música, la melodía y la voz.
- Instrumentos propios y sampler, piano roll, batería, acordes y melodías, MIDI.

**Voces** (Voice Lab, PC)
- **Entrenar una voz** propia o autorizada, de principio a fin: limpia los audios, elige lo que vale y entrena. **Cambiar la voz** de una toma
  (RVC v1 y v2). **Separar** voz e instrumentos. **Audio desde enlaces** de tus vídeos. (`docs/VOICE_LAB.md`, `docs/LINKS.md`)

**Estudio**
- Playlist multipista, tomas, automatización, buses, envíos y sidechain. Grabación con latencia medida. SURGE TUNE, restauración, estirar y
  cambiar el tono. 10 efectos propios y plugins VST3 (PC).
- **SURGE PRODUCER**, el asistente: se le habla en español («la voz no se entiende», «déjala lista para Spotify»). Escucha la canción, enseña lo
  que va a hacer y todo se deshace. Es un intérprete propio, sin internet. (`docs/PRODUCER_AI.md`)
- Mastering con techo real medido, y exportar en WAV, FLAC y MP3 comprobando el archivo.

**En todas partes**: el mismo programa va en Windows y en el navegador, también en el móvil, con una pantalla hecha para el dedo. La voz y la
IA de música solo van en el PC. Nada sale de tu equipo: ni audios, ni voces, ni canciones.

## Versión web (navegador y móvil)

La misma aplicación compilada a WebAssembly: `legendcourt.com/surge/` (portada) y
`legendcourt.com/surge/app/` (la app). Guarda proyectos y audio en el navegador y no envía
nada a ningún servidor. Se compila con `tools/build_web.sh` (ver `docs/BUILD.md`).

## Compilar

Requisitos: CMake 3.20+, Ninja, compilador C++20.

```bash
# Linux (necesita libsdl2-dev, libgl1-mesa-dev, libasound2-dev)
cmake --preset linux-release
cmake --build --preset linux-release
./build/linux/surge_tests          # pruebas automatizadas
./build/linux/SurgeStudio

# Windows x64 desde Linux (mingw-w64; SDL2 incluido en third_party)
cmake --preset windows-release
cmake --build --preset windows-release
tools/build_lame.sh win            # codificador MP3 (LGPL), biblioteca aparte
tools/package_windows.sh           # crea dist/SurgeStudioAI-<versión>-Portable-x64.zip
tools/build_installer.sh           # crea dist/SurgeStudioAI-<versión>-Setup-x64.exe (necesita nsis)
```

En Windows con Visual Studio 2022 también se puede abrir la carpeta con CMake; hace falta
el paquete de desarrollo de SDL2 para MSVC (ver `docs/BUILD.md`).

## Documentación

- `DEVELOPMENT_STATE.md` – estado real: qué está hecho, comprobado y pendiente.
- `ROADMAP.md` – fases hasta la 1.0 y lo que queda.
- `CHANGELOG.md`, `KNOWN_ISSUES.md`.
- `docs/AUDIO_ENGINE.md` – diseño del motor; `docs/VOICE_LAB.md` – las voces; `docs/MUSIC_AI.md` – la IA de música.
- `LICENSES.md` – inventario de dependencias y licencias.
- `AGENTS.md` – normas para quien continúe el desarrollo.

## Privacidad

Funciona en local. No envía audio, grabaciones, modelos ni estadísticas a ningún servidor.
Solo se descarga algo si se pide: el motor de voz, la voz guía, el modelo que separa pistas, la IA de música y los enlaces
que se peguen. La app dice antes qué baja, de dónde y con qué licencia.
La telemetría está desactivada y no hay claves de API en el código. SURGE PRODUCER funciona sin
internet (no usa ningún servicio de inteligencia artificial externo).
