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
            core.save_padmap({0: {"A": ["btn2", "rt"], "UP": ["axis1-", "pov0"], "DOWN": ["axis1+", "pov4"]}, 2: {"PLUS": ["btn4"]}})
            pm = core.load_padmap()
            self.assertEqual(pm[0]["A"], ["btn2", "rt"])
            self.assertEqual(pm[0]["UP"], ["axis1-", "pov0"])
            self.assertEqual(pm[0]["DOWN"], ["axis1+", "pov4"])   # axis1+ ne doit jamais être coupé sur « + »
            self.assertEqual(pm[2]["PLUS"], ["btn4"])
            eff = core.padmap_effective(pm)
            self.assertEqual(eff[0]["B"], ["btn13", "lt"])    # action non définie = défaut
            with open(path, encoding="utf8") as f:
                txt = f.read()
            self.assertIn("pad0.A = btn2, rt", txt)
            self.assertIn("pad0.DOWN = axis1+, pov4", txt)
            # Compatibilité ascendante : ancien séparateur « + » (btn12+rt, axis1++pov4)
            with open(path, "w", encoding="utf8") as f:
                f.write("pad0.A = btn12+rt\npad0.DOWN = axis1++pov4\n")
            pm2 = core.load_padmap()
            self.assertEqual(pm2[0]["A"], ["btn12", "rt"])
            self.assertEqual(pm2[0]["DOWN"], ["axis1+", "pov4"])

    def test_extra_args_windows_paths(self):
        with mock.patch.object(core, "find_exe", return_value="pbr.exe"):
            cmd, _ = core.build_command(dict(core.DEFAULT_CONFIG, extra_args=r'--nand "C:\Jeux\ma save" --uncapped'))
        self.assertIn("--nand", cmd)
        self.assertIn(r"C:\Jeux\ma save", cmd)
        self.assertIn("--uncapped", cmd)

    def test_console_settings_roundtrip(self):
        path = os.path.join(self.t, "pbr-settings.cfg")
        with mock.patch.object(core, "SETTINGS", path):
            st = core.load_settings()
            self.assertEqual((st["language"], st["soundmode"], st["clock"]), (3, 1, 0))   # français, stéréo, horloge du PC
            st.update(language=1, soundmode=2, clock=202611271830)
            core.save_settings(st)
            with open(path, encoding="utf8") as f:
                self.assertIn("clock=202611271830", f.read())
            st2 = core.load_settings()
            self.assertEqual((st2["language"], st2["soundmode"], st2["clock"]), (1, 2, 202611271830))

    def test_save_backup_restore_import(self):
        nand = os.path.join(self.t, "nand")
        self.assertEqual(core.backup_save(nand, os.path.join(self.t, "bk")), "")      # rien à copier
        dol = os.path.join(self.t, "dolphin", "0001000052504250")
        os.makedirs(os.path.join(dol, "GeniusPbr"))
        with open(os.path.join(dol, "GeniusPbr", "PbrSaveData"), "wb") as f:
            f.write(b"SAVE1")
        with open(os.path.join(dol, "banner.bin"), "wb") as f:
            f.write(b"BANNER")
        with mock.patch.object(core, "SAVE_BACKUPS", os.path.join(self.t, "bk")):
            core.import_dolphin_save(dol, nand)
            with open(os.path.join(nand, "GeniusPbr", "PbrSaveData"), "rb") as f:
                self.assertEqual(f.read(), b"SAVE1")
            z = core.backup_save(nand)
            with open(os.path.join(nand, "GeniusPbr", "PbrSaveData"), "wb") as f:
                f.write(b"SAVE2")
            core.restore_save(z, nand)
            with open(os.path.join(nand, "GeniusPbr", "PbrSaveData"), "rb") as f:
                self.assertEqual(f.read(), b"SAVE1")
            self.assertGreaterEqual(len(os.listdir(os.path.join(self.t, "bk"))), 2)   # copie automatique avant chaque remplacement
        with self.assertRaises(core.PrepareError):
            core.import_dolphin_save(self.t, os.path.join(self.t, "n2"))

    def test_prepare_rebuilds_after_update(self):
        """Après une mise à jour du portage, --prepare recompile (moteur changé) ou régénère puis recompile (recompilateur changé)."""
        bd = os.path.join(self.t, "build", "recomp")
        os.makedirs(os.path.join(bd, "gen"))
        with open(os.path.join(bd, "gen", "sources.txt"), "w", encoding="utf8") as f:
            f.write("x")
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

    def test_extract_with_nodtool(self):
        img = os.path.join(self.t, "jeu.rvz")
        with open(img, "wb") as f:
            f.write(b"x")
        dst = os.path.join(self.t, "game")
        calls = []

        class FakeProc:
            returncode = 0

            def __init__(self, cmd, **kw):
                calls.append(cmd)
                fake_game(cmd[-1])

            def communicate(self, timeout=None):
                return "", None

        with mock.patch.object(core, "GAME_DIR", dst), mock.patch.object(core, "ROOT", self.t), \
                mock.patch.object(core, "find_dolphin_tool", return_value=""), \
                mock.patch.object(core, "ensure_nodtool", return_value="nodtool.exe"), \
                mock.patch.object(core.subprocess, "Popen", FakeProc):
            core.extract_image(img, {}, lambda s: None)
        self.assertEqual(calls[0][:5], ["nodtool.exe", "--no-color", "extract", "-q", "-p"])
        self.assertEqual(calls[0][5], "data")
        self.assertTrue(os.path.isfile(os.path.join(dst, "files", "gsfsys.toc")))

    def test_extract_without_any_tool(self):
        img = os.path.join(self.t, "jeu.rvz")
        with open(img, "wb") as f:
            f.write(b"x")
        with mock.patch.object(core, "GAME_DIR", os.path.join(self.t, "game")), mock.patch.object(core, "ROOT", self.t), \
                mock.patch.object(core, "find_dolphin_tool", return_value=""), \
                mock.patch.object(core, "ensure_nodtool", side_effect=core.PrepareError("no network")):
            with self.assertRaises(core.PrepareError):
                core.extract_image(img, {}, lambda s: None)

    def test_ensure_gcc_auto_download(self):
        import io
        import zipfile
        buf = io.BytesIO()
        with zipfile.ZipFile(buf, "w") as z:
            z.writestr("mingw64/bin/gcc.exe", b"MZ-fake-gcc")
        payload = buf.getvalue()
        sha = hashlib.sha256(payload).hexdigest()

        class FakeResp:
            headers = {"Content-Length": str(len(payload))}

            def __init__(self):
                self.bio = io.BytesIO(payload)

            def read(self, n=-1):
                return self.bio.read(n)

            def __enter__(self):
                return self

            def __exit__(self, *a):
                return False

        tools = os.path.join(self.t, "tools")
        orig_find = core.find_gcc

        def find_only_tools(cfg=None):
            p = os.path.join(tools, "mingw64", "bin", "gcc.exe")
            return p if os.path.isfile(p) else ""

        with mock.patch.object(core, "TOOLS_DIR", tools), mock.patch.object(core, "WINLIBS_SHA256", sha), \
                mock.patch.object(core, "find_gcc", side_effect=find_only_tools), \
                mock.patch.object(core.urllib.request, "urlopen", lambda *a, **k: FakeResp()):
            gcc = core.ensure_gcc({}, lambda s: None)
        self.assertTrue(gcc.endswith(os.path.join("mingw64", "bin", "gcc.exe")))
        self.assertTrue(os.path.isfile(gcc))
        self.assertIsNotNone(orig_find)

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

    def test_build_command_net_and_ds_save(self):
        cfg = dict(core.DEFAULT_CONFIG, net_enable=True, net_port=28000, net_peer="192.168.1.50:28000", ds_save=r"C:\Mes Sauvegardes\diamant.sav")
        with mock.patch.object(core, "find_exe", return_value="pbr.exe"), mock.patch.object(core, "game_dir", return_value="g"):
            cmd, _ = core.build_command(cfg)
        self.assertIn("--net", cmd)
        self.assertIn("--net-port", cmd)
        self.assertIn("28000", cmd)
        self.assertIn("--net-peer", cmd)
        self.assertIn("192.168.1.50:28000", cmd)
        self.assertIn("--ds-save", cmd)
        self.assertIn(r"C:\Mes Sauvegardes\diamant.sav", cmd)

    def test_v14_settings_and_presets(self):
        path = os.path.join(self.t, "pbr-settings.cfg")
        with mock.patch.object(core, "SETTINGS", path):
            st = core.load_settings()
            st.update(msaa=4, fpscap=144, framegen=2, ssao=2, tonemap=1, vibrance=125, crt=1, rumble=0, upscale=5, aa=3, fps=2)
            core.save_settings(st)
            st2 = core.load_settings()
            for k in ("msaa", "fpscap", "framegen", "ssao", "tonemap", "vibrance", "crt", "rumble", "upscale", "aa", "fps"):
                self.assertEqual(st2[k], st[k])
        for name, pre in core.GRAPHICS_PRESETS.items():
            for k in pre:
                self.assertIn(k, core.DEFAULT_SETTINGS, f"preset {name} unknown key {k}")

    def test_mod_packs_list_toggle_install(self):
        import zipfile
        mroot = os.path.join(self.t, "mods")
        src_otr = os.path.join(self.t, "hd_pack.otr")
        with zipfile.ZipFile(src_otr, "w") as z:
            z.writestr("textures/tex1_64x64_1234567890abcdef_6.png", b"\x89PNGfake")
            z.writestr("textures/tex1_32x32_abcdef0123456789_14.png", b"\x89PNGfake2")
            z.writestr("readme.txt", b"info")
        src_dir = os.path.join(self.t, "ui_pack")
        os.makedirs(src_dir)
        with open(os.path.join(src_dir, "tex1_16x16_1111111111111111_6.png"), "wb") as f:
            f.write(b"\x89PNG")
        cfg = dict(core.DEFAULT_CONFIG, mods_dir=mroot)
        p1 = core.install_mod_pack(src_otr, cfg)
        p2 = core.install_mod_pack(src_dir, cfg)
        packs = core.list_mod_packs(cfg)
        by_name = {x["name"]: x for x in packs}
        self.assertEqual(by_name["hd_pack.otr"]["textures"], 2)
        self.assertEqual(by_name["hd_pack.otr"]["kind"], "OTR")
        self.assertTrue(by_name["hd_pack.otr"]["enabled"])
        self.assertEqual(by_name["ui_pack"]["textures"], 1)
        dis = core.toggle_mod_pack(p1)
        self.assertTrue(dis.endswith(".disabled"))
        packs2 = {x["name"]: x for x in core.list_mod_packs(cfg)}
        self.assertFalse(packs2["hd_pack.otr"]["enabled"])
        en = core.toggle_mod_pack(dis)
        self.assertEqual(en, p1)
        self.assertTrue(os.path.isdir(p2))

    def test_inspect_ds_save_dp_pt_hgss(self):
        import struct

        def make_dp_pt(gen_sz, sto_sz, tid, party_off, party_cnt, game_code, slot=0):
            buf = bytearray(0x80000)
            goff = 0x40000 if slot else 0
            soff = goff + gen_sz
            tr_off = 0x68 if gen_sz == 0xCF2C else 0x64
            struct.pack_into("<H", buf, goff + tr_off + 0x10, tid)
            buf[goff + tr_off + 0x1C] = game_code
            struct.pack_into("<I", buf, goff + party_off, party_cnt)
            # 2 box pokemon
            struct.pack_into("<I", buf, soff + 4, 0x11223344)
            struct.pack_into("<I", buf, soff + 4 + 0x88, 0x55667788)
            for off, sz in ((goff, gen_sz), (soff, sto_sz)):
                ftr = off + sz - 0x14
                struct.pack_into("<IIII", buf, ftr, 1, 7, sz, 0x20060623)
                struct.pack_into("<H", buf, ftr + 0x12, core._ds_crc16(buf[off:ftr]))
            return bytes(buf)

        def make_hgss(tid, party_cnt, game_code):
            buf = bytearray(0x80000)
            struct.pack_into("<H", buf, 0x64 + 0x10, tid)
            buf[0x64 + 0x1C] = game_code
            struct.pack_into("<I", buf, 0x94, party_cnt)
            struct.pack_into("<I", buf, 0xF700, 0xABCDEF01)
            for off, sz in ((0x00000, 0xF628), (0x0F700, 0x12310)):
                ftr = off + sz - 0x10
                struct.pack_into("<II", buf, ftr, 5, sz)
                struct.pack_into("<H", buf, ftr + 0x0E, core._ds_crc16(buf[off:ftr]))
            return bytes(buf)

        p_dp = os.path.join(self.t, "dp.sav")
        with open(p_dp, "wb") as f:
            f.write(make_dp_pt(0xC100, 0x121E0, 12345, 0x94, 3, 11, slot=1))
        r = core.inspect_ds_save(p_dp)
        self.assertTrue(r["ok"])
        self.assertEqual((r["game"], r["slot"], r["trainer_id"], r["party"], r["boxes"]), ("Pokémon Perle", "B", 12345, 3, 2))

        p_pt = os.path.join(self.t, "pt.sav")
        with open(p_pt, "wb") as f:
            f.write(make_dp_pt(0xCF2C, 0x121E4, 54321, 0x9C, 6, 12, slot=0))
        r = core.inspect_ds_save(p_pt)
        self.assertTrue(r["ok"])
        self.assertEqual((r["game"], r["slot"], r["trainer_id"], r["party"], r["boxes"]), ("Pokémon Platine", "A", 54321, 6, 2))

        p_hg = os.path.join(self.t, "hg.sav")
        with open(p_hg, "wb") as f:
            f.write(make_hgss(7777, 4, 8))
        r = core.inspect_ds_save(p_hg)
        self.assertTrue(r["ok"])
        self.assertEqual((r["game"], r["slot"], r["trainer_id"], r["party"], r["boxes"]), ("Pokémon Argent SoulSilver", "A", 7777, 4, 1))

        self.assertFalse(core.inspect_ds_save(os.path.join(self.t, "missing.sav"))["ok"])

    def test_local_lan_ip(self):
        ip = core.local_lan_ip()
        self.assertEqual(len(ip.split(".")), 4)

    def test_v15_settings_profiles_and_presets(self):
        path = os.path.join(self.t, "pbr-settings.cfg")
        prof = os.path.join(self.t, "my-profile.cfg")
        with mock.patch.object(core, "SETTINGS", path):
            st = core.load_settings()
            new_vals = dict(
                overscan=4, texfilter=2, lodbias=-3, bloom=2, deband=1, colorblind=2,
                vignette=30, grain=15, monitor=1, clipcursor=1, hud_pos=3, ffspeed=4,
                bgmute=1, lowlat=1, audiobuf=0, stereowidth=140, limiter=0, ptrsens=150,
                deadzone=10, rumble_str=75, invy=1, upscale=6, aspect=3,
            )
            st.update(new_vals)
            core.save_settings(st)
            st2 = core.load_settings()
            for k, v in new_vals.items():
                self.assertEqual(st2[k], v, f"mismatch for {k}")
            core.export_profile(prof, st2)
            st3 = core.import_profile(prof)
            for k, v in new_vals.items():
                self.assertEqual(st3[k], v, f"profile mismatch for {k}")
        bad = os.path.join(self.t, "empty.cfg")
        with open(bad, "w", encoding="utf8") as f:
            f.write("# empty\n")
        with self.assertRaises(core.PrepareError):
            core.import_profile(bad)
        self.assertIn("purist", core.GRAPHICS_PRESETS)
        for name, pre in core.GRAPHICS_PRESETS.items():
            for k in pre:
                self.assertIn(k, core.DEFAULT_SETTINGS, f"preset {name} unknown key {k}")

    def test_v15_hardware_cache_screenshots_and_diagnostics(self):
        hw = core.detect_hardware()
        self.assertGreaterEqual(hw["cores"], 1)
        self.assertTrue(bool(hw["gpu"]))
        key, reason = core.recommend_preset(hw)
        self.assertIn(key, core.GRAPHICS_PRESETS)
        self.assertTrue(len(reason) > 10)
        self.assertEqual(core.recommend_preset({"gpu": "AMD Radeon 610M Graphics", "ram_gb": 6.0, "cores": 4})[0], "low")
        self.assertEqual(core.recommend_preset({"gpu": "NVIDIA GeForce RTX 4090", "ram_gb": 32.0, "cores": 16})[0], "ultra")

        bd = os.path.join(self.t, "build", "recomp")
        os.makedirs(bd, exist_ok=True)
        with mock.patch.object(core, "BUILD_DIR", bd):
            self.assertFalse(core.shader_cache_info()["exists"])
            with open(os.path.join(bd, "shader-cache.bin"), "wb") as f:
                f.write(b"0" * 4096)
            info = core.shader_cache_info()
            self.assertTrue(info["exists"])
            self.assertEqual(info["size_bytes"], 4096)
            ok, _ = core.clear_shader_cache()
            self.assertTrue(ok)
            self.assertFalse(core.shader_cache_info()["exists"])

        sdir = os.path.join(self.t, "screenshots")
        os.makedirs(sdir, exist_ok=True)
        p1 = os.path.join(sdir, "shot1.png")
        with open(p1, "wb") as f:
            f.write(b"\x89PNGtest")
        outside = os.path.join(self.t, "outside.png")
        with open(outside, "wb") as f:
            f.write(b"nope")
        with mock.patch.object(core, "ROOT", self.t):
            shots = core.list_screenshots()
            self.assertEqual(len(shots), 1)
            self.assertEqual(shots[0]["name"], "shot1.png")
            with self.assertRaises(core.PrepareError):
                core.delete_screenshot(outside)
            core.delete_screenshot(p1)
            self.assertEqual(core.list_screenshots(), [])

        diag = core.run_diagnostics(dict(core.DEFAULT_CONFIG))
        self.assertGreaterEqual(len(diag), 8)
        for name, st_code, detail in diag:
            self.assertIn(st_code, ("ok", "warn", "err"))
            self.assertTrue(bool(name))

    def test_v16_find_gcc_registry_and_folder_paths(self):
        fake_root = os.path.join(self.t, "CustomMinGW")
        fake_bin = os.path.join(fake_root, "bin")
        os.makedirs(fake_bin, exist_ok=True)
        exe_name = "gcc.exe" if sys.platform.startswith("win") else "gcc"
        fake_gcc = os.path.join(fake_bin, exe_name)
        with open(fake_gcc, "wb") as f:
            f.write(b"MZ")
        real_gcc = os.path.realpath(fake_gcc)

        # Résolution d'un dossier racine ou bin/ passé dans cfg["gcc"] ou PBR_GCC
        self.assertEqual(core._resolve_gcc_candidate(fake_root), real_gcc)
        self.assertEqual(core._resolve_gcc_candidate(fake_bin), real_gcc)
        self.assertEqual(core._resolve_gcc_candidate('"' + fake_gcc + '"'), real_gcc)
        self.assertEqual(core.find_gcc({"gcc": fake_root}), real_gcc)
        with mock.patch.dict(os.environ, {"PBR_GCC": fake_bin}):
            self.assertEqual(core.find_gcc({}), real_gcc)

        # Détection via PATH du Registre Windows (installé après démarrage du lanceur) et Uninstall
        if sys.platform.startswith("win"):
            with mock.patch.dict(os.environ, {"PBR_GCC": ""}), \
                 mock.patch.object(core.shutil, "which", return_value=None), \
                 mock.patch.object(core, "_win_registry_path_dirs", return_value=[fake_bin]), \
                 mock.patch.object(core, "_win_registry_gcc_install_dirs", return_value=[]):
                self.assertEqual(core.find_gcc({}), real_gcc)
            with mock.patch.dict(os.environ, {"PBR_GCC": ""}), \
                 mock.patch.object(core.shutil, "which", return_value=None), \
                 mock.patch.object(core, "_win_registry_path_dirs", return_value=[]), \
                 mock.patch.object(core, "_win_registry_gcc_install_dirs", return_value=[fake_root]):
                # Vérifie que _resolve_gcc_candidate résout bien le dossier retourné par Uninstall
                self.assertEqual(core._resolve_gcc_candidate(fake_root), real_gcc)


if __name__ == "__main__":
    unittest.main()
