"""Host-side EOS 30D sensor characterization tools.

The package is intentionally independent of the frozen photography engine at
runtime: metadata is parsed in Python, and sensor samples are obtained either
from the engine's portable CR2 decoder (built as a small shared library) or,
when that is unavailable, from ``dcraw -E``.

Everything here is host-side ``[HOST]`` evidence.  It does not claim camera
compatibility, and it never modifies a CR2 file.
"""

__version__ = "1.0.0"
SCHEMA = "silver-lantern.sensor-calibration/1"
