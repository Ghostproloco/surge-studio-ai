cmake_minimum_required(VERSION 3.20)

project(SurgeStudioAI
    VERSION 1.18.0
    DESCRIPTION "SURGE STUDIO AI - estacion de trabajo de audio digital"
    LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(SURGE_BUILD_APP   "Compilar la aplicacion de escritorio (necesita SDL2 y OpenGL)" ON)
option(SURGE_BUILD_TESTS "Compilar las pruebas automatizadas" ON)

set(SURGE_TP ${CMAKE_CURRENT_SOURCE_DIR}/third_party)

if(EMSCRIPTEN)
    # Sin excepciones, cualquier fallo (tambien quedarse sin memoria) deja la pagina congelada. Chrome 95, Firefox 100, Safari 15.2.
    add_compile_options(-fwasm-exceptions)
    add_link_options(-fwasm-exceptions)
endif()

# ---------------------------------------------------------------------------
# Avisos del compilador
# ---------------------------------------------------------------------------
function(surge_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Wno-unused-parameter)
    endif()
endfunction()

# ---------------------------------------------------------------------------
# miniaudio (dominio publico / MIT-0): E/S de audio y decodificacion
# ---------------------------------------------------------------------------
add_library(surge_miniaudio STATIC engine/audio/miniaudio_impl.c)
target_include_directories(surge_miniaudio PUBLIC ${SURGE_TP}/miniaudio)
if(WIN32)
    target_link_libraries(surge_miniaudio PUBLIC ole32 winmm)
elseif(EMSCRIPTEN)
    # Navegador: Web Audio. Sin hilos (la pagina no necesita cabeceras COOP/COEP).
else()
    find_package(Threads REQUIRED)
    target_link_libraries(surge_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
endif()

# ---------------------------------------------------------------------------
# Nucleo sin interfaz: motor, DSP, proyecto, exportacion
# Todo lo que se prueba automaticamente vive aqui.
# ---------------------------------------------------------------------------
add_library(surge_core STATIC
    engine/audio/audio_buffer.cpp
    engine/audio/audio_engine.cpp
    engine/audio/media_decoder.cpp
    engine/timeline/project.cpp
    engine/timeline/clip_stretch.cpp
    engine/timeline/clip_grid.cpp
    engine/timeline/edit_time.cpp
    engine/timeline/history.cpp
    engine/rendering/render_graph.cpp
    engine/rendering/renderer.cpp
    dsp/analysis/peak_cache.cpp
    dsp/analysis/live_spectrum.cpp
    dsp/analysis/tempo_key.cpp
    dsp/util/fft.cpp
    dsp/stretch/stretch.cpp
    dsp/analysis/loudness.cpp
    dsp/analysis/live_loudness.cpp
    dsp/analysis/latency.cpp
    dsp/effects/fx_params.cpp
    dsp/effects/fx_processor.cpp
    dsp/pitch/pitch.cpp
    dsp/pitch/psola.cpp
    dsp/restore/restore.cpp
    dsp/instruments/instrument.cpp
    dsp/instruments/inst_dsp.cpp
    dsp/instruments/inst_808.cpp
    dsp/instruments/inst_kit.cpp
    dsp/instruments/kit_pieces.cpp
    dsp/instruments/inst_keys.cpp
    dsp/instruments/inst_piano.cpp
    dsp/instruments/inst_plucked.cpp
    dsp/instruments/inst_ensemble.cpp
    dsp/instruments/inst_wind.cpp
    dsp/instruments/inst_lead.cpp
    dsp/instruments/inst_fx.cpp
    engine/timeline/midi_edit.cpp
    services/midi/smf.cpp
    services/plugins/vst3_host.cpp
    services/plugins/plugin_fx.cpp
    services/projects/project_io.cpp
    services/projects/project_zip.cpp
    services/projects/project_shelf.cpp
    services/projects/recovery.cpp
    services/export/audio_sink.cpp
    services/export/wav_writer.cpp
    services/export/flac_writer.cpp
    services/export/exporter.cpp
    services/export/ready.cpp
    services/export/join_clips.cpp
    services/export/mp3_writer.cpp
    services/mastering/mastering.cpp
    services/producer/producer.cpp
    services/producer/language_words.cpp
    services/producer/language_read.cpp
    services/producer/similar.cpp
    services/producer/language_mix.cpp
    services/producer/language_talk.cpp
    services/producer/language_voice.cpp
    services/producer/language_polish.cpp
    services/producer/ear.cpp
    services/producer/replies.cpp
    services/producer/ear_opinion.cpp
    services/producer/language_music.cpp
    services/producer/language_project.cpp
    services/producer/mix_moves.cpp
    services/producer/tool_api.cpp
    services/producer/local_llm.cpp
    services/compose/compose.cpp
    services/beat/beat_styles.cpp
    services/beat/beat_parse.cpp
    services/beat/beat_phrase.cpp
    services/beat/beat_music.cpp
    services/beat/beat_form.cpp
    services/beat/beat_arrange.cpp
    services/beat/beat_drums.cpp
    services/beat/beat_bass.cpp
    services/beat/beat_harmony.cpp
    services/beat/beat_melody.cpp
    services/beat/beat_compose.cpp
    services/beat/beat_mix.cpp
    services/beat/beat_project.cpp
    services/beat/beat_ai.cpp
    services/music_ai/music_prompt.cpp
    services/music_ai/music_free.cpp
    services/music_ai/music_judge.cpp
    services/music_ai/music_engine.cpp
    services/song/song_spanish.cpp
    services/song/song_words.cpp
    services/song/song_accents.cpp
    services/song/song_lyrics.cpp
    services/song/song_request.cpp
    services/song/song_find.cpp
    services/song/song_styles.cpp
    services/song/song_form.cpp
    services/song/song_flow.cpp
    services/song/song_person.cpp
    services/song/song_melody.cpp
    services/song/song_compose.cpp
    services/song/song_voices.cpp
    services/song/song_measure.cpp
    services/song/song_text.cpp
    services/song/song_sing.cpp
    services/song/song_project.cpp
    services/song/song_recorded.cpp
    services/song/song_polish.cpp
    services/smartedit/smart_edit.cpp
    services/projects/templates.cpp
    services/update/update_check.cpp
    services/jobs/job_manager.cpp
    services/jobs/remote_work.cpp
    services/jobs/remote_voice.cpp
    services/settings/settings.cpp
    services/library/file_index.cpp
    services/util/paths.cpp
    services/util/failure.cpp
    services/util/file_lock.cpp
    services/util/sha256.cpp
    services/util/download.cpp
    services/util/inflate.cpp
    services/util/zip_reader.cpp
    services/util/zip_writer.cpp
    services/import/convert_media.cpp
    services/import/import_place.cpp
    services/import/import_plan.cpp
    dsp/util/resampler.cpp
    services/util/sysinfo.cpp
    services/util/gpu_detect.cpp
    services/diagnostics/diagnostics.cpp
    services/voice/voice_compute.cpp
    services/vocal/vocal_analysis.cpp
    services/vocal/vocal_parts.cpp
    services/voice/voice_engine.cpp
    services/voice/own_python.cpp
    services/voice/voice_library.cpp
    services/voice/voice_auto.cpp
    services/voice/voice_sing.cpp
    services/media/links.cpp
    services/tune/clip_tune.cpp
    services/stretch/clip_render.cpp
    services/restore/clip_restore.cpp
    services/lyrics/lyrics.cpp
    services/voice/voice_training.cpp
)
target_include_directories(surge_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${SURGE_TP}/nlohmann)
# Interfaces VST3 oficiales de Steinberg (MIT). Solo en escritorio.
if(NOT EMSCRIPTEN)
    target_sources(surge_core PRIVATE
        services/plugins/vst3_iids.cpp
        ${SURGE_TP}/vst3sdk/pluginterfaces/base/funknown.cpp
        ${SURGE_TP}/vst3sdk/pluginterfaces/base/coreiids.cpp)
    target_include_directories(surge_core PRIVATE ${SURGE_TP}/vst3sdk)
    # Codigo de terceros sin cambios: sus avisos de formato en MinGW no son nuestros.
    set_source_files_properties(${SURGE_TP}/vst3sdk/pluginterfaces/base/funknown.cpp PROPERTIES COMPILE_OPTIONS "-w")
    target_link_libraries(surge_core PUBLIC ${CMAKE_DL_LIBS})
endif()
target_link_libraries(surge_core PUBLIC surge_miniaudio)
# Etiqueta de desarrollo (alpha/beta/rc). Vacia solo en las versiones estables publicadas.
set(SURGE_VERSION_LABEL "alpha.2")
if(SURGE_VERSION_LABEL)
    set(SURGE_VERSION_FULL "${PROJECT_VERSION}-${SURGE_VERSION_LABEL}")
else()
    set(SURGE_VERSION_FULL "${PROJECT_VERSION}")
endif()
# En un archivo aparte, y no como opcion de todos: asi cambiar de version recompila los ocho que la nombran y no el programa entero.
configure_file(${CMAKE_SOURCE_DIR}/services/util/surge_version.h.in ${CMAKE_BINARY_DIR}/generated/surge_version.h @ONLY)
target_include_directories(surge_core PUBLIC ${CMAKE_BINARY_DIR}/generated)
if(WIN32)
    target_compile_definitions(surge_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(surge_core PUBLIC psapi ws2_32 winhttp version)
endif()
if(EMSCRIPTEN)
    # Los trabajos (importar, exportar) se ejecutan por partes en el hilo principal.
    target_compile_definitions(surge_core PUBLIC SURGE_NO_THREADS)
endif()
surge_warnings(surge_core)

# ---------------------------------------------------------------------------
# Aplicacion de escritorio
# ---------------------------------------------------------------------------
if(SURGE_BUILD_APP)
    if(WIN32 AND EXISTS ${SURGE_TP}/sdl2/x86_64-w64-mingw32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        set(SDL2_ROOT ${SURGE_TP}/sdl2/x86_64-w64-mingw32)
        add_library(SDL2::SDL2 SHARED IMPORTED)
        set_target_properties(SDL2::SDL2 PROPERTIES
            IMPORTED_LOCATION ${SDL2_ROOT}/bin/SDL2.dll
            IMPORTED_IMPLIB ${SDL2_ROOT}/lib/libSDL2.dll.a
            INTERFACE_INCLUDE_DIRECTORIES ${SDL2_ROOT}/include/SDL2)
        add_library(SDL2::SDL2main STATIC IMPORTED)
        set_target_properties(SDL2::SDL2main PROPERTIES
            IMPORTED_LOCATION ${SDL2_ROOT}/lib/libSDL2main.a)
        set(SURGE_SDL_DLL ${SDL2_ROOT}/bin/SDL2.dll)
    elseif(EMSCRIPTEN)
        add_library(SDL2::SDL2 INTERFACE IMPORTED)
        set_target_properties(SDL2::SDL2 PROPERTIES
            INTERFACE_COMPILE_OPTIONS "-sUSE_SDL=2"
            INTERFACE_LINK_OPTIONS "-sUSE_SDL=2")
        add_library(OpenGL::GL INTERFACE IMPORTED)
    else()
        find_package(SDL2 REQUIRED)
    endif()
    if(NOT EMSCRIPTEN)
        find_package(OpenGL REQUIRED)
    endif()

    add_library(surge_imgui STATIC
        ${SURGE_TP}/imgui/imgui.cpp
        ${SURGE_TP}/imgui/imgui_draw.cpp
        ${SURGE_TP}/imgui/imgui_tables.cpp
        ${SURGE_TP}/imgui/imgui_widgets.cpp
        ${SURGE_TP}/imgui/backends/imgui_impl_sdl2.cpp
        ${SURGE_TP}/imgui/backends/imgui_impl_opengl3.cpp
        ui/fx/imgui_hooks.cpp)
    target_include_directories(surge_imgui PUBLIC ${SURGE_TP}/imgui ${SURGE_TP}/imgui/backends PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(surge_imgui PUBLIC SDL2::SDL2 OpenGL::GL)
    # IMGUI_ENABLE_TEST_ENGINE: ImGui avisa de cada control (lo usa ui/fx). No hace falta el motor de pruebas.
    # Con letras de 16 bits, un emoji pegado en la letra de una cancion se perderia al guardarla.
    target_compile_definitions(surge_imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_ENABLE_TEST_ENGINE IMGUI_USE_WCHAR32
        $<$<BOOL:${EMSCRIPTEN}>:ImDrawIdx=ImU32>)  # WebGL2 no tiene BaseVertex: con 16 bits, 65535 vertices por ventana

    set(SURGE_APP_SOURCES
        apps/desktop/main.cpp
        ui/app.cpp
        ui/app_topbar.cpp
        ui/app_home.cpp
        ui/app_diagnostics.cpp
        ui/app_dialogs.cpp
        ui/app_record.cpp
        ui/timeline/playlist_view.cpp
        ui/timeline/clip_tools.cpp
        ui/timeline/sections_band.cpp
        ui/mixer/mixer_view.cpp
        ui/mixer/fx_ui.cpp
        ui/components/widgets.cpp
        ui/command_search.cpp
        ui/mobile/touch.cpp
        ui/mobile/finger.cpp
        ui/mobile/phone_layout.cpp
        ui/mobile/phone.cpp
        ui/mobile/phone_shell.cpp
        ui/mobile/phone_mixer.cpp
        ui/fx/light.cpp
        ui/fx/fx.cpp
        ui/fx/appearance_panel.cpp
        ui/fx/motion_pref.cpp
        ui/components/browser_panel.cpp
        ui/components/inspector_panel.cpp
        ui/voice_lab/voice_convert_panel.cpp
        ui/voice_lab/voice_lab_panel.cpp
        ui/import/import_panel.cpp
        ui/links/links_panel.cpp
        ui/beat/beat_panel.cpp
        ui/beat/beat_ai_panel.cpp
        ui/heavy.cpp
        ui/song/song_run.cpp
        ui/song/song_polish.cpp
        ui/song/song_panel.cpp
        ui/voice_lab/voice_library_panel.cpp
        ui/voice_lab/voice_auto_panel.cpp
        ui/tune/tune_panel.cpp
        ui/media/derived_audio.cpp
        ui/restore/restore_panel.cpp
        ui/stems/stems_panel.cpp
        ui/pianoroll/piano_roll.cpp
        ui/mixer/plugin_ui.cpp
        ui/mastering/master_panel.cpp
        ui/producer/producer_panel.cpp
        ui/producer/producer_listen.cpp
        ui/producer/producer_commands.cpp
        ui/smartedit/smart_edit_panel.cpp
        ui/compose/compose_panel.cpp
        ui/vocal/vocal_panel.cpp
        ui/lyrics/lyrics_panel.cpp
        ui/voice_lab/voice_train_panel.cpp
        ui/theme/theme.cpp
        ui/platform/file_dialogs.cpp)
    if(WIN32)
        string(REGEX MATCH "[0-9]+$" SURGE_VERSION_BUILD "${SURGE_VERSION_LABEL}")
        if(NOT SURGE_VERSION_BUILD)
            set(SURGE_VERSION_BUILD 0)
        endif()
        configure_file(apps/desktop/surge.rc.in ${CMAKE_CURRENT_BINARY_DIR}/surge.rc @ONLY)
        list(APPEND SURGE_APP_SOURCES ${CMAKE_CURRENT_BINARY_DIR}/surge.rc)
    endif()
    add_executable(SurgeStudio WIN32 ${SURGE_APP_SOURCES})
    target_link_libraries(SurgeStudio PRIVATE surge_core surge_imgui)
    if(WIN32)
        target_link_libraries(SurgeStudio PRIVATE $<$<BOOL:${MINGW}>:mingw32> SDL2::SDL2main comdlg32 shell32 ole32 uuid)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_link_options(SurgeStudio PRIVATE -static-libgcc -static-libstdc++ -static -lwinpthread -dynamic)
        endif()
        if(SURGE_SDL_DLL)
            add_custom_command(TARGET SurgeStudio POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${SURGE_SDL_DLL} $<TARGET_FILE_DIR:SurgeStudio>)
        endif()
    endif()
    surge_warnings(SurgeStudio)
    if(EMSCRIPTEN)
        set_target_properties(SurgeStudio PROPERTIES OUTPUT_NAME surge SUFFIX ".js")
        target_link_options(SurgeStudio PRIVATE
            -sUSE_SDL=2 -sUSE_WEBGL2=1 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2
            -sALLOW_MEMORY_GROWTH=1 -sINITIAL_MEMORY=64MB -sMAXIMUM_MEMORY=2GB -sSTACK_SIZE=1MB
            -sEXPORTED_FUNCTIONS=_main,_malloc,_free
            -sEXPORTED_RUNTIME_METHODS=ccall,cwrap,FS,UTF8ToString,stringToNewUTF8
            -sMODULARIZE=0 -sENVIRONMENT=web,worker -sEXIT_RUNTIME=0
            -lidbfs.js
            --preload-file ${CMAKE_CURRENT_SOURCE_DIR}/assets@/assets)
        return()
    endif()
    add_custom_command(TARGET SurgeStudio POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/assets $<TARGET_FILE_DIR:SurgeStudio>/assets
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/ai/worker $<TARGET_FILE_DIR:SurgeStudio>/ai_worker
        COMMAND ${CMAKE_COMMAND} -E copy_directory
            ${CMAKE_CURRENT_SOURCE_DIR}/licenses $<TARGET_FILE_DIR:SurgeStudio>/licenses)
endif()

# ---------------------------------------------------------------------------
# Medidas de rendimiento (1.9): no se distribuye
# ---------------------------------------------------------------------------
if(NOT EMSCRIPTEN)
    add_executable(surge_bench tools/bench/surge_bench.cpp)
    target_link_libraries(surge_bench PRIVATE surge_core)
    # Instrumentales a peticion desde la consola: escribe el WAV y, si se pide, las pistas y el proyecto.
    add_executable(surge_beat tools/beat/surge_beat.cpp)
    target_link_libraries(surge_beat PRIVATE surge_core)
    # Canciones cantadas desde la consola: de una letra a la instrumental, la melodía y la petición para el cantante.
    add_executable(surge_song tools/song/surge_song.cpp)
    target_link_libraries(surge_song PRIVATE surge_core)
    if(WIN32 AND MINGW)
        target_link_options(surge_bench PRIVATE -static-libgcc -static-libstdc++ -static)
        target_link_options(surge_beat PRIVATE -static-libgcc -static-libstdc++ -static)
        target_link_options(surge_song PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
endif()

# ---------------------------------------------------------------------------
# Pruebas
# ---------------------------------------------------------------------------
if(SURGE_BUILD_TESTS AND NOT EMSCRIPTEN)
    enable_testing()
    add_executable(surge_tests
        tests/unit/test_main.cpp
        tests/unit/test_renderer.cpp
        tests/unit/test_wav.cpp
        tests/unit/test_music_ai.cpp
        tests/unit/test_music_free.cpp
        tests/unit/test_song_polish.cpp
        tests/unit/test_own_python.cpp
        tests/unit/test_project.cpp
        tests/unit/test_peaks.cpp
        tests/unit/test_engine.cpp
        tests/unit/test_edit.cpp
        tests/unit/test_flac.cpp
        tests/unit/test_record.cpp
        tests/unit/test_fx.cpp
        tests/unit/test_mix.cpp
        tests/unit/test_tools.cpp
        tests/unit/test_local_llm.cpp
        tests/unit/test_compose.cpp
        tests/unit/test_instruments2.cpp
        tests/unit/test_beat.cpp
        tests/unit/test_beat_phrase.cpp
        tests/unit/test_beat_audio.cpp
        tests/unit/test_smartedit.cpp
        tests/unit/test_studio.cpp
        tests/unit/test_update.cpp
        tests/unit/test_voice.cpp
        tests/unit/test_links.cpp
        tests/unit/test_voice_auto.cpp
        tests/unit/test_voice_sing.cpp
        tests/unit/test_pitch.cpp
        tests/unit/test_tune.cpp
        tests/unit/test_restore.cpp
        tests/unit/test_clip_restore.cpp
        tests/unit/test_lyrics.cpp
        tests/unit/test_stems.cpp
        tests/unit/test_midi.cpp
        tests/unit/test_song_lyrics.cpp
        tests/unit/test_song.cpp
        tests/unit/test_song_manner.cpp
        tests/unit/test_song_flow.cpp
        tests/unit/test_song_voices.cpp
        tests/unit/test_song_recorded.cpp
        tests/unit/test_vst3.cpp
        tests/unit/test_master.cpp
        tests/unit/test_mp3.cpp
        tests/unit/test_producer.cpp
        tests/unit/test_producer_language.cpp
        tests/unit/test_producer_similar.cpp
        tests/unit/test_producer_moves.cpp
        tests/unit/test_producer_ear.cpp
        tests/unit/test_producer_replies.cpp
        tests/unit/test_shortcuts.cpp
        tests/unit/test_touch.cpp
        tests/unit/test_phone_layout.cpp
        tests/unit/test_compute.cpp
        tests/unit/test_theme.cpp
        tests/unit/test_vocal.cpp
        tests/unit/test_light.cpp
        tests/unit/test_clip_grid.cpp
        tests/unit/test_join_clips.cpp
        tests/unit/test_import_place.cpp
        tests/unit/test_import_plan.cpp
        tests/unit/test_resampler.cpp
        tests/unit/test_clip_stretch.cpp
        tests/unit/test_edit_time.cpp
        tests/unit/test_stretch.cpp
        tests/unit/test_tempo_key.cpp
        tests/unit/test_export_steps.cpp
        tests/unit/test_jobs.cpp
        tests/unit/test_remote_work.cpp
        tests/unit/test_recovery.cpp
        tests/unit/test_project_zip.cpp
        ui/command_search.cpp
        ui/mobile/touch.cpp
        ui/mobile/phone_layout.cpp
        ui/fx/light.cpp
        ui/theme/theme.cpp)
    target_link_libraries(surge_tests PRIVATE surge_core surge_imgui)

    # Plugin VST3 de prueba (solo para las pruebas; no se distribuye).
    add_library(surge_test_vst3 MODULE
        tests/vst3_test_plugin/surge_test_gain.cpp
        ${SURGE_TP}/vst3sdk/pluginterfaces/base/funknown.cpp
        ${SURGE_TP}/vst3sdk/pluginterfaces/base/coreiids.cpp)
    target_include_directories(surge_test_vst3 PRIVATE ${SURGE_TP}/vst3sdk)
    set_target_properties(surge_test_vst3 PROPERTIES PREFIX "" CXX_VISIBILITY_PRESET hidden)
    set(SURGE_TEST_VST3_BUNDLE ${CMAKE_BINARY_DIR}/test_plugins/SurgeTestGain.vst3)
    if(WIN32)
        set_target_properties(surge_test_vst3 PROPERTIES OUTPUT_NAME SurgeTestGain SUFFIX ".vst3"
            LIBRARY_OUTPUT_DIRECTORY ${SURGE_TEST_VST3_BUNDLE}/Contents/x86_64-win)
        if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
            target_link_options(surge_test_vst3 PRIVATE -static-libgcc -static-libstdc++ -static)
        endif()
    else()
        set_target_properties(surge_test_vst3 PROPERTIES OUTPUT_NAME SurgeTestGain SUFFIX ".so"
            LIBRARY_OUTPUT_DIRECTORY ${SURGE_TEST_VST3_BUNDLE}/Contents/${CMAKE_SYSTEM_PROCESSOR}-linux)
    endif()
    add_dependencies(surge_tests surge_test_vst3)
    target_compile_definitions(surge_tests PRIVATE SURGE_TEST_VST3="${SURGE_TEST_VST3_BUNDLE}")
    target_compile_definitions(surge_tests PRIVATE SURGE_TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data")
    # Pruebas MP3: biblioteca compilada con tools/build_lame.sh linux (o SURGE_LAME_PATH).
    target_compile_definitions(surge_tests PRIVATE SURGE_TEST_LAME="${CMAKE_SOURCE_DIR}/build/lame/linux/libmp3lame.so.0")
    if(WIN32 AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
        target_link_options(surge_tests PRIVATE -static-libgcc -static-libstdc++ -static)
    endif()
    surge_warnings(surge_tests)
    add_test(NAME surge_unit COMMAND surge_tests)
endif()
