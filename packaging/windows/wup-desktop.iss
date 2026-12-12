; SPDX-License-Identifier: GPL-3.0-or-later
; Copyright (C) 2026 simonn22
; Inno Setup 6 all-in-one installer for WUP Desktop (Windows x64)
; Bundles Qt 6 runtime, ViGEmClient.dll, ViGEmBus driver, Virtual Display Driver (signed),
; and Windows Defender Firewall rule so users need zero manual dependencies.

#ifndef AppVersion
  #define AppVersion "2.0.0"
#endif
#ifndef StageDir
  #define StageDir "..\..\dist\windows-stage"
#endif
#ifndef OutputDir
  #define OutputDir "..\..\dist"
#endif

[Setup]
AppId={{8D6E4A11-4F7E-4A92-9A63-2C1B9F55B0E1}
AppName=WUP Desktop
AppVersion={#AppVersion}
AppPublisher=simonn22
AppPublisherURL=https://github.com/simonn22/wup-desktop
DefaultDirName={autopf}\WUP Desktop
DefaultGroupName=WUP Desktop
LicenseFile=..\..\LICENSE
OutputDir={#OutputDir}
OutputBaseFilename=wup-desktop-{#AppVersion}-windows-x64-setup
Compression=lzma2/ultra64
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=admin
WizardStyle=modern
UninstallDisplayIcon={app}\wup-desktop.exe

[Languages]
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"

[CustomMessages]
spanish.CompCore=WUP Desktop (aplicación principal y librerías Qt 6)
english.CompCore=WUP Desktop (main application and Qt 6 runtime)
spanish.CompVigem=Driver de mando virtual ViGEmBus (Xbox 360 + vibración)
english.CompVigem=ViGEmBus virtual gamepad driver (Xbox 360 + rumble)
spanish.CompVdd=Driver de monitor virtual 854×480 (Virtual Display Driver, firmado)
english.CompVdd=854×480 Virtual Monitor Driver (Virtual Display Driver, signed)
spanish.TaskFirewall=Añadir regla de Firewall de Windows Defender para el GamePad (UDP)
english.TaskFirewall=Add Windows Defender Firewall rule for Wii U GamePad (UDP)
spanish.TaskDesktop=Crear icono en el escritorio
english.TaskDesktop=Create a desktop shortcut
spanish.LaunchApp=Iniciar WUP Desktop al finalizar
english.LaunchApp=Launch WUP Desktop

[Components]
Name: "core"; Description: "{cm:CompCore}"; Types: full compact custom; Flags: fixed
Name: "vigem"; Description: "{cm:CompVigem}"; Types: full
Name: "vdd"; Description: "{cm:CompVdd}"; Types: full

[Tasks]
Name: "firewall"; Description: "{cm:TaskFirewall}"; GroupDescription: "Red / Network:"
Name: "desktopicon"; Description: "{cm:TaskDesktop}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; Main binary + Qt 6 + UCRT64 runtime DLLs + ViGEmClient.dll + config/defaults.json
Source: "{#StageDir}\app\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs; Components: core
Source: "..\..\LICENSE"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "..\..\README.md"; DestDir: "{app}"; Flags: ignoreversion; Components: core
Source: "..\..\README.es.md"; DestDir: "{app}"; Flags: ignoreversion; Components: core

; Bundled drivers (staged into {app}\drivers so they can also be repaired/uninstalled cleanly)
Source: "{#StageDir}\drivers\vigem\*"; DestDir: "{app}\drivers\vigem"; Flags: ignoreversion recursesubdirs skipifsourcedoesntexist; Components: vigem
Source: "{#StageDir}\drivers\vdd\*"; DestDir: "{app}\drivers\vdd"; Flags: ignoreversion recursesubdirs skipifsourcedoesntexist; Components: vdd
Source: "install-vdd.ps1"; DestDir: "{app}\drivers"; Flags: ignoreversion; Components: vdd
Source: "uninstall-vdd.ps1"; DestDir: "{app}\drivers"; Flags: ignoreversion; Components: vdd

[Icons]
Name: "{group}\WUP Desktop"; Filename: "{app}\wup-desktop.exe"
Name: "{group}\Desinstalar WUP Desktop"; Filename: "{uninstallexe}"
Name: "{autodesktop}\WUP Desktop"; Filename: "{app}\wup-desktop.exe"; Tasks: desktopicon

[Run]
; 1. Install ViGEmBus driver silently (skipped if setup exe not staged or already present)
Filename: "{app}\drivers\vigem\ViGEmBus_Setup.exe"; Parameters: "/quiet /norestart"; StatusMsg: "Instalando driver de mando virtual ViGEmBus..."; Flags: runhidden waituntilterminated skipifdoesntexist; Components: vigem

; 2. Install signed Virtual Display Driver (VirtualDrivers/Virtual-Display-Driver)
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\drivers\install-vdd.ps1"" -DriverDir ""{app}\drivers\vdd"""; StatusMsg: "Instalando driver de monitor virtual 854x480..."; Flags: runhidden waituntilterminated; Components: vdd

; 3. Add Windows Defender Firewall rule for GamePad UDP traffic (remove any prior rule first to avoid duplicates)
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=""WUP Desktop (Wii U GamePad)"""; Flags: runhidden waituntilterminated; Tasks: firewall
Filename: "netsh.exe"; Parameters: "advfirewall firewall add rule name=""WUP Desktop (Wii U GamePad)"" dir=in action=allow program=""{app}\wup-desktop.exe"" protocol=UDP enable=yes"; StatusMsg: "Configurando regla de Firewall..."; Flags: runhidden waituntilterminated; Tasks: firewall

; 4. Optional launch after install
Filename: "{app}\wup-desktop.exe"; Description: "{cm:LaunchApp}"; Flags: nowait postinstall skipifsilent

[UninstallRun]
Filename: "netsh.exe"; Parameters: "advfirewall firewall delete rule name=""WUP Desktop (Wii U GamePad)"""; Flags: runhidden; RunOnceId: "RemoveFirewallRule"
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -File ""{app}\drivers\uninstall-vdd.ps1"" -DriverDir ""{app}\drivers\vdd"""; Flags: runhidden waituntilterminated; Components: vdd; RunOnceId: "UninstallVDD"
