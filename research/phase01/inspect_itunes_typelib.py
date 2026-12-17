"""List the installed iTunes automation surface without registering or starting it."""

import ctypes as ct
from ctypes import wintypes as win
from pathlib import Path
import sys


ITUNES = Path(r"C:\Program Files\iTunes\iTunes.exe")
VOICE_TERMS = ("voice", "speak", "speech", "synth", "announcement", "pcm")
SYNC_NAMES = {
    "AddFile", "AddFiles", "CreatePlaylist", "UpdateIPod", "ConvertFile", "EjectIPod",
    "BeginTransfer", "GetVoiceNotesFolderName", "RequestExtendedFunction", "Execute",
}
PTR = ct.c_void_p
OUT_PTR = ct.POINTER(PTR)
HRESULT = ct.c_long


class TypeAttrPrefix(ct.Structure):
    _fields_ = [
        ("guid", ct.c_byte * 16), ("lcid", win.DWORD), ("reserved", win.DWORD),
        ("ctor", win.LONG), ("dtor", win.LONG), ("schema", PTR),
        ("instance_size", win.ULONG), ("typekind", ct.c_int),
        ("functions", win.WORD), ("variables", win.WORD),
    ]


def method(obj, index, result, *parameters):
    table = ct.cast(obj, ct.POINTER(ct.POINTER(PTR))).contents
    return ct.WINFUNCTYPE(result, PTR, *parameters)(table[index])


def check(hr):
    if hr < 0:
        raise OSError(f"Type-library operation failed: 0x{hr & 0xFFFFFFFF:08X}")


def read_name(info, member, free_string):
    name = PTR()
    get_documentation = method(info, 12, HRESULT, win.LONG, OUT_PTR, PTR, PTR, PTR)
    check(get_documentation(info, member, ct.byref(name), None, None, None))
    try:
        return ct.wstring_at(name.value) if name.value else ""
    finally:
        free_string(name)


def read_members(info, free_string):
    attr = PTR()
    check(method(info, 3, HRESULT, OUT_PTR)(info, ct.byref(attr)))
    try:
        prefix = TypeAttrPrefix.from_address(attr.value)
        counts = (prefix.functions, prefix.variables)
    finally:
        method(info, 19, None, PTR)(info, attr)

    entries = []
    for count, getter, releaser in zip(counts, (5, 6), (20, 21)):
        for index in range(count):
            desc = PTR()
            check(method(info, getter, HRESULT, win.UINT, OUT_PTR)(info, index, ct.byref(desc)))
            try:
                member = win.LONG.from_address(desc.value).value
                entries.append(read_name(info, member, free_string))
            finally:
                method(info, releaser, None, PTR)(info, desc)
    return entries


def inspect_type_library(path):
    ole = ct.WinDLL("oleaut32")
    ole.LoadTypeLibEx.argtypes = (win.LPCWSTR, ct.c_int, OUT_PTR)
    ole.LoadTypeLibEx.restype = HRESULT
    ole.SysFreeString.argtypes = (PTR,)
    ole.SysFreeString.restype = None
    library = PTR()
    regkind_none = 2
    check(ole.LoadTypeLibEx(str(path.resolve()), regkind_none, ct.byref(library)))

    entries = []
    try:
        count = method(library, 3, win.UINT)(library)
        for index in range(count):
            info = PTR()
            check(method(library, 4, HRESULT, win.UINT, OUT_PTR)(library, index, ct.byref(info)))
            try:
                name = read_name(info, -1, ole.SysFreeString)
                entries.extend((name, member) for member in read_members(info, ole.SysFreeString))
            finally:
                method(info, 2, win.ULONG)(info)
    finally:
        method(library, 2, win.ULONG)(library)

    print(f"{path.name} type library: {count} types, {len(entries)} declared member entries")
    print("Speech-name matches:", [(t, n) for t, n in entries if any(k in n.lower() for k in VOICE_TERMS)])
    print("Library and sync members:", sorted({(t, n) for t, n in entries if n in SYNC_NAMES}))
    if path.name.lower() != "itunes.exe":
        print("Helper types with members:", sorted({t for t, _ in entries}))


if __name__ == "__main__":
    for name in sys.argv[1:] or [ITUNES]:
        inspect_type_library(Path(name))
