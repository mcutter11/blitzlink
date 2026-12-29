"""Build only inside this checkout. Never run the launcher or the game."""
import argparse
import hashlib
import os
from pathlib import Path
import sys
import subprocess
import struct
import zipfile

root = Path(__file__).resolve().parent
os.chdir(root)
parser = argparse.ArgumentParser(description="Build Blitzlink with standalone x64 MinGW-w64 GCC.")
parser.add_argument("--game-dir", type=Path, default=root.parent, help="Folder containing hoi4.exe and steam_api64.dll")
parser.add_argument("--toolchain", type=Path, default=root / "build/w64devkit",
                    help="GCC installation directory containing bin (default: build/w64devkit)")
parser.add_argument("--test", action="store_true", help="Run isolated tests without starting HOI4")
parser.add_argument("--example", action="store_true", help="Also build NativeExample.zip (automatic for tests)")
args = parser.parse_args()
build = root / "build"
bin_dir = args.toolchain.resolve() / "bin"
gcc, gxx, windres = [(bin_dir / name).resolve() for name in ("gcc.exe", "g++.exe", "windres.exe")]
for tool in (gcc, gxx, windres):
    if not tool.is_file() or tool.parent != bin_dir:
        parser.error(f"Missing standalone tool {tool}. See README.md for w64devkit setup.")
build.mkdir(exist_ok=True)
for var in ("GCC_EXEC_PREFIX", "COMPILER_PATH", "LIBRARY_PATH", "CPATH",
            "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "CXXFLAGS", "LDFLAGS"):
    os.environ.pop(var, None)
os.environ.update(TEMP=str(build), TMP=str(build), TMPDIR=str(build),
                  PATH=os.pathsep.join((str(bin_dir), str(Path(os.environ["SystemRoot"]) / "System32"))))
for compiler in (gcc, gxx):
    target = subprocess.check_output([compiler, "-dumpmachine"], text=True).strip()
    if target != "x86_64-w64-mingw32":
        parser.error(f"Expected x64 MinGW-w64 GCC, got {target}")
print("Building with", gxx, subprocess.check_output([gxx, "-dumpfullversion"], text=True).strip(), flush=True)
if not args.test:
    sdk = args.game_dir.resolve() / "steam_api64.dll"
    if not sdk.is_file() or not (sdk.parent / "hoi4.exe").is_file():
        parser.error("Point --game-dir at the game folder containing hoi4.exe and steam_api64.dll")
vendor = Path("vendor/miniupnpc")


def version_info():
    # VERSIONINFO uses DWORD-aligned children and UTF-16 string lengths.
    def wide(value):
        return (value + "\0").encode("utf-16le")

    def block(key, value=b"", children=(), text=True):
        data = bytearray(6) + wide(key)
        for part in (value, *children):
            data.extend(bytes(-len(data) % 4))
            data.extend(part)
        struct.pack_into("<HHH", data, 0, len(data),
                         len(value)//2 if text else len(value), int(text))
        return data

    fields = {
        "ProductName": "Blitzlink", "FileDescription": "Blitzlink",
        "FileVersion": "1.0.5.0", "ProductVersion": "1.0.5.0",
        "Author": "McUtter11", "CompanyName": "McUtter11",
        "Comments": "Created by McUtter11",
        "LegalCopyright": "© McUtter11",
        "InternalName": "Blitzlink", "OriginalFilename": "Blitzlink.exe",
    }
    table = block("040904B0", children=[block(k, wide(v)) for k, v in fields.items()])
    translation = block("Translation", struct.pack("<HH", 0x409, 1200), text=False)
    fixed = struct.pack("<13I", 0xFEEF04BD, 0x10000, 0x10000, 0x50000, 0x10000, 0x50000,
                        0x3F, 0, 0x40004, 1, 0, 0, 0)
    return block("VS_VERSION_INFO", fixed, [
        block("StringFileInfo", children=[table]),
        block("VarFileInfo", children=[translation])], text=False)


def resources():
    # Windows resource records for RT_ICON, RT_GROUP_ICON and the BSD notice.
    def record(kind, ident, data):
        return (struct.pack("<IIHHHHIHHII",len(data),32,65535,kind,65535,ident,
                            0,0x1030 if kind else 0,0,0,0) + data + bytes(-len(data)%4))
    icons = (16,24,32,48,64,128,256)
    group = struct.pack("<HHH",0,1,len(icons))
    result = record(0,0,b"")
    for ident, size in enumerate(icons,1):
        png = Path(f"assets/icon-{size}.png").read_bytes()
        if struct.unpack_from(">II",png,16) != (size,size):
            raise ValueError("Invalid icon dimensions")
        group += struct.pack("<BBBBHHIH",size%256,size%256,0,0,1,32,len(png),ident)
        result += record(3,ident,png)
    result += record(14,1,group)
    result += record(16,1,version_info())
    result += record(10,100,(vendor/"LICENSE").read_bytes())
    result += record(10,101,Path("vendor/miniz/LICENSE").read_bytes())
    path = build/"launcher.res"
    path.write_bytes(result)
    obj = build / "launcher-res.o"
    subprocess.run([windres, "-J", "res", "-O", "coff", "-i", path, "-o", obj], check=True)
    return obj


sections = ["-ffunction-sections", "-fdata-sections"]
zip_flags = [] if args.test else ["-DMINIZ_NO_DEFLATE_APIS"]


def upnp_objects():
    header = (vendor/"miniupnpcstrings.h.in").read_text().replace('"OS/version"','"Windows"')
    (build/"miniupnpcstrings.h").write_text(header.replace('"version"','"2.3.5"'))
    sources = sorted((vendor/"src").glob("*.c"))
    subprocess.run([gcc,"-x","c","-std=c11",*sections,
                    "-O2","-D_WIN32_WINNT=0x0A00","-DMINIUPNP_STATICLIB",
                    "-DMINIUPNPC_SET_SOCKET_TIMEOUT","-I.","-I../vendor/miniupnpc/include",
                    "-I../vendor/miniupnpc/src","-c",*[s.resolve() for s in sources]],
                   cwd=build,check=True)
    return [build/(s.stem+".o") for s in sources]


def compile_target(name, *sources):
    subprocess.run([gxx, "-std=c++20", *sections, "-Wl,--gc-sections",
                    "-static", "-O2", "-Wall", "-Wextra", "-Wpedantic", "-Werror",
                    "-D_WIN32_WINNT=0x0A00", "-Isrc", "-Ibuild", "-DMINIUPNP_STATICLIB",
                    "-Ivendor/miniupnpc/include",
                    "-Wl,--no-insert-timestamp", "-s", *sources, "-o", build / name],
                   check=True)


objects = upnp_objects()
zip_object = build / "miniz.o"
subprocess.run([gcc, "-std=c11", "-O2", *sections, *zip_flags, "-c", "vendor/miniz/miniz.c",
                "-o", zip_object], check=True)
if args.test or args.example:
    compile_target("NativeExample.dll", "-shared", "sdk/example/plugin.cpp", "-luser32")
    with zipfile.ZipFile(build/"NativeExample.zip","w",zipfile.ZIP_DEFLATED) as example:
        example.writestr("native.plugin","NativeExample.dll\n")
        example.write(build/"NativeExample.dll","NativeExample.dll")
if args.test:
    compile_target("mods.exe", "tests/mods.cpp", zip_object, "-lshell32", "-lole32", "-luuid", "-lbcrypt")
    subprocess.run([build / "mods.exe"], check=True, timeout=30)
    compile_target("loopback.exe", "tests/loopback.cpp", "-lws2_32", "-lbcrypt", "-lcomdlg32", "-ladvapi32")
    subprocess.run([build / "loopback.exe"], check=True, timeout=40)
    compile_target("callbacks.exe", "tests/callbacks.cpp", zip_object, *objects, "-lcomctl32", "-lwinhttp", "-lws2_32",
                   "-lbcrypt", "-liphlpapi", "-lgdi32", "-luser32")
    subprocess.run([build / "callbacks.exe"], check=True, timeout=15)
else:
    compile_target("HOI4-Direct.dll", "-shared", "src/bridge.cpp", "src/bridge.def", *objects, "-lcomctl32",
                   "-lwinhttp", "-lws2_32", "-lbcrypt", "-liphlpapi", "-lgdi32",
                   "-luser32", sdk)
    payload = (build / "HOI4-Direct.dll").read_bytes()
    digest = hashlib.sha256(payload).hexdigest()
    with (build / "module_payload.hpp").open("w", encoding="ascii") as out:
        out.write(f'static constexpr char moduleDigest[]="{digest}";\n')
        out.write('__attribute__((section(".dipmod"))) static constexpr unsigned char moduleBytes[]={\n')
        for i in range(0, len(payload), 32):
            out.write(",".join(map(str, payload[i:i+32])) + ",\n")
        out.write("};\n")
    compile_target("Blitzlink.exe", "-municode", "-mwindows", "src/launcher.cpp", *zip_flags,
                   resources(), zip_object, "-lshell32", "-lole32", "-luuid", "-lbcrypt", "-luser32","-lcomdlg32","-ladvapi32")
    binary = (build / "Blitzlink.exe").read_bytes()
    if payload not in binary or digest.encode() not in binary:
        raise RuntimeError("Embedded adapter verification failed")
    subprocess.run([sys.executable, "-B", "tests/check_build.py", sdk.parent], check=True)
    print("build/Blitzlink.exe SHA256", hashlib.sha256(binary).hexdigest())
