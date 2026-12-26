"""Everything in this folder is public. Fails when something private gets in."""

from pathlib import Path
import re

import pytest

from custom_components.smarthome.const import DEFAULT_SERVER

ROOT = Path(__file__).parent.parent
SKIP = {".git", ".venv", "__pycache__", ".pytest_cache", ".ruff_cache"}
FILES = [p for p in ROOT.rglob("*") if p.is_file() and not SKIP & set(p.relative_to(ROOT).parts)]
TEXTS = [p for p in FILES if p.suffix not in {".png", ".pyc"} and p != Path(__file__)]

# Addresses that may appear. Anything else, such as a development server, may not.
ALLOWED = re.compile(r"https?://(github\.com/|(\w+:\w+@)?server\.example)")

PRIVATE = {
    "an IP address": r"\b(?!127\.0\.0\.1\b)\d{1,3}\.\d{1,3}\.\d{1,3}\.\d{1,3}\b",
    "a broker or database address": r"\b(mqtts?|postgres(ql)?|redis)://",
    "a private key": r"-----BEGIN",
    "a long random value": r"\b(?=\w*\d)(?=\w*[a-zA-Z])[\w-]{32,}\b",
    "a signed token": r"\beyJ[\w-]{10,}",
}


def test_production_server_only() -> None:
    """The address in the form is empty, or a plain https address."""
    assert DEFAULT_SERVER == "" or re.fullmatch(r"https://[a-z0-9.-]+(/[a-z0-9/-]*)?", DEFAULT_SERVER)


def test_no_settings_files() -> None:
    """No .env files, keys or databases."""
    bad = {".env", ".pem", ".key", ".crt", ".p12", ".db", ".sqlite"}
    assert [p.name for p in FILES if p.name.startswith(".env") or p.suffix in bad] == []


@pytest.mark.parametrize("path", TEXTS, ids=lambda p: str(p.relative_to(ROOT)))
def test_nothing_private(path: Path) -> None:
    """No secrets, and no addresses except the known ones."""
    text = path.read_text(encoding="utf-8")
    assert [what for what, pattern in PRIVATE.items() if re.search(pattern, text)] == []
    urls = re.findall(r"https?://[\w.:@-]+[^\s\"')>]*", text)
    assert [u for u in urls if not ALLOWED.match(u) and not (DEFAULT_SERVER and u.startswith(DEFAULT_SERVER))] == []
