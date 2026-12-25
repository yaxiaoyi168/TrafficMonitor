param([string]$RepositoryRoot = (Split-Path -Parent $PSScriptRoot), [switch]$Live)

$ErrorActionPreference = 'Stop'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
if (!(Test-Path -LiteralPath $vswhere)) { throw 'Run on the Windows CI runner with the existing VS C++ toolchain.' }
$installation = & $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$installation) { throw 'Existing VS C++ tools not found.' }
$developerShell = Join-Path $installation 'Common7/Tools/Launch-VsDevShell.ps1'
& $developerShell -Arch amd64 -HostArch amd64 -SkipAutomaticLocation

$temporary = Join-Path ([IO.Path]::GetTempPath()) ('TrafficMonitor-tests-' + [guid]::NewGuid().ToString('N'))
$temporary = [IO.Path]::GetFullPath($temporary)
$tempRoot = [IO.Path]::GetFullPath([IO.Path]::GetTempPath()).TrimEnd('\') + '\'
if (!$temporary.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'Invalid test directory.' }
New-Item -ItemType Directory -Path $temporary | Out-Null
Push-Location $temporary
try {
    $include = Join-Path $RepositoryRoot 'TrafficMonitor'
    $common = @('/nologo', '/std:c++20', '/EHsc', '/W4', '/utf-8', '/DNOMINMAX', '/DUNICODE', '/D_UNICODE', '/D_WIN32_WINNT=0x0601', '/DAPP_TRAFFIC_STANDALONE', "/I$include")
    & cl.exe @common (Join-Path $RepositoryRoot 'tests/AppTrafficDecoderTests.cpp') '/Fe:decoder.exe'
    if ($LASTEXITCODE -ne 0) { throw 'Decoder test compilation failed.' }
    & ./decoder.exe
    if ($LASTEXITCODE -ne 0) { throw 'Decoder regression failed.' }
    & cl.exe @common (Join-Path $RepositoryRoot 'tests/AppTrafficCollectorTests.cpp') `
        (Join-Path $include 'AppTrafficStore.cpp') (Join-Path $include 'EtwAppTraffic.cpp') '/Fe:collector.exe'
    if ($LASTEXITCODE -ne 0) { throw 'Production collector/store test compilation failed.' }
    if ($Live) { & ./collector.exe --live }
    else { & ./collector.exe }
    if ($LASTEXITCODE -ne 0) { throw 'Production collector/store regression failed.' }
}
finally {
    Pop-Location
    $resolved = (Resolve-Path -LiteralPath $temporary).ProviderPath
    if (![string]::Equals($resolved, $temporary, [StringComparison]::OrdinalIgnoreCase) -or
        !$resolved.StartsWith($tempRoot, [StringComparison]::OrdinalIgnoreCase)) { throw 'Refusing cleanup outside the verified test directory.' }
    Remove-Item -LiteralPath $temporary -Recurse -Force
}
