#!/usr/bin/env python3
"""Fast binary indexer & query CLI for generated/default/nascar09_recomp.*.cpp.

Builds a cached pickle index in H:\\recomp\\n09_rexglue\\tmp\\gen_index.pkl (~30 s once)
so subsequent lookups (callers, callees, imports, r3 offsets, condensed PPC dumps) run in <0.3 s.
"""
import argparse, glob, os, pickle, re, sys, time

GEN_DIR = os.path.join('generated', 'default')
DEFAULT_IDX = r'H:\recomp\n09_rexglue\tmp\gen_index.pkl'

RE_FUNC = re.compile(r'^DEFINE_REX_FUNC\(sub_([0-9A-Fa-f]{8})\)')
RE_SUB  = re.compile(r'\bsub_([0-9A-Fa-f]{8})\(ctx,')
RE_IMP  = re.compile(r'\b__imp__([A-Za-z0-9_]+)\(ctx,')
RE_CMT  = re.compile(r'^\s*//\s*(.+)$')
RE_ST   = re.compile(r'^(st[wdhb]u?|stf[sd]u?)\s+\w+,\s*(-?\d+)\(r(\d+)\)')
RE_LD   = re.compile(r'^(l[wdhb]z?u?|lf[sd]u?|lha)\s+\w+,\s*(-?\d+)\(r(\d+)\)')
RE_LIS  = re.compile(r'^lis\s+r(\d+),\s*(-?\d+)')
RE_ADDO = re.compile(r'^(addi|ori|lwz|lhz|lbz)\s+r(\d+),\s*(?:r(\d+),\s*(-?\d+)|(-?\d+)\(r(\d+)\))')


def parse_addr(s: str) -> int:
    return int(s.strip().lower().removeprefix('sub_').removeprefix('0x'), 16)


def build_index(idx_path: str) -> None:
    t0 = time.time()
    files = sorted(glob.glob(os.path.join(GEN_DIR, 'nascar09_recomp.*.cpp')))
    if not files:
        sys.exit(f'No generated files found in {GEN_DIR}')
    funcs = {}
    for fp in files:
        bn = os.path.basename(fp)
        cur = None
        with open(fp, 'r', encoding='utf-8', errors='ignore') as f:
            for ln, line in enumerate(f, 1):
                m = RE_FUNC.match(line)
                if m:
                    addr = int(m.group(1), 16)
                    cur = {
                        'addr': addr, 'file': bn, 'start': ln, 'end': ln,
                        'insns': 0, 'callees': set(), 'imports': set(),
                        'indirect': 0, 'st_r3': set(), 'ld_r3': set(),
                        'st_any': set(), 'ld_any': set(),
                        'lis_vals': {}, 'sym_addrs': set(), 'r3_alias': {3},
                        'uses_f1': False, 'dirty_bits': set(),
                    }
                    funcs[addr] = cur
                    continue
                if cur is None:
                    continue
                if line.startswith('}'):
                    cur['end'] = ln
                    for k in ('callees', 'imports', 'st_r3', 'ld_r3', 'st_any', 'ld_any', 'sym_addrs', 'dirty_bits'):
                        cur[k] = sorted(cur[k])
                    del cur['lis_vals']
                    del cur['r3_alias']
                    cur = None
                    continue
                if 'REX_CALL_INDIRECT' in line or '// bctrl' in line or '// bctr' in line:
                    cur['indirect'] += 1
                for cm in RE_SUB.finditer(line):
                    ca = int(cm.group(1), 16)
                    if ca != cur['addr']:
                        cur['callees'].add(ca)
                for im in RE_IMP.finditer(line):
                    cur['imports'].add(im.group(1))
                mc = RE_CMT.match(line)
                if not mc:
                    continue
                ins = mc.group(1).strip()
                cur['insns'] += 1
                if ' f1,' in ins or ins.endswith(' f1') or ', f1)' in ins:
                    cur['uses_f1'] = True
                if ins.startswith('mr '):
                    parts = ins[3:].split(',')
                    if len(parts) == 2 and parts[0].strip().startswith('r') and parts[1].strip().startswith('r'):
                        try:
                            di, si = int(parts[0].strip()[1:]), int(parts[1].strip()[1:])
                            if si in cur['r3_alias']:
                                cur['r3_alias'].add(di)
                            else:
                                cur['r3_alias'].discard(di)
                        except ValueError:
                            pass
                ms = RE_ST.match(ins)
                if ms:
                    off, reg = int(ms.group(2)), int(ms.group(3))
                    if reg != 1:
                        cur['st_any'].add(off)
                    if reg in cur['r3_alias']:
                        cur['st_r3'].add(off)
                        if ms.group(1) == 'std' and off in (0, 8, 16, 24, 32, 40):
                            cur['dirty_bits'].add(off)
                ml = RE_LD.match(ins)
                if ml:
                    off, reg = int(ml.group(2)), int(ml.group(3))
                    if reg != 1:
                        cur['ld_any'].add(off)
                    if reg in cur['r3_alias']:
                        cur['ld_r3'].add(off)
                mlis = RE_LIS.match(ins)
                if mlis:
                    cur['lis_vals'][int(mlis.group(1))] = (int(mlis.group(2)) & 0xFFFF) << 16
                else:
                    mao = RE_ADDO.match(ins)
                    if mao:
                        op = mao.group(1)
                        sr, lo = (int(mao.group(3)), int(mao.group(4))) if mao.group(3) else (int(mao.group(6)), int(mao.group(5)))
                        if sr in cur['lis_vals']:
                            hi = cur['lis_vals'][sr]
                            val = ((hi + lo) & 0xFFFFFFFF) if op != 'ori' else (hi | (lo & 0xFFFF))
                            if 0x82000000 <= val <= 0x84000000:
                                cur['sym_addrs'].add(val)

    callers = {a: [] for a in funcs}
    for a, fi in funcs.items():
        for c in fi['callees']:
            if c in callers:
                callers[c].append(a)
    for a in callers:
        callers[a].sort()

    os.makedirs(os.path.dirname(idx_path), exist_ok=True)
    with open(idx_path, 'wb') as f:
        pickle.dump({'funcs': funcs, 'callers': callers}, f, protocol=pickle.HIGHEST_PROTOCOL)
    print(f'Indexed {len(funcs)} functions from {len(files)} files in {time.time()-t0:.2f}s -> {idx_path}')


def load_index(idx_path: str):
    if not os.path.exists(idx_path):
        sys.exit(f'Index not found at {idx_path}; run: python scripts/gen_index.py build')
    with open(idx_path, 'rb') as f:
        d = pickle.load(f)
    return d['funcs'], d['callers']


def dump_func(funcs, addr: int, max_lines: int) -> None:
    fi = funcs.get(addr)
    if not fi:
        sys.exit(f'Function sub_{addr:08X} not found')
    fp = os.path.join(GEN_DIR, fi['file'])
    print(f'=== sub_{addr:08X} ({fi["file"]}:{fi["start"]}-{fi["end"]}, {fi["insns"]} insns) ===')
    out = []
    with open(fp, 'r', encoding='utf-8', errors='ignore') as f:
        for ln, line in enumerate(f, 1):
            if ln < fi['start']:
                continue
            if ln > fi['end']:
                break
            mc = RE_CMT.match(line)
            if mc:
                out.append('  ' + mc.group(1).strip())
            elif ('sub_' in line or '__imp__' in line or 'REX_CALL_INDIRECT' in line) and not line.startswith('DEFINE_REX_FUNC'):
                mm = re.search(r'(sub_[0-9A-Fa-f]{8}|__imp__\w+|REX_CALL_INDIRECT\w*)', line)
                if mm:
                    out.append('    -> ' + mm.group(1))
    for l in out[:max_lines]:
        print(l)
    if len(out) > max_lines:
        print(f'  ... ({len(out)-max_lines} more lines)')


def main() -> None:
    ap = argparse.ArgumentParser(description='Index and query recompiled PPC functions.')
    ap.add_argument('--index', default=DEFAULT_IDX, help='Path to pickle index')
    sub = ap.add_subparsers(dest='cmd', required=True)
    sub.add_parser('build')
    for name in ('info', 'callers', 'callees'):
        p = sub.add_parser(name)
        p.add_argument('addr')
    p_imp = sub.add_parser('import')
    p_imp.add_argument('pattern')
    p_off = sub.add_parser('offset')
    p_off.add_argument('offset', type=lambda s: int(s, 0))
    p_off.add_argument('--lo', default='0x82000000')
    p_off.add_argument('--hi', default='0x84000000')
    p_dmp = sub.add_parser('dump')
    p_dmp.add_argument('addr')
    p_dmp.add_argument('--max', type=int, default=120)

    args = ap.parse_args()
    if args.cmd == 'build':
        build_index(args.index)
        return
    funcs, callers = load_index(args.index)
    if args.cmd == 'info':
        a = parse_addr(args.addr)
        fi = funcs.get(a)
        if not fi:
            sys.exit(f'Not found: sub_{a:08X}')
        print(f'sub_{a:08X} ({fi["file"]}:{fi["start"]}-{fi["end"]}, {fi["insns"]} insns, f1={fi["uses_f1"]}, ind={fi["indirect"]})')
        print(f'  callers ({len(callers[a])}): {[f"0x{x:08X}" for x in callers[a][:16]]}')
        print(f'  callees ({len(fi["callees"])}): {[f"0x{x:08X}" for x in fi["callees"][:16]]}')
        print(f'  imports: {fi["imports"]}')
        print(f'  dirty: {fi["dirty_bits"]}  st_r3: {fi["st_r3"][:12]}  ld_r3: {fi["ld_r3"][:12]}')
    elif args.cmd == 'callers':
        a = parse_addr(args.addr)
        for c in callers.get(a, []):
            print(f'sub_{c:08X}')
    elif args.cmd == 'callees':
        a = parse_addr(args.addr)
        for c in funcs.get(a, {}).get('callees', []):
            print(f'sub_{c:08X}')
    elif args.cmd == 'import':
        rx = re.compile(args.pattern, re.I)
        for a in sorted(funcs):
            hits = [i for i in funcs[a]['imports'] if rx.search(i)]
            if hits:
                print(f'sub_{a:08X}\t{",".join(hits)}')
    elif args.cmd == 'offset':
        lo, hi = parse_addr(args.lo), parse_addr(args.hi)
        for a in sorted(funcs):
            if lo <= a < hi:
                fi = funcs[a]
                w = args.offset in fi['st_r3']
                r = args.offset in fi['ld_r3']
                if w or r:
                    print(f'sub_{a:08X}\t{"W" if w else ""}{"R" if r else ""}\tins={fi["insns"]}')
    elif args.cmd == 'dump':
        dump_func(funcs, parse_addr(args.addr), args.max)


if __name__ == '__main__':
    main()
