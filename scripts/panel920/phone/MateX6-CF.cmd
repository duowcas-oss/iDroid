@rem SPDX-License-Identifier: GPL-3.0-or-later
@echo off
setlocal DisableDelayedExpansion
pushd "%~dp0" || exit /b 1
set "OLDCP="
for /f "tokens=2 delims=:" %%A in ('chcp') do set "OLDCP=%%A"
chcp 65001 >nul
rem Keep the complete inline Windows PowerShell command below cmd's 8191-character limit.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoLogo -NoProfile -NonInteractive -Command ^
  "$ErrorActionPreference='Stop'; $report='MateX6-CF-v10.txt'; $result=1;" ^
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
  "  $script:code=$LASTEXITCODE; return ($lines -join [char]10)" ^
  "}" ^
  "function Checked { $out=Bridge @args; if($code -ne 0){ throw 'adb' }; return $out }" ^
  "function Clean($prefix,$dir) {" ^
  "  $paths=foreach($name in $files){ $dir+'/'+$name };" ^
  "  $null=Bridge shell ($prefix+'rm -f '+($paths -join ' ')+' && '+$prefix+'rmdir '+$dir);" ^
  "  if($code -ne 0){ Record ('未能确认清除临时目录 '+$dir); $script:unclean=$true }" ^
  "}" ^
  "try {" ^
  "  Set-Content -LiteralPath $report -Encoding UTF8 -Value 'Mate X6 / Panel 920 / CFBundle v10 vs v7';" ^
  "  Record '检查手机上已准备的系统组件，不安装应用，不重置数据。';" ^
  "  $step='请完整解压到独立文件夹，再双击 MateX6-CF.cmd。';" ^
  "  $files='run-cf.sh','ikernel-cf','ikernel-ref','cfbundles'; $hash=@{};" ^
  "  foreach($name in $files){" ^
  "    $hash[$name]=(Get-FileHash -Algorithm SHA256 -LiteralPath $name).Hash;" ^
  "    if($hash[$name] -notmatch '^[0-9a-f]{64}$'){ throw 'hash' }" ^
  "  };" ^
  "  $step='无法准备 ADB。请把已有的 platform-tools 文件夹放在本脚本旁边。';" ^
  "  $id=[guid]::NewGuid().ToString('N'); $adb=Find-Adb;" ^
  "  $step='请只连接这一台手机，解锁并确认 USB 调试授权，然后重试。';" ^
  "  if($env:ADB_SERVER_SOCKET -or $env:ANDROID_ADB_SERVER_ADDRESS){ $step='请使用本机默认 ADB 服务。'; throw 'remote' };" ^
  "  $target=@('-d'); $serial=Checked get-serialno;" ^
  "  if($serial -notmatch '^[A-Z0-9._-]{1,128}$' -or $serial -eq 'unknown'){ throw 'usb' };" ^
  "  $target=@('-s',$serial);" ^
  "  $vendor=Checked shell getprop ro.product.manufacturer; $model=Checked shell getprop ro.product.model;" ^
  "  if($vendor -ne 'HUAWEI' -or $model -cne 'ICL-AL20'){ $step='未识别到华为 ICL-AL20，已停止。'; throw 'device' };" ^
  "  Record '设备已确认 HUAWEI ICL-AL20';" ^
  "  $version=Bridge shell 'dumpsys package dev.matepanel.compat | grep -m1 versionName=';" ^
  "  if($version -match 'versionName=([A-Za-z0-9._+-]{1,60})'){ Record ('Panel 920 '+$Matches[1]) };" ^
  "  $asApp='run-as dev.matepanel.compat '; $dir='files/mx6cf-'+$id; $stage='/data/local/tmp/mx6cf-'+$id;" ^
  "  $madeApp=$madeStage=$unclean=$false;" ^
  "  try {" ^
  "    $step='无法进入 Panel 920 的调试目录。请保留原应用和已准备的数据。';" ^
  "    $null=Checked shell ($asApp+'mkdir -m 700 '+$dir); $madeApp=$true;" ^
  "    $step='无法创建手机临时目录。';" ^
  "    $null=Checked shell mkdir -m 711 $stage; $madeStage=$true;" ^
  "    foreach($name in $files){" ^
  "      $step='USB 传输失败 '+$name; $src=$stage+'/'+$name; $dst=$dir+'/'+$name;" ^
  "      $null=Checked push $name $src;" ^
  "      $step='无法复制到应用调试目录 '+$name;" ^
  "      $null=Checked shell ('chmod 644 '+$src+' && '+$asApp+'cp '+$src+' '+$dst);" ^
  "      $step='手机端 SHA-256 校验失败 '+$name;" ^
  "      $digest=Checked shell ($asApp+'sha256sum '+$dst);" ^
  "      if(($digest -split '\s+')[0] -ne $hash[$name]){ throw 'digest' }" ^
  "    };" ^
  "    $step='无法准备临时测试程序。';" ^
  "    $null=Checked shell ($asApp+'chmod 700 '+$dir+'/ikernel-cf '+$dir+'/ikernel-ref '+$dir+'/cfbundles');" ^
  "    Record '四个文件的 SHA-256 已核验。正在对照测试，请保持连接，可能需要两分钟。';" ^
  "    $step='组件检查未通过或记录不完整，请保留报告。';" ^
  "    $out=Bridge shell ($asApp+'sh '+$dir+'/run-cf.sh '+$id); $status=$code; $pass=0;" ^
  "    foreach($line in ($out -split '\r?\n')){" ^
  "      if($line -cmatch '^MX6CF '){ Record $line; if($line -ceq 'MX6CF PASS'){ $pass++ } }" ^
  "      switch -Exact ($line) {" ^
  "        'MX6CF new coverage=software-executed' { Record '已在 CoreFoundation 中执行过软件 PACGA 计算。' }" ^
  "        'MX6CF new coverage=loaded-only' { Record '已找到对应指令，未观察到执行。' }" ^
  "        'MX6CF new coverage=unobserved' { Record '未能确认 CoreFoundation 使用了软件计算。' }" ^
  "        'MX6CF new issue=container-query' { Record '系统组件初始化时容器查询失败。' }" ^
  "        'MX6CF new issue=original-breakpoint' { Record '复现了原来的 CoreFoundation 断点。' }" ^
  "      }" ^
  "    };" ^
  "    Record ('exit='+$status); if($status -ne 0 -or $pass -ne 1){ throw 'test' }" ^
  "  } finally {" ^
  "    if($madeStage){ Clean '' $stage }; if($madeApp){ Clean $asApp $dir }" ^
  "  };" ^
  "  Record '跨线程组件读取检查通过。尚未验证 iOS 主屏。'; if(!$unclean){ $result=0 }" ^
  "} catch { Record $step };" ^
  "Write-Host '报告已保存在本文件夹内的 MateX6-CF-v10.txt。'; exit $result"
set "RC=%errorlevel%"
if defined OLDCP chcp %OLDCP% >nul
popd
if not defined MATEX6_NO_PAUSE pause
exit /b %RC%
