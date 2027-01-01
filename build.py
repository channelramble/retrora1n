#!/usr/bin/env python3
import argparse
from contextlib import contextmanager
import fcntl
import hashlib
import json
import os
from pathlib import Path
import plistlib
import shlex
import shutil
import signal
import sqlite3
import subprocess
import sys
import tarfile
import tempfile
from zipfile import BadZipFile

TOOLS = Path(__file__).resolve().parent / "tools"
sys.path.insert(0, str(TOOLS))
import cellular_switch
import device
import extras
import firmware
import guide
import hardware as board
import image
import jailbreak
import kernel
import message_copy
import phone_files
import ramdisk
import sources
import ssh_key
import tweaks

STOCK_HASH = "b1f0a0b7f96ec5639db532409bbd481a6afff32b23d6c2c9de818ced99debbb4"
DEFAULT_OUTPUT = Path("out/D10-unsigned.ipsw")
ENDINGS = (signal.SIGHUP, signal.SIGTERM)
WORK, MARK = "building-", ".retrora1n-build"
# These only deal with the phone. A build stays as it is when they change.
NOT_IN_A_BUILD = {"cellular_switch.py", "device.py", "guide.py", "jailbreak.py", "mac_messages.py", "message_copy.py", "messages",
                  "phone_files.py", "ramdisk.py", "reminders"}

@contextmanager
def undisturbed():
    """Ctrl-C and a closed window wait until hdiutil is done. If they cut that off, the image would stay attached and keep its space, even
    without its file."""
    held = {signal.SIGINT, *ENDINGS}
    before = signal.pthread_sigmask(signal.SIG_BLOCK, held)
    try:
        yield
    finally:
        # One is enough. A second one would interrupt what's cleaned up after the first. A closed window counts more than Ctrl-C.
        for number in sorted(signal.sigpending() & held)[1:]:
            signal.sigwait({number})
        signal.pthread_sigmask(signal.SIG_SETMASK, before)

@contextmanager
def mounted(dmg, *, owners):
    mount = Path(tempfile.mkdtemp(prefix="d10-mount-"))
    try:
        with undisturbed():
            subprocess.run(["hdiutil", "attach", "-readonly", "-nobrowse",
                            "-owners", "on" if owners else "off",
                            "-mountpoint", mount, dmg], check=True)
        yield mount
    finally:
        with undisturbed():
            if mount.is_mount() and subprocess.run(["hdiutil", "detach", mount]).returncode != 0:
                subprocess.run(["hdiutil", "detach", "-force", mount])
            if not mount.is_mount():
                mount.rmdir()

def volumes(inputs, stock, donor, output, release, ipsw, ffmpeg, key, cellular, chosen, packages):
    with mounted(stock, owners=True) as original, mounted(donor, owners=False) as hardware:
        board.configure(inputs, original, hardware, release, ipsw, ffmpeg, key, cellular, chosen, packages)
        subprocess.run([
            sys.executable, "-B", TOOLS / "build_flash_image.py",
            "--stock-mount", original, "--staging", inputs / "stage_d10",
            "--owners", inputs / "owners_d10.json", "--d10-donor", hardware,
            "--out", output,
        ], check=True)

def version():
    """Stands for everything in this folder that goes into a build."""
    result = hashlib.sha256()
    for path in sorted(TOOLS.rglob("*")):
        name = path.relative_to(TOOLS).as_posix()
        if path.is_file() and name.partition("/")[0] not in NOT_IN_A_BUILD and "__pycache__" not in name and not path.name.startswith("."):
            result.update(f"{name}\0{path.stat().st_size}\0".encode() + path.read_bytes())
    return result.hexdigest()[:16]

def check_drive(folder):
    """Looks for what iOS's files need, before gigabytes are downloaded and unpacked."""
    with tempfile.TemporaryDirectory(dir=folder) as scratch:
        file = Path(scratch) / "file"
        file.touch()
        try:
            os.link(file, file.with_name("link"))
        except OSError:
            raise ValueError("this drive can't hold the files of iOS, it's formatted as exFAT, for example. Move the\n"
                             "project folder to the Mac's own drive, or to one formatted as APFS") from None

@contextmanager
def workplace(folder):
    """A folder for the files of one build. The mark beside it says that it's ours, and is locked as long as this build works."""
    name, work = Path(tempfile.mkdtemp(prefix=WORK, dir=folder)), None
    try:
        with (name / "new").open("w") as mark:
            try:
                fcntl.flock(mark, fcntl.LOCK_EX)
                (name / "new").rename(name / MARK)
            except OSError:
                pass  # some network drives don't know locks. A cut off build stays there then
            with tempfile.TemporaryDirectory(dir=name) as work:
                yield Path(work)
    finally:
        # Someone who presses Ctrl-C again and again cuts this off, too. Whatever stays has to keep the mark, so it goes last.
        if work:
            shutil.rmtree(work, ignore_errors=True)
        if not work or not os.path.exists(work):
            shutil.rmtree(name, ignore_errors=True)

def clear_leftovers(folder):
    """A build that was cut off, by a power failure for example, leaves up to 16 GB."""
    for mark in folder.glob(f"{WORK}*/{MARK}"):
        old = mark.parent
        if old.is_symlink():
            continue
        try:
            with mark.open() as file:
                fcntl.flock(file, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except OSError:
            continue  # it's still working, in another window
        print("Removing what a build left that was cut off...", flush=True)
        images = plistlib.loads(subprocess.run(["hdiutil", "info", "-plist"], capture_output=True, check=True).stdout)["images"]
        for image in images:
            if Path(image.get("image-path", "")).is_relative_to(old.resolve()):
                for part in image["system-entities"]:
                    if "mount-point" in part:
                        subprocess.run(["hdiutil", "detach", "-force", part["mount-point"]], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        subprocess.run(["/bin/chmod", "-R", "u+rwX", str(old)], stderr=subprocess.DEVNULL)
        for path in [*(path for path in old.iterdir() if path != mark), old]:  # the mark goes last here, too
            subprocess.run(["/bin/rm", "-rf", str(path)])

def build(cache, offline, output, key, cellular=False, chosen=frozenset(extras.KEYS), replace=False):
    if sys.platform != "darwin" or sys.version_info < (3, 10):
        raise ValueError("macOS with Python 3.10+ required")
    for tool in ("xcrun", "codesign", "hdiutil"):
        if not shutil.which(tool):
            raise ValueError(f"missing tool: {tool}")
    compiler = subprocess.run(["xcrun", "clang", "--version"], stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True)
    if compiler.returncode and "need 'x86_64'" in compiler.stderr:  # Apple's tools for macOS 27 have no part for Intel any more
        raise ValueError("this Python is made for Intel Macs, and Apple's tools don't work with it.\n"
                         "Install the one from https://www.python.org/downloads/ and start this again")
    if compiler.returncode:  # Xcode wants its license accepted, for example
        raise ValueError(f"Apple's command line tools don't work:\n{compiler.stderr.strip()}")
    if not replace and (output.exists() or output.is_symlink()):
        raise FileExistsError(f"already exists: {output}")
    if output.is_relative_to(cache.resolve()):
        raise ValueError("output path cannot be inside cache dir")
    output.parent.mkdir(parents=True, exist_ok=True)
    check_drive(output.parent)
    clear_leftovers(output.parent)
    if shutil.disk_usage(output.parent).free < 20 * 1024**3:
        raise ValueError("need at least 20 GiB free")
    made_by = version()  # now, in case the folder is updated in the meantime
    ssh_key.public(key)  # a key that can't be read shows up before gigabytes are downloaded
    packages = tweaks.fetch(cache, offline, extras.packages(chosen))
    ipsw, member = firmware.D10.obtain(cache, offline)
    ffmpeg, _ = sources.FFMPEG.obtain(cache, offline)
    with workplace(output.parent) as work:
        release, metadata = sources.prepare(cache, offline, work / "dependencies")
        stock = work / "stock.dmg"
        sources.stock_image(*firmware.IOS6.obtain(cache, offline), metadata, stock)
        with stock.open("rb") as src:
            if firmware.digest(src).hex() != STOCK_HASH:
                raise ValueError("unexpected iOS 6 rootfs image")
        donor = work / "donor.dmg"
        sources.unpack(ipsw, member, donor)
        volumes(work, stock, donor, work / "volumes", release, ipsw, ffmpeg, key, cellular, chosen, packages)
        system = work / "system.dmg"
        image.build_os_dmg(work, system, work / "volumes")
        print("Patching D10 kernelcache...", flush=True)
        patched = kernel.build(ipsw)
        candidate = work / "unsigned.ipsw"
        notes = {"Cellular": cellular, "Extras": extras.text(extras.without(chosen, tweaks.skipped)), "DeviceKey": True,
                 "Key": ssh_key.public(key).split()[1], "Version": made_by}
        firmware.package(ipsw, member, system, patched, candidate, notes)
        with candidate.open("rb") as src:
            checksum = firmware.digest(src).hex()
        if replace:
            os.replace(candidate, output)
        else:
            os.link(candidate, output)
        print(f"Built {output}\nSHA-256: {checksum}")
        if tweaks.skipped:
            missing = extras.titles(tweaks.skipped) or tweaks.skipped
            print(f"WARNING: this build is without {', '.join(missing)}. The reason is further up.")

def about(archive):
    notes = firmware.contents(archive)
    if not notes:
        return "Built by an older version of this script."
    return f"Cellular: {'yes' if notes['Cellular'] else 'no'}. Extra apps and features: {notes['Extras']}."

def check_version(archive):
    if firmware.contents(archive).get("Version") != version():
        raise ValueError("this file was built by another version of this script, so the iPhone wouldn't get\n"
                         "what this one has. Build it again (option 1)")

def check(path):
    kind = firmware.check_archive(path)
    if kind == "patched":
        check_version(path)
        print("D10AP/D101AP / 14D27 — IPSW OK (patched kernel + rootfs).")
        print(about(path))
    else:
        print("D10AP/D101AP / 14D27 — stock unpatched kernel (cannot install/boot).")
    return kind

def ask(question):
    try:
        return input(question).strip()
    except EOFError:
        return ""

def save(cache, saves, offline=False, without_key=False, log=print):
    try:
        if not without_key:
            try:
                jailbreak.save(cache, saves, offline, log)
                return
            except jailbreak.Failed as failed:
                if failed.ecid and phone_files.missing(phone_files.folder(saves, failed.ecid)).keys() <= {phone_files.KEY}:
                    raise
                log("\nThe jailbreak didn't work. The activation certificate and the modem ticket can\n"
                    "also be saved without it, but not the device key.")
                if ask("Save the other two now? [y/N]: ").lower() not in ("y", "yes"):
                    raise
                device.renew_dfu(log)
    except KeyboardInterrupt:
        log(f"\nNothing on the phone was changed. If it stays black,\n{ramdisk.RESTART}.")
        raise
    ramdisk.save(cache, saves, offline, log)

def confirm_erase(archive):
    print()
    print("WARNING: ERASES ALL DATA on the connected iPhone 7 (iPhone9,1 / iPhone9,3).")
    print(f"IPSW: {archive}")
    print(about(archive))
    if ask("Type ERASE to continue (Enter cancels): ") != "ERASE":
        raise ValueError("cancelled")

def file_chooser(archive, saves, log):
    """Gives a function that loads the saved files of the phone in DFU mode, as far as this build can use them.

    It asks before going on without them, and then only accepts this one phone."""
    chosen, takes_key = {}, firmware.contents(archive).get("DeviceKey")

    def choose(ecid):
        if not chosen:
            files, gaps = phone_files.load(saves, ecid)
            if not takes_key:
                files = [file for file in files if file[0] != phone_files.IDENTITY_TARGET]
            if gaps:
                log(f"\nThis phone's files in {saves}:")
                for part in phone_files.NEEDED:
                    log(f"  {part}: {gaps.get(part, 'found')}")
                log(f"These won't work on iOS 6 then: {', '.join(phone_files.NEEDED[part] for part in gaps)}.\n"
                    "If you saved the missing files with another project folder,\n"
                    "see \"A newer version\" in the README. Otherwise only iOS 15 has them (option 4).")
                if ask("Continue without? [y/N]: ").lower() not in ("y", "yes"):
                    raise ValueError("cancelled, nothing on the phone was changed. "
                                     "To restart it, hold Power + Volume Down for about 10 seconds")
            chosen[ecid] = files
        if ecid not in chosen:
            raise ValueError("this is a different phone than before, nothing on it was changed")
        return chosen[ecid]
    choose.phones = chosen
    return choose

def installed(cache):
    """Which build is on which iPhone, by its ECID: what build.py noted in its file."""
    try:
        notes = json.loads((cache / "installed.json").read_text())
    except (OSError, ValueError):
        return {}
    return notes if isinstance(notes, dict) else {}

def note_installed(cache, ecid, archive):
    notes = {**installed(cache), f"{ecid:016X}": firmware.contents(archive)}
    (cache / "installed.new").write_text(json.dumps(notes, indent=1))
    os.replace(cache / "installed.new", cache / "installed.json")

@device.finder_waits()
def install(cache, archive, saves, offline=False, log=print, key=None):
    archive = Path(archive)
    if not archive.is_file():
        raise FileNotFoundError(f"IPSW not found: {archive}")
    if firmware.check_archive(archive) != "patched":
        raise ValueError("stock kernel IPSW; build the patched IPSW first")
    check_version(archive)
    made_for = firmware.contents(archive).get("Key")
    if key and made_for and (not key.exists() or ssh_key.public(key).split()[1] != made_for):
        raise ValueError("this file was built with another key than the one in inputs/ssh,\n"
                         "and only its own key opens iOS 6 over the cable.\n"
                         "Build it again (option 1), then install it")
    if not any(path.is_dir() for path in saves.glob("*")):
        log("No saved phone files in this folder yet. Siri and cellular need them.\n"
            "If you saved them with another project folder, see \"A newer version\" in the\n"
            "README. Otherwise save them first, on iOS 15: option 4 in the menu, or\n"
            "python3 build.py save")
    confirm_erase(archive)
    sources.ensure_runtime(cache, offline)
    kit = ramdisk.prepare_kit(cache, offline, log)
    ramdisk.check_parts(kit, offline)
    choose = file_chooser(archive, saves, log)

    def check(info):
        if not choose.phones:  # only before the first try, the later ones find an erased phone
            ramdisk.check_parts(kit, offline, info["product"])  # each model has its own
        choose(info["ecid"])
    files = device.restore(cache, archive, log=log, offline=offline, check=check)
    try:
        for ecid in choose.phones:
            note_installed(cache, ecid, archive)
        ramdisk.rebuild_var(cache, archive, choose, offline=offline, log=log)
    except (Exception, KeyboardInterrupt):
        log("\niOS 6 is installed, but its storage isn't ready yet. Install again (option 2).\n"
            "To repeat only the second part, run this in a new Terminal window,\n"
            f"see \"Command line\" in the README:\n  python3 build.py fix-var {shlex.quote(str(archive))}")
        raise
    log("Done. Enter DFU and run boot.")
    return files

def fix_var(cache, archive, saves, offline=False, log=print):
    archive = Path(archive)
    if not archive.is_file():
        raise FileNotFoundError(f"IPSW not found: {archive}")
    confirm_erase(archive)
    choose = file_chooser(archive, saves, log)

    def fits(ecid):
        """Some programs have one part in the system and another one in the storage."""
        on_it = installed(cache).get(f"{ecid:016X}")
        if on_it and on_it != firmware.contents(archive):
            raise ValueError("this file isn't the build that is on this iPhone, so the storage wouldn't fit.\n"
                             "Nothing on the phone was changed. Install again instead (option 2)")
        if not on_it:
            log("\nThis project folder doesn't know which build is on this iPhone. The storage only\n"
                "fits if iOS 6 was installed with this same file.")
            if ask("Was it? [y/N]: ").lower() not in ("y", "yes"):
                raise ValueError("cancelled, nothing on the phone was changed. Install again instead (option 2)")
        return choose(ecid)
    ramdisk.rebuild_var(cache, archive, fits, offline=offline, log=log)
    log("Done. Enter DFU and run boot.")

def boot(cache, offline=False, log=print):
    sources.ensure_runtime(cache, offline)
    return device.boot(cache, log=log, offline=offline)

def cellular(cache, offline=False, log=print, key=None):
    # Everything that a start needs, before the phone is shut down for it.
    sources.ensure_runtime(cache, offline)
    turdus = device.prepare_turdus(cache, offline)

    def can_start(ecid):
        try:
            return bool(device.find_boot_files(turdus, ecid))
        except ValueError:
            return False
    if cellular_switch.switch(cache, ask, can_start, offline, log, key):
        boot(cache, offline, log)

def fetch(cache, offline=False, chosen=frozenset(extras.KEYS)):
    for source in (firmware.IOS6, firmware.D10, sources.FFMPEG):
        source.obtain(cache, offline)
    with tempfile.TemporaryDirectory() as folder:
        sources.prepare(cache, offline, Path(folder) / "dependencies")
    sources.ensure_runtime(cache, offline)
    device.prepare_turdus(cache, offline)
    ramdisk.prepare_kit(cache, offline, print)
    jailbreak.prepare(cache, offline)
    tweaks.fetch(cache, offline, extras.packages(chosen))
    print("Cache ready.")

def extra_keys(text):
    try:
        return extras.parse(text)
    except ValueError as error:
        raise argparse.ArgumentTypeError(error) from None

def main(argv=None):
    parser = argparse.ArgumentParser()
    parser.add_argument("action", choices=("help", "fetch", "build", "check", "save", "install", "fix-var", "boot",
                                           "cellular", "messages"),
                        help="help explains every step")
    parser.add_argument("archive", nargs="?", type=Path)
    parser.add_argument("--inputs", type=Path, default=Path("inputs"))
    parser.add_argument("--cache", type=Path)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--out", type=Path, default=DEFAULT_OUTPUT)
    parser.add_argument("--cellular", action="store_true", help="build with experimental cellular support")
    parser.add_argument("--replace", action="store_true", help="build again and replace the old file at the end")
    parser.add_argument("--without-key", action="store_true",
                        help="save without the jailbreak, the device key can't be saved then")
    parser.add_argument("--extras", type=extra_keys, metavar="LIST",
                        help=f"extra apps and features: all (default), none, or a list of {', '.join(extras.KEYS)}")
    args = parser.parse_args(argv)
    if args.action == "boot" and args.archive:
        parser.error("boot does not take an archive path")
    if args.cellular and args.action != "build":
        parser.error("--cellular is only for build")
    if args.replace and args.action != "build":
        parser.error("--replace is only for build")
    if args.without_key and args.action != "save":
        parser.error("--without-key is only for save")
    if args.extras is not None and args.action not in ("fetch", "build"):
        parser.error("--extras is only for fetch and build")
    if args.action in ("help", "fetch", "build", "save", "cellular", "messages") and args.archive:
        parser.error("archive path is only for check, install, or fix-var")
    if args.action in ("install", "fix-var") and args.archive is None and args.out == DEFAULT_OUTPUT:
        if any(p.is_file() and p.suffix.lower() == ".ipsw" and p != DEFAULT_OUTPUT
               for p in DEFAULT_OUTPUT.parent.glob("*")):
            parser.error("multiple IPSWs in out/; pass the archive path explicitly")
    archive = args.archive or args.out
    cache = (args.cache or args.inputs.resolve() / "ipsw").resolve()
    saves, key = args.inputs.resolve() / "phone", args.inputs.resolve() / "ssh/iphone"
    chosen = extras.parse("all") if args.extras is None else args.extras
    os.umask(0o077)
    if args.action not in ("help", "check"):  # asleep, the Mac would lose the iPhone. This ends together with the script
        subprocess.Popen(["/usr/bin/caffeinate", "-di", "-w", str(os.getpid())], stdin=subprocess.DEVNULL,
                         stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
    if args.action == "help":
        print(guide.text())
    elif args.action == "check":
        check(archive)
    elif args.action == "fetch":
        fetch(cache, args.offline, chosen)
    elif args.action == "build":
        build(cache, args.offline, args.out.absolute(), key, args.cellular, chosen, args.replace)
    elif args.action == "install":
        install(cache, archive.absolute(), saves, args.offline, key=key)
    elif args.action == "fix-var":
        fix_var(cache, archive.absolute(), saves, args.offline)
    elif args.action == "save":
        save(cache, saves, args.offline, args.without_key)
    elif args.action == "cellular":
        cellular(cache, args.offline, key=key)
    elif args.action == "messages":
        message_copy.start(cache, ask, args.offline, key=key)
    else:
        boot(cache, args.offline)

def end(*_):
    """Someone closed the Terminal window. Ends like after Ctrl-C, so that no program stays behind and no copy of the
    phone's files. There is nobody left to print to."""
    for number in ENDINGS:
        signal.signal(number, signal.SIG_IGN)
    nowhere = os.open(os.devnull, os.O_WRONLY)
    for stream in (1, 2):
        os.dup2(nowhere, stream)
    raise KeyboardInterrupt

if __name__ == "__main__":
    for ending in ENDINGS:
        if signal.getsignal(ending) != signal.SIG_IGN:  # nohup does that, to go on without the window
            signal.signal(ending, end)
    try:
        main()
    except (OSError, ValueError, RuntimeError, ImportError, tarfile.TarError,
            BadZipFile, sqlite3.Error, subprocess.SubprocessError) as error:
        sys.exit(f"error: {error}")
    except KeyboardInterrupt:
        sys.exit("\ninterrupted.")
