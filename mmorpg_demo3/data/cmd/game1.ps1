Set-Location 'E:\ace\mmorpg_demo3'
& 'E:\ace\mmorpg_demo3\scripts\run_with_tee.ps1' -Name 'game1' -Exe 'E:\ace\mmorpg_demo3\bin\game_server.exe' -LogFile 'E:\ace\mmorpg_demo3\data\logs\game1.log' -ProcArgs @('--id', 'game1', '--client-port', '5001', '--intra-port', '6001', '--inter-port', '7000', '--db-port', '9000')
