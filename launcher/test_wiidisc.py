"""Tests de wiidisc : disque Wii synthétique (clé de test inventée, contenu inventé) chiffré puis extrait ; vecteur AES officiel NIST."""
import hashlib
import os
import struct
import sys
import tempfile
import unittest

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import wiidisc as W

def rb(path):
    with open(path, "rb") as f:
        return f.read()


TEST_KEY = bytes(range(16, 32))      # clé commune de TEST (aucun rapport avec une vraie clé)
TITLE_KEY = bytes(range(100, 116))
TITLE_ID = bytes(range(8))


def build_partition_content(first_name="a.bin"):
    """Contenu logique de la partition : boot.bin, bi2.bin, apploader, DOL, FST et deux fichiers, aux offsets alignés sur 4."""
    files = {"a.bin": bytes((i * 7) & 255 for i in range(100000)), "dir/b.txt": b"bonjour"}
    dol_off, dol = 0x30000, bytearray(0x400)
    struct.pack_into(">I", dol, 0x00, 0x100); struct.pack_into(">I", dol, 0x90, 0x300)      # texte 0 : offset 0x100, taille 0x300
    dol[0x100:0x400] = bytes((i ^ 0x5A) & 255 for i in range(0x300))
    blob = bytearray(0x400000)
    blob[0:6] = b"TEST01"
    struct.pack_into(">I", blob, 0x420, dol_off >> 2)
    names, entries, data_pos = bytearray(), [], 0x40000
    place = {}
    for rel in files:
        place[rel] = data_pos
        blob[data_pos:data_pos + len(files[rel])] = files[rel]
        data_pos = (data_pos + len(files[rel]) + 3) & ~3
    # FST : 0 racine ; 1 a.bin ; 2 dir ; 3 dir/b.txt
    nm = lambda s: (names.extend(s.encode() + b"\0"), len(names) - len(s) - 1)[1]
    n_a, n_dir, n_b = nm(first_name), nm("dir"), nm("b.txt")
    ent = [(1, 0, 0, 4), (0, n_a, place["a.bin"] >> 2, len(files["a.bin"])), (1, n_dir, 0, 4), (0, n_b, place["dir/b.txt"] >> 2, 7)]
    fst = b"".join(struct.pack(">BBHII", e[0], (e[1] >> 16) & 255, e[1] & 0xFFFF, e[2], e[3]) for e in ent) + bytes(names)
    fst_off = 0x3F000
    blob[fst_off:fst_off + len(fst)] = fst
    struct.pack_into(">I", blob, 0x424, fst_off >> 2)
    struct.pack_into(">I", blob, 0x428, len(fst) >> 2)
    blob[0x2440 + 0x14:0x2440 + 0x18] = struct.pack(">I", 0x100)
    blob[dol_off:dol_off + 0x400] = dol
    return bytes(blob), files, bytes(dol), fst


def build_iso(path, first_name="a.bin"):
    content, files, dol, fst = build_partition_content(first_name)
    content = content + bytes((-len(content)) % W.DATA)
    ck = W._Aes(TEST_KEY)
    enc_tk = ck.encrypt(TITLE_KEY, TITLE_ID + b"\0" * 8)
    ck.close()
    tk = W._Aes(TITLE_KEY)
    clusters = []
    for i in range(len(content) // W.DATA):
        d = content[i * W.DATA:(i + 1) * W.DATA]
        h = b"".join(hashlib.sha1(d[j * 0x400:(j + 1) * 0x400]).digest() for j in range(31)).ljust(0x400, b"\0")
        eh = tk.encrypt(h, b"\0" * 16)
        ed = tk.encrypt(d, eh[0x3D0:0x3E0])
        clusters.append(eh + ed)
    tk.close()
    part = 0x50000
    hdr = bytearray(0x2C0)
    hdr[0x1BF:0x1CF] = enc_tk
    hdr[0x1DC:0x1E4] = TITLE_ID
    struct.pack_into(">I", hdr, 0x2B8, 0x20000 >> 2)
    struct.pack_into(">I", hdr, 0x2BC, (len(clusters) * W.CLUSTER) >> 2)
    with open(path, "wb") as f:
        head = bytearray(0x60)
        head[0:6] = b"TEST01"
        struct.pack_into(">I", head, 0x18, 0x5D1C9EA3)
        head[0x20:0x28] = b"Test Wii"
        f.write(head)
        f.seek(0x40000); f.write(struct.pack(">II", 1, 0x40020 >> 2))
        f.seek(0x40020); f.write(struct.pack(">II", part >> 2, 0))
        f.seek(part); f.write(hdr)
        f.seek(part + 0x20000)
        for c in clusters:
            f.write(c)
    return files, dol, fst


class Tests(unittest.TestCase):
    def test_aes_nist_cbc(self):   # NIST SP 800-38A F.2.2 (CBC-AES128.Decrypt), premier bloc
        key = bytes.fromhex("2b7e151628aed2a6abf7158809cf4f3c"); iv = bytes.fromhex("000102030405060708090a0b0c0d0e0f")
        ct = bytes.fromhex("7649abac8119b246cee98e9b12e9197d"); pt = bytes.fromhex("6bc1bee22e409f96e93d7e117393172a")
        a = W._Aes(key)
        self.assertEqual(a.decrypt(ct, iv), pt)
        self.assertEqual(a.encrypt(pt, iv), ct)
        a.close()

    def test_extract_roundtrip(self):
        with tempfile.TemporaryDirectory() as d:
            iso = os.path.join(d, "t.iso")
            files, dol, fst = build_iso(iso)
            disc = W.WiiDisc(iso, TEST_KEY)
            self.assertEqual(disc.game_id, "TEST01")
            out = os.path.join(d, "out")
            disc.extract(out)
            disc.close()
            self.assertEqual(rb(os.path.join(out, "files", "a.bin")), files["a.bin"])
            self.assertEqual(rb(os.path.join(out, "files", "dir", "b.txt")), files["dir/b.txt"])
            self.assertEqual(rb(os.path.join(out, "sys", "main.dol")), dol[:0x400])
            self.assertEqual(rb(os.path.join(out, "sys", "fst.bin")), fst)

    def test_path_traversal_refused(self):
        for evil in ("../evil.bin", "..", "a\\b", "c:x", "/abs"):
            with tempfile.TemporaryDirectory() as d:
                iso = os.path.join(d, "t.iso")
                build_iso(iso, evil)
                os.makedirs(os.path.join(d, "sub"))
                out = os.path.join(d, "sub", "out")
                disc = W.WiiDisc(iso, TEST_KEY)
                try:
                    with self.assertRaises(W.DiscError, msg=evil):
                        disc.extract(out)
                finally:
                    disc.close()
                self.assertFalse(os.path.exists(os.path.join(d, "sub", "evil.bin")), evil)
                self.assertFalse(os.path.exists(os.path.join(d, "evil.bin")), evil)

    def test_wrong_key_refused(self):
        with tempfile.TemporaryDirectory() as d:
            iso = os.path.join(d, "t.iso")
            build_iso(iso)
            with self.assertRaises(W.DiscError):
                W.WiiDisc(iso, bytes(16))

    def test_not_a_wii_image(self):
        with tempfile.TemporaryDirectory() as d:
            p = os.path.join(d, "x.iso")
            with open(p, "wb") as f:
                f.write(b"\0" * 0x100)
            with self.assertRaises(W.DiscError):
                W.WiiDisc(p, TEST_KEY)

    def test_parse_key(self):
        self.assertEqual(W.parse_key("00 11 22 33 44 55 66 77 88 99 aa bb cc dd ee ff"), bytes.fromhex("00112233445566778899aabbccddeeff"))
        self.assertIsNone(W.parse_key("abc"))


if __name__ == "__main__":
    unittest.main()
