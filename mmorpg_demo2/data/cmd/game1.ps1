Set-Location 'E:\ace\mmorpg_demo2'
& 'E:\ace\mmorpg_demo2\scripts\run_with_tee.ps1' -Name 'game1' -Exe 'E:\ace\mmorpg_demo2\bin\game_server.exe' -LogFile 'E:\ace\mmorpg_demo2\data\logs\game1.log' -ProcArgs @('--id', 'game1', '--client-port', '5001', '--intra-port', '6001', '--inter-port', '7000', '--db-port', '9000')
