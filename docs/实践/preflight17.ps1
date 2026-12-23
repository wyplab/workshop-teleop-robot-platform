# 在独立 PowerShell 进程使用。临时编译环境只服务于本轮测试。
param([string]$GccHome='D:\Env\msys\ucrt64')
$ErrorActionPreference='Stop'
$g=(Resolve-Path -LiteralPath $GccHome).Path
$compiler=Join-Path $g 'bin\g++.exe'
$version=(& $compiler -dumpfullversion).Trim()
$machine=(& $compiler -dumpmachine).Trim()
if($machine -ne 'x86_64-w64-mingw32' -or $version -notmatch '^\d+(\.\d+)*$'){throw 'Expected x64 MinGW GCC'}
$v="$g\lib\gcc\$machine\$version"
$inc="$g\include\c++\$version"
$root=(Resolve-Path "$PSScriptRoot\..\..").Path
$python=(Get-Command python.exe -CommandType Application | Select-Object -First 1).Source
$tmp=[IO.Path]::GetTempPath()
$t=Join-Path $tmp ('cta17gcc-'+[guid]::NewGuid().ToString('N'))
if(($t+$g) -match '[ %!&^()]'){throw 'Use simple tool and TEMP paths without spaces or shell metacharacters'}
$before=@{}
foreach($k in 'GCC_EXEC_PREFIX','CPLUS_INCLUDE_PATH','LIBRARY_PATH','CXX'){
    $before[$k]=[Environment]::GetEnvironmentVariable($k)
}
New-Item -ItemType Directory -Path $t | Out-Null
Push-Location -LiteralPath $root
try {
    Copy-Item "$g\bin\*.dll","$v\*.exe","$v\liblto_plugin.dll","$g\bin\as.exe","$g\bin\ld.exe" -Destination $t
    $env:GCC_EXEC_PREFIX="$t/"
    $env:CPLUS_INCLUDE_PATH="$inc;$inc\$machine;$inc\backward;$v\include;$v\include-fixed;$g\include"
    $env:LIBRARY_PATH="$v;$g\lib;$g\$machine\lib"
    $env:CXX="$t\static-gxx.cmd"
    Set-Content -LiteralPath $env:CXX -Encoding ascii -Value ('@"'+$compiler+'" -static %*')
    & $python -B ops/preflight.py
    if($LASTEXITCODE -ne 0){throw "preflight exit $LASTEXITCODE"}
} finally {
    Pop-Location
    foreach($k in $before.Keys){[Environment]::SetEnvironmentVariable($k,$before[$k])}
    $item=Get-Item -LiteralPath $t
    if($item.Parent.FullName -eq (Get-Item -LiteralPath $tmp).FullName -and
       $item.Name -match '^cta17gcc-[0-9a-f]{32}$' -and !$item.LinkType){
        Remove-Item -LiteralPath $item.FullName -Recurse -Force
    }
}
