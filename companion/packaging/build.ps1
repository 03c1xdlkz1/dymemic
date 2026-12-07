param(
    [string]$IsccPath = "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe"
)

$ErrorActionPreference = "Stop"
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..\..")).Path
$companionRoot = Join-Path $repoRoot "companion"
$outputRoot = Join-Path $repoRoot "dist"
$packageRoot = Join-Path $outputRoot "msix-stage"
$manifestSource = Join-Path $PSScriptRoot "AppxManifest.xml"
$manifestOutput = Join-Path $packageRoot "AppxManifest.xml"
$verificationRoot = Join-Path $outputRoot "msix-verify-stage"

function Find-SdkTool([string]$name) {
    $command = Get-Command $name -ErrorAction SilentlyContinue
    if ($command) { return $command.Source }
    $sdkRoot = Join-Path ${env:ProgramFiles(x86)} "Windows Kits\10\bin"
    if (Test-Path $sdkRoot) {
        $candidate = Get-ChildItem $sdkRoot -Directory | Sort-Object Name -Descending |
            ForEach-Object { Join-Path $_.FullName "x64\$name" } |
            Where-Object { Test-Path $_ } | Select-Object -First 1
        if ($candidate) { return $candidate }
    }
    throw "Required tool '$name' was not found. Install the Windows 10/11 SDK."
}
if (-not (Get-Command cargo -ErrorAction SilentlyContinue)) {
    throw "Cargo was not found. Install Rust with the x86_64-pc-windows-msvc target."
}
$makeAppx = Find-SdkTool "MakeAppx.exe"
$signTool = Find-SdkTool "SignTool.exe"
if (-not (Test-Path $IsccPath)) {
    throw "Inno Setup 6 compiler not found at '$IsccPath'. Install Inno Setup or pass -IsccPath."
}

New-Item -ItemType Directory -Force -Path $outputRoot | Out-Null
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $packageRoot
Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $verificationRoot
New-Item -ItemType Directory -Force -Path (Join-Path $packageRoot "Assets") | Out-Null

Push-Location $companionRoot
try {
    cargo build --locked --release --target x86_64-pc-windows-msvc
    if ($LASTEXITCODE -ne 0) { throw "Cargo build failed with exit code $LASTEXITCODE." }
} finally {
    Pop-Location
}

Copy-Item (Join-Path $companionRoot "target\x86_64-pc-windows-msvc\release\dynamic-island-companion.exe") `
    (Join-Path $packageRoot "DynamicIslandCompanion.exe")
Copy-Item $manifestSource $manifestOutput

Add-Type -AssemblyName System.Drawing
function New-PackageLogo([string]$path, [int]$size) {
    $bitmap = New-Object System.Drawing.Bitmap($size, $size)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    try {
        $graphics.SmoothingMode = [System.Drawing.Drawing2D.SmoothingMode]::AntiAlias
        $graphics.Clear([System.Drawing.Color]::Transparent)
        $background = New-Object System.Drawing.SolidBrush([System.Drawing.Color]::FromArgb(24, 28, 38))
        $rim = New-Object System.Drawing.Pen([System.Drawing.Color]::FromArgb(220, 245, 250, 255), [Math]::Max(1, $size / 48))
        try {
            $bounds = New-Object System.Drawing.RectangleF(($size * 0.08), ($size * 0.2), ($size * 0.84), ($size * 0.6))
            $pathShape = New-Object System.Drawing.Drawing2D.GraphicsPath
            $diameter = $bounds.Height
            $pathShape.AddArc($bounds.X, $bounds.Y, $diameter, $diameter, 90, 180)
            $pathShape.AddArc(($bounds.Right - $diameter), $bounds.Y, $diameter, $diameter, 270, 180)
            $pathShape.CloseFigure()
            $graphics.FillPath($background, $pathShape)
            $graphics.DrawPath($rim, $pathShape)
            $pathShape.Dispose()
        } finally {
            $background.Dispose()
            $rim.Dispose()
        }
        $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    } finally {
        $graphics.Dispose()
        $bitmap.Dispose()
    }
}

$assets = Join-Path $packageRoot "Assets"
New-PackageLogo (Join-Path $assets "StoreLogo.png") 50
New-PackageLogo (Join-Path $assets "Square150x150Logo.png") 150
New-PackageLogo (Join-Path $assets "Square44x44Logo.png") 44

$certificate = New-SelfSignedCertificate `
    -Type CodeSigningCert `
    -Subject "CN=DynamicIslandMessenger" `
    -CertStoreLocation "Cert:\CurrentUser\My" `
    -KeyExportPolicy Exportable `
    -HashAlgorithm SHA256
$passwordText = [Guid]::NewGuid().ToString("N")
$password = ConvertTo-SecureString -String $passwordText -AsPlainText -Force
$pfxPath = Join-Path $outputRoot "signing-temp.pfx"
$cerPath = Join-Path $outputRoot "DynamicIslandMessenger.cer"
$msixPath = Join-Path $outputRoot "DynamicIslandCompanion.msix"
$setupPath = Join-Path $outputRoot "DynamicIslandSetup.exe"
$certificateStorePath = "Cert:\CurrentUser\My\$($certificate.Thumbprint)"

try {
    Export-PfxCertificate -Cert $certificate -FilePath $pfxPath -Password $password | Out-Null
    Export-Certificate -Cert $certificate -FilePath $cerPath | Out-Null
    Write-Host "Packaging MSIX..."
    & $makeAppx pack /d $packageRoot /p $msixPath /o
    if ($LASTEXITCODE -ne 0) { throw "MakeAppx failed with exit code $LASTEXITCODE." }
    Write-Host "Signing MSIX..."
    & $signTool sign /fd SHA256 /f $pfxPath /p $passwordText $msixPath
    if ($LASTEXITCODE -ne 0) { throw "SignTool failed with exit code $LASTEXITCODE." }

    Write-Host "Validating signed MSIX structure..."
    & $makeAppx unpack /p $msixPath /d $verificationRoot
    if ($LASTEXITCODE -ne 0) { throw "MakeAppx unpack validation failed with exit code $LASTEXITCODE." }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    Add-Type -AssemblyName System.Security
    $archive = [System.IO.Compression.ZipFile]::OpenRead($msixPath)
    try {
        $signatureEntry = $archive.GetEntry("AppxSignature.p7x")
        if (-not $signatureEntry) { throw "Signed MSIX is missing AppxSignature.p7x." }
        $signatureStream = $signatureEntry.Open()
        $signatureBuffer = New-Object System.IO.MemoryStream
        try {
            $signatureStream.CopyTo($signatureBuffer)
            [byte[]]$signatureBytes = $signatureBuffer.ToArray()
        } finally {
            $signatureStream.Dispose()
            $signatureBuffer.Dispose()
        }
    } finally {
        $archive.Dispose()
    }

    if ($signatureBytes.Length -le 4 -or
        $signatureBytes[0] -ne 0x50 -or $signatureBytes[1] -ne 0x4B -or
        $signatureBytes[2] -ne 0x43 -or $signatureBytes[3] -ne 0x58) {
        throw "MSIX signature has an invalid PKCX header."
    }
    [byte[]]$cmsBytes = $signatureBytes[4..($signatureBytes.Length - 1)]
    $signedCms = New-Object System.Security.Cryptography.Pkcs.SignedCms
    $signedCms.Decode($cmsBytes)
    $signedCms.CheckSignature($true)
    $matchingSigner = $false
    foreach ($signerInfo in $signedCms.SignerInfos) {
        if ($signerInfo.Certificate -and
            $signerInfo.Certificate.Thumbprint -eq $certificate.Thumbprint) {
            $matchingSigner = $true
        }
    }
    if (-not $matchingSigner) {
        throw "MSIX signature does not match the temporary signing certificate."
    }
    Write-Host "Verified the MSIX CMS signature and temporary signing certificate."

    Write-Host "Building setup executable..."
    & $IsccPath "/DRepoRoot=$repoRoot" "/DOutputRoot=$outputRoot" `
        (Join-Path $PSScriptRoot "installer.iss")
    if ($LASTEXITCODE -ne 0) { throw "Inno Setup failed with exit code $LASTEXITCODE." }
    Write-Host "Created $setupPath"
} finally {
    Remove-Item -Force -ErrorAction SilentlyContinue $pfxPath
    Remove-Item -Force -ErrorAction SilentlyContinue $certificateStorePath
    Remove-Item -Force -ErrorAction SilentlyContinue $cerPath
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $verificationRoot
}
