# Blitzlink - Hearts of Iron IV

Experimental mod for Hearts of Iron IV on Windows x64, version 1.20.2.1.

Run the launcher from any folder. It finds the game by itself.

Use the same build on both PCs. This version uses 12-character invites and a required password. Older invite formats are incompatible. Steam still handles lobby membership.

1. **Host** ? Open F1, choose a unique password of 1?24 characters and click Host. Create the multiplayer lobby in HOI4. Reopen F1 and copy the code.
2. **Join** ? Open Multiplayer and press F1. Enter the case-sensitive code and password, then click Join. HOI4 may also ask for its own lobby password.

Share the code privately and send the password separately. The code encodes the host's public address. Anyone with the code can recover it. Use a long, unique password because short passwords are easy to guess. Gameplay uses AES-256-GCM over direct TCP. Hosts use ipify over HTTPS to find their public address.

Blitzlink is compatible with all mods. Report any issues here.

If you want to change your playset or mods you must change it normally in the paradox launcher. You should still use Blitzlink to launch the game.

## Install

You can either use the unsigned exe which is flagged by SmartScreen since i did not pay microsoft. Or you can use the Microsoft store version which updates slower but is easier to use and certified by Microsoft to be safe.

https://apps.microsoft.com/detail/9NSQ0T8XKQJW?hl=en-us&gl=US&ocid=pdpshare

## Router setup

The Host tab has a default-on UPnP toggle. Switch it off for manual port forwarding. The router must support UPnP for automatic port forwarding. This may not work if you have a CGNAT, double NAT, firewalls or router policies that prevent incoming connections.

The Windows build statically links [MiniUPnPc 2.3.5](https://miniupnp.tuxfamily.org/files/miniupnpc-2.3.5.tar.gz). The source subset and BSD notice are in vendor/miniupnpc.

## Build on Windows x64

### 1. Set up a standalone GCC compiler

Install Python 3.10 or newer. Download [w64devkit x64 2.12.1](https://github.com/skeeto/w64devkit/releases/tag/v2.12.1) from the publisher. Choose `w64devkit-x64-2.12.1.7z.exe` (GCC 16.2.0). Open PowerShell in the folder containing `build.py` and check the download with

~~~powershell
Get-FileHash "$HOME\Downloads\w64devkit-x64-2.12.1.7z.exe" -Algorithm SHA256
~~~

Expected SHA-256 for that exact release

~~~text
4b83a2d99084cd47a63d7845cfcf6cb21423a2b941ef59f7b17d152d82e3333a
~~~

If the hash differs, stop and verify the download. Extract the archive into the project's build folder. Check that these files exist

~~~text
build/w64devkit/bin/gcc.exe
build/w64devkit/bin/g++.exe
build/w64devkit/bin/windres.exe
~~~

The script uses these tools directly. It makes no downloads, changes no system settings and never searches the system PATH for a compiler. To use an existing standalone installation, append `--toolchain "C:\Tools\w64devkit"` to either command below. Select the folder containing bin.

### 2. Run local tests

~~~powershell
python -B build.py --test
~~~

The tests use loopback sockets, mock Steam interfaces and a simulated router. No game installation is needed for this step.

### 3. Build and verify the launcher

Replace the example path with your own installation folder containing hoi4.exe and steam_api64.dll. Steam's Manage menu has a Browse local files option.

~~~powershell
python -B build.py --game-dir "C:\Games\Hearts of Iron IV"
~~~

If the source folder is directly inside your HOI4 folder, simply run `python -B build.py`. The script compiles the bundled C library, builds the C++20 adapter, embeds it in the launcher, and runs tests/check_build.py. A successful build finishes by printing the SHA-256 of **build/Blitzlink.exe**. Building never starts the game or installs the launcher.

## Package for the Microsoft Store

After building the launcher, run `python -B store/package.py` from the repository root with the Windows App Certification Kit installed. The script checks the package contents and Blitzlink identity. The unsigned MSIX in store/dist/UPLOAD-TO-MICROSOFT is for Partner Center submission.

## Is This a Virus?

No this is not a virus or trojan. Virus Total false flagged this on some tests (4/69). You can have an AI review this public code and it will tell you its not a virus.

[Virus Total 12/17/26](https://www.virustotal.com/gui/file/ea53bc25cc1975af2a29a231a2e712816e7b4c1e6b8a697776862ef544383a57/detection)

AI was used to make this mod. Report issues here.

## Credits

[McUtter11](https://github.com/mcutter11) - Main Dev

OpenAI GPT Astra 6.3 - Dev

[Badkarma](https://github.com/badkama) - Tester
