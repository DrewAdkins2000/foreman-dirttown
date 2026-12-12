# callers.py <exe> <rva>: direct calls (E8 rel32) to a function, with the function each sits in.
import sys, pefile, re, struct, bisect
pe = pefile.PE(sys.argv[1], fast_load=True); data = open(sys.argv[1], 'rb').read()
t = int(sys.argv[2], 16)
text = [s for s in pe.sections if s.Name.startswith(b'.text')][0]
td = data[text.PointerToRawData:text.PointerToRawData + text.SizeOfRawData]; tva = text.VirtualAddress
pe.parse_data_directories(directories=[pefile.DIRECTORY_ENTRY['IMAGE_DIRECTORY_ENTRY_EXCEPTION']])
funcs = sorted((e.struct.BeginAddress, e.struct.EndAddress) for e in pe.DIRECTORY_ENTRY_EXCEPTION); st = [f[0] for f in funcs]
for i in range(len(td) - 5):
    if td[i] == 0xE8 and tva + i + 5 + struct.unpack_from('<i', td, i + 1)[0] == t:
        a = tva + i; k = bisect.bisect_right(st, a) - 1
        print(f'call at {a:#x} in {funcs[k][0]:#x}..{funcs[k][1]:#x}')
