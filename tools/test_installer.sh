#!/usr/bin/env bash
# Prueba el instalador con Wine (wine64) en un prefijo temporal aislado:
#   1) instala la version anterior (por defecto la 1.0.0), 2) crea datos de usuario de prueba (proyecto, ajustes,
#   modelo de voz falso), 3) actualiza a la version nueva, 4) desinstala, y comprueba en cada paso que los datos
#   siguen ahi y que la carpeta del programa queda como debe.
# Wine NO es Windows: esto no sustituye a la prueba del plan docs/WINDOWS_TEST_PLAN.md en un Windows 11 real.
# Uso: tools/test_installer.sh [instalador_anterior.exe] [instalador_nuevo.exe]
set -uo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OLD="${1:-$ROOT/dist/SurgeStudioAI-1.0.0-Setup-x64.exe}"
NUMVERSION="$(sed -n 's/^ *VERSION \([0-9.]*\)$/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
LABEL="$(sed -n 's/^set(SURGE_VERSION_LABEL "\(.*\)")$/\1/p' "$ROOT/CMakeLists.txt" | head -1)"
VERSION="$NUMVERSION${LABEL:+-$LABEL}"
NEW="${2:-$ROOT/dist/SurgeStudioAI-${VERSION}-Setup-x64.exe}"
WINE="$(command -v wine64 || echo /usr/lib/wine/wine64)"
[ -x "$WINE" ] || { echo "Falta wine64"; exit 2; }
SERVER="$(command -v wineserver || echo "$(dirname "$WINE")/wineserver")"  # para esperar a que acabe cada paso
[ -f "$OLD" ] && [ -f "$NEW" ] || { echo "Faltan instaladores: $OLD / $NEW"; exit 2; }

WINEPREFIX="$(mktemp -d)/prefix"
unset TMPDIR  # con otra carpeta temporal, el Wine de Ubuntu 24.04 se cierra al empezar
export WINEPREFIX WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml="
"$WINE" wineboot -i >/dev/null 2>&1
U="$WINEPREFIX/drive_c/users/$(whoami)"
APP="$U/AppData/Local/Programs/SURGE STUDIO AI"
fails=0
ok() { echo "  OK   $1"; }
ko() { echo "  FALLO $1"; fails=$((fails + 1)); }
check() { if eval "$2"; then ok "$1"; else ko "$1"; fi; }
reg() { "$WINE" reg query 'HKCU\Software\Microsoft\Windows\CurrentVersion\Uninstall\SurgeStudioAI' /v "$1" 2>/dev/null | tr -d '\r' | awk -v k="$1" '$1==k{print $3}'; }

echo "1) Instalar $(basename "$OLD")"
"$WINE" "$OLD" /S >/dev/null 2>&1; "$SERVER" -w 2>/dev/null
check "programa instalado" '[ -f "$APP/SurgeStudio.exe" ]'
OLDV="$(reg DisplayVersion)"; echo "       version registrada: $OLDV"

echo "2) Datos de la persona (de prueba)"
mkdir -p "$U/Documents/SURGE STUDIO AI/Proyectos/Prueba" "$U/AppData/Roaming/SURGERAPS/SurgeStudioAI/VoiceModels" \
         "$U/AppData/Local/SURGERAPS/SurgeStudioAI/VoiceEngine"
echo '{"prueba":true}' > "$U/Documents/SURGE STUDIO AI/Proyectos/Prueba/Prueba.surge"
echo '{"theme":"dark"}' > "$U/AppData/Roaming/SURGERAPS/SurgeStudioAI/settings.json"
echo 'modelo de prueba' > "$U/AppData/Roaming/SURGERAPS/SurgeStudioAI/VoiceModels/Yo.surgevoice"
echo 'motor' > "$U/AppData/Local/SURGERAPS/SurgeStudioAI/VoiceEngine/marca.txt"
mkdir -p "$APP/assets/obsoleto"; echo viejo > "$APP/assets/obsoleto/archivo_viejo.txt"
datos() {
    [ -f "$U/Documents/SURGE STUDIO AI/Proyectos/Prueba/Prueba.surge" ] &&
    [ -f "$U/AppData/Roaming/SURGERAPS/SurgeStudioAI/settings.json" ] &&
    [ -f "$U/AppData/Roaming/SURGERAPS/SurgeStudioAI/VoiceModels/Yo.surgevoice" ] &&
    [ -f "$U/AppData/Local/SURGERAPS/SurgeStudioAI/VoiceEngine/marca.txt" ]
}

echo "3) Actualizar con $(basename "$NEW")"
"$WINE" "$NEW" /S >/dev/null 2>&1; "$SERVER" -w 2>/dev/null
check "programa actualizado" '[ -f "$APP/SurgeStudio.exe" ] && [ -f "$APP/SDL2.dll" ] && [ -f "$APP/Desinstalar.exe" ]'
check "version registrada $VERSION" '[ "$(reg DisplayVersion)" = "$VERSION" ]'
check "sin archivos del programa anterior" '[ ! -e "$APP/assets/obsoleto" ]'
check "ejecutable nuevo (contiene $VERSION)" 'grep -qa "$VERSION" "$APP/SurgeStudio.exe"'
check "datos de la persona intactos tras actualizar" datos
check "acceso directo del menu Inicio" '[ -f "$U/AppData/Roaming/Microsoft/Windows/Start Menu/Programs/SURGE STUDIO AI/SURGE STUDIO AI.lnk" ]'
check "sin herramienta de medidas en el instalador" '[ ! -e "$APP/surge_bench.exe" ]'

echo "4) Desinstalar"
"$WINE" "$APP/Desinstalar.exe" /S _?="$(echo "C:\\users\\$(whoami)\\AppData\\Local\\Programs\\SURGE STUDIO AI")" >/dev/null 2>&1
"$SERVER" -w 2>/dev/null
rm -f "$APP/Desinstalar.exe"  # con _? el desinstalador no se borra a si mismo
check "programa quitado" '[ ! -e "$APP/SurgeStudio.exe" ] && [ ! -e "$APP/assets" ] && [ ! -e "$APP/ai_worker" ]'
check "entrada de Aplicaciones quitada" '[ -z "$(reg DisplayVersion)" ]'
check "datos de la persona intactos tras desinstalar" datos

rm -rf "$(dirname "$WINEPREFIX")"
echo
if [ "$fails" -eq 0 ]; then echo "Instalador (Wine): todo bien"; else echo "Instalador (Wine): $fails fallos"; fi
exit "$fails"
