$ErrorActionPreference = 'Stop'
$target = 'D:\lrfhss_engineering\matlab_decode'
New-Item -ItemType Directory -Force -Path $target | Out-Null
Get-ChildItem -LiteralPath $PSScriptRoot | Where-Object { $_.Name -ne 'install_to_D.ps1' } | ForEach-Object {
    Copy-Item -LiteralPath $_.FullName -Destination $target -Recurse -Force
}
Write-Host "Installed MATLAB decoder to $target"
Write-Host "Open MATLAB, cd('$target'), then run: run_lrfhss_decode"
