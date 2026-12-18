#!/usr/bin/env python3
"""Tests for ps2/drafts/tools/level-asset-diff.py with synthetic entity sources and levels."""

import importlib.util
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

TOOL = Path(__file__).resolve().parents[1] / "level-asset-diff.py"
spec = importlib.util.spec_from_file_location("level_asset_diff", TOOL)
lad = importlib.util.module_from_spec(spec)
sys.modules["level_asset_diff"] = lad
spec.loader.exec_module(lad)

ES = {
    "EnemyBase.es": 'class export CEnemyBase : CMovableModelEntity {\ncomponents:\n  0 class CLASS_X "Classes\\\\Debris.ecl",\nfunctions:\n',
    "Debris.es": 'class CDebris : CMovableModelEntity {\ncomponents:\nfunctions:\n',
    "Grunt.es": ('class CGrunt : CEnemyBase {\ncomponents:\n'
                 '  0 class   CLASS_BASE "Classes\\\\EnemyBase.ecl",\n'
                 '  1 model   MODEL_G    "Models\\\\Enemies\\\\Grunt\\\\Grunt.mdl",\n'
                 '//  2 texture TEXTURE_OLD "Models\\\\Enemies\\\\Grunt\\\\Old.tex",\n'
                 ' 50 sound   SOUND_S    "Models\\\\Enemies\\\\Grunt\\\\Sounds\\\\Sight.wav",\nfunctions:\n'),
    "Light.es": 'class CLight : CRationalEntity {\ncomponents:\nfunctions:\n',
}


class DiffTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        d = Path(self.tmp.name)
        (d / "es").mkdir()
        for name, text in ES.items():
            (d / "es" / name).write_text(text)
        (d / "a.wld").write_bytes(b"\0WLD Classes\\Light.ecl\0Textures\\Levels\\A\\Floor.tex\0")
        (d / "b.wld").write_bytes(b"\0Classes\\Light.ecl\0Classes\\Grunt.ecl\0Textures\\Levels\\B\\Wall.tex\0")
        with zipfile.ZipFile(d / "g.gro", "w") as z:
            z.writestr("Models/Enemies/Grunt/Grunt.mdl", b"MDAT Models\\Enemies\\Grunt\\Skin.tex\0")
            z.writestr("Models/Enemies/Grunt/Skin.tex", b"x" * 1000)
            z.writestr("Models/Enemies/Grunt/Sounds/Sight.wav", b"y" * 3500)
        self.d = d

    def tearDown(self):
        self.tmp.cleanup()

    def test_closure_follows_classes_and_models(self):
        ents = lad.Entities(self.d / "es")
        arc = lad.Archive([self.d / "g.gro"])
        _, refs = lad.load_level(str(self.d / "b.wld"), arc)
        assets, why = lad.closure(refs, ents, arc)
        self.assertIn("models/enemies/grunt/skin.tex", assets)          # found inside the .mdl
        self.assertIn("classes/debris.ecl", assets)                     # through EnemyBase
        self.assertNotIn("models/enemies/grunt/old.tex", assets)        # commented-out component
        self.assertEqual(why["models/enemies/grunt/skin.tex"], "models/enemies/grunt/grunt.mdl")
        self.assertTrue(ents.is_enemy("classes/grunt.ecl"))
        self.assertFalse(ents.is_enemy("classes/light.ecl"))

    def test_entity_root(self):
        from unittest.mock import patch
        root = self.d / "repo"
        entities = root / "SamTFE/Sources/Entities"
        entities.mkdir(parents=True)
        with patch.object(lad, "__file__", str(root / "ps2/drafts/tools/level-asset-diff.py")):
            self.assertEqual(lad.default_entities(), entities.resolve())

    def test_cli_diff(self):
        import subprocess
        out = subprocess.run([sys.executable, str(TOOL), str(self.d / "a.wld"), str(self.d / "b.wld"),
                              "--gro", str(self.d / "g.gro"), "--entities", str(self.d / "es")],
                             capture_output=True, text=True)
        self.assertEqual(out.returncode, 0, out.stderr)
        self.assertIn("classes/grunt.ecl", out.stdout)
        self.assertIn("textures/levels/a/floor.tex", out.stdout.split("Only in a")[1])
        self.assertIn("~1 KiB as SPU2 ADPCM", out.stdout)


if __name__ == "__main__":
    unittest.main()
