"""Checks for the shipped Qt translation catalogs. Run with unittest discovery."""
import re
import unittest
import xml.etree.ElementTree as ET
from pathlib import Path

I18N = Path(__file__).resolve().parents[1] / "QtScrcpy" / "res" / "i18n"
TRANSLATED_LANGUAGES = ("es_ES", "zh_CN", "ja_JP", "ko_KR", "fr_FR", "de_DE", "pt_BR")
NEW_LANGUAGES = ("fr_FR", "de_DE", "pt_BR")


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
        for language in TRANSLATED_LANGUAGES:
            for (context, source), translation in entries(language).items():
                if translation is None or translation.get("type") in ("unfinished", "vanished", "obsolete"):
                    continue
                with self.subTest(language=language, context=context, source=source):
                    placeholders = lambda text: sorted(re.findall(r"%[1-9]\d*", text))
                    self.assertEqual(placeholders(source), placeholders("".join(translation.itertext())))

    def test_catalogs_are_bundled(self):
        qrc = ET.parse(I18N.parent / "res.qrc")
        resources = [entry.text for entry in qrc.findall(".//file")]
        for language in TRANSLATED_LANGUAGES:
            with self.subTest(language=language):
                self.assertIn("i18n/" + language + ".qm", resources)
                self.assertTrue((I18N / (language + ".qm")).is_file())

    def test_new_and_completed_catalogs_cover_active_sources(self):
        reference = entries("es_ES")
        for language in ("zh_CN", "ja_JP", "ko_KR", *NEW_LANGUAGES):
            catalog = entries(language)
            for key, translation in reference.items():
                if translation is None or translation.get("type") in ("vanished", "obsolete"):
                    continue
                with self.subTest(language=language, source=key):
                    translated = catalog[key]
                    self.assertNotIn(translated.get("type"), ("unfinished", "vanished", "obsolete"))
                    self.assertTrue("".join(translated.itertext()))


if __name__ == "__main__":
    unittest.main()
