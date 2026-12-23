param(
    [Parameter(Mandatory)][string]$QtHome,
    [Parameter(Mandatory)][string]$VcVars,
    [Parameter(Mandatory)][string]$FFmpegHome,
    [Parameter(Mandatory)][string]$Output
)
$ErrorActionPreference='Stop'
$qt=(Resolve-Path -LiteralPath $QtHome).Path
$vc=(Resolve-Path -LiteralPath $VcVars).Path
$ff=(Resolve-Path -LiteralPath $FFmpegHome).Path
$project=Join-Path (Split-Path $PSScriptRoot) 'ECloudAssistant\ECloudAssistant.pro'
foreach($p in @("$qt\bin\qmake.exe","$qt\lib\Qt6Multimedia.lib","$ff\include\libavcodec\avcodec.h","$ff\lib\avcodec.lib",$project)){
    if(!(Test-Path -LiteralPath $p -PathType Leaf)){throw "Missing $p"}
}
if(Test-Path -LiteralPath $Output){throw 'Use a new build directory'}
$dir=New-Item -ItemType Directory -Path $Output
$vars=@{QTDIR=$qt;VSVARS=$vc;TELEOP_PRO=$project;FFMPEG_HOME=$ff;Path="$qt\bin;$env:Path"}
$prior=@{}
Push-Location -LiteralPath $dir.FullName
try {
    foreach($k in $vars.Keys){
        $prior[$k]=[Environment]::GetEnvironmentVariable($k)
        [Environment]::SetEnvironmentVariable($k,$vars[$k])
    }
    cmd.exe /d /c 'call "%VSVARS%" >nul && "%QTDIR%\bin\qmake.exe" "%TELEOP_PRO%" -spec win32-msvc "CONFIG+=release" "QMAKE_CXXFLAGS+=/MP4" && nmake /nologo release'
    if($LASTEXITCODE){throw "Qt build failed: $LASTEXITCODE"}
    Get-FileHash -LiteralPath '.\release\ECloudAssistant.exe'
} finally {
    foreach($k in $prior.Keys){[Environment]::SetEnvironmentVariable($k,$prior[$k])}
    Pop-Location
}
