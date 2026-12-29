"""Run copied integration suites with each package's own import context."""
from __future__ import annotations

import os
from pathlib import Path
import shutil
import subprocess
import sys


SOURCE = Path(__file__).resolve().parents[1]
LEAD = SOURCE.parent
LOG_DIR = LEAD / "evidence" / "integration-tests"
PYTHON = sys.executable
NODE = shutil.which("node")
POWERSHELL = shutil.which("powershell") or shutil.which("pwsh")


def run(label: str, command: list[str], cwd: Path) -> None:
    print(f"\n=== {label} ===", flush=True)
    LOG_DIR.mkdir(parents=True, exist_ok=True)
    safe_name = "".join(character.lower() if character.isalnum() else "-" for character in label).strip("-")
    result = subprocess.run(command, cwd=cwd, env={**os.environ, "PYTHONDONTWRITEBYTECODE": "1"},
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True,
                            encoding="utf-8", errors="replace")
    output = result.stdout or ""
    print(output, end="" if output.endswith("\n") or not output else "\n", flush=True)
    log_path = LOG_DIR / f"{safe_name}.log"
    log_path.write_text(f"cwd={cwd}\ncommand={subprocess.list2cmdline(command)}\nexit={result.returncode}\n\n{output}",
                        encoding="utf-8", newline="\n")
    if result.returncode:
        raise SystemExit(f"{label} failed with exit code {result.returncode}; see {log_path}")


def require_tool(value: str | None, name: str) -> str:
    if not value:
        raise SystemExit(f"Required tool not found: {name}")
    return value


def main() -> None:
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8", errors="replace")

    run("synthetic M08 vector verification",
        [PYTHON, "-B", "tests/verify_m08_vectors.py"], SOURCE)

    # Discover desktop tests as package modules so their relative imports work.
    run("copied desktop host suite",
        [PYTHON, "-B", "-m", "unittest", "discover", "-s", ".", "-p", "test*.py", "-v"], SOURCE)

    # The accepted Cam 2 tests resolve the shared schema from ../core. Running
    # from this package directory makes that binding self-contained.
    pc = SOURCE / "diagnostics" / "pc-package"
    run("Cam 2 package host suite",
        [PYTHON, "-B", "-m", "unittest", "discover", "-s", "tests", "-v"], pc)

    core = SOURCE / "diagnostics" / "core"
    run("Cam 3 core host suite",
        [PYTHON, "-B", "-m", "unittest", "discover", "-s", "tests", "-v"], core)

    run("copied Studio product route",
        [PYTHON, "-B", "-m", "unittest", "desktop.test_debugging_pc", "-v"], SOURCE)

    node = require_tool(NODE, "node")
    mobile = SOURCE / "diagnostics" / "mobile-package"
    run("Cam 2 browser smoke", [node, "tests/test_browser_smoke.cjs"], pc)
    run("mobile adapter integration", [node, "mobile-integration-tests.js"], mobile)
    run("firmware route static contract", [node, "tests/diagnostics_web_route.cjs"], SOURCE)
    run("mobile adapter syntax", [node, "--check", "web/debugging-mobile-adapter.js"], SOURCE)
    run("mobile page script syntax", [node, "--check", "web/debugging-mobile.js"], SOURCE)

    powershell = require_tool(POWERSHELL, "PowerShell")
    run("Cam 4 package verification and browser suite",
        [powershell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "verify.ps1"], mobile)
    syntax_check = (
        "import ast; from pathlib import Path; "
        "paths=[Path('desktop'),Path('diagnostics/core'),Path('diagnostics/pc-package')]; "
        "files=[p for root in paths for p in root.rglob('*.py')]; "
        "[ast.parse(p.read_text(encoding='utf-8-sig'), filename=str(p)) for p in files]; "
        "print(f'AST syntax PASS: {len(files)} files')"
    )
    run("source Python syntax", [PYTHON, "-B", "-c", syntax_check], SOURCE)
    print("\nINTEGRATION_TEST_RUNNER=PASS", flush=True)


if __name__ == "__main__":
    main()
