param(
    [int]$MysqlPort = 3307
)

$ErrorActionPreference = "Stop"
$demoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$bin = Join-Path $demoRoot "bin"
$logs = Join-Path $demoRoot "data\logs"
$pids = Join-Path $demoRoot "data\demo.pids"

New-Item -ItemType Directory -Force $logs | Out-Null
if (Test-Path $pids) {
    Remove-Item $pids
}

& (Join-Path $PSScriptRoot "start_mysql.ps1") -Port $MysqlPort

$env:ACE_DEMO_MYSQL_HOST = "127.0.0.1"
$env:ACE_DEMO_MYSQL_PORT = "$MysqlPort"
$env:ACE_DEMO_MYSQL_USER = "root"
$env:ACE_DEMO_MYSQL_PASSWORD = ""
$env:ACE_DEMO_MYSQL_DATABASE = "ace_game_demo"

function Start-DemoProcess {
    param(
        [string]$Name,
        [string]$Exe,
        [string[]]$ProcArgs
    )

    $out = Join-Path $logs "$Name.out.log"
    $err = Join-Path $logs "$Name.err.log"
    $process = Start-Process -FilePath $Exe -ArgumentList $ProcArgs -WorkingDirectory $demoRoot -RedirectStandardOutput $out -RedirectStandardError $err -WindowStyle Hidden -PassThru
    "$Name=$($process.Id)" | Add-Content $pids
    Write-Host "$Name pid=$($process.Id)"
}

Start-DemoProcess "dbcache" (Join-Path $bin "dbcache_server.exe") @("--port", "9000", "--fastdb", "data\fastdb\player_cache.fdb", "--flush-sec", "3")
Start-Sleep -Milliseconds 500
Start-DemoProcess "inter" (Join-Path $bin "inter_server.exe") @("--port", "7000")
Start-Sleep -Milliseconds 500
Start-DemoProcess "game1" (Join-Path $bin "game_server.exe") @("--id", "game1", "--client-port", "5001", "--intra-port", "6001", "--inter-port", "7000", "--db-port", "9000")
Start-DemoProcess "game2" (Join-Path $bin "game_server.exe") @("--id", "game2", "--client-port", "5002", "--intra-port", "6002", "--inter-port", "7000", "--db-port", "9000")

Write-Host "Demo started. game1 client port=5001, game2 client port=5002"
