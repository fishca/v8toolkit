# Проверка записи в файловую базу платформой 1С: выгрузка конфигурации и
# обновление конфигурации базы данных.  Используется как независимая проверка
# после правок v8toolkit (ADR-0038…0104); в CI не входит — платформы там нет.
#
#   pwsh tools/platform-check/check.ps1 -Base C:\temp\base -Dump C:\temp\dump
#
# -Base — каталог файловой базы или файл 1Cv8.1CD; -Platform — путь к 1cv8.exe
# нужной версии.  Коды возврата печатаются; при ненулевом коде скрипт выходит
# с кодом 1.

param(
    [Parameter(Mandatory = $true)][string]$Base,
    [string]$Dump = '',
    [string]$Platform = 'C:\Program Files\1cv8\8.3.27.1989\bin\1cv8.exe'
)

$ErrorActionPreference = 'Stop'

if (-not (Test-Path -LiteralPath $Platform)) {
    throw "Не найден 1cv8.exe: $Platform"
}
$basePath = (Resolve-Path -LiteralPath $Base).Path
if (Test-Path -LiteralPath $basePath -PathType Leaf) {
    $basePath = Split-Path -LiteralPath $basePath -Parent
}
if (-not $Dump) {
    $Dump = Join-Path $basePath 'v8tool-dump'
}
$logDir = Join-Path $basePath 'v8tool-logs'
New-Item -ItemType Directory -Force -Path $logDir | Out-Null

function Invoke-Designer {
    param([string[]]$DesignerArgs, [string]$LogName)
    $log = Join-Path $logDir $LogName
    Remove-Item -LiteralPath $log -Force -ErrorAction SilentlyContinue
    $arguments = $DesignerArgs + @("/Out`"$log`"", '/DisableStartupDialogs')
    $process = Start-Process -FilePath $Platform -WindowStyle Hidden -Wait -PassThru `
        -ArgumentList $arguments
    if (Test-Path -LiteralPath $log) {
        Get-Content -LiteralPath $log | ForEach-Object { Write-Host "    $_" }
    }
    return [int]$process.ExitCode
}

Write-Host "База:      $basePath"
Write-Host "Платформа: $Platform"

$dumpCode = Invoke-Designer -LogName 'dump.log' -DesignerArgs @(
    'DESIGNER', "/F`"$basePath`"", "/DumpConfigToFiles`"$Dump`""
)
Write-Host "DumpConfigToFiles: код $dumpCode"

$applyCode = Invoke-Designer -LogName 'apply.log' -DesignerArgs @(
    'DESIGNER', "/F`"$basePath`"", '/UpdateDBCfg'
)
Write-Host "UpdateDBCfg:       код $applyCode"
Write-Host "Выгрузка:          $Dump"

if ($dumpCode -ne 0 -or $applyCode -ne 0) {
    Write-Host 'Проверка платформой не пройдена.'
    exit 1
}
Write-Host 'Проверка платформой пройдена.'
exit 0
