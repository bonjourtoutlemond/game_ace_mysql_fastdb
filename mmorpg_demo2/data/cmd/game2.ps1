Set-Location 'E:\ace\mmorpg_demo2'
& 'E:\ace\mmorpg_demo2\scripts\run_with_tee.ps1' -Name 'game2' -Exe 'E:\ace\mmorpg_demo2\bin\game_server.exe' -LogFile 'E:\ace\mmorpg_demo2\data\logs\game2.log' -ProcArgs @('--id', 'game2', '--client-port', '5002', '--intra-port', '6002', '--inter-port', '7000', '--db-port', '9000')
