"""Mach-O reader for the DDR S program (32-bit ARM, iPhone OS 2 era).

Reads only what the translator and the loader need: segments and sections, the symbol table
(the program still has its debug names, so every function is named), and the indirect-symbol
table that says which Apple / libc function each import stub and pointer slot stands for.
Nothing here is specific to DDR S except where noted.
"""
import struct

LC_SEGMENT, LC_SYMTAB, LC_DYSYMTAB = 0x1, 0x2, 0xB
INDIRECT_SYMBOL_LOCAL, INDIRECT_SYMBOL_ABS = 0x80000000, 0x40000000


class Section:
    def __init__(self, seg, name, addr, size, off, flags, r1, r2):
        self.seg, self.name, self.addr, self.size, self.off = seg, name, addr, size, off
        self.flags, self.r1, self.r2 = flags, r1, r2

    def __repr__(self):
        return f"{self.seg},{self.name} {self.addr:#x}+{self.size:#x}"


class MachO:
    def __init__(self, data):
        self.d = d = data
        magic, cpu, sub, ftype, ncmds, sizecmds, flags = struct.unpack_from('<7I', d, 0)
        if magic != 0xFEEDFACE:
            raise ValueError('not a 32-bit little-endian Mach-O (fat files: pick the arm slice first)')
        self.cpu, self.sub = cpu, sub
        self.segments, self.sections = [], []
        self.symbols = []            # (name, value, type, sect)
        self.indirect = []
        p = 28
        for _ in range(ncmds):
            cmd, cs = struct.unpack_from('<II', d, p)
            if cmd == LC_SEGMENT:
                name = d[p + 8:p + 24].rstrip(b'\0').decode()
                vm, vs, fo, fs, maxp, initp, nsects, fl = struct.unpack_from('<8I', d, p + 24)
                self.segments.append((name, vm, vs, fo, fs))
                q = p + 56
                for _ in range(nsects):
                    sn = d[q:q + 16].rstrip(b'\0').decode()
                    addr, size, off, al, reloff, nreloc, flags, r1, r2 = struct.unpack_from('<9I', d, q + 32)
                    self.sections.append(Section(name, sn, addr, size, off, flags, r1, r2))
                    q += 68
            elif cmd == LC_SYMTAB:
                symoff, nsyms, stroff, strsize = struct.unpack_from('<4I', d, p + 8)
                for i in range(nsyms):
                    strx, ntype, nsect, ndesc, nvalue = struct.unpack_from('<IBBhI', d, symoff + 12 * i)
                    e = d.index(b'\0', stroff + strx)
                    self.symbols.append((d[stroff + strx:e].decode('latin-1'), nvalue, ntype, nsect))
            elif cmd == LC_DYSYMTAB:
                v = struct.unpack_from('<18I', d, p + 8)
                indoff, nind = v[12], v[13]
                self.indirect = list(struct.unpack_from('<%dI' % nind, d, indoff))
                self.extreloff, self.nextrel = v[14], v[15]
            p += cs

    # -- memory image --------------------------------------------------------------------
    def section(self, seg, name):
        for s in self.sections:
            if s.seg == seg and s.name == name:
                return s
        return None

    def read(self, addr, n):
        """bytes at a virtual address (from the file; zero-fill sections read as zeros)"""
        for (name, vm, vs, fo, fs) in self.segments:
            if vm <= addr < vm + vs:
                o = addr - vm
                if o >= fs:
                    return bytes(n)
                return self.d[fo + o:fo + min(o + n, fs)].ljust(n, b'\0')
        raise KeyError(hex(addr))

    def u32(self, addr):
        return struct.unpack('<I', self.read(addr, 4))[0]

    # -- imports ---------------------------------------------------------------------------
    def imports(self):
        """{address: name} for import stubs (__symbol_stub4) and pointer slots (__la/__nl_symbol_ptr)."""
        out = {}
        for s in self.sections:
            kind = s.flags & 0xFF
            if kind == 8:              # S_SYMBOL_STUBS
                step = s.r2
            elif kind in (6, 7):       # S_NON_LAZY_SYMBOL_POINTERS, S_LAZY_SYMBOL_POINTERS
                step = 4
            else:
                continue
            for i in range(s.size // step):
                idx = self.indirect[s.r1 + i]
                if idx & (INDIRECT_SYMBOL_LOCAL | INDIRECT_SYMBOL_ABS):
                    continue
                out[s.addr + i * step] = self.symbols[idx][0]
        return out

    def ext_relocs(self):
        """[(address, symbol name)]: pointers in the data that the loader must point at an
        imported symbol (Objective-C classes, constant-string class, empty cache/vtable ...)"""
        out = []
        for i in range(self.nextrel):
            addr, info = struct.unpack_from('<iI', self.d, self.extreloff + 8 * i)
            symnum, ext, length = info & 0xFFFFFF, (info >> 27) & 1, (info >> 25) & 3
            if not ext or length != 2:
                raise ValueError('unexpected relocation %x %x' % (addr, info))
            out.append((addr & 0xFFFFFFFF, self.symbols[symnum][0]))
        return out

    def stub_section(self):
        for s in self.sections:
            if s.flags & 0xFF == 8:
                return s
        return None

    # -- functions -------------------------------------------------------------------------
    def functions(self):
        """sorted [(address, name)] of the code in __text: debug (stabs N_FUN) and normal symbols."""
        text = self.section('__TEXT', '__text')
        found = {}
        for (name, val, ntype, nsect) in self.symbols:
            if not (text.addr <= val < text.addr + text.size):
                continue
            if ntype == 0x24 and name:           # N_FUN with a name: a function start
                found.setdefault(val, name)
            elif not (ntype & 0xE0) and (ntype & 0x0E) == 0x0E and name:   # N_SECT
                found.setdefault(val, name)
        return sorted(found.items())
