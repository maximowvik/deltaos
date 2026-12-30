#!/usr/bin/env python3
"""Host-тест интеграции AMD-драйверов (amd-gpu, amd-host, amd-lpc, amd-smbus).

Проверяет структуру пакетов, driver_manifest.json, регистрацию драйверов,
политики автозагрузки (etc/drivers.conf и delta-driver), поддержку
pci-vendor: в sys_hw_match и наличие документации.
"""
from pathlib import Path
import json
import sys

ROOT = Path(__file__).resolve().parents[1]

PACKAGES = {
    "amd-gpu": ("drivers/gpu/amd-gpu", "drm_kms"),
    "amd-host": ("drivers/chipset/amd-host", "generic"),
    "amd-lpc": ("drivers/chipset/amd-lpc", "generic"),
    "amd-smbus": ("drivers/chipset/amd-smbus", "generic"),
}

checks = 0
failures = []


def check(condition, message):
    global checks
    checks += 1
    if not condition:
        failures.append(message)


def read(path):
    return (ROOT / path).read_text(encoding="utf-8")


def main():
    for name, (dirname, expected_type) in PACKAGES.items():
        base = ROOT / dirname
        manifest = base / "driver_manifest.json"
        source = base / "main.c"
        check(base.is_dir(), f"{dirname}: каталог пакета существует")
        check(manifest.is_file(), f"{dirname}/driver_manifest.json существует")
        check(source.is_file(), f"{dirname}/main.c существует")
        if manifest.is_file():
            try:
                data = json.loads(read(f"{dirname}/driver_manifest.json"))
            except json.JSONDecodeError as exc:
                check(False, f"{dirname}/driver_manifest.json: битый JSON: {exc}")
                data = {}
            check(data.get("format") == 1, f"{name}: manifest format=1")
            check(data.get("name") == name, f"{name}: manifest name")
            check(bool(data.get("version")), f"{name}: manifest version")
            check(data.get("binary") == f"{name}.drv",
                  f"{name}: manifest binary={name}.drv")
            check(data.get("type") == expected_type,
                  f"{name}: manifest type={expected_type}")
            check(isinstance(data.get("max_restarts"), int) and
                  data.get("max_restarts") >= 0,
                  f"{name}: manifest max_restarts")
        if source.is_file():
            src = read(f"{dirname}/main.c")
            check("DELTA_DRIVER_REGISTER" in src,
                  f"{name}: DELTA_DRIVER_REGISTER")
            check(f'DELTA_DRIVER_REGISTER("{name}"' in src,
                  f"{name}: зарегистрировано имя пакета")
    gpu = read("drivers/gpu/amd-gpu/main.c")
    for token in ("gpu_driver_desc_valid", "gpu_driver_ops_valid",
                  "AMD_GPU_VENDOR_ID", "delta_drv_fb_get",
                  "gpu_plane_fill", "gpu_sw_cursor_update"):
        check(token in gpu, f"amd-gpu/main.c: использует {token}")
    gpu_ids = read("drivers/gpu/amd-gpu/amd_gpu_ids.h")
    for token in ("0x98E4u", '"stoney"', "0x9874u", '"carrizo"'):
        check(token in gpu_ids, f"amd_gpu_ids.h: поддержка Stoney/Carrizo ({token})")
    smbus = read("drivers/chipset/amd-smbus/main.c")
    for token in ("amd_smbus_read_byte", "amd_smbus_write_byte",
                  "amd_smbus_read_byte_data", "amd_smbus_write_byte_data",
                  "amd_smbus_read_word_data", "amd_smbus_write_word_data",
                  "amd_smbus_read_block", "amd_smbus_write_block",
                  "AMD_SMBUS_BLOCK_MAX", "amd_smbus_valid_addr",
                  "amd_smbus_valid_base"):
        check(token in smbus, f"amd-smbus/main.c: примитив {token}")
    host = read("drivers/chipset/amd-host/main.c")
    check("0x1576u" in host and "stoney-host" in host,
          "amd-host: Stoney Ridge root complex 1022:1576")

    stoney_dir = ROOT / "drivers/gpu/amd-stoney"
    for fname in ("driver_manifest.json", "entry.c", "reg.c", "amd_stoney.h"):
        check((stoney_dir / fname).is_file(),
              f"drivers/gpu/amd-stoney/{fname} существует")
    stoney_manifest = stoney_dir / "driver_manifest.json"
    if stoney_manifest.is_file():
        try:
            sdata = json.loads(stoney_manifest.read_text(encoding="utf-8"))
        except json.JSONDecodeError as exc:
            sdata = {}
            check(False, f"amd-stoney manifest: битый JSON: {exc}")
        check(sdata.get("name") == "amd-stoney", "amd-stoney: manifest name")
        check(sdata.get("binary") == "amd-stoney.drv",
              "amd-stoney: manifest binary")
        check(sdata.get("type") == "drm_kms", "amd-stoney: manifest type=drm_kms")
        check("drm-kms" in sdata.get("deps", []), "amd-stoney: deps drm-kms")
    stoney_entry = read("drivers/gpu/amd-stoney/entry.c")
    for token in ('DELTA_DRIVER_REGISTER("amd-stoney"', "AMD_STONEY_DEVICE_ID",
                  "delta_drv_mmio_map", "AMD-STONEY ready", "TODO(1)"):
        check(token in stoney_entry,
              f"amd-stoney/entry.c: содержит {token}")
    stoney_reg = read("drivers/gpu/amd-stoney/reg.c")
    for token in ("stoney_reg_read32", "stoney_reg_write32",
                  "stoney_reg_indirect_read", "stoney_reg_indirect_write",
                  "STONEY_MM_INDEX_OFFSET", "STONEY_MM_DATA_OFFSET"):
        check(token in stoney_reg,
              f"amd-stoney/reg.c: содержит {token}")
    check("amd-stoney" in read("drivers/gpu/README.md"),
          "drivers/gpu/README.md: упомянут amd-stoney")

    kernel = read("kernel/syscall_common.c")
    check("sys_drv_pci_find_vendor" in kernel,
          "sys_hw_match: поиск PCI-устройства по vendor")
    check("sys_pci_find_vendor_cb" in kernel,
          "sys_hw_match: callback перечисления PCI по vendor")

    conf = read("etc/drivers.conf")
    check("pci-vendor:<vendor>" in conf, "drivers.conf: документирован pci-vendor")
    for pkg, match in (
        ("amd-gpu", "pci-vendor:1002"),
        ("amd-stoney", "pci:1002:98e4"),
        ("amd-host", "pci:1022:1450"),
        ("amd-host", "pci:1022:1576"),
        ("amd-lpc", "pci:1022:780e"),
        ("amd-smbus", "pci:1022:790b"),
    ):
        check(any(line.startswith(pkg + " ") and match in line
                  for line in conf.splitlines()),
              f"drivers.conf: политика {pkg} с {match}")

    driver_src = read("programs/delta-driver/main.c")
    for pkg in PACKAGES:
        check(f'drv_policy_add("{pkg}"' in driver_src,
              f"delta-driver: встроенная политика {pkg}")
    check('drv_policy_add("amd-gpu", "pci-vendor:1002", 1)' in driver_src,
          "delta-driver: amd-gpu загружается по pci-vendor:1002")
    check('drv_policy_add("amd-stoney", "pci:1002:98e4", 0)' in driver_src,
          "delta-driver: amd-stoney загружается вручную")
    check(any(line.startswith("amd-stoney ") and "manual" in line
              for line in conf.splitlines()),
          "drivers.conf: amd-stoney manual")

    doc = ROOT / "Documents/os/2.3.10-amd-drivers.md"
    check(doc.is_file(), "Documents/os/2.3.10-amd-drivers.md существует")
    if doc.is_file():
        text = doc.read_text(encoding="utf-8")
        for pkg in PACKAGES:
            check(pkg in text, f"2.3.10-amd-drivers.md: упомянут {pkg}")
        check("amd-stoney" in text,
              "2.3.10-amd-drivers.md: упомянут каркас amd-stoney")
    check("amd-gpu" in read("drivers/gpu/README.md"),
          "drivers/gpu/README.md: упомянут amd-gpu")
    chipset_readme = read("drivers/chipset/README.md")
    for pkg in ("amd-host", "amd-lpc", "amd-smbus"):
        check(pkg in chipset_readme,
              f"drivers/chipset/README.md: упомянут {pkg}")
    check("2.3.10-amd-drivers.md" in read("Documents/os/README.md"),
          "Documents/os/README.md: ссылка на 2.3.10-amd-drivers.md")

    if failures:
        print(f"AMD drivers integration test: {len(failures)} failure(s)")
        for item in failures:
            print("  FAIL:", item)
        return 1
    print(f"PASS: AMD drivers integration ({checks} checks)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
