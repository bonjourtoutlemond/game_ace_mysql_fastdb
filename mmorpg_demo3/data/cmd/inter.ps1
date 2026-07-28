Set-Location 'E:\ace\mmorpg_demo3'
& 'E:\ace\mmorpg_demo3\scripts\run_with_tee.ps1' -Name 'inter' -Exe 'E:\ace\mmorpg_demo3\bin\inter_server.exe' -LogFile 'E:\ace\mmorpg_demo3\data\logs\inter.log' -ProcArgs @('--port', '7000', '--db-port', '9000')
