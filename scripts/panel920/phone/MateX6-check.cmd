@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal DisableDelayedExpansion
pushd "%~dp0" || exit /b 1
set "OLDCP="
for /f "tokens=2 delims=:" %%A in ('chcp') do set "OLDCP=%%A"
chcp 65001 >nul
rem Keep the complete inline Windows PowerShell command below cmd's 8191-character limit.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference='Stop'; $report='MateX6-result-v2.txt'; $result=1;" ^
  "function Record($text) { Write-Host $text; Add-Content -LiteralPath $report -Encoding UTF8 -Value $text }" ^
  "function Find-Adb {" ^
  "  $local=@('.\platform-tools\adb.exe','.\adb.exe',($env:LOCALAPPDATA+'\Android\Sdk\platform-tools\adb.exe'));" ^
  "  if($env:ANDROID_HOME){ $local+=($env:ANDROID_HOME+'\platform-tools\adb.exe') };" ^
  "  $local+=(Get-Command adb.exe -CommandType Application -ErrorAction SilentlyContinue).Source;" ^
  "  foreach($path in $local){ if($path -and (Test-Path -LiteralPath $path -PathType Leaf)){ return (Resolve-Path -LiteralPath $path).Path } };" ^
  "  if(Test-Path -LiteralPath platform-tools){ throw 'existing directory' };" ^
  "  Write-Host '未找到 ADB，正在从 dl.google.com 下载并核验平台工具，存入当前文件夹。';" ^
  "  $zip=New-Item -ItemType File -Path ('mx6-'+$id+'.zip');" ^
  "  try {" ^
  "    [Net.ServicePointManager]::SecurityProtocol=[Net.SecurityProtocolType]::Tls12;" ^
  "    Invoke-WebRequest -UseBasicParsing -Uri https://dl.google.com/android/repository/platform-tools_r37.0.4-win.zip -OutFile $zip.FullName -TimeoutSec 60;" ^
  "    if((Get-FileHash -LiteralPath $zip.FullName).Hash -ne '03970b47fa3fa4115287c1ed1a47226bbee4d7af467abf42b31ddcdbac02722a'){ throw 'adb hash' };" ^
  "    Expand-Archive -LiteralPath $zip.FullName -DestinationPath .;" ^
  "    return (Resolve-Path -LiteralPath '.\platform-tools\adb.exe').Path" ^
  "  } finally { Remove-Item -LiteralPath $zip.FullName }" ^
  "}" ^
  "function Bridge {" ^
  "  $ErrorActionPreference='Continue'; $lines=& $adb @target @args 2>$null;" ^
  "  $script:code=$LASTEXITCODE; return ($lines -join [char]10).Trim()" ^
  "}" ^
  "function Require-Ok { if($code -ne 0){ throw 'adb' } }" ^
  "try {" ^
  "  Set-Content -LiteralPath $report -Encoding UTF8 -Value 'Mate X6 / Panel 920 / CPU v2';" ^
  "  Record '检查处理器和新版 PACGA 适配，不会安装或启动应用。';" ^
  "  $step='请将新版测试包完整解压到独立目录，再双击 MateX6-check.cmd。';" ^
  "  $hash=(Get-Content -Raw -LiteralPath cputest-v2.sha256).Trim();" ^
  "  if($hash -notmatch '^[0-9a-f]{64}$' -or (Get-FileHash -LiteralPath cputest-v2).Hash -ne $hash){ throw 'hash' };" ^
  "  $binary=[IO.File]::ReadAllBytes((Get-Item -LiteralPath cputest-v2).FullName);" ^
  "  if(![Text.Encoding]::ASCII.GetString($binary).Contains('guest PACGA threads=')){ throw 'version' };" ^
  "  $step='无法准备 ADB。请把已有的 platform-tools 文件夹放在本脚本旁边。';" ^
  "  $id=[guid]::NewGuid().ToString('N'); $adb=Find-Adb;" ^
  "  $step='请只连接这一台手机，解锁并确认 USB 调试授权，然后重试。';" ^
  "  if($env:ADB_SERVER_SOCKET -or $env:ANDROID_ADB_SERVER_ADDRESS){ $step='请使用本机默认 ADB 服务。'; throw 'remote' };" ^
  "  $target=@('-d'); $serial=Bridge get-serialno; Require-Ok;" ^
  "  if($serial -notmatch '^[A-Z0-9._-]{1,128}$' -or $serial -eq 'unknown'){ throw 'usb' };" ^
  "  $target=@('-s',$serial);" ^
  "  $vendor=Bridge shell getprop ro.product.manufacturer; Require-Ok;" ^
  "  $model=Bridge shell getprop ro.product.model; Require-Ok;" ^
  "  if($vendor -ne 'HUAWEI' -or $model -cne 'ICL-AL20'){ $step='未识别到华为 ICL-AL20，已停止。'; throw 'device' };" ^
  "  Record '设备已确认 HUAWEI ICL-AL20';" ^
  "  $step='读取设备信息失败。';" ^
  "  $version=Bridge shell 'dumpsys package dev.matepanel.compat | grep -m1 versionName=';" ^
  "  if($version -match 'versionName=([A-Za-z0-9._+-]{1,60})'){ Record ('Panel 920 '+$Matches[1]) } else { Record 'Panel 920 version unavailable' };" ^
  "  $markers='host CPU affinity set to [0-9]+|guest CPUs logical=[0-9]+ physical=[0-9]+|((SpringBoard|backboardd) pid [0-9]+\): )?CoreFoundation\+0xc9ac|sandbox_get_container_expected|pid 1 \(/sbin/launchd\) exits, status 0x[0-9a-f]+|result=(default-pass|single-cpu-qualified|inconclusive)';" ^
  "  foreach($log in 'ikernel.log','ikernel-previous-failed-boot.log','cf-workload.log'){" ^
  "    $hits=Bridge shell ('run-as dev.matepanel.compat grep -aoE '''+$markers+''' files/'+$log);" ^
  "    if($code -ne 0){ Record ($log+' unavailable or no matching markers') } else {" ^
  "      $found=[regex]::Matches($hits,$markers) | ForEach-Object { $_.Value -replace ' pid [0-9]+\): ', ' ' } | Sort-Object -Unique;" ^
  "      if(!$found){ $found='no matching markers' }; Record ($log+' / '+($found -join ', '))" ^
  "    }" ^
  "  };" ^
  "  $step='无法传输或校验临时测试程序。'; $remote='/data/local/tmp/mx6-'+$id;" ^
  "  try {" ^
  "    $null=Bridge push cputest-v2 $remote; Require-Ok;" ^
  "    $digest=Bridge shell sha256sum $remote; Require-Ok; if(!$digest.StartsWith($hash+' ')){throw 'digest'};" ^
  "    $null=Bridge shell chmod 700 $remote; Require-Ok;" ^
  "    $step='新版 CPU 适配检查未通过或记录不完整，请保留报告。'; $failed=0; $mismatch=$false;" ^
  "    foreach($mode in 'default','first'){" ^
  "      $cmd='timeout 30 '+$remote; if($mode -eq 'first'){ $cmd+=' first' };" ^
  "      $out=Bridge shell ($cmd+' 2>&1'); Record ($mode+' / exit='+$code); $guest=0;" ^
  "      foreach($line in ($out -split '\r?\n')){" ^
  "        if($line -match '^CPU consistency tested=(\d+) allowed=(\d+) counter=(ok|unavailable|mismatch) pacga=(ok|unavailable|mismatch)$'){" ^
  "          Record $line; if($Matches[1] -ne $Matches[2]){ Record '仅测试了部分可用核心，未覆盖所有核心。' }" ^
  "          if($Matches[4] -eq 'mismatch'){ $mismatch=$true }" ^
  "        } elseif($line -match '^guest PACGA threads=(ok|failed) fork=(ok|failed) inputs=(ok|failed) layout=(ok|failed)$'){" ^
  "          Record $line; if($line -ceq 'guest PACGA threads=ok fork=ok inputs=ok layout=ok'){ $guest++ } else { $failed++ }" ^
  "        } elseif($line -match '^ikernel: PACGA probe status=(absent|coherent|mismatch|unavailable) format=(ok|mismatch|untested) repeat=(ok|mismatch|untested) cross_thread=(ok|mismatch|untested)$'){" ^
  "          Record $line; if($Matches[1] -eq 'mismatch'){ $mismatch=$true }" ^
  "        } elseif($line -match '^ikernel: PACGA backend=(software|native)$' -or" ^
  "           $line -match '^ikernel: guest CPUs logical=\d+ physical=\d+ source=\w+ cores=\w+ lse=[01] crc32=[01]$' -or" ^
  "           $line -match '^FAIL [a-zA-Z0-9._ :=(),/-]{1,100}$'){ Record $line }" ^
  "      };" ^
  "      if($code -eq 0 -and $guest -eq 1 -and $out -cmatch '(?m)^ok logical=([1-9]\d*) physical=([1-9]\d*) first=\d+$' -and ($mode -eq 'default' -or ($Matches[1] -eq '1' -and $Matches[2] -eq '1'))){ Record $Matches[0] } else { $failed++ }" ^
  "    };" ^
  "    if($mismatch){ Record '原生 PACGA 结果不一致。新版内核的适配效果见 guest PACGA 四项结果。' };" ^
  "    if($failed){throw 'test'}" ^
  "  } finally {" ^
  "    $null=Bridge shell rm -f $remote; if($code -ne 0){Record ('临时文件未能确认清除 '+$remote)}" ^
  "  };" ^
  "  Record '默认和单核模式均通过新版适配检查。iOS 主屏尚未验证。'; $result=0" ^
  "} catch { Record $step };" ^
  "Write-Host '请将本文件夹内的 MateX6-result-v2.txt 发回对话。'; exit $result"
set "RC=%errorlevel%"
if defined OLDCP chcp %OLDCP% >nul
popd
pause
exit /b %RC%
