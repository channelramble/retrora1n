import hashlib
from pathlib import Path
import struct

LAUNCHCTL_OFFSET = 0x5654
LAUNCHCTL_STOCK = bytes.fromhex("f0b503afadf5826d44f6f040")
LAUNCHCTL_PATCHED = bytes.fromhex("00207047")

WIFID_CHANGES = (
    # wifid refuses networks that offer a login type it doesn't know, like WPA2/WPA3 mixed ones.
    # Keep only WPA2's own types (1 enterprise, 2 password) when it reads what a network offers.
    (0x53E28, "05eb86060132043be4787463bdf84c600136adf84c60", "e4780132043b022c05d82e8e01362e8605eb86063463"),
    # No awdl0. Nothing in iOS 6 uses this direct link between devices, and its code in iOS 10 has known holes.
    (0x0EA08, "00f01081", "00f010b9"),
    # Networks without WPA, open or WEP, are only joined by hand: enabled and WPA/WPA2 or enterprise.
    (0x01E90, "00" * 22, "10b504461ff0f4fe20b1a0681ff082fd00f0060010bd"),
    (0x33C7C, "eef700f8", "cef708f9"),
)

# lockbot starts the services that a computer on the cable asks for. For some of them it becomes the user mobile, and root again
# after that. Since iOS 8.3 a program that gives up root doesn't get it back (CVE-2015-1117), so after the first of them no
# other service started any more. Now lockbot leaves root as its saved user and group: setregid(group, 0), setegid(group),
# setreuid(user, 0), seteuid(user), and it ends if one of these fails. What it starts doesn't get the way back.
LOCKBOT_CHANGES = ((0x148C, "b0b502af81b00d4604462846",
                    "b0b502af04460d46284600214ff07f0c80df10d228464ff0b60c80df"
                    "0bd2204600214ff07e0c80df05d220464ff0b70c80df00d2b0bdfede"),)
NOP = bytes.fromhex("1f2003d5")
ARM64_XPC_PATCHES = (
    (0x18074C9E4, bytes.fromhex("01040054"), NOP),
    (0x18074C9EC, bytes.fromhex("c8030035"), NOP),
    (0x1807469B4, bytes.fromhex("8009457a"), bytes.fromhex("80014c7a")),
)
PATCHED_ARM64_CACHE_SHA256 = (
    "9e285d8c58a7ccc10a2164df71f5d304a5767d76b0f3f8ff78187b2029477d7f"
)

LOCATIOND_OFFSET = 0x0038A07D
LOCATIOND_BOARDS = (b"N69\0", b"N43\0", b"D10\0")

def _code_directory(data):
    if len(data) < 32 or struct.unpack_from("<I", data, 0)[0] != 0xFEEDFACE:
        return None
    ncmds = struct.unpack_from("<I", data, 16)[0]
    off, sig = 28, None
    for _ in range(ncmds):
        if off + 8 > len(data):
            return None
        cmd, size = struct.unpack_from("<II", data, off)
        if size < 8:
            return None
        if cmd == 0x1D:
            sig = struct.unpack_from("<I", data, off + 8)[0]
        off += size
    if sig is None or sig + 12 > len(data):
        return None
    if struct.unpack_from(">I", data, sig)[0] != 0xFADE0CC0:
        return None
    for i in range(struct.unpack_from(">I", data, sig + 8)[0]):
        slot, boff = struct.unpack_from(">II", data, sig + 12 + 8 * i)
        if slot == 0:
            return sig + boff
    return None

def _hashed_page(data, offset):
    """Find the page around offset and its hash slot: (start, end, slot, hash size, hash)."""
    cd = _code_directory(data)
    if cd is None:
        return None
    hash_off = struct.unpack_from(">I", data, cd + 16)[0]
    ncode, code_limit = struct.unpack_from(">II", data, cd + 28)
    hsize, htype, _platform, page_shift = data[cd + 36], data[cd + 37], data[cd + 38], data[cd + 39]
    if htype not in (1, 2) or page_shift > 16:
        return None
    page = offset >> page_shift
    slot = cd + hash_off + page * hsize
    if page >= ncode or code_limit > len(data) or slot + hsize > len(data):
        return None
    return (page << page_shift, min((page + 1) << page_shift, code_limit), slot, hsize,
            hashlib.sha1 if htype == 1 else hashlib.sha256)

def _update_page_hash(data, page):
    start, end, slot, hsize, digest = page
    data[slot:slot + hsize] = digest(bytes(data[start:end])).digest()[:hsize]

def patch_launchctl(data):
    data = bytearray(data)
    end = LAUNCHCTL_OFFSET + len(LAUNCHCTL_STOCK)
    if len(data) < end or b"launchctl_enforce_codesign=" not in data:
        return None, "launchctl is not the expected iOS 6.1.4 build; left unchanged"
    current = bytes(data[LAUNCHCTL_OFFSET:end])
    if current[:4] == LAUNCHCTL_PATCHED:
        return None, "launchctl is already patched"
    if current != LAUNCHCTL_STOCK:
        return None, "launchctl is not the expected iOS 6.1.4 build; left unchanged"
    page = _hashed_page(data, LAUNCHCTL_OFFSET)
    if page is None:
        return None, "launchctl code directory is unexpected; left unchanged"

    data[LAUNCHCTL_OFFSET:LAUNCHCTL_OFFSET + len(LAUNCHCTL_PATCHED)] = LAUNCHCTL_PATCHED
    _update_page_hash(data, page)
    return bytes(data), "launchctl patched to read LaunchDaemons from disk"

def patch_launchctl_file(path, backup=None):
    path = Path(path)
    original = path.read_bytes()
    patched, message = patch_launchctl(original)
    if patched is None:
        if message == "launchctl is already patched":
            return message
        raise ValueError(message)
    if backup is not None:
        backup = Path(backup)
        backup.write_bytes(original)
        backup.chmod(0o555)
    path.write_bytes(patched)
    path.chmod(0o555)
    return message

def _patch(data, changes, name):
    data = bytearray(data)
    for offset, old, new in changes:
        old, new = bytes.fromhex(old), bytes.fromhex(new)
        page = _hashed_page(data, offset)
        if page is None or data[offset:offset + len(old)] != old:
            raise ValueError(f"{name} is not the expected iOS 6.1.4 build")
        data[offset:offset + len(new)] = new
        _update_page_hash(data, page)
    return bytes(data)

def patch_wifid(data):
    return _patch(data, WIFID_CHANGES, "wifid")

def patch_lockbot(data):
    return _patch(data, LOCKBOT_CHANGES, "lockbot")

def _be32(data, offset):
    return struct.unpack_from(">I", data, offset)[0]

def _file_sha256(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(4 * 1024**2), b""):
            digest.update(block)
    return digest.hexdigest()

def _read_mappings(stream):
    header = stream.read(0x100)
    if not header.startswith(b"dyld_v1   arm64"):
        raise ValueError("not an arm64 dyld shared cache")
    mapping_offset, mapping_count = struct.unpack_from("<II", header, 0x10)
    stream.seek(mapping_offset)
    mappings = [struct.unpack("<QQQII", stream.read(32)) for _ in range(mapping_count)]

    def file_offset(address):
        for base, size, offset, _, _ in mappings:
            if base <= address < base + size:
                return offset + address - base
        raise ValueError(f"0x{address:x} is not mapped in the cache")

    return header, file_offset

def arm64_cache_state(path):
    with Path(path).open("rb") as stream:
        _, file_offset = _read_mappings(stream)
        states = set()
        for address, original, replacement in ARM64_XPC_PATCHES:
            stream.seek(file_offset(address))
            current = stream.read(4)
            if current == original:
                states.add("orig")
            elif current == replacement:
                states.add("patched")
            else:
                raise ValueError(f"0x{address:x}: unexpected bytes {current.hex()} (not 14D27?)")
    if states == {"patched"}:
        return "patched"
    if states == {"orig"}:
        return "unpatched"
    return f"mixed {sorted(states)}"

def patch_arm64_cache(path, expected_sha256=None):
    path = Path(path)
    state = arm64_cache_state(path)
    if state == "patched":
        if expected_sha256 and _file_sha256(path) != expected_sha256:
            raise ValueError("Patched arm64 dyld cache does not match the pinned hash")
        return 0
    if state != "unpatched":
        raise ValueError(f"Unexpected arm64 dyld cache state: {state}")
    with path.open("r+b") as stream:
        header, file_offset = _read_mappings(stream)

        word_changes = {}
        for address, original, replacement in ARM64_XPC_PATCHES:
            offset = file_offset(address)
            stream.seek(offset)
            if stream.read(4) != original:
                raise ValueError(f"0x{address:x}: unexpected bytes in arm64 cache")
            word_changes[offset] = replacement
        code_signature_offset, code_signature_size = struct.unpack_from("<QQ", header, 0x28)
        if not code_signature_size:
            raise ValueError("arm64 cache has no code signature")
        stream.seek(code_signature_offset)
        superblob = stream.read(code_signature_size)
        if _be32(superblob, 0) != 0xFADE0CC0:
            raise ValueError("arm64 cache has no code signature superblob")
        changes = dict(word_changes)
        word_offsets = sorted(word_changes)
        for index in range(_be32(superblob, 8)):
            _blob_type, blob_offset = struct.unpack_from(">II", superblob, 12 + index * 8)
            if _be32(superblob, blob_offset) != 0xFADE0C02:
                continue
            cd = blob_offset
            hash_offset = _be32(superblob, cd + 16)
            ncode = _be32(superblob, cd + 28)
            hsize, htype, _platform, page_shift = (
                superblob[cd + 36], superblob[cd + 37], superblob[cd + 38], superblob[cd + 39])
            if htype not in (1, 2) or page_shift > 16:
                raise ValueError("Unexpected arm64 cache code directory")
            algorithm = hashlib.sha1 if htype == 1 else hashlib.sha256
            page_size = 1 << page_shift
            for word_offset in word_offsets:
                if word_offset >= code_signature_offset:
                    continue
                page = word_offset // page_size
                if page >= ncode:
                    raise ValueError("arm64 cache patch lies outside the code directory")
                stream.seek(page * page_size)
                page_data = bytearray(stream.read(page_size))
                for offset, replacement in word_changes.items():
                    if page * page_size <= offset < (page + 1) * page_size:
                        start = offset - page * page_size
                        page_data[start:start + len(replacement)] = replacement
                relative_slot = cd + hash_offset + page * hsize
                if relative_slot + hsize > len(superblob):
                    raise ValueError("arm64 cache code directory hash slot is out of range")
                slot = code_signature_offset + relative_slot
                changes[slot] = algorithm(bytes(page_data)).digest()[:hsize]
        for offset, replacement in changes.items():
            stream.seek(offset)
            stream.write(replacement)
    if expected_sha256 and _file_sha256(path) != expected_sha256:
        raise ValueError("Patched arm64 dyld cache does not match the pinned hash")
    return len(word_changes)

def patch_locationd_bytes(data):
    data = bytearray(data)
    end = LOCATIOND_OFFSET + 4
    if len(data) < end:
        raise ValueError("locationd is too small")
    current = bytes(data[LOCATIOND_OFFSET:end])
    if current == b"D10\0":
        return bytes(data), False
    if current not in LOCATIOND_BOARDS:
        raise ValueError(f"locationd board string is unexpected: {current!r}")
    data[LOCATIOND_OFFSET:end] = b"D10\0"
    return bytes(data), True
