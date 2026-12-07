#define AppName "Dynamic Island Messenger"
#define AppVersion "1.0.0"

[Setup]
AppId={{61D32E05-4C5B-4E0C-99DD-86C1D3950B83}}
AppName={#AppName}
AppVersion={#AppVersion}
DefaultDirName={localappdata}\DynamicIslandMessenger
DefaultGroupName={#AppName}
OutputDir={#OutputRoot}
OutputBaseFilename=DynamicIslandSetup
ArchitecturesInstallIn64BitMode=x64
PrivilegesRequired=lowest
WizardStyle=modern
Uninstallable=yes

[Files]
Source: "{#OutputRoot}\DynamicIslandCompanion.msix"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#OutputRoot}\DynamicIslandMessenger.cer"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#RepoRoot}\windhawk\DynamicIslandMessenger.wh.cpp"; DestDir: "{userdocs}\DynamicIslandMessenger"; Flags: ignoreversion

[Icons]
Name: "{group}\Windhawk mod source"; Filename: "{userdocs}\DynamicIslandMessenger\DynamicIslandMessenger.wh.cpp"
Name: "{autodesktop}\Windhawk mod source"; Filename: "{userdocs}\DynamicIslandMessenger\DynamicIslandMessenger.wh.cpp"

[Run]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -Command ""Import-Certificate -FilePath '{app}\DynamicIslandMessenger.cer' -CertStoreLocation 'Cert:\CurrentUser\TrustedPeople' | Out-Null; Add-AppxPackage -Path '{app}\DynamicIslandCompanion.msix'; $package = Get-AppxPackage -Name 'DynamicIslandMessenger.Companion'; if ($package) {{ Start-Process explorer.exe -ArgumentList ('shell:AppsFolder\' + $package.PackageFamilyName + '!App') }}"""; Flags: postinstall waituntilterminated; StatusMsg: "Installing the notification companion..."
Filename: "explorer.exe"; Parameters: """{userdocs}\DynamicIslandMessenger"""; Description: "Open the Windhawk mod source folder"; Flags: postinstall shellexec skipifsilent

[UninstallRun]
Filename: "powershell.exe"; Parameters: "-NoProfile -ExecutionPolicy Bypass -Command ""$package = Get-AppxPackage -Name 'DynamicIslandMessenger.Companion'; if ($package) {{ Remove-AppxPackage -Package $package.PackageFullName }}"""; Flags: runhidden waituntilterminated