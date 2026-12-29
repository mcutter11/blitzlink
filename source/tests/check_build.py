"""Read Windows x64 import/export tables without loading any executable."""
import hashlib
from pathlib import Path
from struct import unpack_from
import sys


class Image:
    def __init__(self, data):
        self.data = data
        pe = self.read("I", 60)[0]
        assert data[pe:pe+4] == b"PE\0\0"
        assert self.read("H", pe+24)[0] == 0x20B
        self.exports, _, self.imports = self.read("III", pe+24+112)
        sections = pe + 24 + self.read("H", pe+20)[0]
        self.sections = [self.read("8sIIII", sections+40*i)
                         for i in range(self.read("H", pe+6)[0])]

    def read(self, fmt, pos):
        return unpack_from("<"+fmt, self.data, pos)

    def offset(self, rva):
        for _, _, base, n, pos in self.sections:
            if base <= rva < base+n:
                return pos+rva-base
        raise ValueError(hex(rva))

    def string(self, rva):
        start = self.offset(rva)
        return self.data[start:self.data.index(b"\0", start)].decode("ascii")

    def exported(self):
        count, _, names = self.read("III", self.offset(self.exports)+24)
        return {self.string(rva) for rva in self.read("I"*count, self.offset(names))}

    def imported(self):
        pos = self.offset(self.imports)
        result = {}
        while True:
            orig, _, _, name, thunk = self.read("IIIII", pos)
            if not name:
                return result
            library = self.string(name).lower()
            names = result.setdefault(library, set())
            i = self.offset(orig or thunk)
            while (entry := self.read("Q", i)[0]):
                names.add(str(entry & 65535) if entry >> 63 else self.string(entry+2))
                i += 8
            pos += 20


root = Path(__file__).resolve().parents[1]
game = Path(sys.argv[1]) if len(sys.argv)>1 else root.parent
original = (game/"hoi4.exe").read_bytes()
assert hashlib.sha256(original).hexdigest() == "d4584fdaf6593ca08696715c8fb773a87bde28727c92b6b7f796c9b01aab16fe"
required = Image(original).imported()["steam_api64.dll"]
sdk = Image((game/"steam_api64.dll").read_bytes()).exported()
module = Image((root/"build"/"HOI4-Direct.dll").read_bytes())
launcher = Image((root/"build"/"Blitzlink.exe").read_bytes())
assert required <= module.exported(), required - module.exported()
assert required <= sdk
assert module.imported()["steam_api64.dll"] <= sdk
network_calls = {s for s in module.imported()["steam_api64.dll"] if "ISteamNetworking" in s}
assert network_calls == {"SteamAPI_ISteamNetworking_AllowP2PPacketRelay"}, network_calls
assert "winhttp.dll" in module.imported()
assert not any(name.startswith("WinHttp") for name in module.imported()["steam_api64.dll"])
assert module.data in launcher.data
assert "steam_api64.dll" not in launcher.imported()
assert "comdlg32.dll" in launcher.imported()
assert any(name.rstrip(b"\0")==b".rsrc" for name, *_ in launcher.sections)
for size in (16,24,32,48,64,128,256):
    assert (root/"assets"/f"icon-{size}.png").read_bytes() in launcher.data
assert (root/"vendor/miniupnpc/LICENSE").read_bytes() in launcher.data
assert (root/"vendor/miniz/LICENSE").read_bytes() in launcher.data
print("PASS: portable picker, seven icon sizes, MiniUPnPc and miniz notices")
print("PASS:",len(required),"game imports covered. Adapter dependencies:",sorted(module.imported()))
print("Launcher dependencies:",sorted(launcher.imported()))
