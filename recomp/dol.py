"""Lecture du DOL Wii et de la carte de symboles de pbr-decomp (RPBP01).

Le DOL est lu depuis le disque personnel de l'utilisateur (research/extracted),
jamais redistribué. Les adresses de fonctions viennent de symbols.txt amont ;
aucune adresse n'est devinée.
"""
import re
import struct
from dataclasses import dataclass
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
DEFAULT_DOL = ROOT / "research" / "extracted" / "RPBP01" / "sys" / "main.dol"
DEFAULT_SYMBOLS = ROOT / "research" / "pbr-decomp" / "config" / "RPBP01" / "symbols.txt"
EXPECTED_SHA1 = "ffcd539d239722b8bb27e45c9ad4aacc818c8933"


@dataclass
class Section:
    index: int
    kind: str  # "text" ou "data"
    offset: int
    address: int
    size: int


class Dol:
    def __init__(self, path=DEFAULT_DOL):
        self.path = Path(path)
        self.data = self.path.read_bytes()
        h = struct.unpack(">18I18I18I", self.data[:0xD8])
        offs, addrs, sizes = h[0:18], h[18:36], h[36:54]
        self.bss_address, self.bss_size, self.entry = struct.unpack(">III", self.data[0xD8:0xE4])
        self.sections = []
        for i in range(18):
            if sizes[i]:
                self.sections.append(Section(i, "text" if i < 7 else "data", offs[i], addrs[i], sizes[i]))

    def section_at(self, address):
        for s in self.sections:
            if s.address <= address < s.address + s.size:
                return s
        return None

    def read(self, address, length):
        s = self.section_at(address)
        if s is None or address + length > s.address + s.size:
            raise ValueError(f"adresse hors section : {address:#x}+{length}")
        o = s.offset + (address - s.address)
        return self.data[o:o + length]

    def word(self, address):
        return struct.unpack(">I", self.read(address, 4))[0]

    def image(self):
        """Image mémoire Wii (octets big-endian) : liste (adresse, octets) par section."""
        return [(s.address, self.data[s.offset:s.offset + s.size]) for s in self.sections]


_SYM = re.compile(r"^(\S+) = ([.\w]+):0x([0-9A-Fa-f]+); // (.*)$")


@dataclass
class Symbol:
    name: str
    section: str
    address: int
    attrs: dict


def load_symbols(path=DEFAULT_SYMBOLS):
    out = []
    for line in Path(path).read_text(encoding="utf-8", errors="replace").splitlines():
        m = _SYM.match(line)
        if not m:
            continue
        attrs = {}
        for token in m.group(4).split():
            if ":" in token:
                k, v = token.split(":", 1)
                attrs[k] = v
        out.append(Symbol(m.group(1), m.group(2), int(m.group(3), 16), attrs))
    return out


def functions(symbols):
    """Liste triée (adresse, taille, nom) des symboles de type function."""
    fns = []
    for s in symbols:
        if s.attrs.get("type") == "function" and "size" in s.attrs:
            fns.append((s.address, int(s.attrs["size"], 16), s.name))
    fns.sort()
    return fns
