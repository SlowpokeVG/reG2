#!/usr/bin/env python3
# Reads a PS Vita core dump (ux0:data/*.psp2dmp, a gzipped ELF core) against the game's ELF (build_vita/gta2): the
# threads, the crashed one's registers and the code addresses on its stack, with addr2line (VitaSDK's, in $VITASDK).
# usage: parse_core.py <core.psp2dmp> <build_vita/gta2> [stack words to scan, 64]
import gzip, os, struct, subprocess, sys

core = gzip.open(sys.argv[1], 'rb').read()
elf_path = sys.argv[2]
nstack = int(sys.argv[3]) if len(sys.argv) > 3 else 64

def u16(d, o): return struct.unpack_from('<H', d, o)[0]
def u32(d, o): return struct.unpack_from('<I', d, o)[0]
def cstr(d, o):
    e = d.find(b'\0', o)
    return d[o:e].decode('latin-1')

# ELF32 program headers
phoff, = struct.unpack_from('<I', core, 0x1C)
phentsize, phnum = struct.unpack_from('<HH', core, 0x2A)
notes = {}
loads = []
for i in range(phnum):
    p_type, p_offset, p_vaddr, p_paddr, p_filesz, p_memsz, p_flags, p_align = struct.unpack_from('<8I', core, phoff + i * phentsize)
    if p_type == 4:  # PT_NOTE
        o = p_offset
        end = p_offset + p_filesz
        while o + 12 <= end:
            namesz, descsz, ntype = struct.unpack_from('<3I', core, o)
            o += 12
            name = core[o:o + namesz].rstrip(b'\0').decode('latin-1')
            o += (namesz + 3) & ~3
            notes[name] = core[o:o + descsz]
            o += (descsz + 3) & ~3
    elif p_type == 1:
        loads.append((p_vaddr, core[p_offset:p_offset + p_filesz]))

def read(addr, size):
    for va, data in loads:
        if va <= addr < va + len(data):
            return data[addr - va:addr - va + size]
    return None

# modules
modules = []
d = notes['MODULE_INFO']
off = 8
for _ in range(u32(d, 4)):
    head = d[off:off + 0x50]
    name = cstr(head, 0x24)
    nseg = u32(head, 0x4C)
    off += 0x50
    segs = []
    for s in range(nseg):
        sd = d[off + 0x14 * s:off + 0x14 * (s + 1)]
        segs.append((s + 1, u32(sd, 8), u32(sd, 12), u32(sd, 4)))
    off += nseg * 0x14 + 0x10
    modules.append((name, segs))

# the game's module, which addr2line reads: its name is the ELF's (vita-elf-create -n), else eboot.bin
game_rx = None
for name, segs in modules:
    if name.endswith('.elf') or name in (os.path.basename(elf_path), 'eboot.bin'):
        game_rx = (name, segs)

elf_rx_vaddr = 0x81000000  # the ELF's code segment, which the module's first segment is a relocated copy of

def a2l(addrs):
    if not addrs:
        return {}
    out = subprocess.run([os.path.join(os.environ.get('VITASDK', '/usr/local/vitasdk'), 'bin', 'arm-vita-eabi-addr2line'), '-e', elf_path, '-f', '-p', '-C', '-i'] +
                         ['0x%x' % a for a in addrs], capture_output=True, text=True).stdout
    return out

def locate(v):
    for name, segs in modules:
        for num, start, size, attr in segs:
            if start <= v < start + size:
                return name, num, v - start
    return None

def describe(v):
    loc = locate(v)
    if not loc:
        return '0x%08x' % v
    name, num, off = loc
    s = '0x%08x (%s@%d+0x%x)' % (v, name, num, off)
    if game_rx and name == game_rx[0] and num == 1:
        s += ' => ' + a2l([elf_rx_vaddr + (off & ~1)]).strip().replace('\n', ' | ')
    return s

stop = {0: 'none', 0x30002: 'undefined instruction', 0x30003: 'prefetch abort', 0x30004: 'data abort', 0x60080: 'division by zero'}

print('=== MODULES ===')
for name, segs in modules:
    print(name, ' '.join('%d:%08x+%x' % (n, s, z) for n, s, z, a in segs))

threads = {}
d = notes['THREAD_INFO']
off = 8
for _ in range(u32(d, 4)):
    sz = u32(d, off)
    t = d[off:off + sz]
    threads[u32(t, 4)] = dict(name=cstr(t, 8), stop=u32(t, 0x74), status=u16(t, 0x30), pc=u32(t, 0x9C))
    off += sz
d = notes['THREAD_REG_INFO']
off = 8
for _ in range(u32(d, 4)):
    sz = u32(d, off)
    r = d[off:off + sz]
    tid = u32(r, 4)
    if tid in threads:
        threads[tid]['regs'] = [u32(r, 8 + 4 * i) for i in range(16)]
    off += sz

print('\n=== THREADS ===')
for tid, t in threads.items():
    print('%-32s id=%x stop=%x(%s) status=%x pc=%s' % (t['name'], tid, t['stop'], stop.get(t['stop'], '?'), t['status'], describe(t['pc'])))

for tid, t in threads.items():
    if t['stop'] == 0:
        continue
    print('\n=== CRASHED: %s (%s) ===' % (t['name'], stop.get(t['stop'], hex(t['stop']))))
    regs = t.get('regs', [0] * 16)
    for i in range(16):
        n = {13: 'SP', 14: 'LR', 15: 'PC'}.get(i, 'R%d' % i)
        print('  %-3s %s' % (n, describe(regs[i]) if i >= 13 or locate(regs[i]) else '0x%08x' % regs[i]))
    print('  PC(thread) %s' % describe(t['pc']))
    sp = regs[13]
    print('  stack words that point into code:')
    for k in range(nstack):
        w = read(sp + 4 * k, 4)
        if not w:
            break
        v = u32(w, 0)
        loc = locate(v)
        if loc and loc[1] == 1:  # a module's code segment: a return address, or a pointer into its code
            print('   sp+0x%03x: %s' % (4 * k, describe(v)))
