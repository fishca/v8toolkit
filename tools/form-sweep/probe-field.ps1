# Поиск поля записи элемента по признаку из выгрузки.
#
# Модель формы строится двумя независимыми разборами — `Form.xml` и двоичной
# записи, — и расхождение в свойстве означает, что один из разборов не читает
# поле.  Когда у свойства есть явный признак в выгрузке (`<Visible>false</Visible>`,
# `<ShowTitle>false</ShowTitle>`, `<Enabled>false</Enabled>`), поле записи
# ищется замером: берутся элементы одного тега с признаком и без тега, у
# каждого снимается узел сериализации (`v8tool cf form … --node`), и печатаются
# поля, где все помеченные дают одно значение, все остальные — другое.
#
#   pwsh tools/form-sweep/probe-field.ps1 -Tag Button -Marker Visible -Value false
#   pwsh tools/form-sweep/probe-field.ps1 -Tag LabelDecoration -Marker Visible -Value false
#
# Замер по кнопкам выгрузки `ut-demo` УТ 11.5.22 (1228 форм `Documents`):
# поле 26 — видимость, поле 7 — доступность (ADR-0224, ADR-0225).
param(
    [Parameter(Mandatory = $true)][string]$Dump,
    [Parameter(Mandatory = $true)][Alias('Database')][string]$Base,
    [Parameter(Mandatory = $true)][string]$Tag,
    [Parameter(Mandatory = $true)][string]$Marker,
    [string]$Value = 'false',
    [string]$Tool = '',
    [string]$Kinds = 'Documents',
    [int]$Limit = 5
)

$ErrorActionPreference = 'Stop'
if ([string]::IsNullOrEmpty($Tool)) {
    $root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
    $Tool = Join-Path $root 'build\windows-ui\apps\cli\Release\v8tool.exe'
}
if (-not (Test-Path -LiteralPath $Tool)) { throw "v8tool не найден: $Tool" }
if (-not (Test-Path -LiteralPath $Base)) { throw "база не найдена: $Base" }

$marked = New-Object System.Collections.ArrayList
$plain = New-Object System.Collections.ArrayList
$tagPattern = '<' + $Tag + ' name="([^"]+)"[^>]*>(?<body>.*?)</' + $Tag + '>'
$markerPattern = '<' + $Marker + '>\s*' + $Value + '\s*</' + $Marker + '>'
foreach ($kind in ($Kinds -split ',')) {
    $kindDir = Join-Path $Dump $kind.Trim()
    if (-not (Test-Path -LiteralPath $kindDir)) { continue }
    foreach ($objectDir in Get-ChildItem -LiteralPath $kindDir -Directory) {
        $formsDir = Join-Path $objectDir.FullName 'Forms'
        if (-not (Test-Path -LiteralPath $formsDir)) { continue }
        foreach ($formDir in Get-ChildItem -LiteralPath $formsDir -Directory) {
            $file = Join-Path (Join-Path $formDir.FullName 'Ext') 'Form.xml'
            if (-not (Test-Path -LiteralPath $file)) { continue }
            $raw = [System.IO.File]::ReadAllText($file)
            foreach ($match in [regex]::Matches($raw, $tagPattern, 'Singleline')) {
                $body = $match.Groups['body'].Value
                $entry = [pscustomobject]@{
                    Object = $objectDir.Name; Form = $formDir.Name; Name = $match.Groups[1].Value
                }
                if ($body -match $markerPattern) {
                    [void]$marked.Add($entry)
                } elseif ($body -notmatch ('<' + $Marker + '>')) {
                    [void]$plain.Add($entry)
                }
            }
        }
    }
}
Write-Output ("{0} <{1}{2}>: с признаком {3}, без тега {4}" -f `
    $Tag, $Marker, $(if ($Value -ne '') { "=$Value" } else { '' }), $marked.Count, $plain.Count)

function Read-Fields($entry) {
    $lines = & $Tool cf form $Base $entry.Object --form $entry.Form --node $entry.Name 2>&1
    $fields = @{}
    foreach ($line in $lines) {
        $match = [regex]::Match($line.Trim(), '^\.(?<path>[0-9]+) = (?<value>.*)$')
        if ($match.Success) { $fields[$match.Groups['path'].Value] = $match.Groups['value'].Value }
    }
    return $fields
}

$markedNodes = @()
foreach ($entry in ($marked | Select-Object -First $Limit)) {
    $node = Read-Fields $entry
    if ($node.Count -gt 0) { $markedNodes += , $node }
}
$plainNodes = @()
foreach ($entry in ($plain | Select-Object -First ($Limit * 2))) {
    $node = Read-Fields $entry
    if ($node.Count -gt 0) { $plainNodes += , $node }
}
Write-Output ("узлов: с признаком {0}, без тега {1}" -f $markedNodes.Count, $plainNodes.Count)
if ($markedNodes.Count -eq 0 -or $plainNodes.Count -eq 0) { return }

$keys = @{}
foreach ($node in $markedNodes + $plainNodes) { foreach ($key in $node.Keys) { $keys[$key] = $true } }
foreach ($key in ($keys.Keys | Sort-Object { [int]$_ })) {
    $markedValues = @($markedNodes | ForEach-Object { $_.$key } | Select-Object -Unique)
    $plainValues = @($plainNodes | ForEach-Object { $_.$key } | Select-Object -Unique)
    if ($markedValues.Count -ne 1 -or $plainValues.Count -ne 1) { continue }
    if ($markedValues[0] -eq $plainValues[0]) { continue }
    if ($markedValues[0] -notmatch '^[0-9]+$' -or $plainValues[0] -notmatch '^[0-9]+$') { continue }
    $missingMarked = @($markedNodes | Where-Object { -not $_.ContainsKey($key) }).Count
    $missingPlain = @($plainNodes | Where-Object { -not $_.ContainsKey($key) }).Count
    Write-Output ("  поле {0}: с признаком {1}, без тега {2} (пропусков {3}/{4})" -f `
        $key, $markedValues[0], $plainValues[0], $missingMarked, $missingPlain)
}
