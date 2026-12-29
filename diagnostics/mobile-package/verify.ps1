$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $MyInvocation.MyCommand.Path
Push-Location $root
try {
  node --check .\mobile-diagnostic.js
  if ($LASTEXITCODE -ne 0) { throw 'mobile-diagnostic.js syntax check failed' }
  node --check .\fetch-adapter.js
  if ($LASTEXITCODE -ne 0) { throw 'fetch-adapter.js syntax check failed' }
  node --check .\browser-tests.js
  if ($LASTEXITCODE -ne 0) { throw 'browser-tests.js syntax check failed' }
  $OutputEncoding = [System.Text.UTF8Encoding]::new($false)
  $html = Get-Content .\index.html -Raw -Encoding UTF8
  if ($html -match '<a\b') { throw 'ordinary navigation link found in standalone fixture' }
  $css = Get-Content .\mobile-diagnostic.css -Raw
  if ($css -notmatch '\[hidden\]\s*\{\s*display\s*:\s*none\s*!important') { throw 'gated controls must be hidden when the gate is closed' }
  $inline = [regex]::Matches($html, '(?s)<script(?![^>]*\bsrc=)[^>]*>(.*?)</script>')
  $inlineIndex = 0
  foreach ($script in $inline) {
    $script.Groups[1].Value | node --check -
    if ($LASTEXITCODE -ne 0) { throw "inline script $inlineIndex syntax check failed" }
    $inlineIndex += 1
  }
  node .\browser-tests.js
  if ($LASTEXITCODE -ne 0) { throw 'browser tests failed' }
  $fixture = Get-Content .\fixtures\synthetic-mobile.json -Raw | ConvertFrom-Json
  if ($fixture.fixture_id -ne 'diag-mobile-synthetic-readonly-v1' -or $fixture.read_only -ne $true) { throw 'synthetic fixture invalid' }
  $example = Get-Content .\fixtures\partial-report.example.json -Raw | ConvertFrom-Json
  if ($example.schema -ne 'mylo.diagnostic.report.v1' -or $example.steps.Count -lt 1) { throw 'partial report fixture invalid' }
  $rows = Import-Csv .\MOBILE-DIAGNOSTIC-MATRIX.csv
  if ($rows.Count -lt 20) { throw 'matrix is incomplete' }
  if ($rows | Where-Object { $_.step_id -eq 'ios.download.manual' -and $_.expected_status -ne 'blocked' }) { throw 'hardware evidence must remain blocked' }
  if ($rows | Where-Object { $_.step_id -eq 'safari.reconnect.manual' -and $_.expected_status -ne 'blocked' }) { throw 'hardware evidence must remain blocked' }
  $source = Get-Content .\mobile-diagnostic.js -Raw
  if ($source -match '(?s)Runner\.prototype\.confirmManual.*?s\.requires_hardware\s*\?\s*\x27passed\x27') { throw 'manual browser confirmation cannot pass a hardware step' }
  $manifestPath = Join-Path $root 'SHA256SUMS.txt'
  $unlisted = Get-ChildItem -File -Recurse -Force | Where-Object { $_.FullName -ne $manifestPath } | ForEach-Object { $_.FullName.Substring($root.Length + 1).Replace('\','/') }
  $manifest = Get-Content .\SHA256SUMS.txt
  $listed = @()
  foreach ($line in $manifest) {
    if ($line -notmatch '^([0-9a-f]{64})  (.+)$') { throw "invalid manifest line: $line" }
    $expected = $Matches[1]
    $relative = $Matches[2]
    if ($relative -cnotin $unlisted -or $relative -in $listed) { throw "unexpected or duplicate manifest entry: $relative" }
    $listed += $relative
    $file = Join-Path $root $relative
    if (-not (Test-Path -LiteralPath $file -PathType Leaf)) { throw "missing manifest file: $relative" }
    $actual = (Get-FileHash -Algorithm SHA256 -LiteralPath $file).Hash.ToLowerInvariant()
    if ($actual -ne $expected) { throw "SHA mismatch: $relative" }
  }
  $missing = @($unlisted | Where-Object { $_ -notin $listed })
  $extra = @($listed | Where-Object { $_ -notin $unlisted })
  if ($missing.Count -or $extra.Count) { throw "manifest coverage mismatch; unlisted=$($missing -join ',') absent=$($extra -join ',')" }
  'VERIFY PASS: syntax, browser checks, shared schema, fixtures, matrix, manifest coverage and SHA'
}
finally { Pop-Location }
