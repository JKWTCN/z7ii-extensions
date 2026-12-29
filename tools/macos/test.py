"""Compatibility entry point for the shared desktop integration tests."""
from pathlib import Path
import runpy

runpy.run_path(str(Path(__file__).resolve().parents[1] / "desktop/test.py"), run_name="__main__")
