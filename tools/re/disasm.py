# dis.py <exe> <rva> [count]: disassemble from an RVA, naming string and call targets.
import sys, pefile, capstone
pe = pefile.PE(sys.argv[1], fast_load=True); data = open(sys.argv[1], 'rb').read()
rva = int(sys.argv[2], 16); n = int(sys.argv[3]) if len(sys.argv) > 3 else 120
off = pe.get_offset_from_rva(rva)
md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64); md.detail = False
def sat(r):
    try:
        o = pe.get_offset_from_rva(r); e = data.find(b'\0', o, o + 120); s = data[o:e]
        if len(s) >= 4 and all(32 <= c < 127 for c in s): return repr(s.decode())[:90]
    except Exception: pass
    return ''
for i, ins in enumerate(md.disasm(data[off:off + 6000], rva)):
    if i >= n: break
    note = ''
    if 'rip +' in ins.op_str or 'rip -' in ins.op_str:
        import re
        m = re.search(r'rip ([+-]) (0x[0-9a-f]+)', ins.op_str)
        t = ins.address + ins.size + (int(m.group(2), 16) * (1 if m.group(1) == '+' else -1))
        note = f'  ; {t:#x} {sat(t)}'
    print(f'{ins.address:#x}: {ins.mnemonic} {ins.op_str}{note}')
    if ins.mnemonic == 'int3': break
