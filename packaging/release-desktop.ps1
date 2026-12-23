# Repackage the current desktop sources with the identical upstream 1.3.0 native runtime.
# Does not start the downloaded launcher or need nested WSL in CI.
param(
    [Parameter(Mandatory = $true)][string]$Project,
    [Parameter(Mandatory = $true)][string]$Out,
    [Parameter(Mandatory = $true)][string]$Work
)
$ErrorActionPreference = 'Stop'
$Project = (Resolve-Path $Project).Path
$upstream = 'https://github.com/bryanmario/q2-emulator/releases/download/v1.3.0/Q2Emulator.exe'
$expected = 'b6fcca53e7fa80ac3fc5338c0949aad2c8e5908eb9006c27e69fc181efc688da'
New-Item -ItemType Directory -Force $Out, $Work | Out-Null
$Out = (Resolve-Path $Out).Path
$Work = (Resolve-Path $Work).Path
Add-Type -AssemblyName System.IO.Compression
Add-Type -AssemblyName System.IO.Compression.FileSystem

function Save-Resource([Reflection.Assembly]$Assembly, [string]$Name, [string]$Path) {
    $stream = $Assembly.GetManifestResourceStream($Name)
    if ($null -eq $stream) { throw "Missing embedded resource: $Name" }
    try {
        $dest = [IO.File]::Create($Path)
        try { $stream.CopyTo($dest) } finally { $dest.Dispose() }
    } finally { $stream.Dispose() }
}

$original = Join-Path $Work 'upstream.exe'
Invoke-WebRequest -UseBasicParsing $upstream -OutFile $original
if ((Get-FileHash $original -Algorithm SHA256).Hash.ToLowerInvariant() -ne $expected) {
    throw 'Upstream runtime checksum mismatch'
}
# Read manifest resources without running the upstream executable.
$assembly = [Reflection.Assembly]::ReflectionOnlyLoadFrom($original)
$linux = Join-Path $Work 'linux.tar.gz'
$oldZip = Join-Path $Work 'upstream-app.zip'
Save-Resource $assembly 'linux.tar.gz' $linux
Save-Resource $assembly 'app.zip' $oldZip
$originalApp = Join-Path $Work 'upstream-app'
[IO.Compression.ZipFile]::ExtractToDirectory($oldZip, $originalApp)
if (-not (Test-Path "$originalApp\bin\qemu-mipsel-static" -PathType Leaf)) {
    throw 'Upstream QEMU binary missing'
}
if (-not (Test-Path "$originalApp\bin\count\q2count-run" -PathType Leaf)) {
    throw 'Upstream measuring mode binary missing'
}
# The rootfs, engine and prebuilt shim match the upstream 1.3.0 sources.
$shimHash = (Get-Content "$Project\emulator\libq2emu.so.sha256" -Raw).Trim().ToLowerInvariant()
if ((Get-FileHash "$Project\emulator\shim.c" -Algorithm SHA256).Hash.ToLowerInvariant() -ne $shimHash) {
    throw 'Prebuilt shim does not match shim.c'
}

$app = Join-Path $Work 'app'
New-Item -ItemType Directory -Force "$app\emulator" | Out-Null
Copy-Item -Recurse "$originalApp\bin" "$app\bin"
Copy-Item "$Project\emulator\*.py", "$Project\emulator\shim.c", "$Project\emulator\libq2emu.so", "$Project\emulator\libq2emu.so.sha256", "$Project\emulator\icon.png", "$Project\emulator\q2-face.png", "$Project\emulator\q2emulator.desktop" "$app\emulator"
(Get-Content "$Project\packaging\desktop-release.json" -Raw | ConvertFrom-Json).version | Set-Content "$app\emulator\version.txt" -Encoding ascii   # emulator/updates.py
Copy-Item "$Project\LICENSE", "$Project\packaging\install.sh", "$Project\docs\THIRD-PARTY.md" $app
$hashes = Get-ChildItem $app -Recurse -File | Sort-Object FullName | ForEach-Object { (Get-FileHash $_.FullName -Algorithm SHA256).Hash }
$sha = [Security.Cryptography.SHA256]::Create()
$version = ([BitConverter]::ToString($sha.ComputeHash([Text.Encoding]::ASCII.GetBytes($hashes -join ''))) -replace '-', '').Substring(0, 16).ToLowerInvariant()
$versionFile = Join-Path $Work 'version.txt'
Set-Content $versionFile $version -Encoding ascii
$appZip = Join-Path $Work 'app.zip'
[IO.Compression.ZipFile]::CreateFromDirectory($app, $appZip)

$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
$exe = Join-Path $Out 'Q2Emulator.exe'
& $csc /nologo /target:winexe /optimize+ "/out:$exe" "/win32icon:$Project\packaging\icon.ico" /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.IO.Compression.dll /r:System.IO.Compression.FileSystem.dll "/resource:$linux,linux.tar.gz" "/resource:$appZip,app.zip" "/resource:$versionFile,version.txt" "$Project\packaging\launcher.cs"
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $exe -PathType Leaf)) { throw 'Launcher compilation failed' }

# Inspect the new launcher without starting WSL; verify embedded app files against source.
# Load the freshly compiled launcher into a separate context. Both launchers
# have the same assembly identity; reflection-only LoadFrom may reuse the old one.
# Loading bytes from our own compiled output does not invoke its entry point.
$built = [Reflection.Assembly]::Load([IO.File]::ReadAllBytes($exe))
$verifiedZip = Join-Path $Work 'verify-app.zip'
$verifiedLinux = Join-Path $Work 'verify-linux.tar.gz'
$verifiedVersion = Join-Path $Work 'verify-version.txt'
Save-Resource $built 'app.zip' $verifiedZip
Save-Resource $built 'linux.tar.gz' $verifiedLinux
Save-Resource $built 'version.txt' $verifiedVersion
foreach ($pair in @(@($appZip,$verifiedZip), @($linux,$verifiedLinux), @($versionFile,$verifiedVersion))) {
    if ((Get-FileHash $pair[0]).Hash -ne (Get-FileHash $pair[1]).Hash) { throw 'Embedded payload verification failed' }
}
$verifiedApp = Join-Path $Work 'verified-app'
[IO.Compression.ZipFile]::ExtractToDirectory($verifiedZip, $verifiedApp)
foreach ($name in @('simulator_device.py','device_view.py','emulator_gui.py','updates.py','q2-face.png','libq2emu.so')) {
    if ((Get-FileHash "$Project\emulator\$name").Hash -ne (Get-FileHash "$verifiedApp\emulator\$name").Hash) {
        throw "Packaged file mismatch: $name"
    }
}
if ((Get-Content "$verifiedApp\emulator\version.txt" -Raw).Trim() -ne (Get-Content "$Project\packaging\desktop-release.json" -Raw | ConvertFrom-Json).version) { throw 'Packaged version mismatch' }
if ((Get-FileHash "$originalApp\bin\qemu-mipsel-static").Hash -ne (Get-FileHash "$verifiedApp\bin\qemu-mipsel-static").Hash) {
    throw 'Packaged QEMU mismatch'
}
$digest = (Get-FileHash $exe -Algorithm SHA256).Hash.ToLowerInvariant()
Set-Content (Join-Path $Out 'SHA256SUMS.txt') "$digest  Q2Emulator.exe" -Encoding ascii
Write-Host "Validated launcher with embedded app version $version"
