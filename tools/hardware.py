import json
import os
from pathlib import Path
import plistlib
import shutil
import stat
import struct
import subprocess
import sys
import tempfile
from zipfile import ZipFile

import d10_fixes
import old_decoders
import roots
import worker_threads

CACHE = "System/Library/Caches/com.apple.dyld/dyld_shared_cache_"
GPU = "System/Library/Extensions/AGXMetalA10.bundle"
TWEAKS = "Library/MobileSubstrate/DynamicLibraries"
JOBS = "System/Library/LaunchDaemons"
SECURITYD_FOLDER = "private/var/skeuse/secd10"
# iOS 10's names for the texts of the question before a computer pairs, by the words in tools/pairing/skeuse_pairing.c
TRUST_TEXTS = {
    "Trust This Computer?": "TRUST_DIALOG_HEADER",
    "Your settings and data will be accessible from this computer when connected.": "TRUST_DIALOG_MESSAGE",
    "Don’t Trust": "TRUST_DIALOG_DENY_TRUST",
    "Trust": "TRUST_DIALOG_ALLOW_TRUST",
}
# What a paired computer could start over the cable and doesn't need
CLOSED_SERVICES = (
    # copies of photos, typed words, logs and the keys of other paired computers, past the password of the backup
    "mobile.file_relay",
    "pcapd",  # everything the phone sends and receives
    "iosdiagnostics.relay",  # for Apple's support; mobile.diagnostics_relay has taken over
    "mobile.debug_image_mount",  # starts programs from a disk image that only Apple can make
    # Apple's own test tools, their programs aren't in the system
    "hpd.mobile", "mobile.MDMService", "purpletestr", "radios.wirelesstester.mobile", "radios.wirelesstester.root", "rasd",
    "thermalmonitor.thermtgraphrelay",
)
# MobileGestalt: whether this model takes panoramas. Yes.
PANORAMA = ((0x8718AB8, "80b545f6", "01207047"),)
HELPERS = (
    ("usr/libexec/mtmergeprops", "mtmergeprops"),
    ("usr/sbin/cfprefsd", "cfprefsd"),
    ("usr/libexec/nfcd", "nfcd"),
    ("usr/libexec/securityd", "securityd"),
    ("usr/libexec/biometrickitd", "biometrickitd"),
    ("usr/sbin/absd", "absd"),
    ("usr/libexec/MobileGestaltHelper", "mghelper", "/usr/lib/libSkeuSEContainer10.dylib"),
    ("usr/sbin/fairplayd.H2", "fairplayd", "/usr/lib/libSkeuSEFairPlay10.dylib",
     "/usr/lib/libSkeuseFairPlay.dylib"),
)

def graphics(donor, stage, scratch):
    import extract_gles10
    import link_se_gpu_compat
    import rebuild_gpu_dyld_info
    import compact_gpu_dylib

    source = donor / (CACHE + "armv7s")
    target = stage / GPU / "AGXMetalA10"
    name = "/" + GPU + "/AGXMetalA10"
    shutil.copytree(donor / GPU, target.parent,
                    ignore=shutil.ignore_patterns("AGXMetalA10", "_CodeSignature"))
    with source.open("rb") as stream:
        stream.seek(16)
        mapping, count, images, total = struct.unpack("<IIII", stream.read(16))
        stream.seek(mapping)
        maps = [struct.unpack("<QQQII", stream.read(32)) for _ in range(count)]
        for index in range(total):
            stream.seek(images + index * 32)
            address, _, _, path, _ = struct.unpack("<QQQII", stream.read(32))
            stream.seek(path)
            if stream.read(len(name) + 1) == name.encode() + b"\0":
                extract_gles10.extract_one(stream, maps, address, str(target))
                break
        else:
            raise ValueError("A10 GPU image missing from donor")
    link_se_gpu_compat.patch_binary(str(target))
    rebuild_gpu_dyld_info.DSC10 = str(source)
    rebuild_gpu_dyld_info.TARGETS = [(name, str(target))]
    previous = Path.cwd()
    try:
        os.chdir(scratch)
        rebuild_gpu_dyld_info.main()
    finally:
        os.chdir(previous)
    compact_gpu_dylib.compact_dylib(str(target))
    subprocess.run(["codesign", "-f", "-s", "-", str(target)],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    target.chmod(0o755)

def replace_board(path, offsets):
    with path.open("r+b") as stream:
        for offset in offsets:
            stream.seek(offset)
            if stream.read(4) not in (b"N69\0", b"N43\0", b"D10\0"):
                raise ValueError(f"Unsupported board data in {path}")
            stream.seek(offset)
            stream.write(b"D10\0")

def facetime_certificate(path):
    """FaceTime checks the other phone's certificate. The two that Apple issues those with ended in 2014 and 2022, so this
    always fails in iOS 6. iOS 10 checks the same certificates without their dates, with a rule that iOS 6 has as well."""
    slot, dated, undated = 0xA2E30E4, bytes.fromhex("855aea32"), bytes.fromhex("215eea32")
    with path.open("r+b") as stream:
        stream.seek(slot)
        if stream.read(4) != dated:
            raise ValueError(f"unexpected bytes in {path} at {slot:#x}")
        stream.seek(slot)
        stream.write(undated)

def profiles(stage, donor, cellular):
    board = stage / "System/Library/CoreServices/SpringBoard.app"
    config = plistlib.loads((board / "N41AP.plist").read_bytes())
    capabilities = config["capabilities"]
    # With HDR on, the Camera app waits for a second photo that never comes. So it doesn't offer HDR.
    capabilities.pop("hdr-image-capture", None)
    if cellular:
        capabilities["marketing-name"] = "iPhone 7"
    else:
        for key in ("telephony", "any-telephony", "cellular-data", "mms", "sms",
                    "personal-hotspot", "3Gvenice", "telephony-maximum-generation"):
            capabilities.pop(key, None)
        capabilities["device-name"] = "iPod"
        capabilities["marketing-name"] = "iPod touch"
        icons = config["iconState"]
        bar = icons["buttonBar"]
        if "com.apple.mobilephone" in bar:
            bar[bar.index("com.apple.mobilephone")] = "com.apple.MobileSMS"
            if "com.apple.MobileSMS" in icons["iconLists"][0]:
                icons["iconLists"][0].remove("com.apple.MobileSMS")
    sb_bytes = plistlib.dumps(config, fmt=plistlib.FMT_BINARY)
    for name in ("D10AP", "D101AP", "D10DEV", "D101DEV", "iPhone9,1", "iPhone9,3", "iPhone"):
        (board / (name + ".plist")).write_bytes(sb_bytes)

    mt = "usr/share/firmware/multitouch/D10.mtprops"
    props = plistlib.loads((donor / mt).read_bytes())
    for device in props.values():
        if isinstance(device, dict):
            device["DisablePowerForUILock"] = True
    (stage / mt).write_bytes(plistlib.dumps(props, fmt=plistlib.FMT_BINARY))
    d101_mt = stage / "usr/share/firmware/multitouch/D101.mtprops"
    if d101_mt.exists() or d101_mt.is_symlink():
        d101_mt.unlink()
    d101_mt.symlink_to("D10.mtprops")
    job = stage / JOBS / "com.apple.mtmergeprops.plist"
    launch = plistlib.loads(job.read_bytes())
    launch["ProgramArguments"] = ["/usr/libexec/skeuse_xpc6launch", "/usr/libexec/skeuse_mtmergeprops10"]
    launch["StandardOutPath"] = "/var/log/mtmergeprops.log"
    launch["StandardErrorPath"] = "/var/log/mtmergeprops.log"
    job.write_bytes(plistlib.dumps(launch))
    bb = stage / JOBS / "com.apple.backboardd.plist"
    bb_job = plistlib.loads(bb.read_bytes())
    bb_job.setdefault("EnvironmentVariables", {})["DYLD_INSERT_LIBRARIES"] = "/usr/lib/libSkeuSECompat.dylib"
    bb.write_bytes(plistlib.dumps(bb_job))
    for name in ("com.apple.CommCenterLite.plist", "com.apple.fairplayd.N41.plist"):
        file = stage / JOBS / name
        info = plistlib.loads(file.read_bytes())
        machines = info.setdefault("LimitLoadToHardware", {}).setdefault("machine", [])
        for machine in ("iPhone9,1", "iPhone9,3"):
            if machine not in machines:
                machines.append(machine)
        file.write_bytes(plistlib.dumps(info, fmt=plistlib.FMT_BINARY))
    itdb = "com.apple.itdbprep.server.plist"
    backup = stage / ".skeuse_backup/disabled_daemons" / itdb
    if backup.is_file() and not (stage / JOBS / itdb).exists():
        shutil.copyfile(backup, stage / JOBS / itdb)
    (stage / "private/var/root/Library/com.apple.itunesstored").mkdir(parents=True, exist_ok=True)

    settings = stage / "Applications/Preferences.app/Skeuse.plist"
    if settings.is_file():
        prefs = plistlib.loads(settings.read_bytes())
        prefs["items"] = [item for item in prefs["items"] if item.get("key") != "safari"]
        settings.write_bytes(plistlib.dumps(prefs, fmt=plistlib.FMT_BINARY))
    # That switch was for the release's own modern Safari, which isn't part of this port. Its page renderer
    # would still run all the time, with 190 wake-ups a second and one per cent of a processor core.
    renderer = "com.skeuse.webd2.plist"
    (stage / JOBS / renderer).rename(stage / ".skeuse_backup/disabled_daemons" / renderer)
    general = stage / "Applications/Preferences.app/General.plist"
    prefs = plistlib.loads(general.read_bytes())
    search = [item.get("bundle") for item in prefs["items"]].index("SearchSettings")
    prefs["items"].insert(search + 1, {
        "cell": "PSLinkListCell", "detail": "PSListItemsController", "label": "Home Button",
        "defaults": "com.skeuse.enhancements", "key": "homeClick", "default": 2,
        "validValues": [1, 2, 3], "validTitles": ["1", "2", "3"], "PostNotification": "com.skeuse.homebtn",
        "staticTextMessage": "From light (1) to strong (3). Press the Home button to feel it."})
    general.write_bytes(plistlib.dumps(prefs, fmt=plistlib.FMT_BINARY))
    haptic_switches(stage / "Applications/Preferences.app/Sounds.plist")

    bkd_job = {
        "Label": "com.skeuse.biometrickitd10",
        "ProgramArguments": ["/usr/libexec/skeuse_biometrickitd10"],
        "RunAtLoad": True,
        "KeepAlive": True,
        "UserName": "root",
        "StandardOutPath": "/var/log/skeuse_biometrickitd10.log",
        "StandardErrorPath": "/var/log/skeuse_biometrickitd10.log",
    }
    (stage / JOBS / "com.skeuse.biometrickitd10.plist").write_bytes(plistlib.dumps(bkd_job))
    # Siri's sign-in asks com.apple.absinthed. iOS 10's absd answers there now, so iOS 6's own job has to go.
    absd_job = {
        "Label": "com.skeuse.absd10",
        "UserName": "mobile",
        "GroupName": "mobile",
        "MachServices": {"com.apple.absd": True, "com.apple.absinthed": True},
        "ProgramArguments": ["/usr/libexec/skeuse_xpc6launch", "/usr/libexec/skeuse_absd10"],
        "StandardErrorPath": "/var/tmp/absd10.out",
    }
    (stage / JOBS / "com.skeuse.absd10.plist").write_bytes(plistlib.dumps(absd_job))
    absinthed = "com.apple.absinthed.plist"
    (stage / JOBS / absinthed).rename(stage / ".skeuse_backup/disabled_daemons" / absinthed)
    for name in ("D10", "D101"):
        (stage / "System/Library/Frameworks/MediaToolbox.framework" / name).symlink_to("N69")
    tunings = stage / "Library/Audio/Tunings/D10"
    tunings.mkdir()
    for kind in ("VAD", "VP"):
        (tunings / kind).symlink_to("../N69/" + kind)
    shutil.copytree(donor / "Library/Audio/Tunings/D10/ButtonHaptics", tunings / "ButtonHaptics")
    (stage / "Library/Audio/Tunings/D101").symlink_to("D10")
    replace_board(stage / (CACHE + "armv7s"), (0x0165CC5E, 0x017770E1))
    facetime_certificate(stage / (CACHE + "armv7s"))

def device_identity(stage):
    """Moves the phone's own certificate and key, which only the installer has (phone_files.py), into iOS 6's keychain."""
    source = Path(__file__).with_name("identity")
    program = stage / "usr/libexec/skeuse_identity"
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(source / "build.sh")], cwd=work, check=True)
        shutil.copyfile(Path(work) / program.name, program)
    program.chmod(0o755)
    shutil.copyfile(source / "com.skeuse.identity.plist", stage / JOBS / "com.skeuse.identity.plist")

def power_off(stage):
    """A program that writes everything down for good again and again, and that ends what keeps the iPhone from switching
    off. The most stubborn of those are iOS 10's programs: the release's launcher leaves them behind, ours doesn't."""
    source = Path(__file__).with_name("poweroff")
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(source / "build.sh")], cwd=work, check=True)
        for name in ("skeuse_poweroff", "skeuse_xpc6launch"):
            target = stage / "usr/libexec" / name
            shutil.copyfile(Path(work) / name, target)
            target.chmod(0o755)
    for job in source.glob("*.plist"):
        shutil.copyfile(job, stage / JOBS / job.name)

def own_keychain(path):
    """iOS 10's service for passwords and certificates gets a folder of its own. The release only sets another home folder
    for it, which it ignores. So it would open iOS 6's keychain and convert it, and iOS 6 throws away what it can't read."""
    data, old, new = path.read_bytes(), b"\0Library/Keychains\0", b"\0" + SECURITYD_FOLDER.removeprefix("private/").encode() + b"\0"
    if data.count(old) != 1 or len(old) != len(new):
        raise ValueError(f"unexpected folder in {path}")
    rights = entitlements(path)
    path.write_bytes(roots.add_anchors(data.replace(old, new)))
    with tempfile.TemporaryDirectory() as work:
        sign(path, rights, Path(work))

def drop_retired_roots(path):
    rights = entitlements(path)
    path.write_bytes(roots.drop_retired(path.read_bytes()))
    with tempfile.TemporaryDirectory() as work:
        sign(path, rights, Path(work))

def sign_in(stage, donor, owners):
    """Two-factor authentication for iOS 6's own sign-ins (tools/signin), with iOS 10's service for it."""
    source, relink = Path(__file__).with_name("signin"), Path(__file__).with_name("ondevice") / "macho64_relink.py"
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(source / "build.sh")], cwd=work, check=True)
        for name in ("usr/libexec/skeuse_signin10", "usr/lib/libSkeuSEAkdShim.dylib", "usr/lib/libSkeuSEAdidShim.dylib",
                     f"{TWEAKS}/SkeuseSignIn.dylib", f"{TWEAKS}/SkeuseStaySignedIn.dylib"):
            shutil.copyfile(Path(work) / Path(name).name, stage / name)
            (stage / name).chmod(0o755)
    for loads_into in source.glob("Skeuse*.plist"):
        shutil.copyfile(loads_into, stage / TWEAKS / loads_into.name)
    for job in source.glob("com.skeuse.*.plist"):
        shutil.copyfile(job, stage / JOBS / job.name)
    framework = "System/Library/PrivateFrameworks/AuthKit.framework"  # its texts are in there as well
    for folder in (framework, "System/Library/Security/Certificates.bundle"):
        shutil.copytree(donor / folder, stage / folder)
    relink_helper(donor / framework / "akd", stage / framework / "akd", ["/usr/lib/libSkeuSEAkdShim.dylib"], relink)
    relink_helper(donor / "usr/libexec/adid", stage / "usr/libexec/skeuse_adid10", ["/usr/lib/libSkeuSEAdidShim.dylib"], relink)
    own_keychain(stage / "usr/libexec/skeuse_securityd10")
    (stage / SECURITYD_FOLDER).mkdir(parents=True)
    shutil.copyfile(stage / "private/var/Keychains/TrustStore.sqlite3", stage / SECURITYD_FOLDER / "TrustStore.sqlite3")
    owners[SECURITYD_FOLDER] = [0, 0, 0o700, stat.S_IFDIR]
    # The release's own try at this, which was never switched on, and its job for the program that has another one here.
    # Only iOS 6's securityd should open iOS 6's keychain, skeuse-cellular refuses to run beside that job.
    for job in ("com.skeuse.gsad.plist", "com.skeuse.securityd10.plist"):
        (stage / JOBS / job).rename(stage / ".skeuse_backup/disabled_daemons" / job)

def entitlements(path):
    """The rights in a program's own signature. codesign shows none if another tool than Apple's has signed it."""
    data = path.read_bytes()
    if data[:4] not in (b"\xce\xfa\xed\xfe", b"\xcf\xfa\xed\xfe"):
        raise ValueError(f"not a program for one processor: {path}")
    command = 32 if data[0] == 0xCF else 28
    for _ in range(struct.unpack_from("<I", data, 16)[0]):
        kind, size = struct.unpack_from("<2I", data, command)
        if kind == 0x1D:  # LC_CODE_SIGNATURE
            signature = struct.unpack_from("<I", data, command + 8)[0]
            for index in range(struct.unpack_from(">I", data, signature + 8)[0]):
                part, start = struct.unpack_from(">2I", data, signature + 12 + 8 * index)
                if part == 5:
                    start += signature
                    return plistlib.loads(data[start + 8:start + struct.unpack_from(">I", data, start + 4)[0]])
            return {}
        command += size
    raise ValueError(f"not signed: {path}")

def sign(path, rights, scratch):
    # codesign would seal the whole .app if it signed the program in place.
    copy, plist = scratch / path.name, scratch / "entitlements.plist"
    shutil.copyfile(path, copy)
    plist.write_bytes(plistlib.dumps(rights))
    subprocess.run(["codesign", "-f", "-s", "-", "--preserve-metadata=identifier",
                    "--entitlements", str(plist), str(copy)],
                   check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if entitlements(copy) != rights:
        raise ValueError(f"entitlements were not kept: {path}")
    shutil.copyfile(copy, path)

def lockdown_rights(stage):
    """The release signs lockdownd with rights of its own and drops Apple's. Without the keychain groups lockdownd can't
    keep the phone's device identity and makes a new key at every start, which no Apple service accepts."""
    program = stage / "usr/libexec/lockdownd"
    with tempfile.TemporaryDirectory() as scratch:
        sign(program, {**entitlements(stage / ".skeuse_backup/lockdownd.orig"), **entitlements(program)}, Path(scratch))

def closed_ports(stage):
    """Rules for the kernel's packet filter and switches for its network code at each start. lockdownd listens to the USB cable
    only, and the release's helper for secure connections to programs on the phone only."""
    source = Path(__file__).with_name("firewall")
    for name in ("skeuse_firewall.conf", "sysctl.conf"):
        shutil.copyfile(source / name, stage / "private/etc" / name)
    shutil.copyfile(source / "com.skeuse.firewall.plist", stage / JOBS / "com.skeuse.firewall.plist")
    path = stage / JOBS / "com.apple.mobile.lockdown.plist"
    job = plistlib.loads(path.read_bytes())
    job["Sockets"]["MyIPv4Socket"]["SockNodeName"] = "127.0.0.1"
    job["Sockets"]["MyIPv6Socket"]["SockNodeName"] = "::1"
    path.write_bytes(plistlib.dumps(job, fmt=plistlib.FMT_BINARY))
    # The helper also listens on a port for programs in a sandbox, which can't reach its socket. There is no sandbox here, and
    # every computer at the cable could use the phone's Internet connection through the port.
    helper, port = stage / "usr/libexec/skeuse_tlsd", 0x43178
    data = bytearray(helper.read_bytes())
    if data[port:port + 4] != bytes.fromhex("40008052"):  # mov w0, #2, for socket(AF_INET, ...)
        raise ValueError(f"unexpected bytes in {helper}")
    data[port:port + 4] = bytes.fromhex("00008012")  # mov w0, #-1: it goes on without the port
    helper.write_bytes(data)
    with tempfile.TemporaryDirectory() as work:
        sign(helper, entitlements(helper), Path(work))

def trust_question(stage, donor):
    """The phone asks before a new computer may pair (tools/pairing), and a paired one gets fewer services."""
    source, library = Path(__file__).with_name("pairing"), "usr/lib/libSkeusePairing.dylib"
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(source / "build.sh"), str(stage / "usr/libexec/lockdownd")], cwd=work, check=True)
        shutil.copyfile(Path(work) / Path(library).name, stage / library)
    (stage / library).chmod(0o755)
    job = stage / JOBS / "com.apple.mobile.lockdown.plist"
    launch = plistlib.loads(job.read_bytes())
    launch["EnvironmentVariables"]["DYLD_INSERT_LIBRARIES"] += ":/" + library
    job.write_bytes(plistlib.dumps(launch))

    folder = "System/Library/Lockdown/Localization.bundle"
    for language in (donor / folder).glob("*.lproj"):
        words = plistlib.loads((language / "Pairing.strings").read_bytes())
        target = stage / folder / language.name / "Localizable.strings"
        target.parent.mkdir(parents=True)
        target.write_bytes(plistlib.dumps({text: words[name] for text, name in TRUST_TEXTS.items()}, fmt=plistlib.FMT_BINARY))
    shutil.copyfile(donor / folder / "Info.plist", stage / folder / "Info.plist")

    listed = stage / "System/Library/Lockdown/Services.plist"
    services = plistlib.loads(listed.read_bytes())
    for name in CLOSED_SERVICES:
        del services["com.apple." + name]
    listed.write_bytes(plistlib.dumps(services, fmt=plistlib.FMT_BINARY))

def no_updates(stage):
    """Apple's list of updates offers iOS 15 to the iPhone 7, whatever runs on it. iOS 6 would download those 4 GB
    by itself on Wi-Fi and ask to install them. So it gets the small list for the Apple TV, finds nothing for
    a phone in it and says "Your software is up to date". The job that installs updates is gone as well."""
    settings = stage / "private/var/Managed Preferences/mobile/com.apple.MobileAsset.plist"
    settings.parent.mkdir(parents=True, exist_ok=True)
    settings.write_bytes(plistlib.dumps(
        {"MobileAssetServerURL-com.apple.MobileAsset.SoftwareUpdate": "http://mesu.apple.com/assets/tv/"},
        fmt=plistlib.FMT_BINARY))
    installer = "com.apple.mobile.softwareupdated.plist"
    (stage / JOBS / installer).rename(stage / ".skeuse_backup/disabled_daemons" / installer)

def haptic_switches(path):
    """Settings > Sounds, at the end. The player in tools/ondevice/d10/Haptic.c reads them."""
    prefs = plistlib.loads(path.read_bytes())
    prefs["items"].append({"cell": "PSGroupCell", "label": "Haptics",
                           "footerText": "Taps from the Taptic Engine for controls and actions."})
    for label, key in (("System Haptics", "systemHaptics"), ("Keyboard Haptics", "keyboardHaptics")):
        prefs["items"].append({"cell": "PSSwitchCell", "label": label, "key": key, "default": True,
                               "defaults": "com.skeuse.enhancements", "PostNotification": "com.skeuse.haptic.settings"})
    path.write_bytes(plistlib.dumps(prefs, fmt=plistlib.FMT_BINARY))

def add_library(stage, name, script, *arguments):
    """Builds a library that loads into apps. The plist next to the script says which ones."""
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(script), *arguments], cwd=work, check=True)
        target = stage / TWEAKS / f"{name}.dylib"
        shutil.copyfile(Path(work) / target.name, target)
        target.chmod(0o755)
    shutil.copyfile(script.with_name(f"{name}.plist"), target.with_suffix(".plist"))

def dark_mode(stage):
    """Settings, below Wallpapers: a page with the switches. The library in tools/dark makes it and reads them; off unless switched on."""
    source, app = Path(__file__).with_name("dark"), stage / "Applications/Preferences.app"
    add_library(stage, "SkeuseDark", source / "build_dark.sh", "SkeuseDark.dylib")
    prefs = plistlib.loads((app / "Settings.plist").read_bytes())
    wallpaper = [item.get("id") for item in prefs["items"]].index("Wallpaper")
    prefs["items"].insert(wallpaper + 1, {
        "cell": "PSLinkCell", "label": "Dark Mode", "icon": "DarkMode.png", "id": "DarkMode", "detail": "SkeuseDarkController"})
    (app / "Settings.plist").write_bytes(plistlib.dumps(prefs, fmt=plistlib.FMT_BINARY))
    for icon in ("DarkMode.png", "DarkMode@2x.png"):
        shutil.copyfile(source / icon, app / icon)

def swipe_back(stage):
    """Settings > Skeuse, above the switch for tweaks. The library in tools/swipeback reads it; on unless switched off."""
    add_library(stage, "SkeuseSwipeBack", Path(__file__).with_name("swipeback") / "build.sh")
    settings = stage / "Applications/Preferences.app/Skeuse.plist"
    if not settings.is_file():
        return
    prefs = plistlib.loads(settings.read_bytes())
    items = prefs["items"]
    tweaks = [i for i, item in enumerate(items) if item.get("key") == "tweaks"]
    items.insert(tweaks[0] if tweaks else len(items), {
        "cell": "PSSwitchCell", "label": "Swipe to Go Back", "key": "swipeBack", "default": True,
        "defaults": "com.skeuse.enhancements", "PostNotification": "com.skeuse.swipeback"})
    settings.write_bytes(plistlib.dumps(prefs, fmt=plistlib.FMT_BINARY))

def relink_helper(source, target, shims, relink_script):
    source, target = Path(source), Path(target)
    shutil.copyfile(source, target)
    target.chmod(0o755)
    with tempfile.TemporaryDirectory() as folder:
        entitlements = Path(folder) / "entitlements.plist"
        inspected = subprocess.run(
            ["codesign", "-d", "--entitlements", ":-", str(source)],
            capture_output=True)
        has_entitlements = inspected.returncode == 0 and b"<plist" in inspected.stdout
        if has_entitlements:
            entitlements.write_bytes(inspected.stdout)
        subprocess.run(["codesign", "--remove-signature", str(target)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run([sys.executable, "-B", str(relink_script), str(target), *shims], check=True)
        sign = ["codesign", "-f", "-s", "-"]
        if has_entitlements:
            sign += ["--entitlements", str(entitlements)]
        sign.append(str(target))
        subprocess.run(sign, check=True)

def runtime(stage, donor, ipsw):
    for tree in ("usr/share/firmware/wifi/C-4355__s-C0",
                 "System/Library/PrivateFrameworks/AGXCompilerCore.framework"):
        shutil.copytree(donor / tree, stage / tree, symlinks=True)
    subprocess.run(["lipo", donor / "usr/lib/dyld", "-thin", "arm64",
                    "-output", stage / "usr/lib/dyld64"], check=True)
    (stage / "usr/lib/dyld64").chmod(0o755)
    cache = CACHE + "arm64"
    shutil.copyfile(donor / cache, stage / cache)
    d10_fixes.patch_arm64_cache(
        stage / cache, expected_sha256=d10_fixes.PATCHED_ARM64_CACHE_SHA256)
    firmware = stage / "usr/standalone/firmware"
    firmware.mkdir(parents=True, exist_ok=True)
    with ZipFile(ipsw) as archive:
        aop = archive.read("Firmware/aopfw.im4p")
        if aop[25:29] != b"\xd3\0\0\0":
            raise ValueError("Unexpected AOP header")
        (firmware / "aopfw.bundle").write_bytes(aop[25:])
        for homer in ("homer_D10.im4p", "homer_D101.im4p"):
            (firmware / homer).write_bytes(archive.read(f"Firmware/{homer}"))
    relink = Path(__file__).with_name("ondevice") / "macho64_relink.py"
    for program, name, *shims in HELPERS:
        target = stage / "usr/libexec" / f"skeuse_{name}10"
        relink_helper(donor / program, target, shims, relink)

def patch_locationd(stage):
    path = stage / "usr/libexec/locationd"
    data, changed = d10_fixes.patch_locationd_bytes(path.read_bytes())
    if not changed:
        return False
    path.write_bytes(data)
    with tempfile.TemporaryDirectory() as folder:
        entitlements = Path(folder) / "entitlements.plist"
        inspected = subprocess.run(
            ["codesign", "-d", "--entitlements", ":-", str(path)], capture_output=True)
        sign = ["codesign", "-f", "-s", "-", "--identifier", "com.apple.locationd"]
        if inspected.returncode == 0 and b"<plist" in inspected.stdout:
            entitlements.write_bytes(inspected.stdout)
            sign += ["--entitlements", str(entitlements)]
        sign.append(str(path))
        subprocess.run(sign, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    path.chmod(0o755)
    return True

def close_bluetooth(stage):
    import btguard
    import btsound
    program = stage / "usr/sbin/BTServer"
    btguard.protect(program)
    btsound.repair(program)
    with tempfile.TemporaryDirectory() as work:
        sign(program, entitlements(program), Path(work))

def video_decoder(stage, ffmpeg):
    """Every video goes through this one, received ones too, and old phones' videos (H.263 and MPEG-4). The release's is from
    2023: it has a known hole, takes many videos for damaged, and shows others with their pictures out of order. Apple's own for
    H.263 is from 2013, and Slim is only for tests with Apple's cameras. iOS 6 does without a decoder that isn't there."""
    target = stage / "System/Library/VideoDecoders/H264H2.videodecoder"
    for old in "VCH263", "Slim":
        target.with_name(old + ".videodecoder").unlink()
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(Path(__file__).with_name("h264") / "build.sh"), str(ffmpeg.resolve())], cwd=work, check=True)
        shutil.copyfile(Path(work) / target.name, target)
    target.chmod(0o755)

def video_encoder(stage):
    """What the camera and apps record goes through this one. The release's stores every picture uncompressed, several gigabytes
    a minute. This one hands them to iOS 10's own encoder, which uses the video chip."""
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(Path(__file__).with_name("videoencoder") / "build.sh")], cwd=work, check=True)
        for name, folder in ("H264H2.videoencoder", "System/Library/VideoEncoders"), ("skeuse_videoenc", "usr/libexec"):
            shutil.copyfile(Path(work) / name, stage / folder / name)
            (stage / folder / name).chmod(0o755)

def heat_protection(stage, donor):
    """iOS 10's heat service (tools/heat). iOS 6's own one knows neither the iPhone 7's sensors nor what can be slowed down in it."""
    tools, source, bundle = Path(__file__).with_name("heat"), donor / "System/Library/Watchdog/ThermalMonitor.bundle", stage / "usr/lib/SkeuHeat.bundle"
    for folder in (".", "D10AP.bundle", "D101AP.bundle"):  # the last two only have the phone's table, the programs in them are empty
        (bundle / folder).mkdir()
        shutil.copyfile(source / folder / "Info.plist", bundle / folder / "Info.plist")
    with tempfile.TemporaryDirectory() as work:
        subprocess.run(["bash", str(tools / "build.sh")], cwd=work, check=True)
        service = Path(work) / "ThermalMonitor"
        subprocess.run(["lipo", source / service.name, "-thin", "armv7s", "-output", service], check=True)
        subprocess.run(["codesign", "--remove-signature", service], check=True)
        libraries = subprocess.run(["otool", "-L", service], check=True, capture_output=True, text=True).stdout.splitlines()[1:]
        changes = [word for line in libraries for word in ("-change", line.split()[0], "/usr/lib/libSkeuHeat.dylib")]
        subprocess.run(["install_name_tool", *changes, service], check=True)
        subprocess.run(["codesign", "-f", "-s", "-", service], check=True)
        for name in ("usr/libexec/skeuse_heatd", "usr/lib/libSkeuHeat.dylib", "usr/lib/SkeuHeat.bundle/ThermalMonitor"):
            shutil.copyfile(Path(work) / Path(name).name, stage / name)
            (stage / name).chmod(0o755)
    shutil.copyfile(tools / "com.skeuse.heat.plist", stage / JOBS / "com.skeuse.heat.plist")

def panorama(stage):
    """The Camera app's panorama mode. iOS 6 only knows the models of its time that have it, this one gets the iPhone 5's settings."""
    for path in (stage / "System/Library/PrivateFrameworks/ACTFramework.framework").glob("firebreak-*.plist"):
        settings = plistlib.loads(path.read_bytes())
        for board in ("D10AP", "D101AP"):
            settings[board] = settings["N41AP"]
            settings["Whitelist"].append(board)
        path.write_bytes(plistlib.dumps(settings, fmt=plistlib.FMT_BINARY))
    old_decoders.patch_cache(stage / (CACHE + "armv7s"), PANORAMA)

def configure(inputs, stock, donor, release, ipsw, ffmpeg, key, cellular=False, chosen=(), packages=None):
    import ssh_key
    import staging
    import tweaks

    stage = inputs / "stage_d10"
    print("Staging iOS 6 rootfs...", flush=True)
    owners = staging.assemble(stock, donor, release, stage)
    print("Building A10 GPU and board profiles...", flush=True)
    graphics(donor, stage, inputs)
    runtime(stage, donor, ipsw)
    profiles(stage, donor, cellular)
    print("Building the video decoder and encoder...", flush=True)
    video_decoder(stage, ffmpeg)
    video_encoder(stage)
    print("Patching launchctl, locationd, wifid and the Bluetooth server...", flush=True)
    launchctl = stage / "bin/launchctl"
    print(" ", d10_fixes.patch_launchctl_file(launchctl, stage / "bin/launchctl.orig"))
    no_updates(stage)
    device_identity(stage)
    power_off(stage)
    lockdown_rights(stage)
    trust_question(stage, donor)
    patch_locationd(stage)
    wifid = stage / "usr/sbin/wifid"
    wifid.write_bytes(d10_fixes.patch_wifid(wifid.read_bytes()))
    lockbot = stage / "usr/libexec/lockbot"
    lockbot.write_bytes(d10_fixes.patch_lockbot(lockbot.read_bytes()))
    closed_ports(stage)
    close_bluetooth(stage)
    ssh_key.lock(stage, ssh_key.public(key))
    print(f"Adding {roots.add(stage)} current root certificates and dropping {len(roots.RETIRED)} old ones...", flush=True)
    drop_retired_roots(stage / "usr/libexec/securityd")
    print("Adding the sign-in with a code...", flush=True)
    sign_in(stage, donor, owners)
    print("Adding the protection from heat and cold...", flush=True)
    heat_protection(stage, donor)
    print("Closing gaps in the lock screen...", flush=True)
    add_library(stage, "SkeuseLockScreen", Path(__file__).with_name("lockscreen") / "build.sh")
    if cellular:
        from cellular import add_cellular
        print("Adding cellular support...", flush=True)
        add_cellular(stage, donor)
    print("Keeping messages, mail and web pages away from old decoders...", flush=True)
    old_decoders.patch_cache(stage / (CACHE + "armv7s"))
    old_decoders.convert_icons(stage)
    print("Giving urgent work and background work their own threads...", flush=True)
    old_decoders.patch_cache(stage / (CACHE + "armv7s"), worker_threads.CHANGES)
    print("Giving the Camera app its panoramas...", flush=True)
    panorama(stage)
    if "dark" in chosen:
        print("Adding dark mode...", flush=True)
        dark_mode(stage)
    if "swipe" in chosen:
        print("Adding the swipe to go back...", flush=True)
        swipe_back(stage)
    if packages:
        print("Installing tweaks...", flush=True)
        tweaks.install(stage, owners, packages)
        tweaks.add_sources(stage, packages)
        if "com.aronsz26.webkit6" in packages:
            # That engine looks for an app that opens a profile or a certificate, and there is none.
            add_library(stage, "SkeuseProfiles", Path(__file__).with_name("profiles") / "build.sh")
    if "brightness" in chosen:
        print("Adding the brightness slider...", flush=True)
        tweaks.install(stage, owners, tweaks.brightness_slider())

    for path in stage.rglob("*"):
        name = str(path.relative_to(stage))
        if name not in owners:
            mode = path.lstat().st_mode
            perm = 0o755 if stat.S_ISDIR(mode) or mode & 0o111 else 0o644
            owners[name] = [0, 0, perm, stat.S_IFMT(mode)]
    owners["bin/launchctl"] = [0, 0, 0o555, stat.S_IFREG]
    owners["bin/launchctl.orig"] = [0, 0, 0o555, stat.S_IFREG]
    (inputs / "owners_d10.json").write_text(json.dumps(owners, sort_keys=True))
