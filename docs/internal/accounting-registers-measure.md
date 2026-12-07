# Замер регистров бухгалтерии (8.3.27)

Подготовка волны issue #40.  Замер сделан на пустой файловой базе 8.3.27:
XML-выгрузка демонстрационной конфигурации (`ДемонстрационнаяКонфигурацияУ
правляемоеПриложение`) загружена `ibcmd config import`, затем в выгрузку
добавлены план счетов `ТестовыйПлан` и регистр бухгалтерии `ТестовыйБух`,
применено `ibcmd config apply`.  Варианты: без корреспонденции, с
корреспонденцией, без измерений, без ресурсов, без документа-регистратора,
с настройками (`PeriodAdjustmentLength`, `EnableTotalsSplitting`,
`DataLockControlMode`, `FullTextSearch`), для строковых измерений и
двух ресурсов.  Сняты описатель `CONFIG`, `DBNames`, `DBSCHEMA`, поля и
индексы таблиц.

## Что движок уже умеет и чего требует платформа

- Регистр **без ресурсов** платформа не принимает: «У регистра не определено
  ни одного ресурса».
- Регистр **без документа-регистратора** не принимает: «Ни один из документов
  не является регистратором для регистра».
- Без измерений регистр принимается (таблица без полей измерений).
- Смена `Correspondence` меняет стандартные реквизиты (см. ниже) и набор
  таблиц; вызов `config apply` после импорта — код 0.

## Описатель

Вид `AccountingRegister` — коллекция
`2deed9b8-0056-4ffe-a473-c20a6c32a0bc`.  Корень: `{1,<заголовок>,6,<6
коллекций>}`.  Заголовок — 31 элемент:

```
0,1   : 22,22 — при PeriodAdjustmentLength=0 первое число 21, а второго
        элемента нет: заголовок короче на один элемент (s-pa0 даёт 30
        элементов, и последним остаётся 0);
2..15 : 14 UUID — семь пар: запись, ExtDimensions, набор записей, ключ записи,
        выборка, список, менеджер;
16    : {0,{3,{1,0,uuid},имя,синоним,комментарий,0,0,000…,0}};
17,18 : 1,1 (стандартные команды, справка);
19    : UUID плана счетов;
20    : 00000000-… (основная форма списка);
21    : корреспонденция: 0 или 1;
22    : DataLockControlMode (0 — Automatic, 1 — Managed);
23    : FullTextSearch (1 — Use, 0 — DontUse);
24    : EnableTotalsSplitting (0/1);
25    : блок стандартных реквизитов {1,{1,N,…}};
26    : 00000000-…;
27,28 : представление списка и расширенное представление;
29    : {0};
30    : PeriodAdjustmentLength (число; при нуле — 0, и заголовок
        30-элементный).
```

Коллекции в корне (порядок как в тексте): измерения
`35b63b9d-0adf-4625-a047-10ae874c19a3`, макеты
`3daea016-69b7-4ed4-9453-127911372fe6`, ресурсы
`63405499-7491-4ce3-ac72-43433cbe4112`, затем три пустые коллекции:
`7162da60-f7fe-4d78-ad5d-e31700f9af18`, `9d28ee33-9c7e-4a1b-8f13-50aa9b36607b`
и `d3b5d6eb-4ea2-4610-a3e2-624d4e815934` (реквизиты, формы и команды —
заполняются платформой при их наличии).

Блок стандартных реквизитов:
- без корреспонденции — 7 реквизитов: коды `-30, -10, -9, -5, -4, -3, -2`;
- с корреспонденцией — 6: `-30, -10, -5, -4, -3, -2` (код `-9` — «Correspond»,
  поле `_CORRESPOND` есть только у некорреспондирующего регистра).
- Карта типа одна и та же у всех, кроме `-3` (регистратор) и `-2` (период):
  у них включено «выдавать ошибку» при проверке заполнения (плюс синонимы).
- UUID типа стандартного реквизита — `510405d3-2a0c-4fea-960a-7fee59b32f9b`.

## Физические таблицы

Имена: движения `_AccRg<NN>`, итоги по счетам `_AccRgAT0<NN>`, итоги по
корреспонденциям `_AccRgCT<NN>` (только при `Correspondence=true`), опции
`_AccRgOpt<NN>`.  Номера берутся подряд из внешнего счётчика `DBNames`
(на замере: `AccRg` 217, поля 218/219, `ByDim` 220, `AccRgAT0` 221,
`TurnoverDt`/`TurnoverCt`/`Turnover` 222–224, `AccRgCT` 225, `AccRgOpt` 226).

Движения, без корреспонденции: `_PERIOD` DT, `_PERIODADJUSTMENT` N1,
`_RECORDERRREF` B16, `_LINENO` N9, `_ACTIVE` L, `_CORRESPOND` N1,
`_ACCOUNTRREF` B16, затем измерения и ресурсы (`_FLD<n>`, у ссылки `RREF`).
С корреспонденцией вместо `_CORRESPOND`/`_ACCOUNTRREF` — `_ACCOUNTDTRREF` B16
и `_ACCOUNTCTRREF` B16.

Индексы движений:
- без корреспонденции: `_ACCRG<NN>_1` уникальный (Period, PeriodAdjustment,
  Recorder, LineNo), `_2` уникальный (Recorder, LineNo), `_3` (Account, все
  измерения, Period, PeriodAdjustment, Recorder, LineNo), далее по индексу на
  измерение `_ACCRG<NN>_<4+i>` (измерение, Period, PeriodAdjustment, Recorder,
  LineNo);
- с корреспонденцией: `_1`, `_2`, затем `_3` (AccountDt, …, …) и `_4`
  (AccountCt, …), затем индексы измерений.

Итоги `_AccRgAT0<NN>`: `_ACCOUNTRREF`, `_PERIOD`, измерения, а на каждый
ресурс — четыре числовых поля: `<Fld>` (остаток; числовое расширяется на 6
разрядов: N15,2 → N21,2), `_TURNOVERDT<f>`, `_TURNOVERCT<f>`, `_TURNOVER<f>`.
`_SPLITTER` N10 появляется **тогда и только тогда**, когда включён
`EnableTotalsSplitting` (варианты `s-split`, `settings`, а также первые
замеры `base`/`corr`, где свойство было включено): при выключенном
разделителе его нет ни в итогах, ни в индексе.  Артефакт `N0` у ресурса
первого замера к появлению `_SPLITTER` отношения не имеет — это ошибка
исходного замерного регистра.  Индекс — уникальный `_ACCRGAT0<NN>_1`
(Account, Period, все измерения, [Splitter]).

Итоги по корреспонденциям `_AccRgCT<NN>`: `_PERIOD`, `_ACCOUNTDTRREF`,
`_ACCOUNTCTRREF`, измерения, ресурсы (числа расширены), `_SPLITTER` N10 при
включённом `EnableTotalsSplitting`; индексы `_ACCRGCT<NN>_1` (Period,
AccountDt, AccountCt, измерения, Splitter), `_2` (Period, AccountCt,
AccountDt, …), `_3` (Period, неуникальный).

Опции `_AccRgOpt<NN>`: `_REGID` B16, `_PERIOD` DT, `_ACTUALPERIOD` L,
`_PERIODICITY` N2, `_REPETITIONFACTOR` N2, `_USETOTALS` N1, `_MINPERIOD` DT,
`_USESPLITTER` L, `_MINCALCULATEDPERIOD` DT; индекс `_ACCRGOPT<NN>_1`
уникальный по `_REGID`.  Платформа создаёт таблицу сама при применении
структуры; в замере после `config apply` в ней 0 или 2 записи.

`DBSCHEMA`:
- `{"AccRg<NN>","N",<NN>,"",…}` — поля Period/PeriodAdjustment/Recorder
  (`{"R",0,0,"Document<NN>",3}`)/LineNo/Active/(Correspond|AccountDt+AccountCt)/
  Fld<n>, индексы ByPeriod/ByRecorder/ByAccount (или ByAccountDt/ByAccountCt)/
  ByDim<fieldNumber>;
- `{"AccRgAT0<NN>","N",…}` — Account, Period, измерения, ресурсы,
  TurnoverDt/TurnoverCt/Turnover, индекс ByPeriod (Account, Period, измерения);
- `{"AccRgCT<NN>","N",…}` — Period, AccountDt, AccountCt, измерения, ресурсы,
  Splitter, индексы ByDt/ByCt/ByPeriod;
- `{"AccRgOpt<NN>","N",…}` — девять полей, индекс ByRegID.

`DBNames` получает строки: `{uuid,"AccRg",NN}`, на каждое измерение/ресурс —
`{fieldUuid,"Fld",n}`, на каждое измерение — `{dimUuid,"ByDim",n}`,
`{uuid,"AccRgAT0",n}`, на каждый ресурс — `{resUuid,"TurnoverDt",n}`,
`{resUuid,"TurnoverCt",n}`, `{resUuid,"Turnover",n}`, при корреспонденции
`{uuid,"AccRgCT",n}` и `{uuid,"AccRgOpt",n}`.

## Субконто

Вариант с `ExtDimensionTypes` (план видов характеристик
`ChartOfCharacteristicTypes.ВидыХарактеристик`, `MaxExtDimensionCount=2`)
прошёл импорт, но `config apply` упал: «Длина ключа индекса превышает
максимально допустимую `_AccRgAT1<NN>_1 (… _Value1_TYPE, _Value1_L, _Value1_N,
_Value1_T, _Value1_S, _Value1_RTRef, _Value1_RRRef)`».  Ошибка объясняется
типом значения плана: у демонстрационного `ВидыХарактеристик` в тип входит
`xs:string(1000)`, а строка композитного поля занимает `1000·2+2` байта —
ключ итогов не влезает.

Повторный замер (2026-12-07, `C:\temp\subconto-measure`) снял ограничение:
в выгрузку добавлены план видов характеристик `ВидыСубконто` (тип значения —
только `CatalogRef.Организации` и `CatalogRef.Товары`), план счетов
`ПланСуб` (`ExtDimensionTypes=ChartOfCharacteristicTypes.ВидыСубконто`,
`MaxExtDimensionCount=2`) и регистр бухгалтерии `БухСуб` (одно измерение,
один ресурс `Сумма N15,2`, без корреспонденции); `config apply` прошёл.
Платформа завела, кроме движений `_AccRg228`, итогов `_AccRgAT0232` и опций
`_AccRgOpt240`:

- **итоги по счетам с субконто** `_AccRgAT1<NN>`, `_AccRgAT2<NN>` — по одной
  таблице на число субконто плана (`MaxExtDimensionCount`).  Поля: `_AccountRRef`
  B16, `_Period` DT, измерения, затем на каждое субконто
  `_Value<n>_TYPE` B1 (NULL), `_Value<n>_RTREF` B4 (NULL),
  `_Value<n>_RRREF` B16 (NULL, GUID), затем ресурсы и `TurnoverDt/Ct/Turnover`.
  AT1 — с `_Value1_*`, AT2 — с `_Value1_*` и `_Value2_*`.  Уникальный индекс
  `_AccRgAT<n><NN>_1` — (Account, Period, измерения, все `_Value1_*` … до
  `_Value<n>_*`).
- **таблица субконто** `_AccRgED<NN>` (ExtDimensions): `_PERIOD`,
  `_PERIODADJUSTMENT`, `_RECORDERRREF`, `_LINENO`, `_KINDRREF` B16 (вид
  субконто — ссылка на `Chrc<NN>`), `_VALUE_TYPE` B1, `_VALUE_RTREF` B4,
  `_VALUE_RRREF` B16.  Индексы: `_1` уникальный (Period, PeriodAdjustment,
  Recorder, LineNo, Kind), `_2` неуникальный (Recorder, LineNo), `_3`
  неуникальный (Value, Period, PeriodAdjustment).
- **таблица «видов субконто» плана счетов** `_Acc<NN>_ExtDim<NN>` (стандартная
  ТЧ `ExtDimensionTypes`): `_ACC<NN>_IDRREF` B16, `_KEYFIELD` B4,
  `_LINENO` N5, `_DIMKINDRREF` B16, `_DIMISMETADATA` L, `_TURNOVERONLY` L;
  запись `DBSCHEMA` — `{"ExtDim<NN>","I",0,"Acc<NN>",{4,{"LineNo",…},
  {"DimKind",…Chrc<NN>…},{"DimIsMetadata",…},{"TurnoverOnly",…}},{0},
  {1,{"ByLineNo",1,{3,"ID","LineNo","DimKind"},…}},…}`, строка `DBNames` —
  `{planUuid,"ExtDim",<NN>}`.
- `DBNames` регистра: `{reg,"AccRg",…}`, поля, `ByDim`, `{reg,"AccRgAT0",…}`,
  обороты, затем `{reg,"AccRgAT1",n}`, `{reg,"AccRgAT2",n}`,
  `{reg,"AccRgED",n}`, `{reg,"AccRgOpt",n}` — без UUID полей.
- движения при субконто **не меняются**: значения лежат в `_AccRgED`, а не в
  `_AccRg`.

Состав композитного поля `_Value<n>_*` выводится из типа значения плана
видов характеристик: `TYPE` всегда, `RTREF`/`RRREF` — если в типе есть
ссылки, `L`/`N`/`T`/`S` — по примитивам типа (в замере примитивов нет, и
полей `_L/_N/_T/_S` нет).  Замер в `C:\temp\subconto-measure` (`dump-sub2`,
`base-sub2`, `desc-sub2.txt`, `dbschema-sub2.txt`, `dbnames-sub2.txt`).
Субконто реализуется следующей волной (issue #40, после ADR-0123).

## Итог волны

По этому замеру регистры бухгалтерии реализованы без платформы: вид
`AccountingRegister`, создание таблиц и `DBSCHEMA`/`DBNames`, чтение полей и
настроек, правка блокировки/поиска и удаление со ссылкой в документе —
ADR-0121.  Субконто, реквизиты и предопределённые счета остаются на
следующую волну: план видов характеристик готов (ADR-0123), замер состава
таблиц субконто сделан (см. выше).

## Файлы замера

`C:\temp\accreg-measure`: `dump-*` (выгрузки вариантов), `base-*` (базы после
`config apply`), `config-*` (извлечённые описатели), `schema-*` (записи
`DBSCHEMA`), `dbnames*.txt`, `plan_maps.json`/`plan_template.txt` (шаблон
плана счетов, из которого собран `chart_of_accounts_template.h`).
