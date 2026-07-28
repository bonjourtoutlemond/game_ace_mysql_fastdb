param(
    [string]$MysqlRoot = "C:\Program Files\MySQL\MySQL Server 8.4",
    [int]$Port = 3308,
    [switch]$Visible
)

$ErrorActionPreference = "Stop"
$demoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$dataDir = Join-Path $demoRoot "data\mysql"
$logs = Join-Path $demoRoot "data\logs"
$cmdDir = Join-Path $demoRoot "data\cmd"
$pidFile = Join-Path $dataDir "mysqld.pid"
$mysqld = Join-Path $MysqlRoot "bin\mysqld.exe"
$mysqladmin = Join-Path $MysqlRoot "bin\mysqladmin.exe"
$runner = Join-Path $PSScriptRoot "run_with_tee.ps1"

New-Item -ItemType Directory -Force $dataDir | Out-Null
New-Item -ItemType Directory -Force $logs | Out-Null
New-Item -ItemType Directory -Force $cmdDir | Out-Null

if (-not (Test-Path $mysqld)) {
    throw "mysqld.exe not found: $mysqld"
}

if (-not (Test-Path (Join-Path $dataDir "auto.cnf"))) {
    & $mysqld --no-defaults "--basedir=$MysqlRoot" "--datadir=$dataDir" --initialize-insecure
}

$existing = Get-NetTCPConnection -LocalPort $Port -State Listen -ErrorAction SilentlyContinue
if ($existing) {
    Write-Host "MySQL already listens on 127.0.0.1:$Port"
    return
}

$outLog = Join-Path $dataDir "mysqld.out.log"
$errLog = Join-Path $dataDir "mysqld.err.log"
$mysqlArgs = @(
    "--no-defaults",
    "--basedir=$MysqlRoot",
    "--datadir=$dataDir",
    "--port=$Port",
    "--bind-address=127.0.0.1",
    "--mysqlx=0",
    "--skip-log-bin",
    "--console"
)

if ($Visible) {
    $log = Join-Path $logs "mysql.log"
    $psPath = Join-Path $cmdDir "mysql.ps1"
    $psArray = "@(" + (($mysqlArgs | ForEach-Object { "'" + ($_ -replace "'", "''") + "'" }) -join ", ") + ")"
    @"
Set-Location '$($demoRoot -replace "'", "''")'
& '$($runner -replace "'", "''")' -Name 'mysql' -Exe '$($mysqld -replace "'", "''")' -LogFile '$($log -replace "'", "''")' -ProcArgs $psArray
"@ | Set-Content -Path $psPath -Encoding UTF8

    $process = Start-Process -FilePath "powershell.exe" -ArgumentList @("-NoExit", "-ExecutionPolicy", "Bypass", "-File", $psPath) -WorkingDirectory $demoRoot -PassThru
} else {
    $argLine = ($mysqlArgs | ForEach-Object { if ($_ -match '\s') { '"' + $_ + '"' } else { $_ } }) -join " "
    $process = Start-Process -FilePath $mysqld -ArgumentList $argLine -WorkingDirectory $demoRoot -RedirectStandardOutput $outLog -RedirectStandardError $errLog -WindowStyle Hidden -PassThru
}
$process.Id | Set-Content $pidFile

for ($i = 0; $i -lt 30; $i++) {
    Start-Sleep -Milliseconds 500
    & $mysqladmin --protocol=tcp --host=127.0.0.1 "--port=$Port" --user=root ping --silent 2>$null
    if ($LASTEXITCODE -eq 0) {
        Write-Host "MySQL started on 127.0.0.1:$Port terminal pid=$($process.Id)"
        return
    }
}

throw "MySQL did not become ready on port $Port"
