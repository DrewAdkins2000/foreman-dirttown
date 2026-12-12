# xref.py <exe> <string...>: functions that load the address of each string (lea reg,[rip+x]).
import sys, pefile, re, struct
pe = pefile.PE(sys.argv[1], fast_load=True)
data = open(sys.argv[1], 'rb').read()
base = pe.OPTIONAL_HEADER.ImageBase
text = [s for s in pe.sections if s.Name.startswith(b'.text')][0]
tdat = data[text.PointerToRawData:text.PointerToRawData + text.SizeOfRawData]
tva = text.VirtualAddress
def off2rva(o):
    for s in pe.sections:
        if s.PointerToRawData <= o < s.PointerToRawData + s.SizeOfRawData: return o - s.PointerToRawData + s.VirtualAddress
# index all lea r64,[rip+disp32]: 48/4C 8D modrm(00 reg 101) disp32
leas = {}
for m in re.finditer(rb'[\x48\x4c]\x8d[\x05\x0d\x15\x1d\x25\x2d\x35\x3d]', tdat):
    i = m.start()
    disp = struct.unpack_from('<i', tdat, i + 3)[0]
    tgt = tva + i + 7 + disp
    leas.setdefault(tgt, []).append(tva + i)
# function starts from .pdata
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
funcs = sorted((e.struct.BeginAddress, e.struct.EndAddress) for e in pe.DIRECTORY_ENTRY_EXCEPTION)
import bisect
starts = [f[0] for f in funcs]
def func_of(rva):
    k = bisect.bisect_right(starts, rva) - 1
    return funcs[k] if k >= 0 and funcs[k][0] <= rva < funcs[k][1] else None
for s in sys.argv[2:]:
    o = data.find(s.encode())
    if o < 0: print(s, 'not found'); continue
    r = off2rva(o)
    refs = leas.get(r, [])
    print(f'{s!r} rva {r:#x}: {len(refs)} ref(s)')
    for x in refs: print(f'   at {x:#x} in function {func_of(x) and hex(func_of(x)[0])}..{func_of(x) and hex(func_of(x)[1])}')
