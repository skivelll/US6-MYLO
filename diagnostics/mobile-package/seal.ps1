$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Push-Location $root
try {
  $manifestPath = Join-Path $root 'SHA256SUMS.txt'
  $files = Get-ChildItem -File -Recurse -Force | Where-Object { $_.FullName -ne $manifestPath } | Sort-Object { $_.FullName.Substring($root.Length + 1).Replace('\','/') }
  $lines = foreach ($file in $files) {
    $relative = $file.FullName.Substring($root.Length + 1).Replace('\','/')
    $hash = (Get-FileHash -Algorithm SHA256 -LiteralPath $file.FullName).Hash.ToLowerInvariant()
    "$hash  $relative"
  }
  Set-Content -LiteralPath .\SHA256SUMS.txt -Value $lines -Encoding ascii
  "SEALED $($lines.Count) files"
}
finally { Pop-Location }
