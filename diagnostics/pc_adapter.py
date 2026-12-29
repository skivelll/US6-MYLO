"""Product-shaped PC diagnostics adapter for the isolated MYLO Studio copy."""
from __future__ import annotations

import os
from pathlib import Path
import sys

PACKAGE = Path(__file__).resolve().parent / "pc-package"
if str(PACKAGE) not in sys.path:
    sys.path.insert(0, str(PACKAGE))

from runner import DiagnosticController  # noqa: E402


def enabled() -> bool:
    """Return the explicit isolated diagnostic build gate."""
    return os.environ.get("MYLO_DIAGNOSTIC_BUILD", "").strip() == "1"


def package_path(*parts: str) -> Path:
    return PACKAGE.joinpath(*parts)


def controller_for(server):
    """Create one controller per Studio server only when the gate is enabled."""
    if not enabled():
        return None
    controller = getattr(server, "diagnostic_controller", None)
    if controller is None:
        controller = DiagnosticController()
        server.diagnostic_controller = controller
    return controller

