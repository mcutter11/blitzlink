from pathlib import Path
import base64, ctypes as c, hashlib, os, shutil, struct, subprocess, tempfile, zipfile
from xml.etree import ElementTree as ET

if not __debug__:
    raise SystemExit("Run without -O so verification stays enabled.")
here = Path(__file__).resolve().parent
root = here.parent
sdk = Path(os.environ["ProgramFiles(x86)"])/"Windows Kits/10/App Certification Kit/makeappx.exe"
files = {"Blitzlink.exe":root/"source/build/Blitzlink.exe", "LICENSE.txt":root/"LICENSE",
         "MiniUPnPc-LICENSE.txt":root/"source/vendor/miniupnpc/LICENSE", "AppxManifest.xml":here/"AppxManifest.xml"}
for name, size in [("Medium",150),("Small",44),("StoreLogo",50)]:
    path = f"Assets/{name}.png"
    files[path] = here/path
    assert struct.unpack(">II",files[path].read_bytes()[16:24]) == (size,size)
exe = files["Blitzlink.exe"].read_bytes()
assert all((root/f"source/assets/icon-{n}.png").read_bytes() in exe for n in (16,24,32,48,64,128,256))
assert exe[struct.unpack_from("<I",exe,60)[0]:][:6] == b"PE\0\0\x64\x86"
dest = here/"dist/UPLOAD-TO-MICROSOFT"
dest.mkdir(parents=True,exist_ok=True)
with tempfile.TemporaryDirectory(dir=here) as tmp:
    stage = Path(tmp)/"stage"
    for name, source in files.items():
        (stage/name).parent.mkdir(parents=True,exist_ok=True)
        shutil.copyfile(source,stage/name)
    result = Path(tmp)/"Blitzlink.msix"
    verify = Path(tmp)/"verify"
    for cmd, directory in [("pack",stage),("unpack",verify)]:
        subprocess.run([sdk,cmd,"/p",result,"/d",directory],check=True)
    with zipfile.ZipFile(result) as z:
        assert z.testzip() is None
        assert sorted(z.namelist()) == sorted([*files,"[Content_Types].xml","AppxBlockMap.xml"])
        remaining = set(files)
        for f in ET.fromstring(z.read("AppxBlockMap.xml")):
            name = f.get("Name").replace("\\","/")
            remaining.remove(name)
            data = z.read(name)
            assert data == (verify/name).read_bytes() == files[name].read_bytes()
            assert len(data) == int(f.get("Size"))
            assert [hashlib.sha256(data[n:n+65536]).digest() for n in range(0,len(data),65536)] == [
                base64.b64decode(block.get("Hash")) for block in f.findall("{*}Block")]
        assert not remaining
        m = ET.fromstring(z.read("AppxManifest.xml"))
    i = m.find("{*}Identity")
    assert i.get("ProcessorArchitecture") == "x64"
    assert m.find(".//{*}PublisherDisplayName").text == "McUtter11"
    assert m.find(".//{*}DisplayName").text == m.find(".//{*}VisualElements").get("DisplayName") == "Blitzlink"
    class ID(c.Structure):
        _fields_ = [("reserved",c.c_uint32),("arch",c.c_uint32),("version",c.c_uint64),
                    ("name",c.c_wchar_p),("publisher",c.c_wchar_p),("resource",c.c_wchar_p),("pubid",c.c_wchar_p)]
    ident = ID(0,9,0,i.get("Name"),i.get("Publisher"),"",None)
    family = c.create_unicode_buffer(256)
    length = c.c_uint32(256)
    assert c.windll.kernel32.PackageFamilyNameFromId(c.byref(ident),c.byref(length),family)==0
    print("PFN",family.value)
    assert family.value == "McUtter11.Blitzlink_wrxwvn4hxz0km"
    sid = c.c_void_p()
    sidstr = c.c_wchar_p()
    assert c.windll.userenv.DeriveAppContainerSidFromAppContainerName(family.value,c.byref(sid))==0
    assert c.windll.advapi32.ConvertSidToStringSidW(sid,c.byref(sidstr))
    print("SID",sidstr.value)
    assert sidstr.value == "S-1-15-2-1520722403-3285860172-132599762-448067912-3902204740-3910717504-2667773866"
    c.windll.advapi32.FreeSid(sid)
    c.windll.kernel32.LocalFree(sidstr)
    target = dest/f"Blitzlink_{i.get('Version')}_x64_Store.msix"
    result.replace(target)
    print(target,hashlib.sha256(target.read_bytes()).hexdigest())
