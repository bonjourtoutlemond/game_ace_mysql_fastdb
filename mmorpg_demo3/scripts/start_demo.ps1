param(
    [int]$MysqlPort = 3308,
    [string]$RedisHost = "127.0.0.1",
    [int]$RedisPort = 6379,
    [switch]$Hidden
)

$ErrorActionPreference = "Stop"
$demoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$bin = Join-Path $demoRoot "bin"
$logs = Join-Path $demoRoot "data\logs"
$pids = Join-Path $demoRoot "data\demo.pids"
$cmdDir = Join-Path $demoRoot "data\cmd"
$runner = Join-Path $PSScriptRoot "run_with_tee.ps1"

New-Item -ItemType Directory -Force $logs | Out-Null
New-Item -ItemType Directory -Force $cmdDir | Out-Null
if (Test-Path $pids) {
    Remove-Item $pids
}

& (Join-Path $PSScriptRoot "start_mysql.ps1") -Port $MysqlPort -Visible:(-not $Hidden)

$env:ASIO_DEMO_MYSQL_HOST = "127.0.0.1"
$env:ASIO_DEMO_MYSQL_PORT = "$MysqlPort"
$env:ASIO_DEMO_MYSQL_USER = "root"
$env:ASIO_DEMO_MYSQL_PASSWORD = ""
$env:ASIO_DEMO_MYSQL_DATABASE = "asio_game_demo3"

function Start-DemoProcess {
    param(
        [string]$Name,
        [string]$Exe,
        [string[]]$ProcArgs
    )

    $log = Join-Path $logs "$Name.log"
    if ($Hidden) {
        $out = Join-Path $logs "$Name.out.log"
        $err = Join-Path $logs "$Name.err.log"
        $process = Start-Process -FilePath $Exe -ArgumentList $ProcArgs -WorkingDirectory $demoRoot -RedirectStandardOutput $out -RedirectStandardError $err -WindowStyle Hidden -PassThru
    } else {
        $psPath = Join-Path $cmdDir "$Name.ps1"
        $psArray = "@(" + (($ProcArgs | ForEach-Object { "'" + ($_ -replace "'", "''") + "'" }) -join ", ") + ")"
        @"
Set-Location '$($demoRoot -replace "'", "''")'
& '$($runner -replace "'", "''")' -Name '$($Name -replace "'", "''")' -Exe '$($Exe -replace "'", "''")' -LogFile '$($log -replace "'", "''")' -ProcArgs $psArray
"@ | Set-Content -Path $psPath -Encoding UTF8

        $process = Start-Process -FilePath "powershell.exe" -ArgumentList @("-NoExit", "-ExecutionPolicy", "Bypass", "-File", $psPath) -WorkingDirectory $demoRoot -PassThru
    }
    "$Name=$($process.Id)" | Add-Content $pids
    Write-Host "$Name terminal pid=$($process.Id) log=$log"
}

Start-DemoProcess "dbcache" (Join-Path $bin "dbcache_server.exe") @("--port", "9000", "--redis-host", $RedisHost, "--redis-port", "$RedisPort", "--redis-prefix", "asio:mmorpg3:", "--flush-sec", "3")
Start-Sleep -Milliseconds 500
Start-DemoProcess "inter" (Join-Path $bin "inter_server.exe") @("--port", "7000", "--db-port", "9000")
Start-Sleep -Milliseconds 500
Start-DemoProcess "game1" (Join-Path $bin "game_server.exe") @("--id", "game1", "--client-port", "5001", "--intra-port", "6001", "--inter-port", "7000", "--db-port", "9000")
Start-DemoProcess "game2" (Join-Path $bin "game_server.exe") @("--id", "game2", "--client-port", "5002", "--intra-port", "6002", "--inter-port", "7000", "--db-port", "9000")

Write-Host "Demo started. game1 client port=5001, game2 client port=5002"
