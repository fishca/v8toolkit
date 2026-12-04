# ADR-0096: Табличные части планов обмена

Статус: принято
Дата: 2026-12-04

## Контекст

После реквизитов и форм плана обмена (ADR-0093…0095) понадобились его
табличные части. Платформа хранит их в отдельной коллекции описателя
`{52293f4b-f98c-43ea-a80f-41047ae7ab58,N,…}`; каждая ТЧ имеет собственные
типы `{11,…}` и таблицу `_Node<NN>_VT<MM>`. В `DBNames` это записи `VT`,
`LineNo` и `Fld`, в `DBSCHEMA` — `VT<MM>` с владельцем `Node<NN>`.

## Решение

1. Добавлены `ExchangePlanTabularSectionDraft`,
   `ExchangePlanTabularSectionInfo`, `addExchangePlanTabularSection`,
   `listExchangePlanTabularSections`, `removeExchangePlanTabularSection`.
2. Пустая ТЧ пишется прямо в `CONFIG`: элемент коллекции `{1,{11,…},5}`;
   физическая таблица создаётся через `createTable`, запись `DBSCHEMA` —
   через `addSchemaEntryText`, `VT`/`LineNo` — в `DBNames`. Платформа не
   запускается.
3. Добавлены `addExchangePlanTabularAttribute` и
   `removeExchangePlanTabularAttribute`: реквизит ТЧ — тот же элемент
   `{8,{27,…}}`, что у справочника; поле добавляется в `_Node<NN>_VT<MM>`,
   `DBSCHEMA` (`VT<MM>`) и `DBNames` (`Fld`). Удаление убирает поле из
   таблицы и схемы.
4. CLI: `plantabulars`, `addplantabular`, `removeplantabular`,
   `addplantabattr`, `removeplantabattr`. UI: у плана — «Добавить табличную
   часть…», у ТЧ — «Добавить реквизит ТЧ…»/«Удалить табличную часть…»,
   у реквизита — «Удалить реквизит ТЧ…».
5. В таблицу GUID-ов состава (`cf_catalog`) добавлены коллекции плана
   `1a1b4fea` (реквизиты), `52293f4b` (табличные части) и `87c509ab`
   (формы) — поэтому дерево v8designer видит формы и ТЧ плана, а не только
   сам объект.

## Проверка

- Без платформы: `addplantabular … ТЧ1` → таблица `_Node53_VT89`, `VT`/
  `LineNo` в `DBNames`; `plantabulars` печатает `ТЧ1 89 _Node53_VT89`.
- `addplantabattr … Колонка1 --type string:20` → поле `_FLD91` (NVC 20) в
  `_Node53_VT89`; `/DumpConfigToFiles` (проверка) — код 0, в XML
  `<TabularSection>` с `<Attribute><Name>Колонка1</Name>`.
- `removeplantabattr` — поле и реквизит исчезают; `removeplantabular` —
  коллекция пуста, dump — 0.
- `v8_tests`: `metadata_exchange_plan_form_section_visible` проверяет, что
  форма плана видна через `cf::Reader` (коллекция `87c509ab`); `231/231`.
- UI: `build-ui` — 0, `v8_designer_tests` — `12/12`.

## Последствия

- Планы обмена теперь содержат реквизиты, табличные части и формы, и всё
  это создаётся/правится без платформы.
- Физическая таблица ТЧ при удалении ТЧ не удаляется — так же поступает
  платформа при удалении табличной части; `DBNames`/`DBSCHEMA` остаются.
- Смена типа реквизита ТЧ (кроме строки/числа/даты/булево/ссылки при
  создании) пока не реализована; это следующий слой.

## Альтернативы

- **Оставить ТЧ только через платформу.** Отклонено требованием работать
  без 1С.
- **Не создавать физическую таблицу, пока платформа не обновит БД.**
  Отклонено: тогда ТЧ не видна в базе до запуска 1С.
