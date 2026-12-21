"""Read-only access to SCS HashFS v2 archives (.scs) by path: CityHash64 v1.0.3 of the path, then the entry and
metadata tables. Standard library only. Used by gen_roadtrip_mod.py."""
import struct
import zlib

M = (1 << 64) - 1
k0, k1, k2 = 0xc3a5c85c97cb3127, 0xb492b66fbe98f273, 0x9ae16a3b2f90404f
kMul = 0x9ddfea08eb382d69


def f64(s, i): return struct.unpack_from('<Q', s, i)[0]
def f32(s, i): return struct.unpack_from('<I', s, i)[0]
def rot(v, n): return v if n == 0 else ((v >> n) | (v << (64 - n))) & M
def smix(v): return v ^ (v >> 47)
def bswap(v): return int.from_bytes(v.to_bytes(8, 'little'), 'big')


def h16(u, v, mul=kMul):
    a = ((u ^ v) * mul) & M
    a ^= a >> 47
    b = ((v ^ a) * mul) & M
    b ^= b >> 47
    return (b * mul) & M


k3 = 0xc949d7c7509e6557


# CityHash 1.0.3 (the version HashFS uses): short-string paths differ from 1.1.
def len0to16(s):
    n = len(s)
    if n > 8:
        a = f64(s, 0)
        b = f64(s, n - 8)
        return h16(a, rot((b + n) & M, n)) ^ b
    if n >= 4:
        a = f32(s, 0)
        return h16((n + (a << 3)) & M, f32(s, n - 4))
    if n > 0:
        a, b, c = s[0], s[n >> 1], s[n - 1]
        y = (a + (b << 8)) & 0xFFFFFFFF
        z = (n + (c << 2)) & 0xFFFFFFFF
        return (smix(((y * k2) ^ (z * k3)) & M) * k2) & M
    return k2


def len17to32(s):
    n = len(s)
    a = (f64(s, 0) * k1) & M
    b = f64(s, 8)
    c = (f64(s, n - 8) * k2) & M
    d = (f64(s, n - 16) * k0) & M
    return h16((rot((a - b) & M, 43) + rot(c, 30) + d) & M, (a + rot(b ^ k3, 20) - c + n) & M)


def len33to64(s):
    n = len(s)
    z = f64(s, 24)
    a = (f64(s, 0) + (n + f64(s, n - 16)) * k0) & M
    b = rot((a + z) & M, 52)
    c = rot(a, 37)
    a = (a + f64(s, 8)) & M
    c = (c + rot(a, 7)) & M
    a = (a + f64(s, 16)) & M
    vf = (a + z) & M
    vs = (b + rot(a, 31) + c) & M
    a = (f64(s, 16) + f64(s, n - 32)) & M
    z = f64(s, n - 8)
    b = rot((a + z) & M, 52)
    c = rot(a, 37)
    a = (a + f64(s, n - 24)) & M
    c = (c + rot(a, 7)) & M
    a = (a + f64(s, n - 16)) & M
    wf = (a + z) & M
    ws = (b + rot(a, 31) + c) & M
    r = smix(((vf + ws) * k2 + (wf + vs) * k0) & M)
    return (smix((r * k0 + vs) & M) * k2) & M


def weak(s, p, a, b):
    w, x, y, z = f64(s, p), f64(s, p + 8), f64(s, p + 16), f64(s, p + 24)
    a = (a + w) & M
    b = rot((b + a + z) & M, 21)
    c = a
    a = (a + x + y) & M
    b = (b + rot(a, 44)) & M
    return (a + z) & M, (b + c) & M


def city64(s: bytes) -> int:
    n = len(s)
    if n <= 32:
        return len0to16(s) if n <= 16 else len17to32(s)
    if n <= 64:
        return len33to64(s)
    x = f64(s, n - 40)
    y = (f64(s, n - 16) + f64(s, n - 56)) & M
    z = h16((f64(s, n - 48) + n) & M, f64(s, n - 24))
    v = weak(s, n - 64, n, z)
    w = weak(s, n - 32, (y + k1) & M, x)
    x = (x * k1 + f64(s, 0)) & M
    left = (n - 1) & ~63
    p = 0
    while True:
        x = (rot((x + y + v[0] + f64(s, p + 8)) & M, 37) * k1) & M
        y = (rot((y + v[1] + f64(s, p + 48)) & M, 42) * k1) & M
        x ^= w[1]
        y = (y + v[0] + f64(s, p + 40)) & M
        z = (rot((z + w[0]) & M, 33) * k1) & M
        v = weak(s, p, (v[1] * k1) & M, (x + w[0]) & M)
        w = weak(s, p + 32, (z + w[1]) & M, (y + f64(s, p + 16)) & M)
        z, x = x, z
        p += 64
        left -= 64
        if left == 0:
            break
    return h16((h16(v[0], w[0]) + smix(y) * k1 + z) & M, (h16(v[1], w[1]) + x) & M)


class HashFs:
    def __init__(self, path):
        self.f = open(path, 'rb')
        h = self.f.read(64)
        magic, ver, salt, method, n, etsize, mcount, mtsize, etoff, mtoff = struct.unpack_from('<4sHH4sIIIIQQ', h)
        if magic != b'SCS#' or ver != 2 or method != b'CITY':
            raise ValueError('not a HashFS v2 archive')
        self.salt = salt
        self.f.seek(etoff)
        et = zlib.decompress(self.f.read(etsize))
        self.f.seek(mtoff)
        self.meta = zlib.decompress(self.f.read(mtsize))
        self.entries = {}
        for i in range(n):
            hsh, midx, mcnt, flags = struct.unpack_from('<QIHH', et, i * 16)
            self.entries[hsh] = (midx, mcnt, flags)

    def hash(self, path: str) -> int:
        p = path.strip('/')
        if self.salt:
            p = str(self.salt) + p
        return city64(p.encode('utf-8'))

    def has(self, path):
        return self.hash(path) in self.entries

    def read(self, path):
        e = self.entries.get(self.hash(path))
        if e is None:
            return None
        midx, mcnt, flags = e
        for i in range(mcnt):
            hdr = f32(self.meta, (midx + i) * 4)
            idx, typ = hdr & 0xFFFFFF, hdr >> 24
            if typ in (0x80, 0x81):  # plain file / directory listing
                o = idx * 4
                csize_c, size, _unk, block = struct.unpack_from('<IIII', self.meta, o)
                csize, comp = csize_c & 0x0FFFFFFF, csize_c >> 28
                size &= 0x0FFFFFFF
                self.f.seek(block * 16)
                data = self.f.read(csize)
                if comp == 1:
                    data = zlib.decompress(data)
                elif comp != 0:
                    raise ValueError(f'compression {comp} not supported')
                return data
        return None

    def listdir(self, path):
        raw = self.read(path)
        if raw is None:
            return None
        n = f32(raw, 0)
        lens = raw[4:4 + n]
        names, p = [], 4 + n
        for ln in lens:
            names.append(raw[p:p + ln].decode('utf-8'))
            p += ln
        return names
