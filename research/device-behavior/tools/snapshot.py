"""Read-only snapshot of a mounted shuffle for the behavioural study.

usage: snapshot.py DEVICE_ROOT OUTPUT_DIR
Copies iPod_Control/iTunes/* and lists every file and folder on the volume from its directory
entry (FindFirstFileW: long name, 8.3 name, size, creation and write times, attributes).
Database files are opened for reading with every share mode, so iTunes can still write, rename
or delete them while the copy runs. No song or announcement is opened and nothing on the device
is written. OUTPUT_DIR must not exist."""
import ctypes
import ctypes.wintypes as wt
import hashlib
import shutil
import sys
from pathlib import Path


class FIND(ctypes.Structure):
    _fields_ = [("attrs", wt.DWORD), ("created", wt.FILETIME), ("accessed", wt.FILETIME),
                ("written", wt.FILETIME), ("size_high", wt.DWORD), ("size_low", wt.DWORD),
                ("r0", wt.DWORD), ("r1", wt.DWORD), ("name", wt.WCHAR * 260), ("short", wt.WCHAR * 14)]


k = ctypes.WinDLL("kernel32", use_last_error=True)
k.FindFirstFileW.restype = wt.HANDLE
k.FindFirstFileW.argtypes = [wt.LPCWSTR, ctypes.POINTER(FIND)]
k.FindNextFileW.argtypes = [wt.HANDLE, ctypes.POINTER(FIND)]
k.FindClose.argtypes = [wt.HANDLE]
k.CreateFileW.restype = wt.HANDLE
k.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
k.ReadFile.argtypes = [wt.HANDLE, wt.LPVOID, wt.DWORD, ctypes.POINTER(wt.DWORD), wt.LPVOID]
k.CloseHandle.argtypes = [wt.HANDLE]
INVALID = wt.HANDLE(-1).value


def ft(t):
    return (t.dwHighDateTime << 32) | t.dwLowDateTime


def entries(folder):
    data = FIND()
    h = k.FindFirstFileW(str(folder / "*"), ctypes.byref(data))
    if h == INVALID:
        return
    try:
        while True:
            if data.name not in (".", ".."):
                yield (data.name, data.short or data.name, (data.size_high << 32) | data.size_low,
                       ft(data.created), ft(data.written), data.attrs)
            if not k.FindNextFileW(h, ctypes.byref(data)):
                break
    finally:
        k.FindClose(h)


def walk(folder, rel, rows):
    found = list(entries(folder))
    for name, short, size, created, written, attrs in found:
        kind = "D" if attrs & 0x10 else "F"
        rows.append(f"{kind}\t{rel}{name}\t{short}\t{size}\t{created}\t{written}\t{attrs:#x}")
    for name, _, _, _, _, attrs in found:
        if attrs & 0x10:
            walk(folder / name, f"{rel}{name}/", rows)


def read_shared(path):
    h = k.CreateFileW(str(path), 0x80000000, 7, None, 3, 0, None)  # GENERIC_READ, share all, OPEN_EXISTING
    if h == INVALID:
        raise OSError(ctypes.get_last_error(), "CreateFileW failed", str(path))
    try:
        chunks, buf, got = [], ctypes.create_string_buffer(1 << 20), wt.DWORD()
        while k.ReadFile(h, buf, len(buf), ctypes.byref(got), None) and got.value:
            chunks.append(buf.raw[:got.value])
        return b"".join(chunks)
    finally:
        k.CloseHandle(h)


def copy_speakable(device, out):
    """iTunes' VoiceOver files outside the announcements (VoiceOverDB, CacheInfo.plist)."""
    lines = []
    src = Path(device) / "iPod_Control" / "Speakable"
    dst = Path(out) / "files" / "iPod_Control" / "Speakable"
    for name, _, size, created, written, attrs in sorted(entries(src)):
        if attrs & 0x10:
            continue
        dst.mkdir(parents=True, exist_ok=True)
        data = read_shared(src / name)
        (dst / name).write_bytes(data)
        lines.append(f"Speakable/{name}\t{len(data)}\t{created}\t{written}\t{hashlib.sha256(data).hexdigest()}")
    return lines


def take(device, out):
    device, out = Path(device), Path(out)
    if out.exists():
        raise SystemExit(f"Use a new output folder: {out}")
    db = out / "files" / "iPod_Control" / "iTunes"
    db.mkdir(parents=True)
    lines = []
    for name, _, size, created, written, attrs in sorted(entries(device / "iPod_Control" / "iTunes")):
        if not attrs & 0x10:
            data = read_shared(device / "iPod_Control" / "iTunes" / name)
            (db / name).write_bytes(data)
            lines.append(f"{name}\t{len(data)}\t{created}\t{written}\t{hashlib.sha256(data).hexdigest()}")
    lines += copy_speakable(device, out)
    (out / "databases.tsv").write_text("\n".join(lines) + "\n", encoding="utf-8")
    rows = []
    walk(device, "", rows)
    (out / "listing.tsv").write_text("kind\tpath\tshort\tsize\tcreated\twritten\tattrs\n" + "\n".join(rows) + "\n",
                                     encoding="utf-8")
    usage = shutil.disk_usage(device)
    (out / "volume.txt").write_text(f"total {usage.total}\nfree {usage.free}\n", encoding="utf-8")
    print(f"{out.name}: {len(lines)} database files, {len(rows)} entries, free {usage.free}")


if __name__ == "__main__":
    take(sys.argv[1], sys.argv[2])
