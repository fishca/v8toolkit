# 0185. Свойства обычной группы в записи элемента: размеры, отступы, выравнивания, цвета

- **Статус:** implemented
- **Дата:** 2026-12-11
- **Связанные решения:** закрывает «остальные свойства группы не поддержаны» из
  [0184](0184-form-group-properties.md); продолжает запись свойств группы в
  [0077](0077-object-inspector.md)

## Контекст

[0184](0184-form-group-properties.md) разметил в узле расположения обычной
группы (поле 20) только пять свойств: ориентацию, поведение, представление,
показ заголовка и свёрнутость.  Остальное — отступы, выравнивания, растяжение,
размеры, ширина колонок, «через интервал», левое поле, цвета и заголовок
свёрнутой группы — оставалось неизвестным: часть из них в поле 20, а часть в
самой записи элемента, но где именно, замером установлено не было.

Сколько это значит на практике, видно по переписи выгрузки «Бухгалтерии
предприятия» (7 890 форм, 48 209 обычных групп, счёт по прямым детям
`<UsualGroup>`):

| Свойство | Групп | Свойство | Групп |
|---|---|---|---|
| `HorizontalStretch` | 7 359 | `VerticalSpacing` | 1 124 |
| `BackColor` | 5 020 | `ThroughAlign` | 1 124 |
| `Width` | 4 232 | `HorizontalSpacing` | 930 |
| `VerticalStretch` | 3 496 | `GroupHorizontalAlign` | 812 |
| `EnableContentChange` | 2 204 | `ControlRepresentation` | 710 |
| `Visible` | 2 026 | `GroupVerticalAlign` | 530 |
| `VerticalAlign` | 1 516 | `ChildItemsWidth` | 470 |
| `HorizontalAlign` | 1 315 | `ToolTipRepresentation` | 449 |
| `HorizontalStretch`+`VerticalStretch` вместе | 3 496 | `TitleFont` | 359 |
| | | `TitleTextColor` | 301 |

То есть без этих свойств группа в форме, созданной нашим писателем, остаётся
«плоской»: её нельзя ни растянуть, ни задать размер, ни покрасить, ни
выровнять содержимое.

## Замер

Протокол прежний: XML-выгрузка → правка `Form.xml` → `1cv8 DESIGNER
/LoadConfigFromFiles … /UpdateDBCfg` → разбор payload (`v8tool cf form … --node
ALL`, 8.3.27.1989).  Место — копия `awa_test_db` с формой «ФормаЭлемента»
справочника «Номенклатура».  Сначала по одному свойству на группу (три прогона,
37 групп), затем сочетания (два прогона, 20 групп).  Для каждой группы
сравнивалась вся запись элемента (`node` из 30 полей) с записью группы без
свойств — менялись только те положения, что в таблицах ниже.

### Свойства в самой записи элемента

| Свойство в XML | Положение | Значения |
|---|---|---|
| `<Enabled>false</Enabled>` | 10 | `0` (умолчание — 1) |
| `<ReadOnly>true</ReadOnly>` | 11 | `1` |
| `<Width>40</Width>` | 12 | число как есть; 0 — авто |
| `<Height>5</Height>` | 13 | число как есть; 0 — авто |
| `<HorizontalStretch>true</HorizontalStretch>` | 14 | `1` — да, `0` — нет, `2` — не задано (умолчание) |
| `<VerticalStretch>true</VerticalStretch>` | 15 | то же |
| `<TitleTextColor>#00FF00</TitleTextColor>` | 16 | запись цвета (см. ниже) |
| `<Visible>false</Visible>` | 22 у пустой группы | `0` (умолчание — 1); у группы с детьми сдвигается на `2 × число детей` — формула [0170](0170-form-pages-decorations-and-command-picture.md) |
| `<ToolTipRepresentation>…</ToolTipRepresentation>` | 23 у пустой группы | `1` — None, `2` — Balloon, `3` — Button, `5` — ShowTop, `6` — ShowLeft, `7` — ShowBottom, `8` — ShowRight; `0` — авто |
| `<GroupHorizontalAlign>…</GroupHorizontalAlign>` | 27 | `0` — Left, `1` — Center, `2` — Right, `3` — не задано |
| `<GroupVerticalAlign>…</GroupVerticalAlign>` | 28 | `0` — Top, `1` — Center, `2` — Bottom, `3` — не задано |

Положение 22 и всё, что после пар детей (`23`, `27`, `28`), считается от числа
детей: у группы с детьми сдвиг `2 × count`.  Доступность, «только чтение»,
размеры и растяжение стоят до счётчика детей и сдвига не имеют.

### Свойства в узле расположения (поле 20)

| Свойство в XML | Положение | Значения |
|---|---|---|
| `<ChildItemsWidth>…</ChildItemsWidth>` | 2 | `1` — Equal, `2` — LeftWide, `3` — LeftWidest, `4` — LeftNarrow, `5` — LeftNarrowest; `0` — не задано |
| `<BackColor>#123456</BackColor>` | 9 | запись цвета |
| `<ControlRepresentation>Picture</ControlRepresentation>` | 11 | `1`; платформа принимает у группы только `Picture` |
| `<ShowLeftMargin>false</ShowLeftMargin>` | 13 | `0` (умолчание — 1) |
| `<CollapsedRepresentationTitle>…</CollapsedRepresentationTitle>` | 14 | локализованная запись `{1,1,{"ru","…"}}` |
| `<HorizontalSpacing>Half</HorizontalSpacing>` | 15 | `1` — None, `2` — Half, `3` — Single, `4` — OneAndHalf, `5` — Double; `0` — не задано |
| `<VerticalSpacing>Double</VerticalSpacing>` | 16 | то же |
| `<HorizontalAlign>Center</HorizontalAlign>` | 17 | `0` — Left, `1` — Center, `2` — Right, `3` — не задано |
| `<VerticalAlign>Center</VerticalAlign>` | 18 | `0` — Top, `1` — Center, `2` — Bottom, `3` — не задано |
| `<ThroughAlign>DontUse</ThroughAlign>` | 19 | `0` — Use, `1` — DontUse; `2` — не задано |
| `<ChildrenAlign>…</ChildrenAlign>` | 20 | `1` — None (умолчание), `2` — ItemsLeftTitlesLeft, `3` — ItemsRightTitlesLeft, `5` — ItemsRightTitlesRight, `6` — TitlesLeftDataAuto |

**Ловушка замера:** «выравнивание детей» — это **двадцатое** положение, а не
двадцать первое.  Первый заход правки писал значение в 21-е, которое у группы
всегда `1`; платформа принимала `/UpdateDBCfg` (код 0), но на
`/DumpConfigToFiles` отвечала «Ошибка формата потока» — то есть испорченную
запись сохраняла, а прочитать уже не могла.  Двадцать первое положение
(`[20].21`) остаётся единицей и не трогается.

### Цвет в записи

Цвет — `{3, режим, {значение}}`: режим `4` — цвет не задан (`{3,4,{0}}`,
умолчание), режим `0` — абсолютный цвет, причём `#123456` даёт 5 649 426, то
есть значение упаковано как `R + G·256 + B·65536` (BGR, как `COLORREF`), режим
`2` — именованный цвет web (номер в таблице платформы: `Red` — 119), режим
`3` — ссылка на элемент стиля.  Режимы 0 и 2 сверены с читателем записи
([0132](0132-binary-form-geometry-and-styles.md), [0137](0137-form-look-of-configurator.md)):
`web:Red` из выгрузки дал ровно `{3,2,{119}}`, что совпало с таблицей
`webColorName`.

### Что платформа игнорирует или не принимает

| Свойство | Что происходит |
|---|---|
| `<United>true</United>` | принимается при загрузке, в запись не попадает вовсе — у обычной группы его нет |
| `<EnableContentChange>false</EnableContentChange>` | то же: загрузка проходит, запись не меняется |
| `<UserVisible>false</UserVisible>` | **отказ загрузки**: «Исключение XDTO произошло при чтении … Form.xml» — у обычной группы такого свойства нет |
| `<ControlRepresentation>Auto</ControlRepresentation>` и `Text` | отказ загрузки: у группы допустимо только `Picture` |
| `<Format>`, `<Shortcut>`, `<CurrentRowUse>`, `<TitleFont>` | в переписи встречаются, но в замере не участвовали — не поддержаны |

## Решение

1. **Свойства пишутся двумя функциями по месту хранения**: `patchFormGroupLayout`
   — узел расположения (поле 20), `patchFormGroupRecord` — сама запись
   элемента.  Обе устроены как таблица «свойство → положение», и обе
   отказывают до записи, если значение вне измеренного набора.
2. **Обычная группа — только вид 5.**  У страницы, группы страниц и группы
   кнопок те же положения заняты другими свойствами (у страницы в поле 20 лежит
   блок `{18,…}`), поэтому `patchFormGroupRecord` отказывает, если вид группы
   не 5, а дизайнер вообще не показывает новые строки инспектора у остальных
   видов групп.
3. **Цвета пишутся только абсолютные**: `#RRGGBB` и `auto` (снять значение).
   Режимы `web:` и `style:` читаются, но не пишутся: номер web-цвета и номер
   элемента стиля — ссылки в таблицы платформы, и подменять их абсолютным
   значением нельзя, а замер их записи не проверял.  Ошибка объясняет, что
   поддержано.
4. **Значение «не задано» возвращается тем же, чем его пишет платформа**: 0 в
   отступах и ширине колонок, 2 в растяжении и «через интервал», 3 в
   выравниваниях и положении, 0 в представлении подсказки, `{3,4,{0}}` в
   цветах.  Тогда снятие свойства возвращает запись к платформенному умолчанию,
   а не к произвольному нулю.
5. **Отступы, выравнивания, «через интервал», ширина колонок, выравнивание
   детей, представление управления, фон и заголовок свёрнутой группы
   поддержаны только у обычной группы**, дальше — отдельный замер, если
   понадобятся у страниц и группы кнопок.
6. **Где это видно**:
   - `form add-group-db` — `--hspacing`, `--vspacing`, `--halign`, `--valign`,
     `--group-halign`, `--group-valign`, `--through-align`, `--left-margin`,
     `--child-items-width`, `--children-align`, `--control-representation`,
     `--hstretch`, `--vstretch`, `--width`, `--height`, `--enabled`,
     `--read-only`, `--tooltip-representation`, `--back-color`,
     `--title-text-color`, `--collapsed-title`;
   - `form set-item-db` — те же параметры (общая таблица разбора), у поля
     остаются свои `--visible`, `--enabled`, `--read-only`, `--width`,
     `--height`, `--multi-line`, `--title-location`;
   - инспектор свойств — строки «Растягивать по горизонтали/вертикали»,
     «Отступ по горизонтали/вертикали», «Выравнивание по горизонтали/вертикали»,
     «Положение по горизонтали/вертикали», «Через интервал», «Левое поле»,
     «Ширина колонок», «Выравнивание детей», «Отображать картинкой»,
     «Представление подсказки», «Фон», «Цвет текста заголовка», «Заголовок
     свёрнутой», «Ширина», «Высота»;
   - правка XML-выгрузки (`FormItemEdit` + `form_xml_writer`) пишет те же теги
     теми же словами, значение «не задано» удаляет тег.

## Проверка

- `C:\temp\gw1` (копия `awa_test_db`): группа одним вызовом
  `form add-group-db` со всеми свойствами — `/UpdateDBCfg` код 0,
  `/DumpConfigToFiles` код **0**, в выгрузке ровно ожидаемые теги:
  `<Enabled>false</Enabled>`, `<ReadOnly>true</ReadOnly>`,
  `<TitleTextColor>#00FF00</TitleTextColor>`,
  `<ToolTipRepresentation>ShowBottom</ToolTipRepresentation>`, `<Width>30</Width>`,
  `<Height>4</Height>`, `<HorizontalStretch>true</HorizontalStretch>`,
  `<VerticalStretch>false</VerticalStretch>`,
  `<GroupHorizontalAlign>Right</GroupHorizontalAlign>`,
  `<GroupVerticalAlign>Center</GroupVerticalAlign>`,
  `<ChildrenAlign>ItemsRightTitlesLeft</ChildrenAlign>`,
  `<HorizontalSpacing>Half</HorizontalSpacing>`,
  `<VerticalSpacing>Double</VerticalSpacing>`,
  `<HorizontalAlign>Center</HorizontalAlign>`, `<VerticalAlign>Bottom</VerticalAlign>`,
  `<CollapsedRepresentationTitle>Свёрнуто</CollapsedRepresentationTitle>`,
  `<ShowLeftMargin>false</ShowLeftMargin>`, `<ChildItemsWidth>Equal</ChildItemsWidth>`,
  `<BackColor>#123456</BackColor>`, `<ThroughAlign>DontUse</ThroughAlign>`;
- запись и узел расположения нашей группы совпали с суммой замеров: `[10]=0`,
  `[11]=1`, `[12]=30`, `[13]=4`, `[14]=1`, `[15]=0`,
  `[16]={3,0,{65280}}`, `[22]=1`, `[23]=7`, `[27]=2`, `[28]=1`;
  `[20] = {29,1,1,3,0,…,{3,0,{5649426}},1,0,1,0,{1,1,{"ru","Свёрнуто"}},2,5,1,2,1,3,1,…}`
  (положения 2, 9, 11, 13, 14, 15, 16, 17, 18, 19, 20);
- **обратная загрузка**: `C:\temp\gw1rt` ← `/LoadConfigFromFiles` выгрузки +
  `/UpdateDBCfg` (код 0), повторный разбор payload — **все 30 полей записи
  совпали**, платформа ничего не нормализовала;
- правка на месте (`form set-item-db`): `--hstretch auto --back-color auto
  --children-align None --width 0 --title-text-color auto
  --tooltip-representation None --group-halign Left` → выгрузка код 0, теги
  `<HorizontalStretch>`, `<BackColor>`, `<Width>`, `<TitleTextColor>` исчезли,
  `<ChildrenAlign>None</ChildrenAlign>`, `<GroupHorizontalAlign>Left</GroupHorizontalAlign>`,
  `<ToolTipRepresentation>None</ToolTipRepresentation>`, остальные свойства
  остались;
- `--control-representation Picture` (`C:\temp\gv1`): выгрузка код 0, в ней
  `<ControlRepresentation>Picture</ControlRepresentation>`;
- отказы (база не изменилась, хеш файла тот же): `--back-color red` — код 1,
  «Цвет «red» не записывается: поддержаны только #RRGGBB и auto»;
  `--children-align 4`, `--tooltip-representation 4`, `--hspacing 6`,
  `--halign 5`, `--child-items-width 7`, `--through-align Use2` — код 2 с
  объяснением;
- замер: одиночные свойства — три прогона по 10, 13 и 10 групп, сочетания — два
  прогона (7 и 13 групп); на первом заходе правки `/DumpConfigToFiles` дал
  «Ошибка формата потока» (позиция 21 вместо 20) — исправлено и перепроверено;
- дизайнер (offscreen): `v8designer C:\temp\gw1 --open-form Номенклатура
  ФормаЭлемента --form-preview-dump … --form-preview-screenshot …` — код 0, в
  таблице геометрии группа `ЗНаша` стоит со своим заголовком и рамкой
  (17 × 135, 893 × 24), то есть разбор записи дошёл до превью.

Тесты: `v8_tests` — **406/406** (в `metadata_add_group_writes_platform_record`
добавлена группа со всеми свойствами и проверены положения записи и узла
расположения, включая записи цветов; новые
`metadata_update_group_properties_in_place` — правка на месте и отказ у
страницы, и `metadata_group_properties_reject_unmeasured_values` — отказы
недопустимых значений без изменения базы); `v8_designer_tests` — **115/115**;
`ctest` — 3/3.

## Последствия

- Запись обычной группы теперь закрыта по всем свойствам, которые платформа
  пишет в выгрузку, кроме шрифта заголовка (`TitleFont`), `Format`,
  `Shortcut` и `CurrentRowUse`.
- У группы, созданной нашим писателем, свойства по умолчанию не пишутся: в
  записи остаются платформенные пометки («не задано») — так же, как у группы
  из Конфигуратора.
- Страницы и группы кнопок свои свойства по-прежнему не пишут: у них другие
  блоки записи, и это следующий замер, а не догадка.
- Ссылки на элементы стиля (`style:…`) и web-цвета в записи читаются, но не
  пишутся; для них нужен замер с конфигурацией, в которой есть общие стили.

## Альтернативы

- **Писать `web:` и `style:` по таблицам читателя** — отвергнуто: номер
  web-цвета и номер элемента стиля — ссылки в таблицы платформы; подставить
  туда абсолютный цвет значит соврать, а замер их записи не проводился.
- **Свести все свойства в одну функцию** — отвергнуто: часть свойств лежит в
  узле расположения, часть в записи элемента, и у страницы те же положения
  заняты другим; две функции — это две разные таблицы замера, и путать их
  нельзя.
- **Писать свойства у любой группы** — отвергнуто: у страницы в поле 20 блок
  `{18,…}`, и запись «выравнивания группы» туда испортила бы страницу.
- **Игнорировать недопустимые значения молча** — отвергнуто: `--hspacing 6`
  или `--children-align 4` — это ошибка пользователя, и она должна быть видна,
  а не превращаться в «ничего не произошло».
