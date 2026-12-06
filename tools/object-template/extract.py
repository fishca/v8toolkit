#!/usr/bin/env python3
"""Снимает шаблон описателя вида объекта с распакованного `CONFIG`.

Вход — каталог, полученный `v8tool 1cd config <база> --extract <каталог> --all`
(ADR-0104).  Скрипт находит список класса коллекции в корне конфигурации,
берёт первый объект, заменяет UUID объекта и поля «имя/синоним/комментарий»
заполнителями и печатает C++-шаблон для `libs/metadata/src/kinds/<вид>.inc`.

Прочие UUID в описателе (внутренние идентификаторы вида) печатаются списком:
их надо сделать отдельными заполнителями и генерировать при создании — сам
скрипт угадать их смысл не может.

Пример:
    python tools/object-template/extract.py C:/temp/ref/config \
        1c57eabe-7349-44b3-b1de-ebfeab67b47d CommandGroup
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

GUID_RE = re.compile(
    r"[0-9a-fA-F]{8}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{4}-[0-9a-fA-F]{12}"
)
ZERO_GUID = "00000000-0000-0000-0000-000000000000"


def read_text(path: Path) -> str:
    raw = path.read_bytes()
    for encoding in ("utf-8-sig", "utf-16", "cp1251"):
        try:
            return raw.decode(encoding)
        except UnicodeDecodeError:
            continue
    raise SystemExit(f"не удалось прочитать {path}")


def config_root_file(directory: Path) -> str:
    root = read_text(directory / "root")
    match = re.match(r"\{\s*2\s*,\s*([0-9a-fA-F-]{36})\s*,", root)
    if not match:
        raise SystemExit("файл root не содержит идентификатор конфигурации")
    return match.group(1)


def class_list(text: str, collection: str) -> list[str]:
    marker = "{" + collection.lower() + ","
    start = text.lower().find(marker)
    if start < 0:
        raise SystemExit(f"в корне конфигурации нет списка класса {collection}")
    i = start + len(marker)
    count_start = i
    while i < len(text) and text[i].isdigit():
        i += 1
    if i == count_start:
        raise SystemExit("не удалось прочитать число объектов списка класса")
    count = int(text[count_start:i])
    entries: list[str] = []
    if i < len(text) and text[i] == "}":
        return entries
    i += 1
    while i < len(text) and text[i] != "}":
        entry_start = i
        while i < len(text) and text[i] not in ",}":
            i += 1
        entry = text[entry_start:i].strip()
        if entry:
            entries.append(entry)
        if i < len(text) and text[i] == ",":
            i += 1
    if len(entries) != count:
        raise SystemExit(
            f"число объектов в списке ({len(entries)}) не совпало с заголовком ({count})"
        )
    return entries


def skip_space(text: str, pos: int) -> int:
    while pos < len(text) and text[pos] in " \r\n\t":
        pos += 1
    return pos


def read_quoted(text: str, pos: int) -> tuple[str, int, int] | None:
    """Значение и границы строки 1С: (текст, начало, конец после кавычки)."""
    if pos >= len(text) or text[pos] != '"':
        return None
    start = pos
    out: list[str] = []
    i = pos + 1
    while i < len(text):
        if text[i] == '"':
            if i + 1 < len(text) and text[i + 1] == '"':
                out.append('"')
                i += 2
                continue
            return "".join(out), start, i + 1
        out.append(text[i])
        i += 1
    return None


def skip_element(text: str, pos: int) -> int | None:
    if pos >= len(text):
        return None
    if text[pos] != "{":
        i = pos
        while i < len(text) and text[i] not in ",}":
            i += 1
        return i
    depth = 0
    quoted = False
    i = pos
    while i < len(text):
        ch = text[i]
        if quoted:
            if ch == '"':
                if i + 1 < len(text) and text[i + 1] == '"':
                    i += 2
                    continue
                quoted = False
            i += 1
            continue
        if ch == '"':
            quoted = True
        elif ch == "{":
            depth += 1
        elif ch == "}":
            depth -= 1
            if depth == 0:
                return i + 1
        i += 1
    return None


def descriptor_spans(text: str, uuid: str):
    """Границы (name, synonym, comment) после заголовка `{d,d,uuid}`."""
    search = 0
    while True:
        found = text.find(uuid, search)
        if found < 0:
            return None
        search = found + 1
        after = found + len(uuid)
        if (
            found < 5
            or after >= len(text)
            or text[after] != "}"
            or text[found - 1] != ","
            or not text[found - 2].isdigit()
            or text[found - 3] != ","
            or not text[found - 4].isdigit()
            or text[found - 5] != "{"
        ):
            continue
        pos = skip_space(text, after + 1)
        if pos >= len(text) or text[pos] != ",":
            continue
        pos = skip_space(text, pos + 1)
        name = read_quoted(text, pos)
        if name is None:
            continue
        pos = skip_space(text, name[2])
        if pos >= len(text) or text[pos] != ",":
            continue
        pos = skip_space(text, pos + 1)
        if pos >= len(text) or text[pos] != "{":
            continue
        synonym_start = pos
        synonym_end = skip_element(text, pos)
        if synonym_end is None:
            continue
        pos = skip_space(text, synonym_end)
        if pos >= len(text) or text[pos] != ",":
            continue
        pos = skip_space(text, pos + 1)
        comment = read_quoted(text, pos)
        if comment is None:
            continue
        return (
            (name[1], name[2]),
            (synonym_start, synonym_end),
            (comment[1], comment[2]),
        )


def extract(directory: Path, collection: str) -> tuple[str, list[str]]:
    config_name = config_root_file(directory)
    config_text = read_text(directory / config_name)
    objects = class_list(config_text, collection)
    if not objects:
        raise SystemExit("в списке класса нет объектов — нечего снимать")
    uuid = objects[0]
    text = read_text(directory / uuid)
    spans = descriptor_spans(text, uuid)
    if spans is None:
        raise SystemExit(f"не удалось разобрать описатель объекта {uuid}")
    name_span, synonym_span, comment_span = spans
    result = (
        text[: name_span[0]]
        + "@NAME@"
        + text[name_span[1] : synonym_span[0]]
        + "@SYNONYM@"
        + text[synonym_span[1] : comment_span[0]]
        + "@COMMENT@"
        + text[comment_span[1] :]
    )
    result = result.replace(uuid, "@UUID@")
    others = sorted(
        {
            guid.lower()
            for guid in GUID_RE.findall(text)
            if guid.lower() not in (uuid.lower(), ZERO_GUID)
        }
    )
    return result, others


def cpp_template(text: str) -> str:
    return 'uR"V8(' + text + ')V8"'


def main() -> int:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config_dir", type=Path, help="каталог распакованного CONFIG")
    parser.add_argument("collection", help="GUID коллекции в корне конфигурации")
    parser.add_argument("kind", help="EDT-имя вида, например CommandGroup")
    args = parser.parse_args()

    text, others = extract(args.config_dir, args.collection)
    print(f"// вид: {args.kind}, коллекция {args.collection}")
    if others:
        print("// внутренние UUID, которые надо генерировать при создании:")
        for guid in others:
            print(f"//   {guid}")
    print()
    print(f"constexpr char16_t k{args.kind}Template[] = {cpp_template(text)};")
    print()
    print("// Запись реестра: заголовки, storage, createsTables и defaults")
    print("// заполняются по замеру (ADR-0104).")
    return 0


if __name__ == "__main__":
    sys.exit(main())
