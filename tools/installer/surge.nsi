; Instalador de SURGE STUDIO AI para Windows 10/11 x64 (NSIS 3).
; Lo genera tools/build_installer.sh a partir de la carpeta portable (tools/package_windows.sh).
;
; - Instalacion por usuario en %LOCALAPPDATA%\Programs\SURGE STUDIO AI: no pide permisos de administrador.
; - Accesos directos en el menu Inicio (y en el escritorio, opcional).
; - Desinstalador en "Aplicaciones instaladas". Al desinstalar se borra solo la carpeta del programa:
;   los proyectos, grabaciones, modelos de voz y ajustes de la persona NO se tocan.
; - Sin firma digital (requiere un certificado de pago: decision del propietario).
; - 1.9: instalador de 64 bits (el programa solo existe para x64). Actualizar una version anterior (1.0 o
;   posterior) sustituye solo los archivos del programa: antes de copiar los nuevos se quitan sus carpetas
;   (assets, ai_worker, licenses) y sus .exe/.dll, para que no quede codigo viejo mezclado. Los datos de la
;   persona estan fuera de la carpeta del programa y no se tocan nunca. Se prueba con tools/test_installer.sh.

Target amd64-unicode
!include "MUI2.nsh"
!include "x64.nsh"
!include "FileFunc.nsh"

!ifndef VERSION
  !error "Falta -DVERSION=x.y.z"
!endif
!ifndef SRCDIR
  !error "Falta -DSRCDIR=carpeta portable"
!endif
!ifndef OUTFILE
  !define OUTFILE "SurgeStudioAI-${VERSION}-Setup-x64.exe"
!endif

!define APPNAME "SURGE STUDIO AI"
!define COMPANY "RICJURAM STUDIOS"
!define UNINSTKEY "Software\Microsoft\Windows\CurrentVersion\Uninstall\SurgeStudioAI"

Name "${APPNAME} ${VERSION}"
OutFile "${OUTFILE}"
InstallDir "$LOCALAPPDATA\Programs\${APPNAME}"
InstallDirRegKey HKCU "Software\SURGERAPS\SurgeStudioAI" "InstallDir"
RequestExecutionLevel user
SetCompressor /SOLID lzma
BrandingText "${COMPANY}"

!ifndef NUMVERSION
  !define NUMVERSION "${VERSION}"
!endif
VIProductVersion "${NUMVERSION}.0"
VIAddVersionKey /LANG=3082 "ProductName" "${APPNAME}"
VIAddVersionKey /LANG=3082 "CompanyName" "${COMPANY}"
VIAddVersionKey /LANG=3082 "LegalCopyright" "${COMPANY}"
VIAddVersionKey /LANG=3082 "FileDescription" "Instalador de ${APPNAME}"
VIAddVersionKey /LANG=3082 "FileVersion" "${VERSION}"
VIAddVersionKey /LANG=3082 "ProductVersion" "${VERSION}"

!define MUI_ICON "${ICON}"
!define MUI_UNICON "${ICON}"
!define MUI_ABORTWARNING
!define MUI_WELCOMEPAGE_TITLE "Instalar ${APPNAME} ${VERSION}"
!define MUI_WELCOMEPAGE_TEXT "Estudio de grabacion, mezcla y mastering para voces, con Voice Lab, SURGE TUNE y el asistente SURGE PRODUCER.$\r$\n$\r$\nSe instala solo para tu usuario y no necesita permisos de administrador.$\r$\n$\r$\nNo envia nada a internet. Tus proyectos y grabaciones se quedan en tu ordenador.$PrevText"
!define MUI_UNCONFIRMPAGE_TEXT_TOP "Se quitara el programa. Tus proyectos y grabaciones (Documentos\SURGE STUDIO AI), tus ajustes, tus modelos de voz y el motor de Voice Lab NO se borran."
!define MUI_FINISHPAGE_RUN "$INSTDIR\SurgeStudio.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Abrir ${APPNAME}"
!define MUI_FINISHPAGE_SHOWREADME "$INSTDIR\LEEME.txt"
!define MUI_FINISHPAGE_SHOWREADME_TEXT "Ver el LEEME"
!define MUI_FINISHPAGE_SHOWREADME_NOTCHECKED

Var PrevVersion
Var PrevText

Function .onInit
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "${APPNAME} necesita Windows de 64 bits." /SD IDOK
    Abort
  ${EndIf}
  SetRegView 64
  ReadRegStr $PrevVersion HKCU "${UNINSTKEY}" "DisplayVersion"
  StrCpy $PrevText ""
  ${If} $PrevVersion != ""
    StrCpy $PrevText "$\r$\n$\r$\nSe actualizara la version $PrevVersion que ya tienes instalada. Tus proyectos, grabaciones, ajustes y modelos de voz se conservan."
  ${EndIf}
FunctionEnd

Function un.onInit
  SetRegView 64
FunctionEnd

!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_LICENSE "${SRCDIR}\licenses\TERCEROS.txt"
!insertmacro MUI_PAGE_COMPONENTS
!insertmacro MUI_PAGE_DIRECTORY
!insertmacro MUI_PAGE_INSTFILES
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "Spanish"

Section "${APPNAME} (obligatorio)" SecMain
  SectionIn RO
  ; Si el programa esta abierto, sus archivos no se pueden sustituir: se pide cerrarlo.
  check:
  IfFileExists "$INSTDIR\SurgeStudio.exe" 0 install
  ClearErrors
  FileOpen $0 "$INSTDIR\SurgeStudio.exe" a
  IfErrors 0 closed
  MessageBox MB_RETRYCANCEL|MB_ICONEXCLAMATION "Cierra ${APPNAME} para continuar." /SD IDCANCEL IDRETRY check
  Abort
  closed:
  FileClose $0
  ; Actualizacion: fuera el programa anterior (solo si de verdad es nuestra carpeta), nunca los datos.
  IfFileExists "$INSTDIR\SurgeStudio.exe" 0 install
  DetailPrint "Quitando los archivos del programa anterior ($PrevVersion)"
  RMDir /r "$INSTDIR\assets"
  RMDir /r "$INSTDIR\ai_worker"
  RMDir /r "$INSTDIR\licenses"
  Delete "$INSTDIR\*.dll"
  Delete "$INSTDIR\SurgeStudio.exe"
  install:
  SetOutPath "$INSTDIR"
  File /r "${SRCDIR}\*.*"
  WriteUninstaller "$INSTDIR\Desinstalar.exe"
  WriteRegStr HKCU "Software\SURGERAPS\SurgeStudioAI" "InstallDir" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTKEY}" "DisplayName" "${APPNAME}"
  WriteRegStr HKCU "${UNINSTKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${UNINSTKEY}" "Publisher" "${COMPANY}"
  WriteRegStr HKCU "${UNINSTKEY}" "DisplayIcon" "$INSTDIR\SurgeStudio.exe"
  WriteRegStr HKCU "${UNINSTKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${UNINSTKEY}" "UninstallString" '"$INSTDIR\Desinstalar.exe"'
  WriteRegDWORD HKCU "${UNINSTKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${UNINSTKEY}" "NoRepair" 1
  WriteRegStr HKCU "${UNINSTKEY}" "URLInfoAbout" "https://legendcourt.com/surge"
  ${GetSize} "$INSTDIR" "/S=0K" $0 $1 $2
  IntFmt $0 "0x%08X" $0
  WriteRegDWORD HKCU "${UNINSTKEY}" "EstimatedSize" "$0"
  CreateDirectory "$SMPROGRAMS\${APPNAME}"
  CreateShortcut "$SMPROGRAMS\${APPNAME}\${APPNAME}.lnk" "$INSTDIR\SurgeStudio.exe"
  CreateShortcut "$SMPROGRAMS\${APPNAME}\Desinstalar ${APPNAME}.lnk" "$INSTDIR\Desinstalar.exe"
SectionEnd

Section "Acceso directo en el escritorio" SecDesktop
  CreateShortcut "$DESKTOP\${APPNAME}.lnk" "$INSTDIR\SurgeStudio.exe"
SectionEnd

!insertmacro MUI_FUNCTION_DESCRIPTION_BEGIN
  !insertmacro MUI_DESCRIPTION_TEXT ${SecMain} "El programa, sus fuentes, el motor de voz (solo codigo, sin modelos) y las licencias."
  !insertmacro MUI_DESCRIPTION_TEXT ${SecDesktop} "Un icono en el escritorio para abrirlo."
!insertmacro MUI_FUNCTION_DESCRIPTION_END

Section "Uninstall"
  ; Solo la carpeta del programa. Los proyectos (Documentos\SURGE STUDIO AI), los ajustes y los
  ; modelos de voz (%APPDATA%\SURGERAPS\SurgeStudioAI) se conservan.
  Delete "$DESKTOP\${APPNAME}.lnk"
  RMDir /r "$SMPROGRAMS\${APPNAME}"
  RMDir /r "$INSTDIR\assets"
  RMDir /r "$INSTDIR\ai_worker"
  RMDir /r "$INSTDIR\licenses"
  Delete "$INSTDIR\SurgeStudio.exe"
  Delete "$INSTDIR\*.dll"
  Delete "$INSTDIR\LEEME.txt"
  Delete "$INSTDIR\Desinstalar.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKCU "${UNINSTKEY}"
  DeleteRegValue HKCU "Software\SURGERAPS\SurgeStudioAI" "InstallDir"
SectionEnd
