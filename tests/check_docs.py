#!/usr/bin/env python3
"""Проверка документации DeltaOS (только чтение).

Что проверяется (ошибки — ненулевой код возврата):
  * относительные ссылки ведут на существующие файлы;
  * код-блоки ``` закрыты;
  * в главах Documents/os ровно один заголовок H1;
  * каждая глава Documents/os указана в её оглавлении Documents/os/README.md;
  * в русских словах нет латинских букв-двойников.

Предупреждения (не влияют на код возврата): пропуски уровней заголовков.

Запуск: python3 tests/check_docs.py   (или make docs-check)
"""
import os
import re
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
BOOK_DIR = os.path.join(ROOT, "Documents", "os")
README = os.path.join(BOOK_DIR, "README.md")

SKIP_DIRS = {".git", "third_party", "build", "distr", "node_modules", "__pycache__"}

LINK_RE = re.compile(r"\[([^\]]*)\]\(([^)\s]+)(?:\s+\"[^\"]*\")?\)")
MIXED_RE = re.compile(
    r"[А-Яа-яЁёA-Za-z]*[А-Яа-яЁё][A-Za-z]+[А-Яа-яЁёA-Za-z]*"
    r"|[А-Яа-яЁёA-Za-z]*[A-Za-z]+[А-Яа-яЁё][А-Яа-яЁёA-Za-z]*"
)


def doc_files():
    """Все Markdown-файлы документации: README, Documents/** и README каталогов кода."""
    found = []
    readme_root = os.path.join(ROOT, "README.md")
    if os.path.isfile(readme_root):
        found.append(readme_root)
    for dirpath, dirnames, filenames in os.walk(ROOT):
        dirnames[:] = [d for d in dirnames if d not in SKIP_DIRS]
        rel = os.path.relpath(dirpath, ROOT)
        top = rel.split(os.sep)[0]
        for name in filenames:
            if not name.endswith(".md"):
                continue
            path = os.path.join(dirpath, name)
            if top == "Documents" or name == "README.md":
                found.append(path)
    return sorted(set(found))


def rel(path):
    return os.path.relpath(path, ROOT).replace(os.sep, "/")


def strip_inline_code(line):
    return re.sub(r"`[^`]*`", " ", line)


def check_file(path, errors, warnings):
    try:
        text = open(path, encoding="utf-8").read()
    except UnicodeDecodeError:
        errors.append("%s: файл не в кодировке UTF-8" % rel(path))
        return
    lines = text.splitlines()
    in_fence = False
    fence_line = 0
    h1_lines = []
    prev_level = 0
    for number, line in enumerate(lines, 1):
        stripped = line.strip()
        if stripped.startswith("```"):
            if in_fence:
                in_fence = False
            else:
                in_fence = True
                fence_line = number
            continue
        if in_fence:
            continue

        m = re.match(r"^(#{1,6})\s+(.+)$", line)
        if m:
            level = len(m.group(1))
            if level == 1:
                h1_lines.append(number)
            if prev_level and level > prev_level + 1:
                warnings.append("%s:%d: пропуск уровня заголовка (%d -> %d): %s"
                                % (rel(path), number, prev_level, level, m.group(2)[:60]))
            prev_level = level
            if "  " in m.group(2):
                warnings.append("%s:%d: двойной пробел в заголовке" % (rel(path), number))

        clean = strip_inline_code(line)
        for lm in LINK_RE.finditer(clean):
            target = lm.group(2)
            if target.startswith(("http://", "https://", "mailto:", "#")):
                continue
            local = target.split("#", 1)[0]
            if not local:
                continue
            resolved = os.path.normpath(os.path.join(os.path.dirname(path), local))
            if not os.path.exists(resolved):
                errors.append("%s:%d: битая ссылка: %s" % (rel(path), number, target))

        for wm in MIXED_RE.finditer(clean):
            word = wm.group(0)
            if len(word) >= 3:
                errors.append("%s:%d: латинские буквы в русском слове: %s"
                              % (rel(path), number, word))

    if in_fence:
        errors.append("%s:%d: не закрыт блок ```" % (rel(path), fence_line))

    if os.path.dirname(path) == BOOK_DIR and path != README:
        h1_count = len(h1_lines)
        if h1_count != 1:
            errors.append("%s: заголовков H1 должно быть ровно 1 (найдено %d)"
                          % (rel(path), h1_count))


def check_book_index(errors):
    if not os.path.isfile(README):
        errors.append("Documents/os/README.md не найден")
        return
    readme_text = open(README, encoding="utf-8").read()
    linked = set()
    for m in LINK_RE.finditer(readme_text):
        target = m.group(2).split("#", 1)[0]
        if target.endswith(".md"):
            linked.add(os.path.basename(target))
    for name in sorted(os.listdir(BOOK_DIR)):
        if name.endswith(".md") and name != "README.md" and name not in linked:
            errors.append("Documents/os/README.md: нет ссылки на главу %s" % name)


def main():
    errors = []
    warnings = []
    files = doc_files()
    for path in files:
        check_file(path, errors, warnings)
    check_book_index(errors)

    for w in warnings:
        print("WARN:", w)
    if errors:
        print("ОШИБКИ ДОКУМЕНТАЦИИ (%d):" % len(errors))
        for e in errors:
            print("  ", e)
        return 1
    print("docs-check: OK — проверено %d файлов, предупреждений: %d" % (len(files), len(warnings)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
