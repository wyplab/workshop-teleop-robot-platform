@echo off
setlocal
pushd "%~dp0ENET"
wsl.exe -d Ubuntu-24.04 -- bash demo/start_servers.sh --stop
powershell.exe -NoProfile -Command "$exe=(Resolve-Path -LiteralPath '..\ECloudAssistant\build-integrated\release\ECloudAssistant.exe').Path; Get-Process -Name ECloudAssistant -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe } | ForEach-Object { [void]$_.CloseMainWindow() }"
popd
