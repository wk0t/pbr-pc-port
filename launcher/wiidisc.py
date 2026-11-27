"""Extraction d'une image de disque Wii (ISO) vers sys/ + files/, sans dépendance externe (AES via Windows CNG, bcrypt.dll).

Le disque de l'utilisateur est chiffré (AES-128-CBC). La clé commune Wii n'est PAS fournie avec ce projet : elle doit venir de
l'utilisateur (variable d'environnement PBR_WII_COMMON_KEY ou fichier launcher/common-key.txt, 32 caractères hexadécimaux). La clé est
validée sur les hachages H0 du disque avant toute extraction : une mauvaise clé est refusée. Sans clé, le lanceur passe par
DolphinTool (s'il est installé) ou par un dossier déjà extrait ; les formats compressés (RVZ, WIA, GCZ, WBFS, NKit) passent par DolphinTool.
"""
import ctypes
import hashlib
import os
import struct

CLUSTER = 0x8000
DATA = 0x7C00


class DiscError(Exception):
    pass


class _Aes:
    """AES-128-CBC (déchiffrement) par bcrypt.dll."""

    def __init__(self, key):
        if len(key) != 16:
            raise DiscError("clé AES de 16 octets attendue")
        b = ctypes.WinDLL("bcrypt")
        self._b = b
        vp = ctypes.c_void_p
        b.BCryptOpenAlgorithmProvider.argtypes = [ctypes.POINTER(vp), ctypes.c_wchar_p, ctypes.c_wchar_p, ctypes.c_ulong]
        b.BCryptSetProperty.argtypes = [vp, ctypes.c_wchar_p, ctypes.c_char_p, ctypes.c_ulong, ctypes.c_ulong]
        b.BCryptGenerateSymmetricKey.argtypes = [vp, ctypes.POINTER(vp), vp, ctypes.c_ulong, ctypes.c_char_p, ctypes.c_ulong, ctypes.c_ulong]
        b.BCryptDecrypt.argtypes = [vp, ctypes.c_char_p, ctypes.c_ulong, vp, ctypes.c_char_p, ctypes.c_ulong, ctypes.c_char_p, ctypes.c_ulong,
                                    ctypes.POINTER(ctypes.c_ulong), ctypes.c_ulong]
        b.BCryptDestroyKey.argtypes = [vp]
        b.BCryptCloseAlgorithmProvider.argtypes = [vp, ctypes.c_ulong]
        self.alg, self.key = vp(), vp()
        if b.BCryptOpenAlgorithmProvider(ctypes.byref(self.alg), "AES", None, 0):
            raise DiscError("AES indisponible (bcrypt.dll)")
        mode = "ChainingModeCBC"
        raw = mode.encode("utf-16-le") + b"\0\0"
        if b.BCryptSetProperty(self.alg, "ChainingMode", raw, len(raw), 0):
            raise DiscError("mode CBC indisponible")
        if b.BCryptGenerateSymmetricKey(self.alg, ctypes.byref(self.key), None, 0, bytes(key), 16, 0):
            raise DiscError("clé AES refusée")

    def decrypt(self, data, iv):
        n = len(data)
        out = ctypes.create_string_buffer(n)
        got = ctypes.c_ulong(0)
        ivb = ctypes.create_string_buffer(bytes(iv), 16)   # modifié sur place par CNG : copie neuve à chaque appel
        if self._b.BCryptDecrypt(self.key, bytes(data), n, None, ivb, 16, out, n, ctypes.byref(got), 0):
            raise DiscError("échec du déchiffrement AES")
        return out.raw[:got.value]

    def encrypt(self, data, iv):
        """Utilisé uniquement par les tests (construction d'un disque synthétique)."""
        b = self._b
        b.BCryptEncrypt.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_ulong, ctypes.c_void_p, ctypes.c_char_p, ctypes.c_ulong,
                                    ctypes.c_char_p, ctypes.c_ulong, ctypes.POINTER(ctypes.c_ulong), ctypes.c_ulong]
        n = len(data)
        out = ctypes.create_string_buffer(n)
        got = ctypes.c_ulong(0)
        ivb = ctypes.create_string_buffer(bytes(iv), 16)
        if b.BCryptEncrypt(self.key, bytes(data), n, None, ivb, 16, out, n, ctypes.byref(got), 0):
            raise DiscError("échec du chiffrement AES")
        return out.raw[:got.value]

    def close(self):
        try:
            self._b.BCryptDestroyKey(self.key)
            self._b.BCryptCloseAlgorithmProvider(self.alg, 0)
        except Exception:
            pass


def parse_key(text):
    text = "".join(ch for ch in (text or "") if ch in "0123456789abcdefABCDEF")
    if len(text) != 32:
        return None
    return bytes.fromhex(text)


def load_common_key(here):
    """Clé commune fournie par l'utilisateur : variable d'environnement ou launcher/common-key.txt ; None si absente."""
    k = parse_key(os.environ.get("PBR_WII_COMMON_KEY", ""))
    if k:
        return k
    try:
        with open(os.path.join(here, "common-key.txt"), encoding="utf8") as f:
            return parse_key(f.read())
    except OSError:
        return None


class WiiDisc:
    def __init__(self, path, common_key):
        self.f = open(path, "rb")
        try:
            self._init(common_key)
        except BaseException:
            self.f.close()
            raise

    def _init(self, common_key):
        head = self.f.read(0x60)
        if len(head) < 0x60 or struct.unpack(">I", head[0x18:0x1C])[0] != 0x5D1C9EA3:
            raise DiscError("ce fichier n'est pas une image ISO de disque Wii (les formats RVZ/WIA/GCZ/WBFS demandent DolphinTool)")
        self.game_id = head[:6].decode("ascii", "replace")
        self.title = head[0x20:0x60].split(b"\0")[0].decode("latin-1")
        self.f.seek(0x40000)
        tabs = [struct.unpack(">II", self.f.read(8)) for _ in range(4)]
        part = None
        for cnt, off in tabs:
            if not cnt:
                continue
            self.f.seek(off << 2)
            for _ in range(cnt):
                po, pt = struct.unpack(">II", self.f.read(8))
                if pt == 0 and part is None:
                    part = po << 2
        if part is None:
            raise DiscError("partition de données introuvable")
        self.part = part
        self.f.seek(part)
        hdr = self.f.read(0x2C0)
        enc_title_key, title_id = hdr[0x1BF:0x1CF], hdr[0x1DC:0x1E4]
        self.data_off = part + (struct.unpack(">I", hdr[0x2B8:0x2BC])[0] << 2)
        self.data_size = struct.unpack(">I", hdr[0x2BC:0x2C0])[0] << 2
        ck = _Aes(common_key)
        try:
            title_key = ck.decrypt(enc_title_key, title_id + b"\0" * 8)
        finally:
            ck.close()
        self.aes = _Aes(title_key)
        self._cache_idx, self._cache = -1, b""
        self._verify_key()

    def _verify_key(self):
        """H0 : SHA-1 de chacun des 31 blocs de 0x400 octets du premier groupe, stockés dans l'en-tête déchiffré du cluster."""
        self.f.seek(self.data_off)
        raw = self.f.read(CLUSTER)
        if len(raw) < CLUSTER:
            raise DiscError("image tronquée")
        hashes = self.aes.decrypt(raw[:0x400], b"\0" * 16)
        data = self.aes.decrypt(raw[0x400:], raw[0x3D0:0x3E0])
        for i in range(31):
            if hashlib.sha1(data[i * 0x400:(i + 1) * 0x400]).digest() != hashes[i * 20:(i + 1) * 20]:
                raise DiscError("clé commune incorrecte pour ce disque (les hachages ne correspondent pas)")

    def _cluster(self, idx):
        if idx != self._cache_idx:
            self.f.seek(self.data_off + idx * CLUSTER)
            raw = self.f.read(CLUSTER)
            if len(raw) < CLUSTER:
                raise DiscError("image tronquée")
            self._cache = self.aes.decrypt(raw[0x400:], raw[0x3D0:0x3E0])
            self._cache_idx = idx
        return self._cache

    def read(self, off, n):
        out = []
        while n > 0:
            idx, rel = divmod(off, DATA)
            take = min(n, DATA - rel)
            out.append(self._cluster(idx)[rel:rel + take])
            off += take
            n -= take
        return b"".join(out)

    def close(self):
        self.aes.close()
        self.f.close()

    def read_into(self, off, size, dst, progress=None):
        """Écrit size octets du système de fichiers de la partition vers un fichier, cluster par cluster."""
        with open(dst, "wb") as o:
            while size > 0:
                idx, rel = divmod(off, DATA)
                take = min(size, DATA - rel)
                o.write(self._cluster(idx)[rel:rel + take])
                off += take
                size -= take
                if progress:
                    progress(take)

    def extract(self, out_dir, progress=None, cancel=None):
        """Produit out_dir/sys (boot.bin, bi2.bin, apploader.img, main.dol, fst.bin) et out_dir/files. progress(octets) ; cancel() -> bool."""
        sysd, filesd = os.path.join(out_dir, "sys"), os.path.join(out_dir, "files")
        os.makedirs(sysd, exist_ok=True)
        boot = self.read(0, 0x440)
        dol_off = struct.unpack(">I", boot[0x420:0x424])[0] << 2
        fst_off, fst_size = (struct.unpack(">I", boot[0x424:0x428])[0] << 2, struct.unpack(">I", boot[0x428:0x42C])[0] << 2)
        bi2 = self.read(0x440, 0x2000)
        ah = self.read(0x2440, 0x20)
        apploader = self.read(0x2440, 0x20 + struct.unpack(">I", ah[0x14:0x18])[0] + struct.unpack(">I", ah[0x18:0x1C])[0])
        dh = self.read(dol_off, 0x100)
        offs, sizes = struct.unpack(">18I", dh[0:0x48]), struct.unpack(">18I", dh[0x90:0xD8])
        dol_size = max([o + s for o, s in zip(offs, sizes) if s] + [0x100])
        fst = self.read(fst_off, fst_size)
        for name, blob in (("boot.bin", boot), ("bi2.bin", bi2), ("apploader.img", apploader), ("fst.bin", fst)):
            with open(os.path.join(sysd, name), "wb") as o:
                o.write(blob)
        self.read_into(dol_off, dol_size, os.path.join(sysd, "main.dol"))
        count = struct.unpack(">I", fst[8:12])[0]
        names = fst[12 * count:]

        root = os.path.realpath(out_dir)

        def name_of(i):
            o = struct.unpack(">I", fst[12 * i:12 * i + 4])[0] & 0xFFFFFF
            try:
                return names[o:names.index(b"\0", o)].decode("latin-1")
            except ValueError:
                raise DiscError("table des noms du disque corrompue")

        def safe_join(base, name):
            """Nom de l'arborescence du disque (non fiable) -> chemin sous out_dir ; refuse vide, ., .., séparateurs, ':' et NUL (traversée de répertoire)."""
            if not name or name in (".", "..") or any(ch in name for ch in "/\\:\0"):
                raise DiscError("nom de fichier refusé dans l'image : " + repr(name))
            path = os.path.join(base, name)
            try:
                inside = os.path.commonpath([root, os.path.realpath(path)]) == root
            except ValueError:
                inside = False
            if not inside:
                raise DiscError("chemin hors du dossier de destination refusé : " + repr(name))
            return path

        stack = [(count, filesd)]   # (indice de fin, dossier courant)
        os.makedirs(filesd, exist_ok=True)
        for i in range(1, count):
            if cancel and cancel():
                raise DiscError("annulé")
            while stack and i >= stack[-1][0]:
                stack.pop()
            flag = fst[12 * i]
            a, b = struct.unpack(">II", fst[12 * i + 4:12 * i + 12])
            path = safe_join(stack[-1][1], name_of(i))
            if flag:
                os.makedirs(path, exist_ok=True)
                stack.append((b, path))
            else:
                self.read_into(a << 2, b, path, progress)
        return out_dir
