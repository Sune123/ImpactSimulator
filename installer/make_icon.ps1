Add-Type -AssemblyName System.Drawing
$src = Join-Path $PSScriptRoot "..\build\ImpactSimulator.exe"
$dst = Join-Path $PSScriptRoot "..\assets\app.ico"
New-Item -ItemType Directory -Force -Path (Split-Path $dst) | Out-Null
$icon = [System.Drawing.Icon]::ExtractAssociatedIcon((Resolve-Path $src))
$fs = [System.IO.File]::Create($dst)
$icon.Save($fs)
$fs.Close()
Write-Output "Saved $dst"
