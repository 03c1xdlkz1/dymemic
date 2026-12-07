# Dynamic Island Messenger

Windhawk overlay for media controls and Windows notifications. The project
contains a single-file Windhawk mod and an optional packaged notification
companion.

## Requirements

- Windows 10 version 2004 (build 19041) or later, x64.
- Windhawk installed.
- Windows App Installer to install the companion MSIX.
- Notification access must be allowed in the Windows prompt.

## Download and setup

Download `DynamicIslandSetup.exe` from the repository's GitHub Actions
`DynamicIslandSetup` artifact or release asset. Run the installer normally; it
does not launch PowerShell or import a mod into Windhawk.

The setup copies the mod source to
`Documents\DynamicIslandMessenger\DynamicIslandMessenger.wh.cpp` and includes
the companion MSIX. A setup task can optionally add the development
certificate to the current user's Trusted People store. It is self-signed and
intended only for local sideloading; only select that task if you trust this
build. App Installer then opens so you can review and confirm the MSIX
installation.

## Install the Windhawk mod

1. Open Windhawk and choose **Create new mod**.
2. Open `DynamicIslandMessenger.wh.cpp` from the Documents folder, copy all of
   its contents, and paste them into the Windhawk editor.
3. Compile the mod and enable it.
4. Open the installed **Dynamic Island Messenger Companion** from the Start
   menu. Approve Windows notification access when prompted.

Windhawk source installation is manual. The setup does not use an undocumented
Windhawk import mechanism. The mod creates a local named pipe at
`\\.\pipe\DynamicIslandMessenger`; it rejects remote pipe clients and accepts
only bounded UTF-8 percent-encoded notification frames.

## Uninstall

Disable and remove **Dynamic Island Messenger** in Windhawk. Remove
**Dynamic Island Messenger Companion** from **Windows Settings > Apps >
Installed apps**. If you opted to trust the development certificate, remove
the `DynamicIslandMessenger` certificate from the current user's
**Trusted People** certificate store if no longer needed.

## Build from source

On Windows x64, install Rust with the `x86_64-pc-windows-msvc` target, Visual
Studio C++ Build Tools, Windows 10/11 SDK, and Inno Setup 6. Run from the
repository root:

```powershell
powershell -ExecutionPolicy Bypass -File .\companion\packaging\build.ps1
```

The build creates `dist\DynamicIslandSetup.exe`. PowerShell is used only by
this developer/CI build script; it is not started by setup or uninstall. The
build generates a temporary self-signed certificate, signs the MSIX, validates
its package structure, and cryptographically checks its embedded CMS signature
against the temporary signer. It does not assert that the development
certificate chains to a public or trusted CA. The build then deletes the
temporary PFX and private certificate-store entry.

## Project files

- `windhawk/DynamicIslandMessenger.wh.cpp`: Windhawk overlay and GSMTC controls.
- `companion/src/main.rs`: packaged notification listener and pipe client.
- `companion/packaging/AppxManifest.xml`: MSIX identity and capabilities.
- `companion/packaging/build.ps1`: Windows build, package, and signing steps.
- `companion/packaging/installer.iss`: setup UI and file packaging.
