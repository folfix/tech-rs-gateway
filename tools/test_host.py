#!/usr/bin/env python3
"""Compile host tests against the same separate implementation files as firmware."""

import os
from pathlib import Path
import shlex
import subprocess

ROOT = Path(__file__).resolve().parents[1]
CORE_DIR = ROOT / "components/tech_rs"
ADAPTER_DIR = ROOT / "components/tech_rs_gateway"
TESTS = {
    "wire": [CORE_DIR / "wire.cpp"],
    "menu": [],
    "session": [],
    "monitor": [],
    "audit": [],
    "api": [ADAPTER_DIR / "menu_api.cpp"],
    "mqtt_projection": [ADAPTER_DIR / "mqtt_projection.cpp"],
    "mqtt_settings": [ADAPTER_DIR / "mqtt_settings.cpp"],
}
CORE = [
    "binary_records.cpp",
    "controller_service.cpp",
    "dynamic_menu.cpp",
    "internet_session.cpp",
    "menu_text.cpp",
    "operation_result.cpp",
    "passive_monitor.cpp",
    "record_audit.cpp",
    "wire.cpp",
]
NEEDS_CORE = {"menu", "session", "monitor", "audit", "api", "mqtt_projection"}


def main():
    """Compile and run host suites against the production implementation files.

    Writes executables under build/. CXX selects the compiler and may contain arguments, such
    as ``zig c++``; the default is ``c++``. HOST_SANITIZERS=0 drops the sanitizers for compilers
    without them, and HOST_TESTS limits the run to space-separated suite names. Compilation or
    test failures propagate as CalledProcessError; no device is used.
    """
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    compiler = shlex.split(os.environ.get("CXX", "c++"))
    sanitizers = os.environ.get("HOST_SANITIZERS", "1") != "0"
    selected = set(os.environ.get("HOST_TESTS", "").split()) or set(TESTS)

    for name, sources in TESTS.items():
        if name not in selected:
            continue

        executable = build / f"test_{name}"
        command = [*compiler, "-std=c++17", "-fno-exceptions"]
        if sanitizers:
            command += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer"]
        command.append(str(ROOT / f"tests/test_{name}.cpp"))
        command.extend(str(source) for source in sources)
        if name in NEEDS_CORE:
            command.extend(str(CORE_DIR / source) for source in CORE)
            command.append("-pthread")
        command.extend(["-o", str(executable)])
        subprocess.run(command, check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
