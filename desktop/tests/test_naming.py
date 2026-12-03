from __future__ import annotations

import tempfile
import unittest
from pathlib import Path

from desktop.darkroom import naming


class NamingTests(unittest.TestCase):
    def test_tokens_and_extension(self):
        ctx = naming.NamingContext.from_values(
            name="IMG_8676", sequence="Morning roll", recipe="Portra 400",
            profile="portra400.film", format="jpg", captured_at="2026-11-30T09:41:22",
            index=2, total=7, frames=3, fusion="denoise", camera="Canon EOS 30D", iso=400,
        )
        self.assertEqual(naming.render_filename("{name}_{recipe}_{index}", ctx),
                         "IMG_8676_Portra-400_002.jpg")
        self.assertEqual(ctx.tokens()["date"], "20261130")
        self.assertEqual(ctx.tokens()["time"], "094122")

    def test_format_token_does_not_double_the_suffix(self):
        ctx = naming.NamingContext.from_values(name="a", recipe="r", format="tif")
        self.assertEqual(naming.render_filename("{name}.{format}", ctx), "a.tif")

    def test_unsafe_characters_are_replaced(self):
        ctx = naming.NamingContext.from_values(name='a<b>:"c|d?*', recipe="r", format="jpg")
        self.assertEqual(naming.render_filename("{name}", ctx), "a-b-c-d.jpg")

    def test_unknown_token_and_separator_are_refused(self):
        ctx = naming.NamingContext.from_values(name="a", recipe="r", format="jpg")
        with self.assertRaises(naming.NamingError):
            naming.render_filename("{unknown}", ctx)
        with self.assertRaises(naming.NamingError):
            naming.render_filename("folder/{name}", ctx)

    def test_escaped_braces_are_literal(self):
        ctx = naming.NamingContext.from_values(name="a", recipe="r", format="jpg")
        self.assertEqual(naming.render_filename("{{name}}_{name}", ctx), "{name}_a.jpg")

    def test_unique_path_never_replaces_by_default(self):
        with tempfile.TemporaryDirectory() as td:
            d = Path(td)
            first = d / "a.jpg"
            first.write_bytes(b"x")
            second = naming.unique_path(first)
            self.assertEqual(second.name, "a-2.jpg")
            third = naming.unique_path(first, taken=[second])
            self.assertEqual(third.name, "a-3.jpg")
            self.assertEqual(naming.unique_path(first, overwrite=True), first)

    def test_reserved_windows_name(self):
        ctx = naming.NamingContext.from_values(name="CON", recipe="r", format="jpg")
        self.assertEqual(naming.render_filename("{name}", ctx), "CON_.jpg")


if __name__ == "__main__":
    unittest.main()
