#!/usr/bin/env python3
"""Единый раннер тестов DeltaOS (TEST-001).

Запускает цели Makefile из tests/test_matrix.py, сохраняет stdout/stderr,
команду, время, длительность и exit code каждого теста в лог, формирует
машиночитаемую и человекочитаемую сводку.

Примеры:
  python3 tests/run_tests.py --list
  python3 tests/run_tests.py --check
  python3 tests/run_tests.py --type unit --type host
  python3 tests/run_tests.py test-sched test-heap
  python3 tests/run_tests.py --type qemu --timeout 1800
"""

from __future__ import annotations

import argparse
import datetime as dt
import json
import os
import re
import shutil
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
sys.path.insert(0, str(Path(__file__).resolve().parent))

from test_matrix import TARGETS, BY_NAME, AGGREGATES, ORPHAN_FILES  # noqa: E402

META_TARGETS = ("test-matrix", "test-matrix-check", "test-report")
MAKEFILE = ROOT / "Makefile"
TESTING_DOC = ROOT / "Documents" / "TESTING.md"
BEGIN_MARK = "<!-- TEST-MATRIX:BEGIN -->"
END_MARK = "<!-- TEST-MATRIX:END -->"


# --------------------------------------------------------------------------
# Разбор Makefile и проверка матрицы
# --------------------------------------------------------------------------
def makefile_test_targets() -> list[str]:
    """Все цели Makefile, относящиеся к тестам, кроме агрегаторов."""
    text = MAKEFILE.read_text(encoding="utf-8")
    names = set(re.findall(r"^(test-[A-Za-z0-9_-]+|meteoritd-test)\s*:", text, re.M))
    return sorted(names - set(AGGREGATES) - set(META_TARGETS))


def makefile_aggregate(name: str) -> set[str]:
    """Цели, перечисленные в агрегаторе test-host/test-qemu (с учётом \\)."""
    text = MAKEFILE.read_text(encoding="utf-8")
    m = re.search(rf"^{re.escape(name)}\s*:(.*?)(?<!\\)\n", text, re.M)
    # Продолжения строки: собираем все строки до первой без завершающего '\'
    lines = text.splitlines()
    for i, line in enumerate(lines):
        if re.match(rf"^{re.escape(name)}\s*:", line):
            body = line.split(":", 1)[1]
            j = i
            while lines[j].rstrip().endswith("\\"):
                j += 1
                body += " " + lines[j].split("#", 1)[0]
            body = body.split("#", 1)[0]
            return set(body.split())
    del m
    return set()


def generate_markdown() -> str:
    lines = [
        "| Цель | Тип | Группа | Что проверяет | Требования | В агрегате |",
        "|:-----|:----|:-------|:--------------|:-----------|:-----------|",
    ]
    host_agg = makefile_aggregate("test-host")
    qemu_agg = makefile_aggregate("test-qemu")
    for t in TARGETS:
        agg = []
        if t["name"] in host_agg:
            agg.append("`test-host`")
        if t["name"] in qemu_agg:
            agg.append("`test-qemu`")
        agg_s = ", ".join(agg) if agg else "—"
        desc = t["description"].replace("|", "\\|")
        tools = ", ".join(t["tools"])
        lines.append(
            f"| `{t['name']}` | {t['type']} | {t['group']} | {desc} | {tools} | {agg_s} |"
        )
    return "\n".join(lines)


def check() -> int:
    problems: list[str] = []
    mk = makefile_test_targets()
    matrix_names = sorted(t["name"] for t in TARGETS)

    missing_in_matrix = sorted(set(mk) - set(matrix_names))
    missing_in_makefile = sorted(set(matrix_names) - set(mk))
    if missing_in_matrix:
        problems.append("Цели Makefile без записи в матрице: " + ", ".join(missing_in_matrix))
    if missing_in_makefile:
        problems.append("Записи матрицы без цели Makefile: " + ", ".join(missing_in_makefile))

    if len(matrix_names) != len(set(matrix_names)):
        problems.append("В матрице есть дубли имён")

    host_agg = makefile_aggregate("test-host")
    qemu_agg = makefile_aggregate("test-qemu")
    for t in TARGETS:
        name, typ = t["name"], t["type"]
        if t.get("alias"):
            continue
        if typ == "qemu":
            if name in host_agg:
                problems.append(f"{name}: QEMU-тест ошибочно входит в test-host")
        else:
            if name in qemu_agg:
                problems.append(f"{name}: не-QEMU тест входит в test-qemu")
            if typ != "hardware" and name not in host_agg:
                problems.append(f"{name}: host/unit-тест отсутствует в test-host")
            if name in host_agg and typ == "hardware":
                problems.append(f"{name}: hardware-тест входит в test-host")

    if TESTING_DOC.exists():
        doc = TESTING_DOC.read_text(encoding="utf-8")
        if BEGIN_MARK not in doc or END_MARK not in doc:
            problems.append("Documents/TESTING.md: нет маркеров матрицы")
        else:
            block = doc.split(BEGIN_MARK, 1)[1].split(END_MARK, 1)[0].strip("\n")
            if block.strip() != generate_markdown().strip():
                problems.append(
                    "Documents/TESTING.md: таблица матрицы устарела "
                    "(обновите: python3 tests/run_tests.py --markdown)"
                )
        for orphan in ORPHAN_FILES:
            if orphan not in doc:
                problems.append(f"Documents/TESTING.md: не упомянут скрипт вне матрицы {orphan}")
    else:
        problems.append("Documents/TESTING.md не найден")

    for orphan in ORPHAN_FILES:
        if not (ROOT / orphan).exists():
            problems.append(f"ORPHAN_FILES: файл не найден {orphan}")

    if problems:
        print("ПРОВЕРКА МАТРИЦЫ: FAIL")
        for p in problems:
            print("  -", p)
        return 1
    print(
        f"ПРОВЕРКА МАТРИЦЫ: PASS "
        f"({len(TARGETS)} целей: unit={sum(t['type']=='unit' for t in TARGETS)}, "
        f"host={sum(t['type']=='host' for t in TARGETS)}, "
        f"qemu={sum(t['type']=='qemu' for t in TARGETS)}, "
        f"hardware={sum(t['type']=='hardware' for t in TARGETS)})"
    )
    return 0


def print_list() -> int:
    host_agg = makefile_aggregate("test-host")
    qemu_agg = makefile_aggregate("test-qemu")
    print(f"{'Цель':<28} {'Тип':<8} {'Группа':<9} В агрегате")
    print("-" * 78)
    for t in TARGETS:
        agg = []
        if t["name"] in host_agg:
            agg.append("test-host")
        if t["name"] in qemu_agg:
            agg.append("test-qemu")
        print(
            f"{t['name']:<28} {t['type']:<8} {t['group']:<9} "
            f"{','.join(agg) if agg else '-'}"
        )
    return 0


# --------------------------------------------------------------------------
# Запуск тестов
# --------------------------------------------------------------------------
def select_targets(args: argparse.Namespace) -> list[dict]:
    chosen: list[dict] = []
    if args.targets:
        for raw in args.targets:
            name = raw if raw in BY_NAME else f"test-{raw}"
            if name not in BY_NAME:
                print(f"Ошибка: неизвестная цель {raw!r}", file=sys.stderr)
                raise SystemExit(2)
            if BY_NAME[name] not in chosen:
                chosen.append(BY_NAME[name])
    types = args.type or []
    groups = args.group or []
    if not args.targets:
        types = types or ["unit", "host"]
        for t in TARGETS:
            if t["type"] in types and (not groups or t["group"] in groups):
                chosen.append(t)
    elif types or groups:
        chosen = [
            t for t in chosen
            if (not types or t["type"] in types)
            and (not groups or t["group"] in groups)
        ]
    if not chosen:
        print("Не выбрано ни одного теста. См. --list / --type / --group.", file=sys.stderr)
        raise SystemExit(2)
    return chosen


def preflight(t: dict) -> list[str]:
    missing = [tool for tool in t["tools"] if shutil.which(tool) is None]
    return missing


def run_one(t: dict, log_dir: Path, timeout: int | None) -> dict:
    name = t["name"]
    log_path = log_dir / f"{name}.log"
    missing = preflight(t)
    started = dt.datetime.now().astimezone()
    t0 = time.monotonic()
    if missing:
        result = {
            "target": name,
            "type": t["type"],
            "group": t["group"],
            "status": "SKIP",
            "reason": "нет инструментов: " + ", ".join(missing),
            "command": [],
            "returncode": None,
            "duration_s": 0.0,
            "log": str(log_path),
        }
        log_path.write_text(
            f"# target: {name}\n# status: SKIP\n# reason: {result['reason']}\n",
            encoding="utf-8",
        )
        print(f"[SKIP] {name} — {result['reason']}")
        return result

    cmd = ["make", name]
    header = (
        f"# target: {name}\n"
        f"# type: {t['type']}\n"
        f"# group: {t['group']}\n"
        f"# command: {' '.join(cmd)}\n"
        f"# started: {started.isoformat(timespec='seconds')}\n"
    )
    timed_out = False
    env = os.environ.copy()
    env["DELTA_TEST_ARTIFACT_DIR"] = str(log_dir / "artifacts" / name)
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(ROOT),
            env=env,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            timeout=timeout if timeout and timeout > 0 else None,
            check=False,
        )
        output = proc.stdout.decode("utf-8", "replace")
        returncode = proc.returncode
        status = "PASS" if returncode == 0 else "FAIL"
    except subprocess.TimeoutExpired as exc:
        output = (exc.stdout or b"").decode("utf-8", "replace")
        returncode = None
        status = "FAIL"
        timed_out = True
    duration = time.monotonic() - t0
    footer = (
        f"\n# finished: {dt.datetime.now().astimezone().isoformat(timespec='seconds')}\n"
        f"# duration_s: {duration:.2f}\n"
        f"# returncode: {returncode}\n"
        f"# status: {'TIMEOUT' if timed_out else status}\n"
    )
    log_path.write_text(header + output + footer, encoding="utf-8")
    result = {
        "target": name,
        "type": t["type"],
        "group": t["group"],
        "status": status,
        "reason": f"timeout {timeout}s" if timed_out else "",
        "command": cmd,
        "returncode": returncode,
        "duration_s": round(duration, 2),
        "log": str(log_path),
    }
    print(f"[{result['status']}] {name} ({duration:.1f}s)")
    if status != "PASS":
        print(f"       лог: {log_path}")
    return result


def write_summary(results: list[dict], log_dir: Path, timeout: int | None) -> None:
    counts = {k: sum(r["status"] == k for r in results) for k in ("PASS", "FAIL", "SKIP")}
    meta = {
        "generated": dt.datetime.now().astimezone().isoformat(timespec="seconds"),
        "root": str(ROOT),
        "timeout_s": timeout,
        "counts": counts,
    }
    try:
        meta["git_commit"] = subprocess.check_output(
            ["git", "rev-parse", "HEAD"], cwd=str(ROOT), text=True
        ).strip()
    except Exception:
        meta["git_commit"] = None
    (log_dir / "summary.json").write_text(
        json.dumps({"meta": meta, "results": results}, ensure_ascii=False, indent=2) + "\n",
        encoding="utf-8",
    )
    md = [
        "# Сводка запуска тестов DeltaOS",
        "",
        f"- Время: {meta['generated']}",
        f"- Commit: `{meta['git_commit'] or 'н/д'}`",
        f"- PASS: {counts['PASS']}, FAIL: {counts['FAIL']}, SKIP: {counts['SKIP']}",
        "",
        "| Цель | Тип | Статус | Время, с | Exit | Лог |",
        "|:-----|:----|:-------|---------:|-----:|:----|",
    ]
    for r in results:
        md.append(
            f"| `{r['target']}` | {r['type']} | {r['status']} | "
            f"{r['duration_s']:.2f} | {r['returncode'] if r['returncode'] is not None else '—'} | "
            f"`{Path(r['log']).name}` |"
        )
    (log_dir / "summary.md").write_text("\n".join(md) + "\n", encoding="utf-8")
    print(
        f"Итог: PASS={counts['PASS']} FAIL={counts['FAIL']} SKIP={counts['SKIP']}; "
        f"сводка: {log_dir / 'summary.md'}"
    )


def main() -> int:
    parser = argparse.ArgumentParser(description="Единый раннер тестов DeltaOS")
    parser.add_argument("targets", nargs="*", help="цели Makefile (можно без test-)")
    parser.add_argument("--list", action="store_true", help="показать матрицу тестов")
    parser.add_argument("--markdown", action="store_true", help="таблица матрицы в Markdown")
    parser.add_argument("--check", action="store_true",
                        help="проверить матрицу против Makefile и Documents/TESTING.md")
    parser.add_argument("--type", action="append", choices=["unit", "host", "qemu", "hardware"],
                        help="фильтр по типу (можно несколько; по умолчанию unit + host)")
    parser.add_argument("--group", action="append", help="фильтр по подсистеме")
    parser.add_argument("--timeout", type=int, default=900,
                        help="таймаут одной цели, секунд (0 — без таймаута; по умолчанию 900)")
    parser.add_argument("--log-dir", default=None,
                        help="каталог логов (по умолчанию distr/test-logs/<время>)")
    parser.add_argument("--strict", action="store_true",
                        help="считать SKIP ошибкой (exit code 1)")
    parser.add_argument("--dry-run", action="store_true", help="показать цели без запуска")
    args = parser.parse_args()

    if args.check:
        return check()
    if args.list:
        return print_list()
    if args.markdown:
        print(generate_markdown())
        return 0

    chosen = select_targets(args)
    if args.dry_run:
        for t in chosen:
            missing = preflight(t)
            suffix = f" (SKIP: нет {', '.join(missing)})" if missing else ""
            print(f"make {t['name']}{suffix}")
        return 0

    if args.log_dir:
        log_dir = Path(args.log_dir)
        if not log_dir.is_absolute():
            log_dir = ROOT / log_dir
    else:
        run_id = dt.datetime.now().strftime("%Y%m%d-%H%M%S")
        log_dir = ROOT / "distr" / "test-logs" / run_id
    log_dir.mkdir(parents=True, exist_ok=True)

    print(f"Запуск {len(chosen)} тест(ов), логи: {log_dir}")
    results = []
    for t in chosen:
        results.append(run_one(t, log_dir, args.timeout))
    write_summary(results, log_dir, args.timeout)

    failed = any(r["status"] == "FAIL" for r in results)
    skipped = any(r["status"] == "SKIP" for r in results)
    if failed:
        return 1
    if args.strict and skipped:
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
