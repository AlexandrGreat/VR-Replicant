"""Loads vr_replicant.dll (from ..\\bin) into the running game."""
import ctypes
import os
import subprocess
from ctypes import wintypes

PROCESS_NAME = "NieR Replicant ver.1.22474487139.exe"


def main():
    path = os.path.join(os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "bin", "vr_replicant.dll")
    if not os.path.isfile(path):
        print("vr_replicant.dll not found, build it first.")
        return
    out = subprocess.check_output(["tasklist", "/FO", "CSV", "/NH"]).decode("cp866", errors="ignore")
    pid = next((int(line.split('","')[1]) for line in out.splitlines()
                if line.lower().startswith(f'"{PROCESS_NAME.lower()}"')), None)
    if not pid:
        print("Game process not found.")
        return

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    H, V, S = wintypes.HANDLE, ctypes.c_void_p, ctypes.c_size_t
    k32.OpenProcess.restype = H
    k32.VirtualAllocEx.restype = V
    k32.VirtualAllocEx.argtypes = [H, V, S, wintypes.DWORD, wintypes.DWORD]
    k32.WriteProcessMemory.argtypes = [H, V, V, S, V]
    k32.GetModuleHandleW.restype = H
    k32.GetModuleHandleW.argtypes = [wintypes.LPCWSTR]
    k32.GetProcAddress.restype = V
    k32.GetProcAddress.argtypes = [H, ctypes.c_char_p]
    k32.CreateRemoteThread.restype = H
    k32.CreateRemoteThread.argtypes = [H, V, S, V, V, wintypes.DWORD, V]
    k32.WaitForSingleObject.argtypes = [H, wintypes.DWORD]
    k32.CloseHandle.argtypes = [H]

    process = k32.OpenProcess(0x1F0FFF, False, pid)
    if not process:
        print("Access denied. Run as administrator.")
        return
    data = ctypes.create_unicode_buffer(path)
    size = ctypes.sizeof(data)
    remote = k32.VirtualAllocEx(process, None, size, 0x3000, 0x04)
    k32.WriteProcessMemory(process, remote, data, size, None)
    load = k32.GetProcAddress(k32.GetModuleHandleW("kernel32.dll"), b"LoadLibraryW")
    thread = k32.CreateRemoteThread(process, None, 0, load, remote, 0, None)
    if thread:
        k32.WaitForSingleObject(thread, 5000)
        k32.CloseHandle(thread)
        print("DLL loaded. See bin\\vr_replicant.log.")
    else:
        print("Could not create a thread in the game.")
    k32.CloseHandle(process)


if __name__ == "__main__":
    main()
