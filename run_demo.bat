@echo off
chcp 65001 >nul
rem ============ 一键启动遥操作演示 ============
rem 1) 在 WSL Ubuntu-24.04 里启动 RtmpSvr + SigSvr + RobotSim
rem 2) 在 Windows 上启动 ECloudAssistant 客户端直连信令服务器
rem 双击运行即可；停止请用 stop_demo.bat
setlocal
set "ROOT=%~dp0"
rem QT_PLUGIN_PATH 指向 build-msvc 影子构建目录：那里集中了 Qt DLL 与 platforms 插件，
rem 供实际启动的 build-integrated EXE 在运行时加载（两个构建目录各司其职，勿合并）
set "QT_PLUGIN_PATH=%ROOT%ECloudAssistant\build-msvc\release"
set "PATH=%QT_PLUGIN_PATH%;%PATH%"
if not exist "%ROOT%ECloudAssistant\build-integrated\release\ECloudAssistant.exe" (
    echo Missing integrated Qt build. See ENET/tests/README.md
    exit /b 1
)
pushd "%ROOT%ENET"
echo [1/2] 启动 WSL 服务端 ...
if /i "%~1"=="--record" (
    wsl.exe -d Ubuntu-24.04 -- env RTMP_RECORD_DIR=demo/records RTMP_RECORD_SEGMENT_SEC=60 bash demo/start_servers.sh
) else (
    wsl.exe -d Ubuntu-24.04 -- bash demo/start_servers.sh
)
if errorlevel 1 (
    popd
    echo 服务端启动失败，未拉起客户端。
    pause
    exit /b 1
)
popd

echo [2/2] 启动客户端 ...
if not exist "%ROOT%ECloudAssistant\logs" mkdir "%ROOT%ECloudAssistant\logs"
set "ECLOUD_LOG=%ROOT%ECloudAssistant\logs\client.log"
start "" "%ROOT%ECloudAssistant\build-integrated\release\ECloudAssistant.exe" --remote 127.0.0.1:6539 robot01

echo.
echo 已启动。客户端日志: ECloudAssistant\logs\client.log
echo 停止: 双击 stop_demo.bat
endlocal
