"""Injected adapter contracts for PC and mobile consumers."""
from __future__ import annotations
from typing import Any, Protocol

class ConnectionAdapter(Protocol):
    """Transport lifecycle seam; implementations are supplied by consumers."""
    def connect(self) -> bool: ...
    def disconnect(self) -> None: ...
    def reconnect(self, attempt: int) -> bool: ...

class CatalogAdapter(Protocol):
    """Read-only catalog seam; no mutation methods are part of this protocol."""
    def catalog(self) -> dict[str, Any]: ...
    def thumbnail(self, name: str) -> dict[str, Any]: ...
    def original(self, name: str) -> dict[str, Any]: ...
    def checksum(self, name: str) -> dict[str, Any]: ...

class ReadOnlyDiagnosticAdapter(ConnectionAdapter, CatalogAdapter, Protocol):
    def discovery(self) -> dict[str, Any]: ...
    def status(self) -> dict[str, Any]: ...

class RestrictedAdapter(Protocol):
    def execute_test_data_action(self, action: str, confirmation: str) -> dict[str, Any]: ...

def safe_steps(adapter: ReadOnlyDiagnosticAdapter):
    """Return the canonical read-only suite in stable order."""
    try:
        from .diagnostic_core import Step
    except ImportError:
        from diagnostic_core import Step
    return [
        Step("discovery.read", "Обнаружение", "Проверяем доступность injected adapter.", "api", "host", "Ответ получен.", lambda ctx: adapter.discovery()),
        Step("status.read", "Состояние", "Читаем состояние без изменения данных.", "api", "host", "Состояние получено.", lambda ctx: adapter.status()),
        Step("catalog.read", "Каталог", "Читаем каталог в режиме только для чтения.", "api", "host", "Каталог получен.", lambda ctx: adapter.catalog()),
    ]
