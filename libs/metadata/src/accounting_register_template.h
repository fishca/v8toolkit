/// Описатель регистра бухгалтерии: шаблон снят с платформы 8.3.27 (ADR-0121).
///
/// Замер: регистр `ТестовыйБух` загружен в пустую базу через `ibcmd config
/// import` и `config apply`.  Заголовок — 31 элемент:
///
/// * 0,1 — версия заголовка: `22,22`, если `PeriodAdjustmentLength` не
///   ноль; при нуле первое число `21`, второго элемента нет (заголовок
///   короче на один элемент, а последним остаётся `0`);
/// * 2..15 — семь пар `TypeId`/`ValueId` порождаемых типов (запись,
///   ссылка, выборка, список, менеджер, набор записей, ключ записи);
/// * 16 — общий блок `{0,{3,{1,0,<uuid>},<имя>,<синоним>,<комментарий>,…}}`;
/// * 17,18 — стандартные команды и справка (1,1);
/// * 19 — UUID плана счетов;
/// * 20 — основная форма списка (нулевой UUID);
/// * 21 — корреспонденция, 22 — режим блокировки (`Automatic` 0,
///   `Managed` 1), 23 — полнотекстовый поиск (1 — `Use`, 0 — `DontUse`),
///   24 — `EnableTotalsSplitting` (проверено по вариантам замера: при
///   включённом разделителе итогов платформа заводит ещё `_SPLITTER` в
///   таблицах итогов);
/// * 25 — блок стандартных реквизитов (`@STANDARDATTRIBUTES@`);
/// * 26 — нулевой UUID; 27,28 — представления списка, 29 — `{0}`;
/// * 30 — `PeriodAdjustmentLength` (при нуле заголовок кончается `0`).
///
/// Коллекции в корне: измерения `35b63b9d`, макеты `3daea016`, ресурсы
/// `63405499`, затем три пустые (`7162da60`, `9d28ee33`, `d3b5d6eb`) —
/// реквизиты, формы и команды платформа заполняет при их наличии.
///
/// Заполнители: `@VERSIONPREFIX@` (строится по `PeriodAdjustmentLength`),
/// `@UUID@`, `@NAME@`, `@SYNONYM@`, `@COMMENT@`, `@CHARTOFACCOUNTS@`,
/// `@CORRESPONDENCE@`, `@DATALOCK@`, `@FULLTEXTSEARCH@`,
/// `@TOTALSSPLITTING@`, `@STANDARDATTRIBUTES@`, `@PERIODADJUSTMENT@` и
/// четырнадцать порождаемых типов.
constexpr char16_t kAccountingRegisterTemplate[] = uR"V8({1,
@VERSIONPREFIX@@OBJECT_TYPEID@,
@OBJECT_VALUEID@,
@REF_TYPEID@,
@REF_VALUEID@,
@SELECTION_TYPEID@,
@SELECTION_VALUEID@,
@LIST_TYPEID@,
@LIST_VALUEID@,
@MANAGER_TYPEID@,
@MANAGER_VALUEID@,
@RECORDSET_TYPEID@,
@RECORDSET_VALUEID@,
@RECORDKEY_TYPEID@,
@RECORDKEY_VALUEID@,
{0,
{3,
{1,0,@UUID@},@NAME@,
@SYNONYM@,@COMMENT@,0,0,00000000-0000-0000-0000-000000000000,0}
},1,1,@CHARTOFACCOUNTS@,00000000-0000-0000-0000-000000000000,@CORRESPONDENCE@,@DATALOCK@,@FULLTEXTSEARCH@,@TOTALSSPLITTING@,
@STANDARDATTRIBUTES@,00000000-0000-0000-0000-000000000000,
{1,"ru","Журнал проводок"},
{1,"ru","Журнал проводок (бухгалтерский и налоговый учет)"},
{0},@PERIODADJUSTMENT@},6,
{35b63b9d-0adf-4625-a047-10ae874c19a3,0},
{3daea016-69b7-4ed4-9453-127911372fe6,0},
{63405499-7491-4ce3-ac72-43433cbe4112,0},
{7162da60-f7fe-4d78-ad5d-e31700f9af18,0},
{9d28ee33-9c7e-4a1b-8f13-50aa9b36607b,0},
{d3b5d6eb-4ea2-4610-a3e2-624d4e815934,0}
}
)V8";
