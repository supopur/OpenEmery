Unicode true
RequestExecutionLevel user
ManifestDPIAware true
SetCompressor /SOLID lzma
!include "MUI2.nsh"
!include "x64.nsh"
!include "WinVer.nsh"
!include "FileFunc.nsh"
!include "nsDialogs.nsh"

Name "OpenEmery"
OutFile "${OUTPUT}"
InstallDir "$LOCALAPPDATA\Programs\OpenEmery"
!define UNINSTALL "Software\Microsoft\Windows\CurrentVersion\Uninstall"
!define APPKEY "${UNINSTALL}\OpenEmery"
!define MENU "UI\Game\MainMenu\mainmenu.xml"
Var GameDir
Var GameField
!ifdef EDITOR
Var EditorCheckbox
Var InstallEditor
!endif
VIProductVersion "${NUMERIC_VERSION}"
VIAddVersionKey "CompanyName" "OpenEmery contributors"
VIAddVersionKey "FileDescription" "OpenEmery Setup"
VIAddVersionKey "ProductName" "OpenEmery"
VIAddVersionKey "ProductVersion" "${VERSION}"
VIAddVersionKey "FileVersion" "${VERSION}"
VIAddVersionKey "LegalCopyright" "OpenEmery contributors"

!define MUI_WELCOMEPAGE_TITLE "OpenEmery Developer Preview"
!define MUI_WELCOMEPAGE_TEXT "Version ${VERSION} for Windows x64$\r$\n$\r$\nSetup installs OpenEmery for your account and adds it to the Start menu.$\r$\n$\r$\nHave your copy of Emergency 4 or 911: First Responders installed before continuing. Setup will ask you to confirm its location.$\r$\n$\r$\nFor multiplayer, use the same build and game files on a trusted network."
!insertmacro MUI_PAGE_WELCOME
Page custom GamePage ConfirmGame
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_RUN "$INSTDIR\oe-game.exe"
!define MUI_FINISHPAGE_RUN_TEXT "Play OpenEmery"
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_LANGUAGE "English"

; Check the same menu file as oe-game. Accept both the installation and Data itself.
Function CheckGame
  ${If} $GameDir != ""
  ${AndIfNot} ${FileExists} "$GameDir\Data\${MENU}"
  ${AndIfNot} ${FileExists} "$GameDir\${MENU}"
    StrCpy $GameDir ""
  ${EndIf}
FunctionEnd

!macro TryFolder path
  StrCpy $GameDir "${path}"
  Call CheckGame
  ${If} $GameDir != ""
    Return
  ${EndIf}
!macroend

; Steam and other installers can register an InstallLocation on any drive.
!macro CheckInstalls root
  StrCpy $0 0
  ${Do}
    EnumRegKey $1 ${root} "${UNINSTALL}" $0
    ${If} $1 == ""
      ${ExitDo}
    ${EndIf}
    IntOp $0 $0 + 1
    ReadRegStr $2 ${root} "${UNINSTALL}\$1" "InstallLocation"
    !insertmacro TryFolder "$2"
  ${Loop}
!macroend

Function DetectGame
  ReadRegStr $0 HKCU "${APPKEY}" "GameDirectory"
  !insertmacro TryFolder "$0"
  !insertmacro CheckInstalls HKCU
  !insertmacro CheckInstalls HKLM
  SetRegView 32
  !insertmacro CheckInstalls HKLM
  ReadRegStr $0 HKCU "Software\Valve\Steam" "SteamPath"
  ${If} $0 != ""
    !insertmacro TryFolder "$0\steamapps\common\911 - First Responders"
    !insertmacro TryFolder "$0\steamapps\common\Emergency 4 Deluxe"
  ${EndIf}
  !insertmacro TryFolder "$PROGRAMFILES32\sixteen tons entertainment\Emergency 4"
  !insertmacro TryFolder "$DOCUMENTS\911 - First Responders"
  !insertmacro TryFolder "$DOCUMENTS\Emergency 4"
FunctionEnd

Function .onInit
  ${IfNot} ${RunningX64}
  ${OrIfNot} ${AtLeastWin10}
    MessageBox MB_OK|MB_ICONSTOP "OpenEmery requires 64-bit Windows 10 or later." /SD IDOK
    Abort
  ${EndIf}
  SetRegView 64
  ${GetParameters} $0
!ifdef EDITOR
  StrCpy $InstallEditor ${BST_CHECKED}
  ${GetOptions} $0 "/NOEDITOR" $1
  ${IfNot} ${Errors}
    StrCpy $InstallEditor ${BST_UNCHECKED}
  ${EndIf}
!endif
  ${GetOptions} $0 "/GAME=" $GameDir
  ${If} ${Errors}
    Call DetectGame
    SetRegView 64
  ${Else}
    Call CheckGame
  ${EndIf}
  ${If} ${Silent}
  ${AndIf} $GameDir == ""
    SetErrorLevel 2
    Abort
  ${EndIf}
FunctionEnd

Function GamePage
  !insertmacro MUI_HEADER_TEXT "Find your game" "Choose the files OpenEmery will use."
  nsDialogs::Create 1018
  Pop $0
  ${If} $0 == error
    Abort
  ${EndIf}
  ${NSD_CreateLabel} 0 0 100% 30u "Select your Emergency 4 or 911: First Responders installation, or its Data folder. If setup found a copy, check that it is the one you want to play."
  Pop $0
  ${NSD_CreateDirRequest} 0 36u 78% 14u "$GameDir"
  Pop $GameField
  ${NSD_CreateBrowseButton} 80% 35u 20% 16u "Browse..."
  Pop $0
  ${NSD_OnClick} $0 BrowseGame
  ${NSD_CreateLabel} 0 65u 100% 28u "Setup leaves the original game and mods in place. OpenEmery will be installed separately in $INSTDIR."
  Pop $0
!ifdef EDITOR
  ${NSD_CreateCheckBox} 0 100u 100% 18u "Install OpenEmery Editor and add it to the Start menu"
  Pop $EditorCheckbox
  ${NSD_SetState} $EditorCheckbox $InstallEditor
!endif
  nsDialogs::Show
FunctionEnd

Function BrowseGame
  Pop $0
  ${NSD_GetText} $GameField $0
  nsDialogs::SelectFolderDialog "Select your Emergency 4 or 911: First Responders folder" "$0"
  Pop $0
  ${If} $0 != error
    ${NSD_SetText} $GameField "$0"
  ${EndIf}
FunctionEnd

Function ConfirmGame
  ${NSD_GetText} $GameField $GameDir
!ifdef EDITOR
  ${NSD_GetState} $EditorCheckbox $InstallEditor
!endif
  Call CheckGame
  ${If} $GameDir == ""
    MessageBox MB_OK|MB_ICONEXCLAMATION "Could not find the game's main menu. Choose the folder containing Data or the Data folder itself."
    Abort
  ${EndIf}
FunctionEnd

!macro RemoveEditor
  ClearErrors
  Delete "$INSTDIR\oe-editor.exe"
  ${If} ${Errors}
    MessageBox MB_OK|MB_ICONSTOP "Close OpenEmery Editor and try again." /SD IDOK
    Abort
  ${EndIf}
  Delete "$SMPROGRAMS\OpenEmery Editor.lnk"
!macroend

Section "OpenEmery"
  SetRegView 64
  SetOutPath "$INSTDIR"
  File "/oname=oe-game.exe" "${GAME}"
  File "/oname=oe-bugsquasher.exe" "${SQUASHER}"
!ifdef EDITOR
  ${If} $InstallEditor == ${BST_CHECKED}
    File "/oname=oe-editor.exe" "${EDITOR}"
    CreateShortcut "$SMPROGRAMS\OpenEmery Editor.lnk" "$INSTDIR\oe-editor.exe"
  ${Else}
    ; Re-running setup with the box cleared removes the previous editor.
    !insertmacro RemoveEditor
  ${EndIf}
!endif
!ifdef ONLINE
  File "/oname=oe-online.exe" "${ONLINE}"
  File "/oname=OnlineNotices.txt" "${ONLINE_NOTICES}"
!endif
  File "/oname=LICENSE.txt" "..\..\LICENSE"
  File "/oname=ThirdParty.txt" "${NOTICES}"
  File "ReadMe.txt"
  ; The engine's own data (D-123), found beside oe-game. Cleared first: an update may drop files.
  RMDir /r "$INSTDIR\engine"
  SetOutPath "$INSTDIR\engine"
  File /r "${ENGINE}\*.*"
  RMDir /r "$INSTDIR\modsdk"
  SetOutPath "$INSTDIR\modsdk"
  File "${MODTOOLS}\compile_mod_shaders.py"
  File "${MODTOOLS}\compile_shaders.py"
  File "${GRAPHICSDOC}"
  SetOutPath "$INSTDIR\modsdk\shaders"
  File /r "${SHADERS}\*.*"
  SetOutPath "$INSTDIR\modsdk\shaders\oe\render" ; included by the shaders, shared with C++
  File "${MODTOOLS}\..\src\render\include\oe\render\ray_shared.h"
  ; The header some shaders include, where compile_shaders.py looks for it.
  SetOutPath "$INSTDIR\modsdk\shaders\oe\render"
  File "${SHADERS}\..\..\render\include\oe\render\ray_shared.h"
  SetOutPath "$INSTDIR" ; also the shortcuts' working directory
  WriteUninstaller "$INSTDIR\Uninstall.exe"
  CreateShortcut "$SMPROGRAMS\OpenEmery.lnk" "$INSTDIR\oe-game.exe"
  WriteRegStr HKCU "${APPKEY}" "DisplayName" "OpenEmery"
  WriteRegStr HKCU "${APPKEY}" "DisplayVersion" "${VERSION}"
  WriteRegStr HKCU "${APPKEY}" "Publisher" "OpenEmery contributors"
  WriteRegStr HKCU "${APPKEY}" "InstallLocation" "$INSTDIR"
  WriteRegStr HKCU "${APPKEY}" "GameDirectory" "$GameDir"
  WriteRegStr HKCU "${APPKEY}" "DisplayIcon" "$INSTDIR\oe-game.exe"
  WriteRegStr HKCU "${APPKEY}" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKCU "${APPKEY}" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKCU "${APPKEY}" "NoModify" 1
  WriteRegDWORD HKCU "${APPKEY}" "NoRepair" 1
SectionEnd

Section "Uninstall"
  SetRegView 64
  !insertmacro RemoveEditor
  ClearErrors
  Delete "$INSTDIR\oe-game.exe"
  IfErrors 0 +3
    MessageBox MB_OK|MB_ICONSTOP "Close OpenEmery and run the uninstaller again." /SD IDOK
    Abort
  Delete "$SMPROGRAMS\OpenEmery.lnk"
  Delete "$INSTDIR\oe-online.exe"
  Delete "$INSTDIR\oe-bugsquasher.exe"
  Delete "$INSTDIR\OnlineNotices.txt"
  Delete "$INSTDIR\ReadMe.txt"
  Delete "$INSTDIR\LICENSE.txt"
  Delete "$INSTDIR\ThirdParty.txt"
  RMDir /r "$INSTDIR\engine"
  RMDir /r "$INSTDIR\modsdk"
  Delete "$INSTDIR\Uninstall.exe"
  RMDir "$INSTDIR"
  DeleteRegKey HKCU "${APPKEY}"
SectionEnd
