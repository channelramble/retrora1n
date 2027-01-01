import hashlib
import io
import os
from pathlib import Path
import plistlib
import re
import stat
import subprocess
import tarfile
import tempfile

from firmware import Download
import webkit6_fix

VICTORLOBE = "https://repo.victorlobe.me/"
PRELOADING = "https://cydia.preloading.dev/"
WEBKIT6 = "https://github.com/aronsz26/WebKit6/releases/download/v1.1.3/"
SOURCES = "private/etc/apt/sources.list.d/retrora1n.list"
DPKG = "private/var/lib/dpkg"

class Package(Download):
    tries = 3  # The build goes on without it.

    @property
    def id(self):
        return self.name.split("_")[0]

# A package comes after the ones it needs.
PACKAGES = (
    Package(VICTORLOBE + "debs/com.victorlobe.veterishelper_1.3.4_iphoneos-arm.deb", 79488,
            "0d0919d3d2ddc78e2756f66df94f70e264d59ec87c3d55b5c7ac3f0489865cd6"),
    Package(VICTORLOBE + "debs/com.victorlobe.veteris_4.2.3_iphoneos-arm.deb", 6796876,
            "1da04ad718671689e8155afbe0c579c44330442ce7e1f21de60e536061d68559"),
    Package(VICTORLOBE + "debs/com.victorlobe.icloudmailfix_2.0.3_iphoneos-arm.deb", 740744,
            "b72ec9569e9772514b5db9cb60878c4b1e4a6b7fefd2809828b3da5dae93a74d"),
    Package(VICTORLOBE + "debs/com.victorlobe.googlefix_2.0.1_iphoneos-arm.deb", 126176,
            "11e4463b6ed0ff505e7d45fa2ae95e3ee9a320b2a635acf20297497b33e56e4f"),
    Package(VICTORLOBE + "debs/com.victorlobe.fixmyfriends_1.0.2_iphoneos-arm.deb", 44868,
            "576969c87cdf57e60768aefdc032c6978bc28758c53e16263300d64e3fbc1e01"),
    Package(VICTORLOBE + "debs/com.victorlobe.pinterestfix_2.0.3_iphoneos-arm.deb", 126474,
            "94fc463ec2125932c83ba41d8a578419b332d4e96ca644ac05b2caf3f1d3dd93"),
    Package(PRELOADING + "dev.preloading.tubereplacer_2.1.1_iphoneos-arm.deb", 781006,
            "db00d98edbcfa3d6cd6f81d45629051f8a341eab508eb7e475f312a94f502574"),
    Package(PRELOADING + "dev.preloading.retranslate_1.1.0_iphoneos-arm.deb", 18432,
            "f9dd235a3461dc6a55aaa5bf5aa669d200568cb5e38cecdaa5199e607be7ae83"),
    Package(WEBKIT6 + "com.aronsz26.webkit6_1.1.3_iphoneos-arm.deb", 64474346,
            "70302bf43d5e8f88275fac20bdcdf8e1aaf4396779dbb2f242bb2df2743ea9f2"),
)

skipped = []

def skip(name, reason):
    skipped.append(name)
    print(f"WARNING: {name} won't be installed: {reason}", flush=True)

def unpack(deb):
    # An ar archive of debian-binary, control.tar and data.tar.
    members, at = [], 8
    while at < len(deb):
        size = int(deb[at + 48:at + 58])
        members.append(io.BytesIO(deb[at + 60:at + 60 + size]))
        at += 60 + size + size % 2
    _, control, data = members
    return tarfile.open(fileobj=control), tarfile.open(fileobj=data)

def fetch(cache, offline, chosen):
    packages = {}
    for package in PACKAGES:
        if package.id not in chosen:
            continue
        try:
            path, _ = package.obtain(cache, offline)
        except (OSError, ValueError) as error:
            skip(package.id, error)
            continue
        packages[package.id] = unpack(path.read_bytes())
    return packages

def brightness_slider():
    script = Path(__file__).with_name("switcher") / "build.sh"
    with tempfile.TemporaryDirectory() as folder:
        subprocess.run(["bash", str(script)], cwd=folder, check=True)
        deb = (Path(folder) / "SwitcherBrightness.deb").read_bytes()
    return {"com.retrora1n.switcherbrightness": unpack(deb)}

# Adds the packages like dpkg does. Their scripts can't run on the Mac: the one of Veteris sets the
# modes below and picks the iOS 6 icons, which it comes with already. The one of iCloudMailFix
# starts its job, which every boot does too. The one of WebKit6 does that and makes the folder for
# Safari's cookies and pages.
def install(stage, owners, packages):
    stage = stage.resolve()

    def put(name, content, mode=0o644, uid=0, gid=0):
        with (stage / name).open("xb") as file:
            file.write(content)
        owners[name] = [uid, gid, mode, stat.S_IFREG]

    missing = {package.id for package in PACKAGES}
    for name, (control, data) in packages.items():
        scripts = {m.name.removeprefix("./"): m for m in control if m.isfile()}
        entry = control.extractfile(scripts.pop("control")).read().decode().strip()
        needs = [other for other in missing if re.search(rf"^Depends:.*\b{other}\b", entry, re.M)]
        if needs:
            skip(name, f"needs {', '.join(needs)}")
            continue

        files = {m.name.removeprefix("./"): m for m in data}
        new = {}
        for path, member in files.items():
            target = stage / path
            target = target.parent.resolve() / target.name  # /etc and /var are links.
            if not (member.isdir() and target.is_dir()):
                new[path] = str(target.relative_to(stage))
        taken = [path for path, target in new.items() if os.path.lexists(stage / target)]
        if taken:
            skip(name, f"/{taken[0]} exists already")
            continue

        sums = ""
        for path, target in new.items():
            member = files[path]
            # dpkg goes by the names, the numbers are from the author's Mac.
            uid = 0 if member.uname == "root" else member.uid
            gid = 0 if member.gname == "wheel" else member.gid
            mode = member.mode & 0o7777
            if path.startswith("Applications/Veteris.app"):
                gid, mode = 501, 0o755
            if member.isdir():
                (stage / target).mkdir()
                owners[target] = [uid, gid, mode, stat.S_IFDIR]
            elif member.isfile():
                content = data.extractfile(member).read()
                if path == "var/lib/webkit6/WebKit6Safari.dylib":
                    content = webkit6_fix.repair(content)
                elif path == "Library/LaunchDaemons/com.victorlobe.iCloudMailFix.plist":
                    # The helper ends when a connection breaks off at a bad moment. Nothing would start it again then, and iCloud
                    # Mail wouldn't work until the next start of the phone.
                    content = plistlib.dumps({**plistlib.loads(content), "KeepAlive": True})
                put(target, content, mode, uid, gid)
                sums += f"{hashlib.md5(content).hexdigest()}  {path}\n"
            else:
                raise ValueError(f"unexpected file type in {name}: {path}")

        if name == "com.aronsz26.webkit6":
            folder = "private/var/lib/webkit6/data"
            (stage / folder).mkdir()
            owners[folder] = [501, 501, 0o700, stat.S_IFDIR]
            # Without an answer, it sends its author data about the phone once a day.
            put("private/var/mobile/Library/Preferences/com.aronsz26.webkit6.safari.plist",
                plistlib.dumps({"ShareDiagnostics": False}), uid=501, gid=501)

        info = f"{DPKG}/info/{name}"
        put(f"{info}.list", "".join(f"/{path}\n" for path in files).encode())
        put(f"{info}.md5sums", sums.encode())
        for script, member in scripts.items():
            put(f"{info}.{script}", control.extractfile(member).read(), member.mode & 0o7777)
        entry = entry.replace("\nVersion:", "\nStatus: install ok installed\nVersion:", 1)
        with (stage / DPKG / "status").open("ab") as status:
            status.write(f"{entry}\n\n".encode())
        missing.discard(name)
        print(f"  {name}", flush=True)

def add_sources(stage, packages):
    """The Cydia sources these came from, for their updates."""
    urls = [package.url for package in PACKAGES if package.id in packages]
    lines = [f"deb {source} ./\n" for source in (VICTORLOBE, PRELOADING) if any(url.startswith(source) for url in urls)]
    if lines:
        (stage / SOURCES).write_text("".join(lines))
