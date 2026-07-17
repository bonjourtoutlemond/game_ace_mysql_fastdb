$ErrorActionPreference = "SilentlyContinue"
$demoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$pids = Join-Path $demoRoot "data\demo.pids"
$mysqlPid = Join-Path $demoRoot "data\mysql\mysqld.pid"

if (Test-Path $pids) {
    Get-Content $pids | ForEach-Object {
        $parts = $_ -split "="
        if ($parts.Length -eq 2) {
            Stop-Process -Id ([int]$parts[1]) -Force
            Write-Host "stopped $($parts[0]) pid=$($parts[1])"
        }
    }
    Remove-Item $pids
}

if (Test-Path $mysqlPid) {
    $id = [int](Get-Content $mysqlPid -TotalCount 1)
    Stop-Process -Id $id -Force
    Write-Host "stopped mysql pid=$id"
    Remove-Item $mysqlPid
}

