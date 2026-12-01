# Строковый ключ 1CD = sort key ICU 4.6: план реализации

Справочник для задачи «ключи для всего Unicode» по [ADR-0027](../adr/0027-icu-collation-reference.md).
Коротко: ключ индексируемого строкового поля 1CD байт в байт совпадает с
`ucol_getSortKey` ICU 4.6 для локали `ru`, strength `SECONDARY`, normalization
`ON`, alternate `NON_IGNORABLE`, после отбрасывания хвостовых `U+0020`.

## Источники

- Данные и код: `C:\Program Files\1cv8\<версия>\bin\icuuc46.dll`,
  `icuin46.dll`, `icudt46.dll` (в поставке есть и 5.6; для ключей нужна 4.6).
- Исходники: GitHub `unicode-org/icu`, тег `icu-release-4-6-1`
  (`source/i18n/ucol.cpp`, `source/i18n/ucol_imp.h`).
- UCA 6.0: `https://www.unicode.org/Public/UCA/6.0.0/allkeys.txt`.

## Точка входа

```
coll = ucol_open("ru");
ucol_setAttribute(coll, UCOL_STRENGTH = 5, UCOL_SECONDARY = 1);
ucol_setAttribute(coll, UCOL_NORMALIZATION_MODE = 4, UCOL_ON = 17);
ucol_setAttribute(coll, UCOL_ALTERNATE_HANDLING = 1, UCOL_NON_IGNORABLE = 21);
ucol_getSortKey(coll, text, len, buf, 3*len + 2);
```

- `ucol_getSortKey` — `ucol.cpp:4251`; при strength ≤ tertiary работает
  `ucol_calcSortKeySimpleTertiary` (`:5293`, выбор в `:6870`).
- Для `ru` таблица перестановки ведущих байтов (`leadBytePermutationTable`)
  не используется: кириллица не переставляется перед латиницей, что видно по
  ключам (`еa` = `5c 34 03 27`, `aе` = `27 5c 34`).
- Нормализация — FCD (`:5325-5340`): перед кодированием строка приводится к
  быстрой канонической декомпозиции. В порте можно начать с NFD и сверить
  фаззингом; расхождения ловятся на комбинируемых знаках.

## Данные, которые нужно выгрузить

Из `icudt46.dll` через `ucol_openElements`/`ucol_next` (CE = 32 бита:
`primary << 16 | secondary << 8 | tertiary`):

1. Для каждого code point — список CE (`primary1`, `primary2`, `secondary`;
   tertiary не нужен при strength secondary). Список длиннее одного элемента —
   экспансия (`№`, `…`, `¼`, лигатуры); пустой/игнорируемый — мягкий перенос,
   BOM, ZWJ.
2. Контракции — кандидаты из многосимвольных строк `allkeys.txt` UCA 6.0
   (`l·`, `L·` и т. п.), проверенные через ICU.
3. Имплицитные веса для не assigned и CJK — по формулам ICU
   (`uprv_uca_getImplicitFromRaw`, `uprv_uca_getImplicitPrimary`,
   `ucol.cpp:931-1160`, ведущие `0xE0–0xE4`), а не таблицей.

Альтернатива — выгрузить CE всех code points и не портировать имплицитные
формулы; объём решает. Оценка: явные данные UCA 6.0 — около 23 тыс. строк,
поэтому компактный ресурс реалистичен.

### Измеренный объём (icu46 из 8.3.27.1989)

- code points с непустым набором CE — **1 111 423**;
- имплицитные (ведущий байт `0xE0–0xE4`) — **1 078 665**, явные — **32 758**
  (уникальных последовательностей среди них 28 822);
- компактная таблица явных (дельта code point + число CE + 3 байта на CE) —
  **276 570 байт ≈ 277 КиБ**; имплицитные диапазоны в таблицу не входят;
- у 407 явных символов больше трёх CE, максимум — 18.

Примеры выгруженных CE (первичный вес, вторичный вес):

| символ | CE |
|---|---|
| `е` | `5C34.05` |
| `ё` | `5C34.05`, `0000.9D` |
| `№` | `4100.05`, `4300.05` |
| `…` | `0900.05` × 3 |
| `½` | `1400.05`, `0D22.05`, `0400.00`, `1600.05` |
| `中` | `E004.05`, `6000.00` (имплицитный) |
| `가` | `780A.05`, `7834.05` (разложение на чамо) |
| мягкий перенос | — |
| комбинируемый акут `U+0301` | `0000.8D` |

CE с нулевым вторичным весом (как `6000.00` у `中`) на втором уровне не
считаются — поэтому «число элементов + 4» у CJK равно 5, как и у одной
кириллической буквы.

## Порт writer (только нужные ветки)

Состояние: `leadPrimary = 0`, `count2 = 0`. Для каждого CE
(`primary1`, `primary2`, `secondary`), в порядке сравнения:

```
# основной уровень
if primary1 != 0:
    if primary1 == leadPrimary:
        emit primary2
    else:
        if leadPrimary != 0:
            emit 0xFF if primary1 > leadPrimary else 0x03
        if primary2 == 0:
            emit primary1; leadPrimary = 0
        elif 0x5B <= primary1 <= 0x7A:            # isCompressible
            emit primary1; leadPrimary = primary1; emit primary2
        else:
            leadPrimary = 0; emit primary1; emit primary2

# вторичный уровень
if secondary != 0:              # для strength secondary всё, что не 0
    if secondary == 0x05:       # UCOL_COMMON2
        ++count2
    else:
        flush_count2(if secondary > 0x05 else "bottom")
        emit secondary

# в конце строки
if count2: flush_count2("bottom")     # = 0x05 + (count2-1), по 64 — 0x45
emit 0x01                              # UCOL_LEVELTERMINATOR
emit вторичные байты
emit 0x00
```

`flush_count2` для «сверху» (`secondary > 0x05`): пока `count2 > 64` —
байт `0x86 - 64 = 0x46`, `count2 -= 64`; затем `0x86 - (count2-1)`.
Для хвоста — `0x05 + (count2-1)`, по 64 — `0x45`. Если строка кончается
акцентом (`secondary > 0x05`), хвостового байта нет — только `0x01`.

Константы (`ucol_imp.h:395,645-715`): `UCOL_LEVELTERMINATOR = 0x01`,
`UCOL_BYTE_SHIFT_PREFIX = UCOL_BYTE_UNSHIFTED_MIN = 0x03`,
`UCOL_BYTE_COMMON = 0x05`, `UCOL_BYTE_FIRST_NON_LATIN_PRIMARY = 0x5B`,
`maxRegularPrimary = 0x7A`, `UCOL_BYTE_UNSHIFTED_MAX = 0xFF`,
`UCOL_COMMON_TOP2 = 0x86`, `UCOL_COMMON_BOT2 = 0x05`,
`UCOL_TOTAL2 = 0x80`, `UCOL_TOP_COUNT2 = 64`, `UCOL_BOT_COUNT2 = 64`.

## Ширина ключа и обрезка

1С отводит ключу `3·len + 2` байт (`len` — длина UTF-16) и просит у ICU буфер
этой ширины. При переполнении ICU возвращает `U_BUFFER_OVERFLOW_ERROR` и
заполненный префикс; 1С пишет именно префикс (у 255 букв `ё` — ровно 767 байт
без завершающего `00`). Порт должен повторять обрезку. Для CJK ключ на символ
длиннее трёх байт, поэтому обрезка возможна и её поведение нужно проверить
оракулом на длинных CJK-строках.

## Проверка

1. Фаззинг: наша реализация против `ucol_getSortKey_46` на случайных строках
   из всех диапазонов Unicode, плюс контракции, комбинируемые знаки, очень
   длинные строки (проверка обрезки). Сравнение побайтовое.
2. Оракул 1С (как в ADR-0026/0027): строки в копию эталонной базы,
   `/IBCheckAndRepair -ReIndex`, сверка с нашей реализацией.
3. Реальная база: `set`/`addrow`/`delrow` в индексируемом поле со строками
   всех скриптов, `verify --indexes`, повторная переиндексация 1С — ключи
   побайтово те же.

## Открытые вопросы

- Нужны ли данные для контракций в `ru` помимо root (проверить ICU: `l·`).
- Поведение при обрезке внутри вторичного уровня и на границе `0x01`.
- Объём выгруженной таблицы и способ её хранения (отдельный ресурс против
  сгенерированного `.inc`).
