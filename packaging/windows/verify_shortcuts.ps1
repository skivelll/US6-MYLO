param([string]$Run="trial-01")
$ErrorActionPreference="Stop"
$trial=Join-Path (Join-Path $PSScriptRoot '..\..\..') $Run
$dst=Join-Path $trial "packaging-audit\links"
if (Test-Path -LiteralPath $dst) { throw "Use a fresh destination" }
[IO.Directory]::CreateDirectory($dst) | Out-Null
foreach($file in @('US6-MYLO.exe','CREATE_SHORTCUT.cmd')) { Copy-Item -LiteralPath (Join-Path "$trial\portable" $file) -Destination $dst }
Push-Location -LiteralPath $dst
try {
 & $env:ComSpec /d /c CREATE_SHORTCUT.cmd 
 if($LASTEXITCODE -ne 0){throw "Shortcut utility failed with $LASTEXITCODE"}
 $sh=New-Object -ComObject WScript.Shell
 $results=@()
 foreach($pair in @(@("MYLO.lnk",""),@("MYLO-Editor.lnk","--local"))) {
   $f=(Join-Path $dst $pair[0]);$l=$sh.CreateShortcut($f);$ok=((Test-Path -LiteralPath $f) -and $l.TargetPath -eq (Join-Path $dst "US6-MYLO.exe") -and $l.Arguments -eq $pair[1] -and $l.WorkingDirectory -eq $dst)
   $results+= [pscustomobject]@{check=$pair[0];ok=[bool]$ok;target=$l.TargetPath;arguments=$l.Arguments;working_directory=$l.WorkingDirectory}
   if(!$ok){ throw "Bad shortcut: $f" }
 }
 $results | ConvertTo-Json | Set-Content -Encoding utf8 -LiteralPath "$trial\packaging-audit\links.json"
 Write-Output "PASS: two generated local shortcuts; default camera shortcut not launched"
}finally{Pop-Location}