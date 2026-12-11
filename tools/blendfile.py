"""Minimal .blend (old 12-byte header, 64-bit LE) reader: SDNA + blocks + struct field access."""
import struct, sys

class Blend:
    def __init__(self, path):
        d = open(path, 'rb').read()
        self.d = d
        assert d[:7] == b'BLENDER' and d[7:8] == b'-' and d[8:9] == b'v'
        off = 12
        self.blocks = []
        self.byptr = {}
        while off < len(d):
            code = d[off:off+4]
            ln, = struct.unpack_from('<i', d, off+4)
            ptr, = struct.unpack_from('<Q', d, off+8)
            sdna, cnt = struct.unpack_from('<ii', d, off+16)
            b = (code, ln, ptr, sdna, cnt, off+24)
            self.blocks.append(b)
            if ptr: self.byptr[ptr] = b
            off += 24 + ln
            if code == b'ENDB': break
        self.parse_sdna()

    def parse_sdna(self):
        b = [x for x in self.blocks if x[0] == b'DNA1'][0]
        d = self.d; o = b[5]
        assert d[o:o+4] == b'SDNA'; o += 4
        base = b[5]
        def sect(o, tag):
            o = base + (((o - base) + 3) & ~3)
            assert d[o:o+4] == tag, (d[o:o+4], tag)
            return o + 4
        o = sect(o, b'NAME'); n, = struct.unpack_from('<i', d, o); o += 4
        names = []
        for _ in range(n):
            e = d.index(b'\0', o); names.append(d[o:e].decode()); o = e + 1
        o = sect(o, b'TYPE'); n, = struct.unpack_from('<i', d, o); o += 4
        types = []
        for _ in range(n):
            e = d.index(b'\0', o); types.append(d[o:e].decode()); o = e + 1
        o = sect(o, b'TLEN'); tlen = list(struct.unpack_from('<%dh' % n, d, o)); o += 2 * n
        o = sect(o, b'STRC'); ns, = struct.unpack_from('<i', d, o); o += 4
        structs = []
        for _ in range(ns):
            t, nf = struct.unpack_from('<hh', d, o); o += 4
            fields = []
            for _ in range(nf):
                ft, fn = struct.unpack_from('<hh', d, o); o += 4
                fields.append((types[ft], names[fn]))
            structs.append((types[t], fields))
        self.names, self.types, self.tlen, self.structs = names, types, tlen, structs
        self.sidx = {s[0]: i for i, s in enumerate(structs)}
        # field layouts
        self.layout = {}
        for sname, fields in structs:
            off = 0; lay = {}
            for ft, fn in fields:
                size = self.field_size(ft, fn)
                base = fn.strip('*').split('[')[0].replace('(', '').replace(')', '')
                lay[base] = (off, ft, fn)
                off += size
            self.layout[sname] = lay

    def field_size(self, ft, fn):
        if fn.startswith('*') or fn.startswith('(*'):
            base = 8
        else:
            base = self.tlen[self.types.index(ft)]
        mult = 1
        import re
        for m in re.findall(r'\[(\d+)\]', fn): mult *= int(m)
        return base * mult

    def stype(self, b): return self.structs[b[3]][0]

    def get(self, sname, off, field):
        o, ft, fn = self.layout[sname][field]
        o += off
        d = self.d
        if fn.startswith('*') or fn.startswith('(*'):
            return struct.unpack_from('<Q', d, o)[0]
        fmt = {'int': 'i', 'short': 'h', 'char': 'b', 'float': 'f', 'double': 'd', 'uchar': 'B', 'int64_t': 'q', 'uint64_t': 'Q', 'uint': 'I', 'ushort': 'H', 'int8_t': 'b', 'uint8_t': 'B', 'int32_t': 'i', 'uint32_t': 'I', 'int16_t': 'h', 'uint16_t': 'H'}.get(ft)
        import re
        dims = [int(x) for x in re.findall(r'\[(\d+)\]', fn)]
        if ft == 'char' and dims:
            raw = d[o:o + dims[-1] if len(dims) == 1 else o]
            return raw.split(b'\0')[0].decode('latin1')
        if fmt is None:
            return o   # nested struct: return absolute offset
        n = 1
        for x in dims: n *= x
        v = struct.unpack_from('<%d%s' % (n, fmt), d, o)
        return v[0] if n == 1 else list(v)

    def blk(self, ptr): return self.byptr.get(ptr)

if __name__ == '__main__':
    B = Blend(sys.argv[1])
    from collections import Counter
    c = Counter((b[0], B.stype(b)) for b in B.blocks)
    for k, v in sorted(c.items(), key=lambda x: -x[1])[:40]: print(k, v)
