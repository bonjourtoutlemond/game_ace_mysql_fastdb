Set-Location 'E:\ace\mmorpg_demo3'
& 'E:\ace\mmorpg_demo3\scripts\run_with_tee.ps1' -Name 'dbcache' -Exe 'E:\ace\mmorpg_demo3\bin\dbcache_server.exe' -LogFile 'E:\ace\mmorpg_demo3\data\logs\dbcache.log' -ProcArgs @('--port', '9000', '--redis-host', '127.0.0.1', '--redis-port', '6379', '--redis-prefix', 'asio:mmorpg3:', '--flush-sec', '3')
