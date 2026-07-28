$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Push-Location $root
try {
    $output = & doxygen "etc\ace-learning.doxygen" 2>&1
    $exitCode = $LASTEXITCODE

    $output | Where-Object {
        $_ -notmatch "HTML_TIMESTAMP" -and
        $_ -notmatch "LATEX_TIMESTAMP" -and
        $_ -notmatch "DOT_MULTI_TARGETS" -and
        $_ -notmatch "PAPER_TYPE" -and
        $_ -notmatch "To avoid this warning" -and
        $_ -notmatch "Using the default: a4"
    }

    if ($exitCode -ne 0) {
        throw "Doxygen failed with exit code $exitCode"
    }

    $index = Join-Path $root "html\ace-learning-doc\index.html"
    if (-not (Test-Path $index)) {
        throw "Doxygen completed, but index.html was not found: $index"
    }

    Start-Process $index
    Write-Host "Opened $index"
}
finally {
    Pop-Location
}
