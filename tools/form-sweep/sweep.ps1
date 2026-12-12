# Сверка двух разборов одной формы: из базы (`--open-form`) и из выгрузки
# (`--open-form-xml`).  Один и тот же менеджер форм читает `Form.xml` и
# двоичную запись конфигурации, и расхождение результатов — ошибка одного из
# двух разборов.  Скрипт снимает у каждой формы таблицу раскладки
# (`--form-preview-dump`), а в режиме `-Model` — ещё и модель
# (`--form-model-dump`: вид, флаги, заголовок, синоним, путь данных), и пишет
# сводку по формам.  Раскладка показывает следствие, модель — причину
# (ADR-0216).
#
#   pwsh tools/form-sweep/sweep.ps1 -Dump E:\dump\src -Base E:\base\1Cv8.1CD
#   pwsh tools/form-sweep/sweep.ps1 -Dump ... -Base ... -Limit 40 -Model
#
# Формы берутся из выгрузки: `<Dump>/<Kind>/<объект>/Forms/<форма>/Ext/Form.xml`,
# а в базе тот же объект ищется по имени объекта и имени формы.
param(
    [Parameter(Mandatory = $true)][string]$Dump,
    [Parameter(Mandatory = $true)][Alias('Database')][string]$Base,
    [string]$Out = 'form-sweep',
    [string[]]$Kinds = @('Documents', 'Catalogs', 'DataProcessors', 'Reports', 'CommonForms'),
    [int]$Limit = 0,
    [int]$Page = 0,
    [int]$Width = 1148,
    [string]$Designer = '',
    [switch]$Model
)

$ErrorActionPreference = 'Continue'
if ([string]::IsNullOrEmpty($Designer)) {
    $root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
    $Designer = Join-Path $root 'build\windows-ui\apps\designer\Release\v8designer.exe'
}
if (-not (Test-Path -LiteralPath $Designer)) { throw "конструктор не найден: $Designer" }
if (-not (Test-Path -LiteralPath $Base)) { throw "база не найдена: $Base" }

$Tsv = Join-Path $Out 'tsv'
New-Item -ItemType Directory -Force -Path $Tsv | Out-Null

$forms = New-Object System.Collections.ArrayList
foreach ($kind in $Kinds) {
    $kindDir = Join-Path $Dump $kind
    if (-not (Test-Path -LiteralPath $kindDir)) { continue }
    foreach ($objectDir in Get-ChildItem -LiteralPath $kindDir -Directory) {
        $formsDir = Join-Path $objectDir.FullName 'Forms'
        if (-not (Test-Path -LiteralPath $formsDir)) { continue }
        foreach ($formDir in Get-ChildItem -LiteralPath $formsDir -Directory) {
            $file = Join-Path (Join-Path $formDir.FullName 'Ext') 'Form.xml'
            if (Test-Path -LiteralPath $file) {
                [void]$forms.Add([pscustomobject]@{
                    Kind = $kind; Object = $objectDir.Name; Form = $formDir.Name; File = $file
                })
            }
        }
    }
}
Write-Output ("форм в выгрузке: {0}" -f $forms.Count)
if ($forms.Count -eq 0) { throw "в $Dump нет ни одной формы: проверьте -Kinds и путь выгрузки" }
if ($Limit -gt 0 -and $forms.Count -gt $Limit) { $forms = $forms[0..($Limit - 1)] }

# Модель сравнивается по строкам-элементам: служебные записи (подсказка,
# контекстное меню) в выгрузке не хранятся как дети, и их число заведомо
# разное, поэтому `children` в сравнении не участвует.  Ключ — путь в дереве,
# а не имя: одинаковые имена встречаются у разных таблиц.
function Read-Model([string]$path) {
    $rows = @{}
    if (-not (Test-Path -LiteralPath $path)) { return $rows }
    $lines = Get-Content -LiteralPath $path -Encoding UTF8
    if ($lines.Count -eq 0) { return $rows }
    $header = $lines[0] -split "`t"
    for ($i = 1; $i -lt $lines.Count; $i++) {
        $parts = $lines[$i] -split "`t"
        if ($parts.Count -lt $header.Count) { continue }
        $row = @{}
        for ($c = 0; $c -lt $header.Count; $c++) { $row[$header[$c]] = $parts[$c] }
        $rows[$row['path']] = $row
    }
    return $rows
}

$modelCompareProps = @('kind', 'type', 'groupKind', 'fieldKind', 'visible', 'showTitle',
                       'titleLocation', 'representation', 'formKind', 'multiLine',
                       'textEdit', 'width', 'height', 'maxWidth', 'autoMaxWidth',
                       'horizontal',
                       'fontStyle', 'fontHeight', 'fontBold', 'titleFontStyle',
                       'titleFontHeight', 'hyperlink', 'titleDataPath',
                       'caption', 'synonym', 'dataPath')
$modelPropTotals = @{}
$results = New-Object System.Collections.ArrayList
$index = 0
foreach ($form in $forms) {
    $index++
    $safe = ('{0:D3}-{1}-{2}' -f $index, $form.Object, $form.Form) -replace '[^\w\-\.]', '_'
    $xmlTsv = Join-Path $Tsv "$safe-xml.tsv"
    $dbTsv = Join-Path $Tsv "$safe-db.tsv"
    $xmlModel = Join-Path $Tsv "$safe-xml-model.tsv"
    $dbModel = Join-Path $Tsv "$safe-db-model.tsv"
    $xmlPng = Join-Path $Tsv "$safe-xml.png"
    $dbPng = Join-Path $Tsv "$safe-db.png"

    # Снимок вместе с таблицей: без `--form-preview-screenshot` прогон не
    # пишет ничего, и «нет файла» означало бы «форма не открылась».
    #
    # Запуск повторяется: на 160 формах одиночный сбой (упавший процесс)
    # иначе выглядит как «формы нет в базе» и портит итог замера.  Вывод
    # последней попытки при провале пишется в `<форма>-fail.log` — по нему
    # видно, конструктор упал или не нашёл форму.
    #
    # `Start-Process -Wait` обязателен: конструктор — GUI-приложение, и при
    # запуске через `&` PowerShell возвращает управление, не дожидаясь
    # процесса.  Тогда проверка файла видит его отсутствие, повтор поднимает
    # второй экземпляр, и два конструктора идут внахлёст: часть таблиц терялась
    # (прогон давал «both-missing: 40» на 160 формах).
    $run = {
        param([string[]]$DesignerArgs, [string]$Output, [string]$FailLog)
        for ($attempt = 0; $attempt -lt 3; $attempt++) {
            $process = Start-Process -FilePath $Designer -ArgumentList $DesignerArgs `
                -NoNewWindow -Wait -PassThru `
                -RedirectStandardOutput "$Output.out" -RedirectStandardError "$Output.err"
            if (Test-Path -LiteralPath $Output) {
                Remove-Item -LiteralPath "$Output.out", "$Output.err" -ErrorAction SilentlyContinue
                return
            }
            Start-Sleep -Milliseconds 500
        }
        $text = "exit=$($process.ExitCode)`n"
        foreach ($suffix in @('.out', '.err')) {
            if (Test-Path -LiteralPath "$Output$suffix") {
                $text += "--- $suffix`n" + (Get-Content -LiteralPath "$Output$suffix" -Raw)
            }
        }
        $text | Set-Content -LiteralPath $FailLog -Encoding UTF8
        Remove-Item -LiteralPath "$Output.out", "$Output.err" -ErrorAction SilentlyContinue
    }
    $xmlArgs = @('--open-form-xml', $form.File, '--form-page', "$Page",
                 '--form-preview-width', "$Width", '--form-preview-dump', $xmlTsv,
                 '--form-preview-screenshot', $xmlPng, '--form-model-dump', $xmlModel,
                 '--theme', '1c', '--appearance', 'light')
    & $run $xmlArgs $xmlTsv (Join-Path $Tsv "$safe-xml-fail.log")
    $dbArgs = @($Base, '--open-form', $form.Object, $form.Form, '--form-page', "$Page",
                '--form-preview-width', "$Width", '--form-preview-dump', $dbTsv,
                '--form-preview-screenshot', $dbPng, '--form-model-dump', $dbModel,
                '--theme', '1c', '--appearance', 'light')
    & $run $dbArgs $dbTsv (Join-Path $Tsv "$safe-db-fail.log")

    $status = 'both-missing'
    $diff = 0
    $rows = 0
    $modelDiff = ''
    $modelRows = 0
    $missing = 0
    $modelPropText = ''
    if ((Test-Path -LiteralPath $xmlTsv) -and (Test-Path -LiteralPath $dbTsv)) {
        $a = Get-Content -LiteralPath $xmlTsv -Encoding UTF8
        $b = Get-Content -LiteralPath $dbTsv -Encoding UTF8
        $rows = $a.Count
        $diff = (Compare-Object $a $b | Measure-Object).Count
        $status = if ($diff -eq 0) { 'same' } else { 'differs' }
    } elseif (Test-Path -LiteralPath $xmlTsv) { $status = 'db-missing' }
    elseif (Test-Path -LiteralPath $dbTsv) { $status = 'xml-missing' }

    if ($Model -and $status -ne 'both-missing') {
        $xmlRows = Read-Model $xmlModel
        $dbRows = Read-Model $dbModel
        $differing = New-Object System.Collections.ArrayList
        $counts = @{}
        foreach ($path in $xmlRows.Keys) {
            if ($xmlRows[$path]['service'] -ne '0') { continue }
            if (-not $dbRows.ContainsKey($path)) {
                $missing++
                [void]$differing.Add(('{0}: нет в базе' -f $xmlRows[$path]['name']))
                continue
            }
            $changed = @()
            foreach ($prop in $modelCompareProps) {
                if ($xmlRows[$path][$prop] -ne $dbRows[$path][$prop]) {
                    $changed += ('{0}:{1}/{2}' -f $prop, $xmlRows[$path][$prop], $dbRows[$path][$prop])
                    if ($counts.ContainsKey($prop)) { $counts[$prop]++ } else { $counts[$prop] = 1 }
                }
            }
            if ($changed.Count -gt 0) {
                [void]$differing.Add("$($xmlRows[$path]['name']) $($changed -join ',')")
            }
        }
        $modelRows = $differing.Count - $missing
        $modelDiff = $differing -join ' | '
        $modelPropText = (($counts.GetEnumerator() | Sort-Object Value -Descending |
            ForEach-Object { '{0}={1}' -f $_.Key, $_.Value }) -join ';')
        foreach ($key in $counts.Keys) {
            if ($modelPropTotals.ContainsKey($key)) { $modelPropTotals[$key] += $counts[$key] }
            else { $modelPropTotals[$key] = $counts[$key] }
        }
    }

    Write-Output ("[{0}/{1}] {2}/{3}/{4}: {5} (строк {6}, расхождений {7}){8}" -f `
        $index, $forms.Count, $form.Kind, $form.Object, $form.Form, $status, $rows, $diff,
        $(if ($modelDiff) { " модель: $modelDiff" } else { '' }))
    [void]$results.Add([pscustomobject]@{
        Kind = $form.Kind; Object = $form.Object; Form = $form.Form
        Status = $status; Rows = $rows; Diff = $diff
        ModelRows = $modelRows; Missing = $missing; ModelProps = $modelPropText
        Model = $modelDiff
    })
}

$report = Join-Path $Out 'sweep-report.tsv'
$results | Export-Csv -LiteralPath $report -Delimiter "`t" -NoTypeInformation -Encoding UTF8
Write-Output ''
Write-Output '=== итог ==='
$results | Group-Object Status | ForEach-Object { '{0}: {1}' -f $_.Name, $_.Count }
if ($Model) {
    $totalRows = ($results | Measure-Object -Property ModelRows -Sum).Sum
    $totalMissing = ($results | Measure-Object -Property Missing -Sum).Sum
    Write-Output ("модель: строк с расхождениями {0}, нет в базе {1}" -f $totalRows, $totalMissing)
    if ($modelPropTotals.Count -gt 0) {
        $line = ($modelPropTotals.GetEnumerator() | Sort-Object Value -Descending |
            ForEach-Object { '{0}={1}' -f $_.Key, $_.Value }) -join ', '
        Write-Output ("свойства модели: {0}" -f $line)
    }
}
Write-Output ("отчёт: {0}" -f $report)
