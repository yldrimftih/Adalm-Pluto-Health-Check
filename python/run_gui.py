"""Launcher: python python/run_gui.py [--sim]"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

from pluto_health.gui.main import main  # noqa: E402

sys.exit(main())
