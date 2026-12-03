$ErrorActionPreference = 'Stop'
Set-Location $PSScriptRoot

Write-Host "Verificando ferramentas..." -ForegroundColor Cyan
$cmake = Get-Command cmake -ErrorAction SilentlyContinue
if (-not $cmake) {
    Write-Host "Erro: CMake não encontrado no PATH" -ForegroundColor Red
    exit 1
}
Write-Host "CMake: $($cmake.Version)" -ForegroundColor Green

Write-Host "`nConfigurando projeto..." -ForegroundColor Cyan
cmake -S . -B build -G 'Visual Studio 17 2022' -A x64
if ($LASTEXITCODE -ne 0) { 
    Write-Host "Erro na configuração do CMake" -ForegroundColor Red
    exit $LASTEXITCODE 
}

Write-Host "`nCompilando..." -ForegroundColor Cyan
cmake --build build --config Release --parallel
if ($LASTEXITCODE -ne 0) { 
    Write-Host "Erro na compilação" -ForegroundColor Red
    exit $LASTEXITCODE 
}

Write-Host "`nExecutando testes..." -ForegroundColor Cyan
ctest --test-dir build -C Release --output-on-failure
if ($LASTEXITCODE -ne 0) { 
    Write-Host "Erro nos testes" -ForegroundColor Red
    exit $LASTEXITCODE 
}

$exe = "build\Release\FiskMediaWidget.exe"
if (Test-Path $exe) {
    $size = [math]::Round((Get-Item $exe).Length / 1KB, 2)
    Write-Host "`nCompilação concluída com sucesso!" -ForegroundColor Green
    Write-Host "Executável: $exe" -ForegroundColor Green
    Write-Host "Tamanho: $size KB" -ForegroundColor Green
} else {
    Write-Host "`nErro: Executável não foi gerado" -ForegroundColor Red
    exit 1
}

# Replace the distributed binary only after a successful build and test run.
$target = Join-Path $PSScriptRoot 'dist\FiskMediaWidget.exe'
Get-Process -Name FiskMediaWidget -ErrorAction SilentlyContinue | Where-Object {
    try { $_.Path -eq $target } catch { $false }
} | ForEach-Object { Stop-Process -Id $_.Id -Force; $_.WaitForExit() }
New-Item -ItemType Directory -Force -Path (Join-Path $PSScriptRoot 'dist') | Out-Null
Copy-Item -LiteralPath $exe -Destination $target -Force
Copy-Item -LiteralPath 'README.md' -Destination 'dist\README.md' -Force
Write-Host "Distribui??o atualizada: $target"
