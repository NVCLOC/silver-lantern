"""Silver Lantern desktop package."""

from __future__ import annotations

import sys
from pathlib import Path

# The vendored TkDND package lives outside site-packages so the desktop app
# works without a network install. Importing the package is harmless on systems
# without a display; only Tk() creation needs one.
_vendor = Path(__file__).resolve().parent / "vendor"
if _vendor.is_dir() and str(_vendor) not in sys.path:
    sys.path.insert(0, str(_vendor))

__all__ = ["__version__"]
__version__ = "0.1.0"
