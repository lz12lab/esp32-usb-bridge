Unicode true
!include "MUI2.nsh"
!include "LogicLib.nsh"
!include "x64.nsh"
!include "WinVer.nsh"

Name "Lz12 USB Bridge"
Icon "../App/Assets/brand.ico"
UninstallIcon "../App/Assets/brand.ico"
!define MUI_ICON "../App/Assets/brand.ico"
!define MUI_UNICON "../App/Assets/brand.ico"
OutFile "../Lz12-USB-Bridge-0.4.3-Setup-x64.exe"
InstallDir "$PROGRAMFILES64\UsbBridge"
RequestExecutionLevel admin
SetCompressor /SOLID lzma
SetCompressorDictSize 16
CRCCheck on
ShowInstDetails show
ShowUninstDetails show
VIProductVersion "0.4.3.0"
VIAddVersionKey /LANG=2052 "CompanyName" "略知一二科技工作室"
VIAddVersionKey /LANG=2052 "ProductName" "Lz12 USB Bridge"
VIAddVersionKey /LANG=2052 "FileDescription" "Lz12 USB Bridge 离线安装程序"
VIAddVersionKey /LANG=2052 "FileVersion" "0.4.3"
VIAddVersionKey /LANG=2052 "LegalCopyright" "略知一二科技工作室"

!define MUI_WELCOMEPAGE_TITLE "安装 Lz12 USB Bridge"
!define MUI_WELCOMEPAGE_TEXT "自动安装 Windows 客户端、后台服务和 USB 驱动。$\r$\n$\r$\n安装完成后，搜索局域网设备，选择后短按 ESP32 的 BOOT 即可确认连接。无需解压或手动运行脚本。$\r$\n$\r$\n略知一二科技工作室$\r$\n$\r$\n如果 Windows 要求重启，安装结束时会提示。"
!define MUI_PAGE_CUSTOMFUNCTION_SHOW WelcomeShow
!insertmacro MUI_PAGE_WELCOME
!insertmacro MUI_PAGE_INSTFILES
!define MUI_FINISHPAGE_TITLE "安装完成"
!define MUI_FINISHPAGE_TEXT "客户端和后台服务已安装。$\r$\n$\r$\n打开 Lz12 USB Bridge，搜索局域网设备，选择后按提示短按 BOOT 确认。"
!define MUI_FINISHPAGE_RUN
!define MUI_FINISHPAGE_RUN_TEXT "打开 Lz12 USB Bridge"
!define MUI_FINISHPAGE_RUN_FUNCTION LaunchClient
!insertmacro MUI_PAGE_FINISH
!insertmacro MUI_UNPAGE_CONFIRM
!insertmacro MUI_UNPAGE_INSTFILES
!insertmacro MUI_UNPAGE_FINISH
!insertmacro MUI_LANGUAGE "SimpChinese"

Var Mutex
Var NativePowerShell
!macro Init
  ${IfNot} ${RunningX64}
    MessageBox MB_ICONSTOP "需要 Windows 10/11 x64。"
    Quit
  ${EndIf}
  ${IfNot} ${AtLeastWin10}
    MessageBox MB_ICONSTOP "需要 Windows 10/11 x64。"
    Quit
  ${EndIf}
  ReadEnvStr $0 PROCESSOR_ARCHITEW6432
  ${If} $0 == "ARM64"
    MessageBox MB_ICONSTOP "此安装包适用于 x64 电脑，不支持 ARM64 驱动。"
    Quit
  ${EndIf}
  System::Call 'kernel32::CreateMutexW(p 0, i 0, w "Global\Lz12UsbBridgeSetup") p.r9 ?e'
  Pop $0
  StrCpy $Mutex $9
  ${If} $Mutex == 0
  ${OrIf} $0 == 183
    MessageBox MB_ICONSTOP "另一个安装或卸载程序正在运行，请等待完成后重试。"
    Quit
  ${EndIf}
  StrCpy $INSTDIR "$PROGRAMFILES64\UsbBridge"
  SetRegView 64
  SetShellVarContext all
  ; nsExec launches on another thread: a thread-local WOW64 toggle cannot
  ; select its child architecture. Use the explicit native-system alias.
  !if ${NSIS_PTR_SIZE} > 4
    StrCpy $NativePowerShell "$WINDIR\System32\WindowsPowerShell\v1.0\powershell.exe"
  !else
    StrCpy $NativePowerShell "$WINDIR\Sysnative\WindowsPowerShell\v1.0\powershell.exe"
  !endif
  nsExec::ExecToStack '"$NativePowerShell" -NoLogo -NoProfile -NonInteractive -Command "if ([Environment]::Is64BitProcess) { exit 0 } else { exit 64 }"'
  Pop $0
  Pop $1
  ${If} $0 != 0
    MessageBox MB_ICONSTOP "无法启动 64 位 Windows PowerShell，安装/卸载尚未执行。$\r$\n退出码：$0$\r$\n$1"
    SetErrorLevel 1
    Quit
  ${EndIf}
!macroend
Function .onInit
  !insertmacro Init
FunctionEnd
Function un.onInit
  !insertmacro Init
FunctionEnd
Function WelcomeShow
  GetDlgItem $0 $HWNDPARENT 1
  SendMessage $0 ${WM_SETTEXT} 0 "STR:安装"
FunctionEnd
Function LaunchClient
  ; Use the existing interactive Explorer shell instead of starting the tray
  ; directly as a child of the elevated setup process.
  ExecShell "open" "$WINDIR\explorer.exe" '"$INSTDIR\UsbBridge.exe"'
FunctionEnd

Section "Install"
  InitPluginsDir
  SetOutPath "$PLUGINSDIR\payload"
  File /r "payload/*"
  WriteUninstaller "$PLUGINSDIR\payload\Uninstall.exe"
  DetailPrint "正在验证并安装客户端与 USB 驱动，请稍候…"
  nsExec::ExecToStack '"$NativePowerShell" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$PLUGINSDIR\payload\setup-actions.ps1" -Action Install -Payload "$PLUGINSDIR\payload"'
  Pop $0
  Pop $1
  DetailPrint "$1"
  ${If} $0 == 3010
    SetRebootFlag true
    SetErrorLevel 3010
  ${ElseIf} $0 != 0
    MessageBox MB_ICONSTOP "安装未完成。$\r$\n$\r$\n$1$\r$\n$\r$\n详细日志：$APPDATA\UsbBridge\SetupLogs\latest.log"
    SetErrorLevel 1
    Abort
  ${EndIf}
  CreateDirectory "$SMPROGRAMS\Lz12 USB Bridge"
  CreateShortcut "$SMPROGRAMS\Lz12 USB Bridge\Lz12 USB Bridge.lnk" "$INSTDIR\UsbBridge.exe"
  CreateShortcut "$SMPROGRAMS\Lz12 USB Bridge\卸载.lnk" "$INSTDIR\Uninstall.exe"
  CreateShortcut "$DESKTOP\Lz12 USB Bridge.lnk" "$INSTDIR\UsbBridge.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "DisplayName" "Lz12 USB Bridge"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "DisplayVersion" "0.4.3"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "Publisher" "略知一二科技工作室"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "InstallLocation" "$INSTDIR"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "DisplayIcon" "$INSTDIR\UsbBridge.exe"
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "UninstallString" '"$INSTDIR\Uninstall.exe"'
  WriteRegStr HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "QuietUninstallString" '"$INSTDIR\Uninstall.exe" /S'
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "NoModify" 1
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "NoRepair" 1
  WriteRegDWORD HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge" "EstimatedSize" 120000
SectionEnd

Section "Uninstall"
  nsExec::ExecToStack '"$NativePowerShell" -NoLogo -NoProfile -NonInteractive -ExecutionPolicy Bypass -File "$INSTDIR\Installer\setup-actions.ps1" -Action Remove'
  Pop $0
  Pop $1
  DetailPrint "$1"
  ${If} $0 != 0
    MessageBox MB_ICONSTOP "无法停止或移除后台服务，卸载已停止。$\r$\n$1$\r$\n请查看 $APPDATA\UsbBridge\SetupLogs\latest.log"
    SetErrorLevel 1
    Abort
  ${EndIf}
  Delete "$DESKTOP\Lz12 USB Bridge.lnk"
  RMDir /r "$SMPROGRAMS\Lz12 USB Bridge"
  DeleteRegKey HKLM "Software\Microsoft\Windows\CurrentVersion\Uninstall\Lz12UsbBridge"
  RMDir /r "$INSTDIR"
  ; Pairing/settings and shared USBip drivers deliberately remain installed.
SectionEnd
