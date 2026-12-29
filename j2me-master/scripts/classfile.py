"""Small class-file reader/patcher (no JDK needed): constant pool, members, bytecode scan."""
import struct

BRANCH = set(range(0x99, 0xAA)) | {0xAA, 0xAB, 0xC6, 0xC7, 0xC8, 0xC9}
INVOKE = {0xB6: "virtual", 0xB7: "special", 0xB8: "static", 0xB9: "interface"}
# opcode -> operand bytes (switches and wide are handled separately)
_LEN = {}
for ops, n in (((0x10, 0x12, 0xA9, 0xBC, *range(0x15, 0x1A), *range(0x36, 0x3B)), 1),
               ((0x11, 0x13, 0x14, 0x84, *range(0x99, 0xA9), *range(0xB2, 0xB9), 0xBB, 0xBD, 0xC0, 0xC1, 0xC6, 0xC7), 2),
               ((0xC5,), 3), ((0xB9, 0xBA, 0xC8, 0xC9), 4)):
    for op in ops:
        _LEN[op] = n

def mutf8(b):
    return b.replace(b"\xc0\x80", b"\x00").decode("utf-8", "surrogatepass").encode(
        "utf-16", "surrogatepass").decode("utf-16", "replace")

def to_mutf8(s):
    out = bytearray()
    units = s.encode("utf-16-be", "surrogatepass")
    for i in range(0, len(units), 2):
        c = (units[i] << 8) | units[i + 1]
        if 0 < c < 0x80:
            out.append(c)
        elif c < 0x800:
            out += bytes((0xC0 | c >> 6, 0x80 | c & 0x3F))
        else:
            out += bytes((0xE0 | c >> 12, 0x80 | (c >> 6) & 0x3F, 0x80 | c & 0x3F))
    return bytes(out)

class ClassFile:
    def __init__(self, data):
        if data[:4] != b"\xca\xfe\xba\xbe":
            raise ValueError("bad magic")
        self.data = data
        self.minor, self.major, count = struct.unpack_from(">HHH", data, 4)
        self.pool = [None] * count
        self.offsets = [None] * count
        pos, i = 10, 1
        while i < count:
            tag, self.offsets[i] = data[pos], pos
            pos += 1
            if tag == 1:
                n = struct.unpack_from(">H", data, pos)[0]
                self.pool[i] = (tag, mutf8(data[pos + 2:pos + 2 + n]))
                pos += 2 + n
            elif tag in (7, 8, 16, 19, 20):
                self.pool[i] = (tag, struct.unpack_from(">H", data, pos)[0]); pos += 2
            elif tag in (9, 10, 11, 12, 17, 18):
                self.pool[i] = (tag, struct.unpack_from(">HH", data, pos)); pos += 4
            elif tag == 15:
                self.pool[i] = (tag, (data[pos], struct.unpack_from(">H", data, pos + 1)[0])); pos += 3
            elif tag == 3:
                self.pool[i] = (tag, struct.unpack_from(">i", data, pos)[0]); pos += 4
            elif tag == 4:
                self.pool[i] = (tag, struct.unpack_from(">f", data, pos)[0]); pos += 4
            elif tag in (5, 6):
                self.pool[i] = (tag, struct.unpack_from(">q" if tag == 5 else ">d", data, pos)[0]); pos += 8
                i += 1
            else:
                raise ValueError(f"unknown constant tag {tag}")
            i += 1
        self.pool_end = pos
        self.access, this, sup, n = struct.unpack_from(">HHHH", data, pos)
        pos += 8
        self.name = self.class_name(this)
        self.super = self.class_name(sup) if sup else None
        self.interfaces = [self.class_name(struct.unpack_from(">H", data, pos + 2 * k)[0]) for k in range(n)]
        pos += 2 * n
        self.fields, pos = self._members(pos)
        self.methods, pos = self._members(pos)

    def _members(self, pos):
        out = []
        count = struct.unpack_from(">H", self.data, pos)[0]
        pos += 2
        for _ in range(count):
            access, name, desc, nattr = struct.unpack_from(">HHHH", self.data, pos)
            pos += 8
            member = {"name": self.utf(name), "desc": self.utf(desc), "access": access,
                      "calls": [], "ints": [], "branches": False, "handlers": 0, "stackmap": False}
            for _ in range(nattr):
                an, length = struct.unpack_from(">HI", self.data, pos)
                if self.utf(an) == "Code":
                    self._code(pos + 6, member)
                pos += 6 + length
            out.append(member)
        return out, pos

    def _code(self, pos, m):
        _, _, n = struct.unpack_from(">HHI", self.data, pos)
        code = self.data[pos + 8:pos + 8 + n]
        p = pos + 8 + n
        m["handlers"] = struct.unpack_from(">H", self.data, p)[0]
        p += 2 + 8 * m["handlers"]
        nattr = struct.unpack_from(">H", self.data, p)[0]
        p += 2
        for _ in range(nattr):
            an, length = struct.unpack_from(">HI", self.data, p)
            if self.utf(an) in ("StackMap", "StackMapTable"):
                m["stackmap"] = True
            p += 6 + length
        i = 0
        while i < len(code):
            op = code[i]
            if op in BRANCH:
                m["branches"] = True
            if op in INVOKE:
                m["calls"].append(self.ref(struct.unpack_from(">H", code, i + 1)[0]))
            elif op == 0x10:
                m["ints"].append(struct.unpack_from(">b", code, i + 1)[0])
            elif op == 0x11:
                m["ints"].append(struct.unpack_from(">h", code, i + 1)[0])
            elif 0x02 <= op <= 0x08:
                m["ints"].append(op - 3)
            if op in (0xAA, 0xAB):
                base = (i + 4) & ~3
                if op == 0xAA:
                    lo, hi = struct.unpack_from(">ii", code, base + 4)
                    m["ints"] += list(range(lo, hi + 1))[:256]
                    i = base + 12 + 4 * (hi - lo + 1)
                else:
                    pairs = struct.unpack_from(">i", code, base + 4)[0]
                    m["ints"] += [struct.unpack_from(">i", code, base + 8 + 8 * k)[0] for k in range(pairs)]
                    i = base + 8 + 8 * pairs
            elif op == 0xC4:
                i += 6 if code[i + 1] == 0x84 else 4
            else:
                i += 1 + _LEN.get(op, 0)

    def utf(self, i):
        return self.pool[i][1]

    def class_name(self, i):
        return self.utf(self.pool[i][1])

    def ref(self, i):
        cls, nat = self.pool[i][1]
        name, desc = self.pool[nat][1]
        return (self.class_name(cls), self.utf(name), self.utf(desc))

    def strings(self):
        """(constant index, value) for every String literal."""
        return [(i, self.utf(e[1])) for i, e in enumerate(self.pool) if e and e[0] == 8]

    def referenced_classes(self):
        out = set()
        for e in self.pool:
            if e and e[0] == 7:
                n = self.utf(e[1])
                if n.startswith("["):
                    n = n.lstrip("[")
                    n = n[1:-1] if n.startswith("L") else None
                if n:
                    out.add(n)
        return out

def replace_string(data, old, new):
    """Point every String literal equal to `old` at a new UTF-8 entry appended to the pool.
    Appending keeps every existing index and bytecode offset valid. Returns (bytes, count)."""
    cf = ClassFile(data)
    hits = [i for i, v in cf.strings() if v == old]
    if not hits:
        return data, 0
    encoded = to_mutf8(new)
    if len(encoded) > 0xFFFF:
        raise ValueError("string too long for a class file")
    out = bytearray(data)
    new_index = len(cf.pool)
    for i in hits:
        struct.pack_into(">H", out, cf.offsets[i] + 1, new_index)
    out[cf.pool_end:cf.pool_end] = b"\x01" + struct.pack(">H", len(encoded)) + encoded
    struct.pack_into(">H", out, 8, new_index + 1)
    ClassFile(bytes(out))
    return bytes(out), len(hits)
