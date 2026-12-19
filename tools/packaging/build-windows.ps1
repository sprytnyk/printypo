$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$build = Resolve-Path build/windows
$stage = "$build/Printypo"
$archive = "$build/$env:NAME.zip"
cmake --install $build --config Release --prefix $stage
windeployqt --release --no-compiler-runtime "$stage/Printypo.exe"
Copy-Item LICENSE "$stage/Printypo-LICENSE.txt"
Copy-Item resources/menu-icons/LICENSE.txt "$stage/Phosphor-LICENSE.txt"
Copy-Item resources/qt/*.txt $stage
Copy-Item "$env:DEPS/share/lcms/copyright" "$stage/LittleCMS-LICENSE.txt"
Copy-Item "$env:DEPS/share/zlib/copyright" "$stage/zlib-LICENSE.txt"
Compress-Archive -Path $stage -DestinationPath $archive

$destination = "$env:RUNNER_TEMP/Printypo test"
Expand-Archive -LiteralPath $archive -DestinationPath $destination
$app = "$destination/Printypo"
foreach ($file in 'Printypo.exe', 'platforms/qwindows.dll', 'imageformats/qjpeg.dll',
                  'msvcp140.dll', 'vcruntime140.dll', 'LittleCMS-LICENSE.txt', 'zlib-LICENSE.txt',
                  'Qt-NOTICE.txt', 'LGPL-3.0.txt', 'GPL-3.0.txt') {
    if (!(Get-Item "$app/$file").Length) { throw "Empty file in archive: $file" }
}

foreach ($binary in Get-ChildItem $app -Recurse -File -Include *.exe, *.dll) {
    $reader = [System.Reflection.PortableExecutable.PEReader]::new($binary.OpenRead())
    try {
        if ($reader.PEHeaders.CoffHeader.Machine -ne 'Amd64') {
            throw "Expected x64: $binary"
        }
    } finally {
        $reader.Dispose()
    }
}

$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$env:PRINTYPO_NO_SETTINGS = '1'
$env:PRINTYPO_NO_RECOVERY = '1'
$env:PRINTYPO_NO_UPDATE_CHECK = '1'

function Invoke-PrintypoProbe {
    $output = "$destination/probe.txt"
    $process = Start-Process -FilePath "$app/Printypo.exe" -ArgumentList $args `
        -WorkingDirectory $PWD -RedirectStandardOutput $output -Wait -PassThru
    if ($process.ExitCode -ne 0) { throw "Printypo $args exited with $($process.ExitCode)" }
    Get-Content -LiteralPath $output
}

$version = Invoke-PrintypoProbe --version
if ($version -ne "printypo $env:VERSION") { throw "Unexpected version: $version" }
$startup = Invoke-PrintypoProbe --startup-probe | ConvertFrom-Json
if (!$startup.ready) { throw 'The extracted app failed to start' }
$benchmark = Invoke-PrintypoProbe --benchmark resources/printypo-256.png | ConvertFrom-Json
if ($benchmark.sourcePixels -ne 65536) { throw 'PNG import or PDF export failed' }
$photo = Invoke-PrintypoProbe --benchmark assets/screenshot.jpg | ConvertFrom-Json
if ($photo.sourcePixels -le 0) { throw 'JPEG import or PDF export failed' }
