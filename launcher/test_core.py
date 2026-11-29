"""Tests de pbr_core : réglages, validation du disque, extraction (dossier, DolphinTool simulé), symboles (téléchargement simulé)."""
import hashlib
import os
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pbr_core as core


def fake_game(root, game_id=b"RPBP01", dol=b"dol"):
    os.makedirs(os.path.join(root, "sys"), exist_ok=True)
    os.makedirs(os.path.join(root, "files"), exist_ok=True)
    with open(os.path.join(root, "sys", "main.dol"), "wb") as f:
        f.write(dol)
    with open(os.path.join(root, "sys", "boot.bin"), "wb") as f:
        f.write(game_id + b"\0" * 10)
    with open(os.path.join(root, "files", "gsfsys.toc"), "wb") as f:
        f.write(b"toc")


class Tests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.t = self.tmp.name

    def test_settings_roundtrip(self):
        with mock.patch.object(core, "SETTINGS", os.path.join(self.t, "pbr-settings.cfg")):
            st = core.load_settings()
            self.assertEqual(st, core.DEFAULT_SETTINGS)
            st.update(scale=3, aniso=8, mute=1, volume=40)
            core.save_settings(st)
            self.assertEqual(core.load_settings()["scale"], 3)
            self.assertEqual(core.load_settings()["volume"], 40)
            st.update(widescreen=1, aa=2)
            core.save_settings(st)
            self.assertEqual(core.load_settings()["widescreen"], 1)   # clé lue par menu.c (écran large)
            self.assertEqual(core.load_settings()["aa"], 2)   # clé lue par menu.c (FXAA)
            with open(core.SETTINGS, encoding="utf8") as f:
                self.assertIn("scale=3", f.read())   # même format que menu.c

    def test_padmap_roundtrip(self):
        path = os.path.join(self.t, "pbr-padmap.cfg")
        with mock.patch.object(core, "PADMAP", path):
            self.assertEqual(core.load_padmap(), {})
            eff = core.padmap_effective(core.load_padmap())
            self.assertEqual(eff[0]["A"], ["btn12", "rt"])   # défaut XInput
            self.assertEqual(eff[3]["UP"], ["pov0"])
            core.save_padmap({0: {"A": ["btn2"], "UP": ["axis1-", "pov0"]}, 2: {"PLUS": ["btn4"]}})
            pm = core.load_padmap()
            self.assertEqual(pm[0]["A"], ["btn2"])
            self.assertEqual(pm[0]["UP"], ["axis1-", "pov0"])
            self.assertEqual(pm[2]["PLUS"], ["btn4"])
            eff = core.padmap_effective(pm)
            self.assertEqual(eff[0]["B"], ["btn13", "lt"])    # action non définie = défaut
            txt = open(path, encoding="utf8").read()
            self.assertIn("pad0.A = btn2", txt)
            self.assertIn("pad0.UP = axis1-+pov0", txt)

    def test_console_settings_roundtrip(self):
        path = os.path.join(self.t, "pbr-settings.cfg")
        with mock.patch.object(core, "SETTINGS", path):
            st = core.load_settings()
            self.assertEqual((st["language"], st["soundmode"], st["clock"]), (3, 1, 0))   # français, stéréo, horloge du PC
            st.update(language=1, soundmode=2, clock=202611271830)
            core.save_settings(st)
            self.assertIn("clock=202611271830", open(path).read())
            st2 = core.load_settings()
            self.assertEqual((st2["language"], st2["soundmode"], st2["clock"]), (1, 2, 202611271830))

    def test_save_backup_restore_import(self):
        nand = os.path.join(self.t, "nand")
        self.assertEqual(core.backup_save(nand, os.path.join(self.t, "bk")), "")      # rien à copier
        dol = os.path.join(self.t, "dolphin", "0001000052504250")
        os.makedirs(os.path.join(dol, "GeniusPbr"))
        open(os.path.join(dol, "GeniusPbr", "PbrSaveData"), "wb").write(b"SAVE1")
        open(os.path.join(dol, "banner.bin"), "wb").write(b"BANNER")
        with mock.patch.object(core, "SAVE_BACKUPS", os.path.join(self.t, "bk")):
            core.import_dolphin_save(dol, nand)
            self.assertEqual(open(os.path.join(nand, "GeniusPbr", "PbrSaveData"), "rb").read(), b"SAVE1")
            z = core.backup_save(nand)
            open(os.path.join(nand, "GeniusPbr", "PbrSaveData"), "wb").write(b"SAVE2")
            core.restore_save(z, nand)
            self.assertEqual(open(os.path.join(nand, "GeniusPbr", "PbrSaveData"), "rb").read(), b"SAVE1")
            self.assertGreaterEqual(len(os.listdir(os.path.join(self.t, "bk"))), 2)   # copie automatique avant chaque remplacement
        with self.assertRaises(core.PrepareError):
            core.import_dolphin_save(self.t, os.path.join(self.t, "n2"))

    def test_prepare_rebuilds_after_update(self):
        """Après une mise à jour du portage, --prepare recompile (moteur changé) ou régénère puis recompile (recompilateur changé)."""
        bd = os.path.join(self.t, "build", "recomp")
        os.makedirs(os.path.join(bd, "gen"))
        open(os.path.join(bd, "gen", "sources.txt"), "w").write("x")
        calls = []
        stamps = {"cur": ("g1", "r1")}
        patches = [mock.patch.object(core, "BUILD_DIR", bd), mock.patch.object(core, "BUILD_STAMP", os.path.join(bd, "build-stamp.txt")),
                   mock.patch.object(core, "PGO_MARK", os.path.join(bd, "pgo-ok.txt")),
                   mock.patch.object(core, "game_dir", return_value=self.t), mock.patch.object(core, "check_game_dir", return_value=(True, "")),
                   mock.patch.object(core, "ensure_symbols", return_value="sym"), mock.patch.object(core, "find_exe", return_value="pbr.exe"),
                   mock.patch.object(core, "source_stamps", side_effect=lambda: stamps["cur"]),
                   mock.patch.object(core, "generate", side_effect=lambda *a: calls.append("gen")),
                   mock.patch.object(core, "compile_game", side_effect=lambda *a: calls.append("cc"))]
        for p in patches:
            p.start()
            self.addCleanup(p.stop)
        os.makedirs(self.t, exist_ok=True)
        core.prepare({}, lambda m: None)              # installation sans empreinte : considérée à jour
        self.assertEqual(calls, [])
        stamps["cur"] = ("g1", "r2")                   # moteur modifié
        core.prepare({}, lambda m: None)
        self.assertEqual(calls, ["cc"])
        stamps["cur"] = ("g2", "r2")                   # recompilateur modifié
        core.prepare({}, lambda m: None)
        self.assertEqual(calls, ["cc", "gen", "cc"])
        core.prepare({}, lambda m: None)              # rien de changé
        self.assertEqual(calls, ["cc", "gen", "cc"])
        stamps["cur"] = ("g2", "r3")                   # compilation interrompue : l'empreinte « en cours » force la reprise
        core.compile_game.side_effect = core.PrepareError("coupure")
        with self.assertRaises(core.PrepareError):
            core.prepare({}, lambda m: None)
        core.compile_game.side_effect = lambda *a: calls.append("cc")
        core.prepare({}, lambda m: None)
        self.assertEqual(calls, ["cc", "gen", "cc", "cc"])

    def test_bigpicture_fullscreen(self):
        with mock.patch.object(core, "find_exe", return_value="pbr.exe"), mock.patch.dict(os.environ, {"RECOMPLAUNCHER_MODE": "bigpicture"}):
            cmd, _ = core.build_command(dict(core.DEFAULT_CONFIG))
        self.assertIn("--fullscreen", cmd)
        with mock.patch.object(core, "find_exe", return_value="pbr.exe"), mock.patch.dict(os.environ, {"RECOMPLAUNCHER_MODE": "desktop"}):
            cmd, _ = core.build_command(dict(core.DEFAULT_CONFIG))
        self.assertNotIn("--fullscreen", cmd)

    def test_mods_env(self):
        with mock.patch.object(core, "find_exe", return_value="pbr.exe"):
            _, env = core.build_command(dict(core.DEFAULT_CONFIG))
            self.assertNotIn("PBR_NOMODS", env)          # mods actifs par défaut
            self.assertNotIn("PBR_TEXDUMP_PNG", env)
            _, env = core.build_command(dict(core.DEFAULT_CONFIG, mods=False, texdump=True))
            self.assertEqual(env["PBR_NOMODS"], "1")
            self.assertTrue(env["PBR_TEXDUMP_PNG"].endswith(os.path.join("mods", "dump")))

    def test_pgo_training_ok(self):
        ok = '[auto] segment 8/8 declenche a la lecture 28547 (attente 0) : "Que doit faire"'
        self.assertTrue(core.pgo_training_ok(0, ok))
        self.assertFalse(core.pgo_training_ok(1, ok))   # jeu arrêté anormalement
        self.assertFalse(core.pgo_training_ok(0, '[auto] segment 8/8 declenche a la lecture 31547 (attente 3000) : "Que doit faire"'))   # délai : combat non atteint
        self.assertFalse(core.pgo_training_ok(0, "[auto] segment 7/8 declenche a la lecture 28546 (attente 14000)"))

    def test_exit_message(self):
        self.assertIn("OpenGL 3.3", core.exit_message(3))
        self.assertIn("main.dol", core.exit_message(2))
        self.assertIn("libwinpthread", core.exit_message(-1073741515))   # 0xC0000135 tel que le renvoie Popen.wait()
        self.assertIn("libwinpthread", core.exit_message(0xC0000135))
        self.assertIn("0x00000007", core.exit_message(7))

    def test_check_game_dir(self):
        d = os.path.join(self.t, "g")
        self.assertFalse(core.check_game_dir(d)[0])
        fake_game(d)
        ok, msg = core.check_game_dir(d)
        self.assertFalse(ok)
        self.assertIn("différent", msg)   # empreinte du main.dol
        d2 = os.path.join(self.t, "g2")
        fake_game(d2, game_id=b"RPBE01")
        self.assertIn("RPBE01", core.check_game_dir(d2)[1])
        d3 = os.path.join(self.t, "g3")
        fake_game(d3)
        os.remove(os.path.join(d3, "files", "gsfsys.toc"))
        self.assertIn("incomplète", core.check_game_dir(d3)[1])

    def test_extract_from_folder(self):
        src = os.path.join(self.t, "src", "DATA")
        fake_game(src)
        dst = os.path.join(self.t, "game")
        with mock.patch.object(core, "GAME_DIR", dst), mock.patch.object(core, "sha1_file", return_value=core.DOL_SHA1):
            out = core.extract_image(os.path.join(self.t, "src"), {}, lambda s: None)
            self.assertEqual(out, src)                     # dossier déjà extrait : utilisé sur place, sans copie
            self.assertFalse(os.path.exists(dst))
            self.assertEqual(core.game_dir({"image": os.path.join(self.t, "src")}), src)
            self.assertEqual(core.game_dir({}), dst)       # sans image : game/ par défaut
            cmd, _ = core.build_command({"image": os.path.join(self.t, "src"), "window": [1024, 768]})
            self.assertEqual(cmd[cmd.index("--dol") + 1], os.path.join(src, "sys", "main.dol"))

    def test_extract_with_dolphintool(self):
        img = os.path.join(self.t, "jeu.rvz")
        with open(img, "wb") as f:
            f.write(b"x")
        dst = os.path.join(self.t, "game")
        calls = []

        class FakeProc:
            returncode = 0

            def __init__(self, cmd, **kw):
                calls.append(cmd)
                fake_game(os.path.join(cmd[cmd.index("-o") + 1], "DATA"))

            def communicate(self, timeout=None):
                return "", None

        with mock.patch.object(core, "GAME_DIR", dst), mock.patch.object(core, "ROOT", self.t), \
                mock.patch.object(core, "find_dolphin_tool", return_value="DolphinTool.exe"), mock.patch.object(core.subprocess, "Popen", FakeProc):
            core.extract_image(img, {}, lambda s: None)
        self.assertEqual(calls[0][:2], ["DolphinTool.exe", "extract"])
        self.assertIn("-g", calls[0])
        self.assertTrue(os.path.isfile(os.path.join(dst, "files", "gsfsys.toc")))

    def test_extract_without_any_tool(self):
        img = os.path.join(self.t, "jeu.rvz")
        with open(img, "wb") as f:
            f.write(b"x")
        with mock.patch.object(core, "GAME_DIR", os.path.join(self.t, "game")), mock.patch.object(core, "ROOT", self.t), \
                mock.patch.object(core, "find_dolphin_tool", return_value=""):
            with self.assertRaises(core.PrepareError):
                core.extract_image(img, {}, lambda s: None)

    def test_symbols_download_checked(self):
        dst = os.path.join(self.t, "build", "symbols.txt")
        data = b"contenu quelconque"

        class Resp:
            def __init__(self, d):
                self.d = d

            def read(self):
                return self.d

            def __enter__(self):
                return self

            def __exit__(self, *a):
                return False

        with mock.patch.object(core, "SYMBOLS_PATHS", [dst]), mock.patch.object(core.urllib.request, "urlopen", lambda *a, **k: Resp(data)):
            with self.assertRaises(core.PrepareError):   # empreinte différente de SYMBOLS_SHA256
                core.ensure_symbols(lambda s: None)
            self.assertFalse(os.path.exists(dst))
            with mock.patch.object(core, "SYMBOLS_SHA256", hashlib.sha256(data).hexdigest()):
                self.assertEqual(core.ensure_symbols(lambda s: None), dst)
                with open(dst, "rb") as f:
                    self.assertEqual(f.read(), data)
                self.assertEqual(core.ensure_symbols(lambda s: None), dst)   # déjà présent : pas de nouveau téléchargement

    def test_run_module_captures_output(self):
        import types
        lines = []
        fake = types.SimpleNamespace(main=lambda: (print("bonjour"), print("deux", file=sys.stderr), 0)[2])
        with mock.patch.dict(sys.modules, {"recomp.fake": fake}):
            rc = core._run_module("fake", [], lines.append)
        self.assertEqual(rc, 0)
        self.assertEqual(lines, ["bonjour", "deux"])

    def test_run_module_log_to_original_stdout_does_not_recurse(self):
        import types
        out = []
        fake = types.SimpleNamespace(main=lambda: (print("ligne"), 0)[1])
        real = sys.stdout

        class Sink:
            def write(self, m):
                out.append(m)
                return len(m)

            def flush(self):
                pass

        with mock.patch.dict(sys.modules, {"recomp.fake": fake}), mock.patch.object(sys, "__stdout__", Sink()):
            core._run_module("fake", [], lambda m: print(m, file=sys.__stdout__))
        self.assertIs(sys.stdout, real)
        self.assertIn("ligne", "".join(out))


if __name__ == "__main__":
    unittest.main()
