#!/usr/bin/env python3
"""Zero-overhead external Windows sampling profiler for Release nascar09.exe.

Reads the live ReXGlue guest function dispatch table (base + 0x82E50000) to map
host RIP / stack RVAs back to exact guest sub_82XXXXXX function names, with zero
Tracy or in-process instrumentation overhead.

Usage:
  python scripts/profile_live.py [--duration 15] [--interval-ms 5] [--top 30]
"""

import argparse
import bisect
import collections
import ctypes
import ctypes.wintypes as wt
import pathlib
import re
import struct
import sys
import time

GUEST_BASE = 0x100000000
CODE_BASE = 0x821B0000
CODE_SIZE = 0x91F130
FUNC_TABLE_VA = GUEST_BASE + 0x82E50000
FUNC_TABLE_SIZE = CODE_SIZE * 2

PROCESS_QUERY_INFORMATION = 0x0400
PROCESS_VM_READ = 0x0010
TH32CS_SNAPPROCESS = 0x00000002
TH32CS_SNAPTHREAD = 0x00000004
THREAD_SUSPEND_RESUME = 0x0002
THREAD_GET_CONTEXT = 0x0008
THREAD_QUERY_INFORMATION = 0x0040
CONTEXT_FULL = 0x10000B

kernel32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
dbghelp = ctypes.WinDLL("dbghelp", use_last_error=True)


class PROCESSENTRY32W(ctypes.Structure):
    _fields_ = [
        ("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ProcessID", wt.DWORD),
        ("th32DefaultHeapID", ctypes.c_size_t), ("th32ModuleID", wt.DWORD),
        ("cntThreads", wt.DWORD), ("th32ParentProcessID", wt.DWORD),
        ("pcPriClassBase", wt.LONG), ("dwFlags", wt.DWORD), ("szExeFile", wt.WCHAR * 260),
    ]


class THREADENTRY32(ctypes.Structure):
    _fields_ = [
        ("dwSize", wt.DWORD), ("cntUsage", wt.DWORD), ("th32ThreadID", wt.DWORD),
        ("th32OwnerProcessID", wt.DWORD), ("tpBasePri", wt.LONG),
        ("tpDeltaPri", wt.LONG), ("dwFlags", wt.DWORD),
    ]


class FILETIME(ctypes.Structure):
    _fields_ = [("dwLowDateTime", wt.DWORD), ("dwHighDateTime", wt.DWORD)]


class MODULEINFO(ctypes.Structure):
    _fields_ = [
        ("lpBaseOfDll", ctypes.c_uint64),
        ("SizeOfImage", wt.DWORD),
        ("EntryPoint", ctypes.c_uint64),
    ]


class M128A(ctypes.Structure):
    _fields_ = [("Low", ctypes.c_uint64), ("High", ctypes.c_int64)]


class CONTEXT64(ctypes.Structure):
    _align_ = 16
    _fields_ = [
        ("P1Home", ctypes.c_uint64), ("P2Home", ctypes.c_uint64),
        ("P3Home", ctypes.c_uint64), ("P4Home", ctypes.c_uint64),
        ("P5Home", ctypes.c_uint64), ("P6Home", ctypes.c_uint64),
        ("ContextFlags", wt.DWORD), ("MxCsr", wt.DWORD),
        ("SegCs", wt.WORD), ("SegDs", wt.WORD), ("SegEs", wt.WORD),
        ("SegFs", wt.WORD), ("SegGs", wt.WORD), ("SegSs", wt.WORD),
        ("EFlags", wt.DWORD),
        ("Dr0", ctypes.c_uint64), ("Dr1", ctypes.c_uint64), ("Dr2", ctypes.c_uint64),
        ("Dr3", ctypes.c_uint64), ("Dr6", ctypes.c_uint64), ("Dr7", ctypes.c_uint64),
        ("Rax", ctypes.c_uint64), ("Rcx", ctypes.c_uint64), ("Rdx", ctypes.c_uint64),
        ("Rbx", ctypes.c_uint64), ("Rsp", ctypes.c_uint64), ("Rbp", ctypes.c_uint64),
        ("Rsi", ctypes.c_uint64), ("Rdi", ctypes.c_uint64), ("R8", ctypes.c_uint64),
        ("R9", ctypes.c_uint64), ("R10", ctypes.c_uint64), ("R11", ctypes.c_uint64),
        ("R12", ctypes.c_uint64), ("R13", ctypes.c_uint64), ("R14", ctypes.c_uint64),
        ("R15", ctypes.c_uint64), ("Rip", ctypes.c_uint64),
        ("Header", M128A * 2), ("Legacy", M128A * 8), ("Xmm", M128A * 16),
        ("VectorRegister", M128A * 26), ("VectorControl", ctypes.c_uint64),
        ("DebugControl", ctypes.c_uint64), ("LastBranchToRip", ctypes.c_uint64),
        ("LastBranchFromRip", ctypes.c_uint64), ("LastExceptionToRip", ctypes.c_uint64),
        ("LastExceptionFromRip", ctypes.c_uint64),
    ]


class ADDRESS64(ctypes.Structure):
    _fields_ = [("Offset", ctypes.c_uint64), ("Segment", wt.WORD), ("Mode", wt.DWORD)]


class KDHELP64(ctypes.Structure):
    _fields_ = [
        ("Thread", ctypes.c_uint64), ("ThCallbackStack", wt.DWORD),
        ("ThCallbackBStore", wt.DWORD), ("NextCallback", wt.DWORD),
        ("FramePointer", wt.DWORD), ("KiCallUserMode", ctypes.c_uint64),
        ("KeUserCallbackDispatcher", ctypes.c_uint64), ("SystemRangeStart", ctypes.c_uint64),
        ("KiUserExceptionDispatcher", ctypes.c_uint64), ("StackBase", ctypes.c_uint64),
        ("StackLimit", ctypes.c_uint64), ("BuildVersion", wt.DWORD),
        ("RetpolineStubFunctionTableSize", wt.DWORD), ("RetpolineStubFunctionTable", ctypes.c_uint64),
        ("RetpolineStubOffset", wt.DWORD), ("RetpolineStubSize", wt.DWORD),
        ("Reserved0", ctypes.c_uint64 * 2),
    ]


class STACKFRAME64(ctypes.Structure):
    _fields_ = [
        ("AddrPC", ADDRESS64), ("AddrReturn", ADDRESS64), ("AddrFrame", ADDRESS64),
        ("AddrStack", ADDRESS64), ("AddrBStore", ADDRESS64), ("FuncTableEntry", ctypes.c_void_p),
        ("Params", ctypes.c_uint64 * 4), ("Far", wt.BOOL), ("Virtual", wt.BOOL),
        ("Reserved", ctypes.c_uint64 * 3), ("KdHelp", KDHELP64),
    ]


class SYMBOL_INFO(ctypes.Structure):
    _fields_ = [
        ("SizeOfStruct", wt.ULONG), ("TypeIndex", wt.ULONG), ("Reserved", ctypes.c_uint64 * 2),
        ("Index", wt.ULONG), ("Size", wt.ULONG), ("ModBase", ctypes.c_uint64),
        ("Flags", wt.ULONG), ("Value", ctypes.c_uint64), ("Address", ctypes.c_uint64),
        ("Register", wt.ULONG), ("Scope", wt.ULONG), ("Tag", wt.ULONG),
        ("NameLen", wt.ULONG), ("MaxNameLen", wt.ULONG), ("Name", ctypes.c_char * 256),
    ]


def setup_prototypes():
    kernel32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    kernel32.OpenProcess.restype = wt.HANDLE
    kernel32.ReadProcessMemory.argtypes = [
        wt.HANDLE, ctypes.c_uint64, ctypes.c_void_p, ctypes.c_size_t, ctypes.POINTER(ctypes.c_size_t)
    ]
    kernel32.ReadProcessMemory.restype = wt.BOOL
    kernel32.OpenThread.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    kernel32.OpenThread.restype = wt.HANDLE
    kernel32.SuspendThread.argtypes = [wt.HANDLE]
    kernel32.SuspendThread.restype = wt.DWORD
    kernel32.ResumeThread.argtypes = [wt.HANDLE]
    kernel32.ResumeThread.restype = wt.DWORD
    kernel32.GetThreadContext.argtypes = [wt.HANDLE, ctypes.c_void_p]
    kernel32.GetThreadContext.restype = wt.BOOL
    kernel32.GetThreadTimes.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p]
    kernel32.GetThreadTimes.restype = wt.BOOL
    kernel32.GetThreadDescription.argtypes = [wt.HANDLE, ctypes.POINTER(ctypes.c_wchar_p)]
    kernel32.GetThreadDescription.restype = ctypes.c_long
    kernel32.LocalFree.argtypes = [ctypes.c_void_p]
    kernel32.CloseHandle.argtypes = [wt.HANDLE]
    kernel32.CreateToolhelp32Snapshot.argtypes = [wt.DWORD, wt.DWORD]
    kernel32.CreateToolhelp32Snapshot.restype = wt.HANDLE
    kernel32.Process32FirstW.argtypes = [wt.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32FirstW.restype = wt.BOOL
    kernel32.Process32NextW.argtypes = [wt.HANDLE, ctypes.POINTER(PROCESSENTRY32W)]
    kernel32.Process32NextW.restype = wt.BOOL
    kernel32.Thread32First.argtypes = [wt.HANDLE, ctypes.POINTER(THREADENTRY32)]
    kernel32.Thread32First.restype = wt.BOOL
    kernel32.Thread32Next.argtypes = [wt.HANDLE, ctypes.POINTER(THREADENTRY32)]
    kernel32.Thread32Next.restype = wt.BOOL

    psapi.EnumProcessModulesEx.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD, ctypes.POINTER(wt.DWORD), wt.DWORD]
    psapi.EnumProcessModulesEx.restype = wt.BOOL
    psapi.GetModuleInformation.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.POINTER(MODULEINFO), wt.DWORD]
    psapi.GetModuleInformation.restype = wt.BOOL
    psapi.GetModuleBaseNameW.argtypes = [wt.HANDLE, ctypes.c_uint64, wt.LPWSTR, wt.DWORD]
    psapi.GetModuleBaseNameW.restype = wt.DWORD
    psapi.GetModuleFileNameExW.argtypes = [wt.HANDLE, ctypes.c_uint64, wt.LPWSTR, wt.DWORD]
    psapi.GetModuleFileNameExW.restype = wt.DWORD

    dbghelp.SymSetOptions.argtypes = [wt.DWORD]
    dbghelp.SymInitialize.argtypes = [wt.HANDLE, ctypes.c_char_p, wt.BOOL]
    dbghelp.SymInitialize.restype = wt.BOOL
    dbghelp.SymCleanup.argtypes = [wt.HANDLE]
    dbghelp.StackWalk64.argtypes = [
        wt.DWORD, wt.HANDLE, wt.HANDLE, ctypes.POINTER(STACKFRAME64), ctypes.c_void_p,
        ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_void_p,
    ]
    dbghelp.StackWalk64.restype = wt.BOOL
    dbghelp.SymFunctionTableAccess64.argtypes = [wt.HANDLE, ctypes.c_uint64]
    dbghelp.SymFunctionTableAccess64.restype = ctypes.c_void_p
    dbghelp.SymGetModuleBase64.argtypes = [wt.HANDLE, ctypes.c_uint64]
    dbghelp.SymGetModuleBase64.restype = ctypes.c_uint64
    dbghelp.SymFromAddr.argtypes = [wt.HANDLE, ctypes.c_uint64, ctypes.POINTER(ctypes.c_uint64), ctypes.POINTER(SYMBOL_INFO)]
    dbghelp.SymFromAddr.restype = wt.BOOL


def find_pid(exe_name: str) -> int:
    snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0)
    pe = PROCESSENTRY32W()
    pe.dwSize = ctypes.sizeof(pe)
    pid = 0
    if kernel32.Process32FirstW(snap, ctypes.byref(pe)):
        while True:
            if pe.szExeFile.lower() == exe_name.lower():
                pid = pe.th32ProcessID
                break
            if not kernel32.Process32NextW(snap, ctypes.byref(pe)):
                break
    kernel32.CloseHandle(snap)
    return pid


def list_threads(pid: int) -> list[int]:
    snap = kernel32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    te = THREADENTRY32()
    te.dwSize = ctypes.sizeof(te)
    tids = []
    if kernel32.Thread32First(snap, ctypes.byref(te)):
        while True:
            if te.th32OwnerProcessID == pid:
                tids.append(te.th32ThreadID)
            if not kernel32.Thread32Next(snap, ctypes.byref(te)):
                break
    kernel32.CloseHandle(snap)
    return tids


def ft_ms(ft: FILETIME) -> float:
    return ((ft.dwHighDateTime << 32) | ft.dwLowDateTime) / 10000.0


def get_thread_info(tid: int):
    h = kernel32.OpenThread(THREAD_QUERY_INFORMATION, False, tid)
    if not h:
        return (0.0, 0.0, "")
    c, e, k, u = FILETIME(), FILETIME(), FILETIME(), FILETIME()
    kernel32.GetThreadTimes(h, ctypes.byref(c), ctypes.byref(e), ctypes.byref(k), ctypes.byref(u))
    desc = ctypes.c_wchar_p()
    name = ""
    if kernel32.GetThreadDescription(h, ctypes.byref(desc)) >= 0 and desc.value:
        name = desc.value
        kernel32.LocalFree(desc)
    kernel32.CloseHandle(h)
    return (ft_ms(u), ft_ms(k), name)


def load_map_symbols(map_path: pathlib.Path) -> tuple[list[int], list[str]]:
    """Parse an MSVC / lld-link .map file into sorted (rva, symbol_name) lists."""
    if not map_path.is_file():
        return [], []
    preferred_base = 0
    syms: list[tuple[int, str]] = []
    base_re = re.compile(r"Preferred load address is ([0-9a-fA-F]+)")
    sym_re = re.compile(r"^\s*[0-9a-fA-F]{4}:[0-9a-fA-F]{8}\s+(\S+)\s+([0-9a-fA-F]{8,16})\s")
    with map_path.open("r", encoding="utf-8", errors="ignore") as f:
        for line in f:
            if not preferred_base:
                bm = base_re.search(line)
                if bm:
                    preferred_base = int(bm.group(1), 16)
                    continue
            sm = sym_re.match(line)
            if sm and preferred_base:
                name, addr_s = sm.group(1), sm.group(2)
                addr = int(addr_s, 16)
                if addr >= preferred_base:
                    syms.append((addr - preferred_base, name))
    syms.sort()
    dedup_rvas: list[int] = []
    dedup_names: list[str] = []
    for rva, name in syms:
        if dedup_rvas and dedup_rvas[-1] == rva:
            continue
        dedup_rvas.append(rva)
        dedup_names.append(name)
    return dedup_rvas, dedup_names


def main():
    parser = argparse.ArgumentParser(description="Live Release sampling profiler for nascar09.exe")
    parser.add_argument("--process", default="nascar09.exe")
    parser.add_argument("--duration", type=float, default=15.0)
    parser.add_argument("--interval-ms", type=float, default=5.0)
    parser.add_argument("--top", type=int, default=30)
    parser.add_argument("--max-depth", type=int, default=8)
    parser.add_argument("--map", default="", help="Optional path to nascar09.map")
    args = parser.parse_args()

    setup_prototypes()
    pid = find_pid(args.process)
    if not pid:
        print(f"ERROR: process '{args.process}' not running.", file=sys.stderr)
        return 1

    hproc = kernel32.OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, False, pid)
    if not hproc:
        print(f"ERROR: OpenProcess({pid}) failed: {ctypes.get_last_error()}", file=sys.stderr)
        return 1

    mods_arr = (ctypes.c_uint64 * 512)()
    cb = wt.DWORD()
    psapi.EnumProcessModulesEx(hproc, mods_arr, ctypes.sizeof(mods_arr), ctypes.byref(cb), 0x03)
    mod_list = []
    exe_base = 0
    exe_size = 0
    exe_path = ""
    for i in range(cb.value // 8):
        mi = MODULEINFO()
        psapi.GetModuleInformation(hproc, mods_arr[i], ctypes.byref(mi), ctypes.sizeof(mi))
        buf = ctypes.create_unicode_buffer(260)
        psapi.GetModuleBaseNameW(hproc, mods_arr[i], buf, 260)
        mod_list.append((mi.lpBaseOfDll, mi.lpBaseOfDll + mi.SizeOfImage, buf.value))
        if buf.value.lower() == args.process.lower():
            exe_base = mi.lpBaseOfDll
            exe_size = mi.SizeOfImage
            pbuf = ctypes.create_unicode_buffer(520)
            if psapi.GetModuleFileNameExW(hproc, mods_arr[i], pbuf, 520):
                exe_path = pbuf.value

    if not exe_base:
        print("ERROR: failed to locate main module base.", file=sys.stderr)
        return 1

    map_path = pathlib.Path(args.map) if args.map else (pathlib.Path(exe_path).with_suffix(".map") if exe_path else pathlib.Path())
    map_rvas, map_names = load_map_symbols(map_path) if str(map_path) else ([], [])

    # Read guest function dispatch table
    tbl = (ctypes.c_ubyte * FUNC_TABLE_SIZE)()
    nread = ctypes.c_size_t(0)
    entries = []
    if kernel32.ReadProcessMemory(hproc, FUNC_TABLE_VA, tbl, FUNC_TABLE_SIZE, ctypes.byref(nread)) and nread.value == FUNC_TABLE_SIZE:
        raw = bytes(tbl)
        for off in range(0, len(raw), 8):
            ptr = struct.unpack_from("<Q", raw, off)[0]
            if exe_base <= ptr < exe_base + exe_size:
                entries.append((ptr - exe_base, CODE_BASE + (off // 2)))
        entries.sort()
    rvas = [e[0] for e in entries]
    print(f"Attached to {args.process} PID={pid} base=0x{exe_base:X} mapped_funcs={len(entries)} map_syms={len(map_rvas)}")

    dbghelp.SymSetOptions(0x00000012)
    dbghelp.SymInitialize(hproc, None, True)
    sym_cache: dict[int, str] = {}

    def resolve(addr: int) -> str:
        cached = sym_cache.get(addr)
        if cached is not None:
            return cached
        if exe_base <= addr < exe_base + exe_size and (rvas or map_rvas):
            rva = addr - exe_base
            # Prefer exact linker .map symbol when closer than kPPCFuncMappings entry
            best_dist = 0xFFFFFFFF
            res = f"{args.process}+0x{rva:X}"
            if rvas:
                idx = bisect.bisect_right(rvas, rva) - 1
                if idx >= 0:
                    best_dist = rva - rvas[idx]
                    res = f"sub_{entries[idx][1]:08X}"
            if map_rvas:
                midx = bisect.bisect_right(map_rvas, rva) - 1
                if midx >= 0 and (rva - map_rvas[midx]) < best_dist:
                    res = map_names[midx]
        else:
            res = f"0x{addr:016X}"
            for lo, hi, name in mod_list:
                if lo <= addr < hi:
                    si = SYMBOL_INFO()
                    si.SizeOfStruct = 88
                    si.MaxNameLen = 255
                    disp = ctypes.c_uint64(0)
                    if dbghelp.SymFromAddr(hproc, addr, ctypes.byref(disp), ctypes.byref(si)):
                        res = f"{name}!{si.Name.decode('utf-8', 'ignore')}"
                    else:
                        res = f"{name}+0x{addr - lo:X}"
                    break
        if len(sym_cache) < 200000:
            sym_cache[addr] = res
        return res

    tids = list_threads(pid)
    t_names = {}
    t0 = {}
    for tid in tids:
        u, k, name = get_thread_info(tid)
        t0[tid] = (u, k)
        t_names[tid] = name

    # Pick high-signal threads to sample RIP (plus full stack walk on RenderLoop / SimulationLoop)
    target_tids = []
    target_handles = {}
    for tid in tids:
        nm = t_names[tid]
        if any(tag in nm for tag in ("RenderLoop", "SimulationLoop", "Job Manager", "RWAudioCore", "GPU Commands", "UIDelayLoop")):
            h = kernel32.OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, False, tid)
            if h:
                target_tids.append(tid)
                target_handles[tid] = h

    excl_by_thread: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
    incl_by_thread: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
    excl_all = collections.Counter()
    samples_by_thread = collections.Counter()

    print(f"Sampling {len(target_tids)} threads for {args.duration:.1f}s @ {args.interval_ms:.1f}ms...")
    t_start = time.perf_counter()
    interval_s = args.interval_ms / 1000.0
    n_iters = 0

    while (time.perf_counter() - t_start) < args.duration:
        n_iters += 1
        for tid in target_tids:
            nm = t_names[tid]
            group = nm.split(" (")[0]
            walk_stack = group in ("RenderLoop", "SimulationLoop")
            h = target_handles[tid]
            if kernel32.SuspendThread(h) == 0xFFFFFFFF:
                continue
            ctx = CONTEXT64()
            ctx.ContextFlags = CONTEXT_FULL
            ok = kernel32.GetThreadContext(h, ctypes.byref(ctx))
            stack_pcs = []
            if ok:
                stack_pcs.append(ctx.Rip)
                if walk_stack:
                    sf = STACKFRAME64()
                    sf.AddrPC.Offset = ctx.Rip
                    sf.AddrPC.Mode = 3
                    sf.AddrFrame.Offset = ctx.Rbp
                    sf.AddrFrame.Mode = 3
                    sf.AddrStack.Offset = ctx.Rsp
                    sf.AddrStack.Mode = 3
                    for _ in range(args.max_depth):
                        if not dbghelp.StackWalk64(
                            0x8664, hproc, h, ctypes.byref(sf), ctypes.byref(ctx), None,
                            dbghelp.SymFunctionTableAccess64, dbghelp.SymGetModuleBase64, None,
                        ):
                            break
                        pc = sf.AddrPC.Offset
                        if pc == 0:
                            break
                        if pc != stack_pcs[-1]:
                            stack_pcs.append(pc)
            kernel32.ResumeThread(h)

            if stack_pcs:
                samples_by_thread[group] += 1
                top_sym = resolve(stack_pcs[0])
                excl_by_thread[group][top_sym] += 1
                excl_all[top_sym] += 1
                if walk_stack:
                    seen = set()
                    for pc in stack_pcs:
                        s = resolve(pc)
                        if s not in seen:
                            seen.add(s)
                            incl_by_thread[group][s] += 1
        time.sleep(interval_s)

    wall_ms = (time.perf_counter() - t_start) * 1000.0
    for h in target_handles.values():
        kernel32.CloseHandle(h)

    # Final CPU deltas
    rows = []
    for tid in tids:
        u1, k1, nm = get_thread_info(tid)
        u0, k0 = t0.get(tid, (u1, k1))
        du, dk = u1 - u0, k1 - k0
        dtot = du + dk
        if dtot > 0 or nm:
            rows.append((dtot, du, dk, u1 + k1, tid, nm))
    rows.sort(reverse=True)

    print(f"\n=== PER-THREAD CPU ({wall_ms:.0f} ms wall, {n_iters} sweeps) ===")
    total_cpu_pct = 0.0
    for dtot, du, dk, tot, tid, nm in rows[:20]:
        pct = (dtot / wall_ms) * 100.0
        total_cpu_pct += pct
        print(f"  {pct:6.1f}%  (u={du:6.0f}ms k={dk:5.0f}ms)  TID={tid:<6} {nm or '<unnamed>'}")
    print(f"  ------  Total top-20 = {total_cpu_pct:.1f}% of 1 core ({total_cpu_pct / 4.0:.1f}% of 4 logical)")

    def print_top(title: str, counter: collections.Counter, denom: int):
        if denom == 0 or not counter:
            return
        print(f"\n=== {title} (n={denom}) ===")
        for sym, cnt in counter.most_common(args.top):
            print(f"  {100.0 * cnt / denom:6.2f}%  ({cnt:4d})  {sym}")

    for grp in ("RenderLoop", "SimulationLoop", "GPU Commands", "RWAudioCore Dac"):
        print_top(f"EXCLUSIVE: {grp}", excl_by_thread[grp], samples_by_thread[grp])
    for grp in ("RenderLoop", "SimulationLoop"):
        print_top(f"INCLUSIVE: {grp}", incl_by_thread[grp], samples_by_thread[grp])
    print_top("EXCLUSIVE: ALL SAMPLED THREADS", excl_all, sum(samples_by_thread.values()))

    dbghelp.SymCleanup(hproc)
    kernel32.CloseHandle(hproc)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
