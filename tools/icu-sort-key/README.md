# Генератор таблицы строкового ключа ICU 4.6

`generate.py` выгружает коллационные данные из DLL ICU 4.6, которые
поставляет 1С:Предприятие, и пишет таблицу для кодировщика строкового ключа
индекса (`libs/storage/src/index_key.cpp` использует
`libs/storage/src/index_key_icu46.inc`).

Зачем это нужно и откуда взялись настройки — [ADR-0027](../../docs/adr/0027-icu-collation-reference.md);
устройство кодировщика — [docs/internal/icu-sort-key.md](../../docs/internal/icu-sort-key.md).

## Запуск

```
python tools/icu-sort-key/generate.py \
    --icu-bin "C:\Program Files\1cv8\8.3.27.1989\bin" \
    --output libs/storage/src/index_key_icu46.inc
```

Нужен Python 3 (стандартная библиотека, `ctypes`) и установленная 1С с файлами
`icuin46.dll`, `icuuc46.dll`, `icudt46.dll` в `--icu-bin`. Ни ICU SDK, ни
заголовочные файлы не требуются.

Скрипт детерминирован: при тех же DLL он пишет тот же файл. Сгенерированный
include закоммичен, сборка без Python не нужна.

## Что выгружается

- элементы коллации каждого кодпойнта поддерживаемых блоков
  (`ucol_openElements`/`ucol_next`) — сырые 32-битные CE ICU;
- ненулевые канонические классы комбинируемости (`u_getCombiningClass`);
- контракции (`ucol_getContractionsAndExpansions`), только двухкодпойнтные.

Параметры коллатора зашиты в скрипт и повторяют платформу: локаль `ru`,
strength `SECONDARY`, нормализация **выключена**, alternate `NON_IGNORABLE`.

Набор блоков — константа `RANGES` в скрипте: Basic Latin, Latin-1, Latin
Extended-A/B, IPA, Spacing Modifier Letters, Combining Diacritical Marks,
Cyrillic, Cyrillic Supplement, Cyrillic Extended-A/B/C, Latin Ext-C/D, Latin
Extended Additional, Phonetic Extensions, Combining Diacritical Marks
Extended/Supplement, General Punctuation, Superscripts and Subscripts,
Currency Symbols, Letterlike Symbols, Number Forms, латинские лигатуры.

## Данные и лицензия

Данные — производная Unicode Character Database / ICU collation data:
Copyright (c) 1991-2011 Unicode, Inc., распространяется по
[Unicode License](https://www.unicode.org/license.txt). Уведомление включено
в шапку сгенерированного файла.

## Когда платформа обновится

Таблица привязана к ICU 4.6 (UCA 6.0). Если новая 1С начнёт строить другие
ключи, это покажет `v8tool 1cd index --check` на копии базы. Тогда нужно
перегенерировать таблицу из DLL новой установки и перепроверить векторы
`tests/test_storage_index_keys.cpp` оракулом
(`/IBCheckAndRepair -ReIndex` + `1cd index --raw`).
