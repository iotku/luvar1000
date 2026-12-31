"""Sound and pictures for the made-up server: short tones as WAV and FLAC, covers as PNG, made without any other program.

The FLAC files have verbatim frames, that is, samples as they are: every decoder can read them, and they take as much room as WAV.
"""
import array, functools, hashlib, struct, sys, zlib


def _table(poly, bits):
    top, mask, out = 1 << (bits - 1), (1 << bits) - 1, []
    for i in range(256):
        c = i << (bits - 8)
        for _ in range(8):
            c = (c << 1 ^ (poly if c & top else 0)) & mask
        out.append(c)
    return out


_CRC8, _CRC16 = _table(0x07, 8), _table(0x8005, 16)


def crc8(data):
    c = 0
    for b in data:
        c = _CRC8[c ^ b]
    return c


def crc16(data, c=0):
    for b in data:
        c = (c << 8 & 0xFF00) ^ _CRC16[c >> 8 ^ b]
    return c


def _apply(matrix, c):
    out = 0
    for bit in range(16):
        if c >> bit & 1:
            out ^= matrix[bit]
    return out


@functools.lru_cache(64)
def _past(length):
    """What that many bytes of zero do to a CRC-16. So the sum of a frame comes from that of its header and that of its samples, which repeat"""
    step, out = [crc16(b"\0", 1 << b) for b in range(16)], [1 << b for b in range(16)]
    while length:
        if length & 1:
            out = [_apply(step, c) for c in out]
        step = [_apply(step, c) for c in step]
        length >>= 1
    return out


def _wave(block, cycles, loudness):
    """A tenth of a second of something like a sine, in integers, so that it is the same everywhere"""
    out = []
    for n in range(block):
        half, q = divmod(2 * cycles * n % (2 * block), block)
        v = 4 * loudness * q * (block - q) // (block * block)
        out.append(-v if half else v)
    return out


def _pack(values, bits, big):
    a = array.array("i", (v << (32 - bits) for v in values))
    if sys.byteorder == "big":
        a.byteswap()
    b, width = a.tobytes(), bits // 8
    out = bytearray(len(values) * width)
    for i in range(width):
        out[i::width] = b[(3 - i if big else 4 - width + i)::4]
    return bytes(out)


class Tone:
    """The sound of a song. Each second has other notes, so that it shows whether a decoder is where it should be"""

    def __init__(self, number, seconds, rate=44100, channels=2, bits=16):
        self.number, self.seconds, self.rate, self.channels, self.bits = number, int(seconds), rate, channels, bits
        self.block = rate // 10

    def _planes(self, second):
        loud = (1 << (self.bits - 1)) * (3 + self.number % 5) // 10
        return [_wave(self.block, 20 + (self.number * 7 + second * 13 + c * 5) % 80, loud) for c in range(self.channels)]

    def pcm(self, start=0):
        """In pieces of a second, little-endian"""
        for s in range(int(start), self.seconds):
            planes = self._planes(s)
            mixed = [0] * (self.block * self.channels)
            for c, plane in enumerate(planes):
                mixed[c::self.channels] = plane
            yield _pack(mixed, self.bits, False) * 10

    def wav(self, start=0, endless=False):
        """endless: without knowing the length, as from a converter"""
        size = 0x7FFFFFFF if endless else (self.seconds - int(start)) * self.rate * self.channels * self.bits // 8
        yield (b"RIFF" + struct.pack("<I", min(size + 36, 0x7FFFFFFF)) + b"WAVEfmt " +
               struct.pack("<IHHIIHH", 16, 1, self.channels, self.rate, self.rate * self.channels * self.bits // 8, self.channels * self.bits // 8, self.bits) +
               b"data" + struct.pack("<I", size))
        yield from self.pcm(start)

    def flac(self, start=0, endless=False):
        total = 0 if endless else (self.seconds - int(start)) * self.rate
        digest = b"\0" * 16
        if not endless:
            md5 = hashlib.md5()
            for part in self.pcm(start):
                md5.update(part)
            digest = md5.digest()
        about = self.rate << 44 | (self.channels - 1) << 41 | (self.bits - 1) << 36 | total
        yield b"fLaC\x80\0\0\x22" + struct.pack(">HH", self.block, self.block) + bytes(6) + about.to_bytes(8, "big") + digest
        number = 0
        for s in range(int(start), self.seconds):
            body = b"".join(b"\x02" + _pack(plane, self.bits, True) for plane in self._planes(s))
            of_body, past = crc16(body), _past(len(body))
            frames = []
            for _ in range(10):
                n = bytes([number]) if number < 0x80 else chr(number).encode("utf-8", "surrogatepass")
                head = bytes([0xFF, 0xF8, 0x70, (self.channels - 1) << 4 | {16: 4, 24: 6}[self.bits] << 1]) + n + struct.pack(">H", self.block - 1)
                head += bytes([crc8(head)])
                frames.append(head + body + struct.pack(">H", _apply(past, crc16(head)) ^ of_body))
                number += 1
            yield b"".join(frames)


def decode(data):
    """What wav() and flac() made: (rate, channels, bits, samples). Checks every sum. Reads no other FLAC files"""
    if data[:4] == b"RIFF":
        channels, rate, _, _, bits = struct.unpack_from("<HIIHH", data, 22)
        size = struct.unpack_from("<I", data, 40)[0]
        return rate, channels, bits, data[44:44 + size]
    if data[:4] != b"fLaC":
        raise ValueError("neither WAV nor FLAC")
    about = int.from_bytes(data[18:26], "big")
    rate, channels, bits, total = about >> 44, (about >> 41 & 7) + 1, (about >> 36 & 31) + 1, about & (1 << 36) - 1
    width, at, out = bits // 8, 42, []
    while at < len(data):
        first = data[at + 4]
        extra = 0 if first < 0x80 else 1 if first < 0xE0 else 2 if first < 0xF0 else 3
        head = at + 7 + extra
        block = struct.unpack_from(">H", data, head - 2)[0] + 1
        end = head + 1 + channels * (1 + block * width)
        if data[at:at + 2] != b"\xFF\xF8" or crc8(data[at:head]) != data[head] or crc16(data[at:end]) != struct.unpack_from(">H", data, end)[0]:
            raise ValueError("a FLAC frame is damaged")
        mixed = bytearray(block * channels * width)
        for c in range(channels):
            plane = data[head + 2 + c * (1 + block * width):][:block * width]
            for i in range(width):
                mixed[c * width + i::channels * width] = plane[width - 1 - i::width]
        out.append(bytes(mixed))
        at = end + 2
    pcm = b"".join(out)
    if total and (len(pcm) != total * channels * width or hashlib.md5(pcm).digest() != data[26:42]):
        raise ValueError("a FLAC file is not what it says")
    return rate, channels, bits, pcm


def widen(pcm, bits):
    """As 32-bit samples, as which navidrome_driver writes them"""
    width = bits // 8
    out = bytearray(len(pcm) // width * 4)
    for i in range(width):
        out[4 - width + i::4] = pcm[i::width]
    return bytes(out)


def png(number, size):
    """A square with stripes and a colour of its own"""
    a, b = ((number * k + 40) % 200 + 30 for k in (67, 113))
    rows = []
    for y in range(size):
        band = y * 8 // size
        rows.append(b"\0" + bytes((a, (b + band * 20) % 256, 90)) * (size // 2) + bytes((b, a, (band * 31) % 256)) * (size - size // 2))
    chunk = lambda kind, body: struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body))
    # Stored, not packed: zlib versions pack differently, and pictures are compared by their bytes
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(b"".join(rows), 0)) + chunk(b"IEND", b""))
