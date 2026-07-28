param(
    [int]$Game1Port = 5001,
    [int]$Game2Port = 5002
)

$ErrorActionPreference = "Stop"

function New-Client {
    param([int]$Port)
    $tcp = [System.Net.Sockets.TcpClient]::new("127.0.0.1", $Port)
    $stream = $tcp.GetStream()
    $reader = [System.IO.StreamReader]::new($stream)
    $writer = [System.IO.StreamWriter]::new($stream)
    $writer.AutoFlush = $true
    [pscustomobject]@{ Tcp = $tcp; Reader = $reader; Writer = $writer }
}

function Read-Available {
    param($Client, [int]$Ms = 300)
    Start-Sleep -Milliseconds $Ms
    $lines = @()
    while ($Client.Tcp.Available -gt 0) {
        $lines += $Client.Reader.ReadLine()
        Start-Sleep -Milliseconds 50
    }
    $lines
}

$c1 = New-Client $Game1Port
$c2 = New-Client $Game2Port

Read-Available $c1 | ForEach-Object { "client1 <= $_" }
Read-Available $c2 | ForEach-Object { "client2 <= $_" }

$c1.Writer.WriteLine("login alice")
$c2.Writer.WriteLine("login bob")
Read-Available $c1 500 | ForEach-Object { "client1 <= $_" }
Read-Available $c2 500 | ForEach-Object { "client2 <= $_" }

$c1.Writer.WriteLine("friend add bob")
Read-Available $c1 500 | ForEach-Object { "client1 <= $_" }

$c1.Writer.WriteLine("friend list")
Read-Available $c1 500 | ForEach-Object { "client1 <= $_" }

$c1.Writer.WriteLine("say bob hello-from-game1")
Read-Available $c1 500 | ForEach-Object { "client1 <= $_" }
Read-Available $c2 500 | ForEach-Object { "client2 <= $_" }

$c2.Writer.WriteLine("team alice join-my-team")
Read-Available $c2 500 | ForEach-Object { "client2 <= $_" }
Read-Available $c1 500 | ForEach-Object { "client1 <= $_" }

$c1.Writer.WriteLine("exp 125")
Read-Available $c1 500 | ForEach-Object { "client1 <= $_" }

$c1.Writer.WriteLine("quit")
$c2.Writer.WriteLine("quit")
$c1.Tcp.Close()
$c2.Tcp.Close()
