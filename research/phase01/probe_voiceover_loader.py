"""Resolve the installed Apple speech exports in a detached Windows x64 process."""

import ctypes
from ctypes import wintypes
import struct


DLL = r"C:\Program Files\iTunes\iPodVoiceOver.dll"
EXPORTS = (
    b"VVViTSLInitialize",
    b"VVViTSLInitializeLibrary",
    b"VVViTSLInitializeRulesets",
    b"VVViTSLCopySupportedLanguages",
    b"VVViTSLCopyLanguageForString",
    b"VVViTSLGeneratePCM",
    b"VVViTSLGeneratePCMData",
    b"VVViTSLClose",
)


def main():
    if struct.calcsize("P") != 8:
        raise SystemExit("Run this probe with x64 Python on this Windows PC.")

    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.LoadLibraryExW.argtypes = (wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD)
    kernel.LoadLibraryExW.restype = wintypes.HMODULE
    kernel.GetModuleHandleW.argtypes = (wintypes.LPCWSTR,)
    kernel.GetModuleHandleW.restype = wintypes.HMODULE
    kernel.GetProcAddress.argtypes = (wintypes.HMODULE, ctypes.c_char_p)
    kernel.GetProcAddress.restype = ctypes.c_void_p
    kernel.FreeLibrary.argtypes = (wintypes.HMODULE,)
    kernel.FreeLibrary.restype = wintypes.BOOL

    load_library_search_dll_load_dir = 0x100
    load_library_search_system32 = 0x800
    module = kernel.LoadLibraryExW(
        DLL, None, load_library_search_dll_load_dir | load_library_search_system32,
    )
    if not module:
        raise ctypes.WinError(ctypes.get_last_error())

    try:
        if not kernel.GetModuleHandleW("CoreFoundation.dll"):
            raise RuntimeError("The expected CoreFoundation dependency is absent.")
        print("Apple speech DLL and CoreFoundation loaded.")
        for export in EXPORTS:
            if not kernel.GetProcAddress(module, export):
                raise ctypes.WinError(ctypes.get_last_error())
            print(f"Resolved {export.decode('ascii')}")
    finally:
        if not kernel.FreeLibrary(module):
            raise ctypes.WinError(ctypes.get_last_error())
        print("Apple speech DLL released.")


if __name__ == "__main__":
    main()
