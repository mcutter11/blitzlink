"""Build one C++ plugin as a drop-in BlitzLink ZIP without rebuilding the launcher."""
import argparse
import os
import re
from pathlib import Path
import subprocess
import tempfile
import zipfile

sdk = Path(__file__).resolve().parent
build = sdk.parent / "build"
parser = argparse.ArgumentParser()
parser.add_argument("source", type=Path, help="Plugin .cpp file")
parser.add_argument("output", type=Path, help="Output .zip path")
parser.add_argument("--toolchain", type=Path, default=build / "w64devkit")
args = parser.parse_args()
compiler = args.toolchain.resolve() / "bin" / "g++.exe"
if not compiler.is_file() or not args.source.is_file() or args.output.suffix.lower() != ".zip":
    parser.error("Provide w64devkit, an existing source file and a .zip destination.")
stem=re.sub(r"[^a-zA-Z0-9_-]", "_", args.output.stem)[:64]
if stem.lower()=="blitzlink":
    parser.error("Use a distinct mod name. blitzlink.dll is reserved for legacy ZIPs.")
name=stem+".dll"
env = dict(os.environ, PATH=os.pathsep.join((str(compiler.parent), str(Path(os.environ["SystemRoot"]) / "System32"))))
with tempfile.TemporaryDirectory() as tmp:
    dll = Path(tmp) / name
    subprocess.run([compiler, "-std=c++20", "-shared", "-static", "-O2", "-s", "-Wall",
                    "-Wextra", "-I", sdk, args.source.resolve(), "-o", dll, "-luser32"],
                   env=env, check=True)
    with zipfile.ZipFile(args.output, "w", zipfile.ZIP_DEFLATED) as out:
        out.writestr("native.plugin",name+"\n")
        out.write(dll, name)
print(args.output.resolve())
