# Dynamic Island Messenger

Windows overlay mod for Windhawk with GSMTC media controls and an optional MSIX
companion for Windows notifications.

## Build the installer

Build on Windows 10/11 x64. Install Rust with the `x86_64-pc-windows-msvc`
target, Visual Studio C++ Build Tools, Windows 10/11 SDK, and Inno Setup 6.
From the repository root, run PowerShell:

```powershell
powershell -ExecutionPolicy Bypass -File .\companion\packaging\build.ps1
```

The build produces `dist\DynamicIslandSetup.exe`. It signs the MSIX with a
local self-signed development certificate, installs the companion, and places
the Windhawk source in Documents. This certificate is for local sideloading,
not public distribution.

## Install the Windhawk mod

After setup, open Windhawk, create a new mod, and paste the contents of
`Documents\DynamicIslandMessenger\DynamicIslandMessenger.wh.cpp` into its
editor. Compile and enable it. The installer cannot silently import source
through Windhawk's UI, so this step is manual.

The companion requests notification access from Windows and sends notification
text to the mod over `\\.\pipe\DynamicIslandMessenger`. Keep the companion
running; it is launched after installation and can also be started from the
Start menu. Media control runs directly in the Windhawk mod.

## Files

- `windhawk/DynamicIslandMessenger.wh.cpp`: Windhawk overlay source.
- `companion/src/main.rs`: packaged notification listener and pipe client.
- `companion/packaging/AppxManifest.xml`: MSIX identity and capabilities.
- `companion/packaging/build.ps1`: builds, signs, and invokes Inno Setup.