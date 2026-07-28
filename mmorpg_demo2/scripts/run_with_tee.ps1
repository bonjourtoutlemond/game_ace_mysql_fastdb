param(
    [Parameter(Mandatory = $true)]
    [string]$Name,

    [Parameter(Mandatory = $true)]
    [string]$Exe,

    [Parameter(Mandatory = $true)]
    [string]$LogFile,

    [string[]]$ProcArgs = @()
)

$ErrorActionPreference = "Stop"
$host.UI.RawUI.WindowTitle = $Name

$logDir = Split-Path -Parent $LogFile
New-Item -ItemType Directory -Force $logDir | Out-Null

"============================================================" | Tee-Object -FilePath $LogFile -Append
"[$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')] starting $Name" | Tee-Object -FilePath $LogFile -Append
"exe: $Exe" | Tee-Object -FilePath $LogFile -Append
"args: $($ProcArgs -join ' ')" | Tee-Object -FilePath $LogFile -Append
"cwd:  $(Get-Location)" | Tee-Object -FilePath $LogFile -Append
"============================================================" | Tee-Object -FilePath $LogFile -Append

try {
    & $Exe @ProcArgs 2>&1 | ForEach-Object {
        $_ | Tee-Object -FilePath $LogFile -Append
    }
    $exitCode = $LASTEXITCODE
} catch {
    $_ | Tee-Object -FilePath $LogFile -Append
    $exitCode = 1
}

"============================================================" | Tee-Object -FilePath $LogFile -Append
"[$(Get-Date -Format 'yyyy-MM-dd HH:mm:ss')] $Name exited with code $exitCode" | Tee-Object -FilePath $LogFile -Append
"============================================================" | Tee-Object -FilePath $LogFile -Append

Write-Host ""
Write-Host "$Name exited with code $exitCode. Press any key to close this window."
$null = $Host.UI.RawUI.ReadKey("NoEcho,IncludeKeyDown")
exit $exitCode

