Set-Location 'E:\ace\mmorpg_demo2'
& 'E:\ace\mmorpg_demo2\scripts\run_with_tee.ps1' -Name 'dbcache' -Exe 'E:\ace\mmorpg_demo2\bin\dbcache_server.exe' -LogFile 'E:\ace\mmorpg_demo2\data\logs\dbcache.log' -ProcArgs @('--port', '9000', '--redis-host', '127.0.0.1', '--redis-port', '6379', '--redis-prefix', 'ace:mmorpg2:', '--flush-sec', '3')
