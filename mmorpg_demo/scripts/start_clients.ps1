param(
    [int]$Game1Clients = 1,
    [int]$Game2Clients = 1,
    [string]$NamePrefix = "player"
)

$ErrorActionPreference = "Stop"
$demoRoot = Resolve-Path (Join-Path $PSScriptRoot "..")
$clientExe = Join-Path $demoRoot "bin\game_client.exe"

if (-not (Test-Path $clientExe)) {
    throw "game_client.exe not found: $clientExe. Build the project first."
}

function Start-GameClient {
    param(
        [int]$Port,
        [string]$PlayerName,
        [string]$Title
    )

    $command = @(
        "title $Title",
        "cd /d `"$demoRoot`"",
        "`"$clientExe`" --port $Port --login $PlayerName",
        "echo.",
        "echo Client exited. Press any key to close.",
        "pause >nul"
    ) -join " & "

    Start-Process -FilePath "cmd.exe" -ArgumentList @("/k", $command) -WorkingDirectory $demoRoot
    Write-Host "started $Title -> $PlayerName on port $Port"
}

for ($i = 1; $i -le $Game1Clients; $i++) {
    Start-GameClient -Port 5001 -PlayerName "$NamePrefix`_g1_$i" -Title "game1-$i"
}

for ($i = 1; $i -le $Game2Clients; $i++) {
    Start-GameClient -Port 5002 -PlayerName "$NamePrefix`_g2_$i" -Title "game2-$i"
}

