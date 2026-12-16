"""Checks for the shipped Qt translation catalogs. Run with unittest discovery."""
import re
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

I18N = Path(__file__).resolve().parents[1] / "QtScrcpy" / "res" / "i18n"


def entries(language):
    root = ET.parse(I18N / (language + ".ts")).getroot()
    return {(context.findtext("name"), message.findtext("source")): message.find("translation")
            for context in root.findall("context") for message in context.findall("message")}


class CatalogTests(unittest.TestCase):
    def test_spanish_interface_and_editor_are_translated(self):
        catalog = entries("es_ES")
        for key in [("Widget", "Use Simple Mode"), ("Widget", "Edit map"),
                    ("Dialog", "WiFi via USB (first time)"),
                    ("Dialog", "Pairing port:"), ("VideoForm", "Camera"),
                    ("VideoForm", "Switch: %1 · %2")]:
            with self.subTest(key=key):
                translation = catalog[key]
                self.assertNotEqual(translation.get("type"), "unfinished")
                self.assertTrue(translation.text)
                self.assertNotEqual(translation.text, key[1])

    def test_format_placeholders_are_preserved(self):
        for language in ("es_ES", "zh_CN", "ja_JP", "ko_KR"):
            for (context, source), translation in entries(language).items():
                if translation is None or translation.get("type") in ("unfinished", "vanished", "obsolete"):
                    continue
                with self.subTest(language=language, context=context, source=source):
                    placeholders = lambda text: sorted(re.findall(r"%[1-9]\d*", text))
                    self.assertEqual(placeholders(source), placeholders("".join(translation.itertext())))

    def test_spanish_catalog_is_bundled(self):
        qrc = ET.parse(I18N.parent / "res.qrc")
        self.assertIn("i18n/es_ES.qm", [entry.text for entry in qrc.findall(".//file")])
        self.assertTrue((I18N / "es_ES.qm").is_file())


if __name__ == "__main__":
    unittest.main()
