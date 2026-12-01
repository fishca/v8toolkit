# Строковый ключ 1CD = sort key ICU 4.6: реализация

Справочник по коду, который считает строковый ключ индекса; решение и
доказательства — [ADR-0027](../adr/0027-icu-collation-reference.md).

## Настройки эталона

```
coll = ucol_open("ru");
ucol_setAttribute(coll, UCOL_STRENGTH = 5, UCOL_SECONDARY = 1);
ucol_setAttribute(coll, UCOL_NORMALIZATION_MODE = 4, UCOL_OFF = 16);
ucol_setAttribute(coll, UCOL_ALTERNATE_HANDLING = 1, UCOL_NON_IGNORABLE = 21);
ucol_getSortKey(coll, text, len, buf, 3 * len + 2);
```

- `ucol_getSortKey` при strength `SECONDARY` вызывает `ucol_calcSortKey`
  (`source/i18n/ucol.cpp:4656`), а не `ucol_calcSortKeySimpleTertiary`.
- Нормализация **выключена**: строка сравнивается ровно как сохранена.
  Предкомпонованная буква и разложение дают один ключ, только если их
  элементы складываются в одну последовательность (`ё`, `й`, `ї`, `ў`, `ґ`).
  Переставленные марки дают разные ключи.
- 1С дополнительно отбрасывает хвостовые `U+0020`; NBSP и em space — нет.
- Платформа получает полный ключ и оставляет `3·len + 2` байт (ширина ключа
  `NVC`-поля). Для 50 букв `ё` полный ключ 153 байта, в индексе 152.

Проверка: `Проверено ключей … расхождений: 0` у `v8tool 1cd index --check` на
копии эталонной базы после `/IBCheckAndRepair -ReIndex`.

## Данные

Генератор: `tools/icu-sort-key/generate.py`, выход
`libs/storage/src/index_key_icu46.inc`. Требуются только DLL из установки 1С:

```
python tools/icu-sort-key/generate.py \
    --icu-bin "C:\Program Files\1cv8\8.3.27.1989\bin" \
    --output libs/storage/src/index_key_icu46.inc
```

Генератор через `ucol_openElements`/`ucol_next` выгружает:

1. элементы каждого кодпойнта набора (сырые 32-битные ICU CE: основной вес
   `16` бит, вторичный `8`, третичный байт с маркером продолжения `0xC0`);
2. ненулевые канонические классы комбинируемости (`u_getCombiningClass`);
3. контракции (`ucol_getContractionsAndExpansions`).

Текущий объём: **2455 кодпойнтов, 3803 элемента, 194 класса, 6 контракций**,
≈88 КиБ сгенерированного include. Данные — производная Unicode/ICU, лицензия
указана в шапке файла.

Набор блоков (константа `RANGES` в генераторе): Basic Latin, Latin-1,
Latin Extended-A/B, IPA, Spacing Modifier Letters, Combining Diacritical
Marks, Cyrillic, Cyrillic Supplement, Cyrillic Extended-A/B/C, Latin Ext-C/D,
Latin Extended Additional, Phonetic Extensions, Combining Diacritical Marks
Extended/Supplement, General Punctuation, Superscripts and Subscripts,
Currency Symbols, Letterlike Symbols, Number Forms, латинские лигатуры.
Символы вне набора кодировщик отклоняет.

## Порт алгоритма

`libs/storage/src/index_key.cpp`:

1. **Разбор UTF-16** → кодпойнты; одиночные суррогаты и символы вне набора —
   ошибка с кодом `U+XXXX`.
2. **Контракции.** Двухкодпойнтные записи: `l·`, `L·`, `И`/`и` + `U+0306`,
   `И`/`и` + `U+0308`.
   - Сначала проверяется точное совпадение пары; оно важнее одиночного
     символа.
   - Иначе — поиск «вразрыв», как в `getDiscontiguous` ICU: пропускаются
     комбинируемые знаки (`ccc != 0`) после первого несовпавшего символа;
     первый пропускаемый знак должен иметь `0 < ccc ≤ maxCC`, где `maxCC` —
     максимальный класс замыкающих символов контракции (230 у `И`+марка,
     0 у `l·`); ожидаемый символ принимается, только если его класс
     отличается от класса непосредственно предыдущей марки. Пропущенные
     знаки дают элементы **после** элементов контракции.
3. **Запись ключа** — порт `ucol_calcSortKey` для strength `SECONDARY`
   (`.cpp:4770-5450`): основной уровень со сжатием ведущего байта, затем
   `0x01`, затем вторичный уровень со сжатием серий общих весов `0x05`,
   затем `0x00`.

Состояние writer'а: `leadPrimary = 0`, `count2 = 0`. Для каждого CE
(`primary1`, `primary2`, `secondary`; CE = 0 пропускается):

```
# основной уровень
if primary1 != 0:
    if continuation:              # у CE выставлены биты 0xC0 в третичном байте
        emit primary1; if primary2: emit primary2
    elif primary1 == leadPrimary:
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
if secondary != 0:
    if secondary == 0x05 and not continuation:
        ++count2
    else:
        flush_count2(if secondary > 0x05 else "bottom")
        emit secondary

# в конце строки
if count2: flush_count2("bottom")
emit 0x01                       # UCOL_LEVELTERMINATOR
emit secondaries
emit 0x00
```

`flush_count2` для «сверху» (`secondary > 0x05`): пока `count2 > 64` — байт
`0x46`, `count2 -= 64`; затем `0x86 - (count2-1)`. Для хвоста — `0x05 +
(count2-1)`, по 64 — `0x45`. Константы (`ucol_imp.h:395,645-715`):
`UCOL_LEVELTERMINATOR = 0x01`, `UCOL_BYTE_SHIFT_PREFIX = 0x03`,
`UCOL_BYTE_UNSHIFTED_MAX = 0xFF`, `UCOL_BYTE_FIRST_NON_LATIN_PRIMARY = 0x5B`,
`maxRegularPrimary = 0x7A`, `UCOL_COMMON2 = 0x05`, `UCOL_COMMON_TOP2 = 0x86`,
`UCOL_TOP_COUNT2 = UCOL_BOT_COUNT2 = 64`.

Элементы с `primary1 == 0` (чистые акценты и игнорируемые символы) основной
уровень не пишут; CE = 0 полностью игнорируется (мягкий перенос, BOM, ZWJ).

## Обрезка

`encodeFieldKey` считает полный ключ и оставляет `3·field.length + 2` байт —
ровно как платформа. Для `ё` это заметно: ключ на символ длиннее трёх байт,
и строка из 50 `ё` теряет последний байт.

## Проверка

- `tests/test_storage_index_keys.cpp` — 423 посимвольных вектора и 20 строк
  из [0026], 36 векторов расширенного набора (все измерены на платформе).
- Платформенный фаззинг: 4 раунда × 36 записей × 10 индексов = 1440 ключей,
  `1cd index --check` — 0 расхождений.
- Python-модель против ICU 4.6 с теми же настройками: все 2455 кодпойнтов и
  30 000 случайных строк побайтово — 0 расхождений.
- На синтетической базе правка индексируемого поля, вставка/удаление,
  `verify --indexes` — чисто.

## Открытые края

- `NC`-поля (строки фиксированной длины) в индексах не поддержаны.
- Расширение на другие письменности — добавление блоков в `RANGES` и
  повторная выгрузка; код кодировщика не меняется.
- При обновлении 1С нужно перепроверить версию ICU: таблица привязана к 4.6
  (UCA 6.0).
