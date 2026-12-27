param(
    [Parameter(Mandatory = $true)]
    [string]$PackageName,

    [Parameter(Mandatory = $true)]
    [string]$PackageVersion,

    [string]$BuildDirectory = "build",

    [Parameter(Mandatory = $true)]
    [string]$Configuration
)

$ErrorActionPreference = "Stop"

$outputDir = "out"
$packageNameWithExtension = "$PackageName-$PackageVersion.zip"
$packageFile = Join-Path $outputDir $packageNameWithExtension
$workDir = Join-Path ([System.IO.Path]::GetTempPath()) "SILICON package $([guid]::NewGuid())"
$stage = Join-Path $workDir "stage"
$archive = Join-Path $workDir $packageNameWithExtension
$extracted = Join-Path $workDir "extracted copy"

New-Item -ItemType Directory -Path $workDir | Out-Null
try {
    cmake --install $BuildDirectory --config $Configuration --prefix $stage
    if ($LASTEXITCODE -ne 0) {
        throw "CMake installation failed with exit code $LASTEXITCODE."
    }

    Compress-Archive -Path (Join-Path $stage "*") -DestinationPath $archive
    Expand-Archive -LiteralPath $archive -DestinationPath $extracted
    foreach ($file in @(
        "SILICON.exe",
        "qt.conf",
        "share/silicon/yosys/silicon_cells.v",
        "share/silicon/yosys/silicon_techmap.v",
        "LICENSE.md"
    )) {
        if (-not (Test-Path -LiteralPath (Join-Path $extracted $file) -PathType Leaf)) {
            throw "The Windows ZIP is missing $file."
        }
    }

    $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
    $startInfo.FileName = Join-Path $extracted "SILICON.exe"
    $startInfo.Arguments = "--version"
    $startInfo.WorkingDirectory = $workDir
    $startInfo.UseShellExecute = $false
    $startInfo.RedirectStandardOutput = $true
    $startInfo.RedirectStandardError = $true
    foreach ($name in @($startInfo.Environment.Keys)) {
        if ($name -like "QT_*") {
            $startInfo.Environment.Remove($name) | Out-Null
        }
    }
    $startInfo.Environment["PATH"] = "$env:SystemRoot\System32;$env:SystemRoot"
    $startInfo.Environment["QT_QPA_PLATFORM"] = "windows"
    $startInfo.Environment["QT_COMMAND_LINE_PARSER_NO_GUI_MESSAGE_BOXES"] = "1"

    $process = [System.Diagnostics.Process]::Start($startInfo)
    try {
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        if (-not $process.WaitForExit(30000)) {
            $process.Kill()
            $process.WaitForExit()
            throw "The extracted SILICON.exe did not exit within 30 seconds."
        }
        $version = $stdout.GetAwaiter().GetResult().Trim()
        if ($process.ExitCode -ne 0 -or $version -notmatch '^SILICON \S+$') {
            throw "The extracted SILICON.exe failed the startup check (exit $($process.ExitCode)). $version $($stderr.GetAwaiter().GetResult())"
        }
        Write-Output "Verified extracted $version"
    } finally {
        $process.Dispose()
    }

    New-Item -ItemType Directory -Force -Path $outputDir | Out-Null
    Move-Item -LiteralPath $archive -Destination $packageFile -Force
} finally {
    Remove-Item -LiteralPath $workDir -Recurse -Force
}
