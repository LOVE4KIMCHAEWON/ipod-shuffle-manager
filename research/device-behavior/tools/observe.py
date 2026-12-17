"""Observe one iTunes operation on the shuffle without touching it.

usage: observe.py DEVICE_ROOT NAME
1. Snapshot the device into samples/NAME-before (snapshot.py).
2. Record every create, delete, rename and write on the volume into logs/NAME.log, in order,
   with ReadDirectoryChangesW. The volume root is opened with every share mode, so iTunes is
   never blocked. Reads are not reported: FAT keeps no access time.
3. Stop after iTunesSD has changed and the volume has then been quiet for QUIET seconds, or on
   Ctrl+C, or when the volume goes away. Windows refuses to eject the shuffle while this runs.
4. Snapshot into samples/NAME-after and write samples/NAME-diff.txt (diffsnap.py).
Nothing on the device is written."""
import ctypes
import ctypes.wintypes as wt
import datetime
import sys
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import diffsnap  # noqa: E402
import snapshot  # noqa: E402

QUIET = 45
k = ctypes.WinDLL("kernel32", use_last_error=True)


class OVERLAPPED(ctypes.Structure):
    _fields_ = [("Internal", ctypes.c_void_p), ("InternalHigh", ctypes.c_void_p),
                ("Offset", wt.DWORD), ("OffsetHigh", wt.DWORD), ("hEvent", wt.HANDLE)]


k.CreateFileW.restype = wt.HANDLE
k.CreateFileW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, wt.LPVOID, wt.DWORD, wt.DWORD, wt.HANDLE]
k.CreateEventW.restype = wt.HANDLE
k.CreateEventW.argtypes = [wt.LPVOID, wt.BOOL, wt.BOOL, wt.LPCWSTR]
k.ResetEvent.argtypes = [wt.HANDLE]
k.ReadDirectoryChangesW.argtypes = [wt.HANDLE, wt.LPVOID, wt.DWORD, wt.BOOL, wt.DWORD,
                                    ctypes.POINTER(wt.DWORD), ctypes.POINTER(OVERLAPPED), wt.LPVOID]
k.GetOverlappedResult.argtypes = [wt.HANDLE, ctypes.POINTER(OVERLAPPED), ctypes.POINTER(wt.DWORD), wt.BOOL]
k.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
k.CancelIoEx.argtypes = [wt.HANDLE, ctypes.POINTER(OVERLAPPED)]
k.CloseHandle.argtypes = [wt.HANDLE]
ACTIONS = {1: "add", 2: "remove", 3: "write", 4: "rename-from", 5: "rename-to"}
# file name, directory name, attributes, size, last write, creation
FILTER = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x40


def watch(device, log_path):
    h = k.CreateFileW(str(device), 0x1, 7, None, 3, 0x02000000 | 0x40000000, None)
    if h == wt.HANDLE(-1).value:
        raise OSError(ctypes.get_last_error(), "cannot open the volume root", str(device))
    ov = OVERLAPPED()
    ov.hEvent = k.CreateEventW(None, True, False, None)
    buf = ctypes.create_string_buffer(64 * 1024)
    sd_changed, last_event, events = False, time.monotonic(), 0
    previous, repeat = None, 0
    log = open(log_path, "w", encoding="utf-8")

    def flush_repeat():
        nonlocal repeat
        if repeat:
            log.write(f"\t(previous line repeated {repeat} more times)\n")
            repeat = 0

    print(f"Watching {device} -> {log_path}. Stops {QUIET} s after iTunesSD changes; Ctrl+C stops now.")
    try:
        while True:
            k.ResetEvent(ov.hEvent)
            if not k.ReadDirectoryChangesW(h, buf, len(buf), True, FILTER, None, ctypes.byref(ov), None):
                log.write(f"# ReadDirectoryChangesW failed: {ctypes.get_last_error()}\n")
                break
            while k.WaitForSingleObject(ov.hEvent, 500) != 0:
                if sd_changed and time.monotonic() - last_event >= QUIET:
                    k.CancelIoEx(h, ctypes.byref(ov))
                    got = wt.DWORD()
                    k.GetOverlappedResult(h, ctypes.byref(ov), ctypes.byref(got), True)
                    log.write(f"# stopped: iTunesSD changed and the volume was quiet for {QUIET} s\n")
                    return events
            got = wt.DWORD()
            if not k.GetOverlappedResult(h, ctypes.byref(ov), ctypes.byref(got), False):
                log.write(f"# watch ended: error {ctypes.get_last_error()} (volume removed?)\n")
                break
            stamp = datetime.datetime.now().isoformat(timespec="milliseconds")
            last_event = time.monotonic()
            if got.value == 0:
                flush_repeat()
                log.write(f"{stamp}\t# buffer overflow, some events were lost\n")
                continue
            raw, pos = buf.raw[:got.value], 0
            while True:
                nxt = int.from_bytes(raw[pos:pos + 4], "little")
                action = int.from_bytes(raw[pos + 4:pos + 8], "little")
                length = int.from_bytes(raw[pos + 8:pos + 12], "little")
                name = raw[pos + 12:pos + 12 + length].decode("utf-16-le")
                events += 1
                if name.lower() == "ipod_control\\itunes\\itunessd":
                    sd_changed = True
                key = (ACTIONS.get(action, str(action)), name)
                if key == previous:
                    repeat += 1
                else:
                    flush_repeat()
                    log.write(f"{stamp}\t{key[0]}\t{name}\n")
                    previous = key
                if not nxt:
                    break
                pos += nxt
            log.flush()
    except KeyboardInterrupt:
        k.CancelIoEx(h, ctypes.byref(ov))
        log.write("# stopped by Ctrl+C\n")
    finally:
        flush_repeat()
        log.close()
        k.CloseHandle(ov.hEvent)
        k.CloseHandle(h)
    return events


def main():
    device, name = Path(sys.argv[1]), sys.argv[2]
    root = HERE.parent
    (root / "logs").mkdir(exist_ok=True)
    before, after = root / "samples" / f"{name}-before", root / "samples" / f"{name}-after"
    snapshot.take(device, before)
    events = watch(device, root / "logs" / f"{name}.log")
    print(f"{events} events recorded")
    if (device / "iPod_Control" / "iTunes" / "iTunesSD").exists():
        snapshot.take(device, after)
        diffsnap.run(before, after, root / "samples" / f"{name}-diff.txt")
        print(f"Done. The shuffle can be ejected now. Diff: samples/{name}-diff.txt")
    else:
        print("The volume is gone; no after snapshot was taken.")


if __name__ == "__main__":
    main()
