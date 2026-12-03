param(
    [ValidateRange(1, 600)] [int] $Seconds = 25,
    [ValidateSet('engine', 'preview')] [string] $Profile = 'engine'
)

$ErrorActionPreference = 'Stop'
if (Get-Process -Name 'NyxMap*' -ErrorAction SilentlyContinue) {
    throw 'Close NyxMap before running the benchmark so it does not compete for the GPU.'
}

$oldProfile = [Environment]::GetEnvironmentVariable('BENCH_PBR_PROFILE', 'Process')
$oldInstancing = [Environment]::GetEnvironmentVariable('NYXMAP_DISABLE_3D_INSTANCING', 'Process')
Push-Location $PSScriptRoot
try {
    # Keep the compiler environment configured by build.ps1 in this process.
    & .\build.ps1 --benchmark-pbr
    if ($LASTEXITCODE -ne 0) { throw "NyxMap build failed ($LASTEXITCODE)." }

    $build = Join-Path $PWD 'build-pbr'
    $benchmark = Join-Path $build 'nyxmap_scene_view_bench.exe'
    $project = Join-Path $PWD 'examples\pbr\PBR.nyxmap'
    $env:BENCH_PBR_PROFILE = $Profile
    foreach ($instancing in @('sans-instanciation', 'avec-instanciation')) {
        [Environment]::SetEnvironmentVariable('NYXMAP_DISABLE_3D_INSTANCING',
            $(if ($instancing -eq 'sans-instanciation') { '1' } else { $null }), 'Process')
        $log = Join-Path $PWD "pbr-$instancing.log"
        $errors = Join-Path $PWD "pbr-$instancing.stderr.log"
        Write-Host "PBR $Profile, $instancing ($Seconds s)"
        $result = Start-Process -FilePath $benchmark -ArgumentList ('"{0}" {1}' -f $project, $Seconds) `
            -WorkingDirectory $build -NoNewWindow -Wait -PassThru `
            -RedirectStandardOutput $log -RedirectStandardError $errors
        Get-Content -LiteralPath $log
        if ($result.ExitCode -ne 0) {
            Get-Content -LiteralPath $errors
            throw "Benchmark failed ($($result.ExitCode)). See $log and $errors."
        }
    }
} finally {
    [Environment]::SetEnvironmentVariable('BENCH_PBR_PROFILE', $oldProfile, 'Process')
    [Environment]::SetEnvironmentVariable('NYXMAP_DISABLE_3D_INSTANCING', $oldInstancing, 'Process')
    Pop-Location
}
