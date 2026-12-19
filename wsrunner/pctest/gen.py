# Test ROMs for comparing two builds of the WonderSwan core.
# kind "s": structured: a loop that writes video ports, video RAM, palettes,
#   tile maps and does DMA at random moments (delay loops spread the writes
#   across scanlines), so lines are drawn between all kinds of changes.
# kind "r": random bytes as code.
import random, struct, sys, os
out, n_s, n_r = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
os.makedirs(out, exist_ok=True)
SIZE = 0x20000  # 128 KB: seg E000 = file 0x00000, seg F000 = file 0x10000

def footer(rom, seg, off, colour, rnd):
    f = bytearray(16)
    f[0] = 0xEA; f[1:3] = struct.pack('<H', off); f[3:5] = struct.pack('<H', seg)
    f[6] = 1; f[7] = colour; f[8] = rnd.randrange(256); f[10] = 1; f[11] = 0; f[12] = 4
    rom[SIZE-16:] = f

def structured(rnd):
    rom = bytearray(rnd.randrange(256) for _ in range(SIZE))
    c = bytearray()
    def out_(port, v): c.extend([0xB0, v & 0xFF, 0xE6, port & 0xFF])
    c += bytes([0xFA, 0xB8, 0, 0, 0x8E, 0xD0])                   # CLI; AX=0; SS=AX
    mode = rnd.choice([0x00, 0x00, 0x80, 0xC0, 0xE0])
    out_(0x60, mode | rnd.randrange(32))
    # fill all 64 KB of RAM from ROM: DS=E000, SI=rand, ES=0, DI=0, CX=8000h, REP MOVSW
    c += bytes([0xB8, 0x00, 0xE0, 0x8E, 0xD8, 0xBE]) + struct.pack('<H', rnd.randrange(0, 0x100, 2))
    c += bytes([0xB8, 0, 0, 0x8E, 0xC0, 0xBF, 0, 0, 0xB9, 0x00, 0x80, 0xFC, 0xF3, 0xA5])
    c += bytes([0xB8, 0, 0, 0x8E, 0xD8, 0xBC]) + struct.pack('<H', rnd.randrange(0x100, 0x10000, 2))  # DS=0, SP
    for port in list(range(0x01, 0x40)):
        if port not in (0x02, 0x03): out_(port, rnd.randrange(256))
    out_(0x06, rnd.randrange(129))
    out_(0x00, rnd.randrange(256) | 0x07)
    loop = 0x10000 * 0 + len(c)
    video_ports = [0x00, 0x01] + list(range(0x04, 0x14)) + list(range(0x1C, 0x40)) + [0x03, 0x14, 0x15]
    for _ in range(rnd.randrange(200, 1500)):
        k = rnd.random()
        if k < 0.30:
            out_(rnd.choice(video_ports), rnd.randrange(256))
        elif k < 0.33:
            out_(0x60, rnd.choice([0x00, 0x80, 0xC0, 0xE0]) | rnd.randrange(32))
        elif k < 0.60:
            r = rnd.random()
            a = rnd.randrange(0xFE00, 0x10000) if r < 0.15 else rnd.randrange(0x4000) if r < 0.6 else rnd.randrange(0x10000)
            c += bytes([0xC6, 0x06]) + struct.pack('<H', a) + bytes([rnd.randrange(256)])
        elif k < 0.66:
            a = rnd.randrange(0x10000 - 1)
            c += bytes([0xC7, 0x06]) + struct.pack('<HH', a, rnd.randrange(0x10000))
        elif k < 0.96:
            c += bytes([0xB9]) + struct.pack('<H', rnd.randrange(1, 400)) + bytes([0xE2, 0xFE])
        else:  # general DMA ROM -> RAM
            src = 0xE0000 + rnd.randrange(0, 0x10000, 2)
            out_(0x40, src); out_(0x41, src >> 8); out_(0x42, src >> 16)
            d = rnd.randrange(0, 0x10000, 2); out_(0x44, d); out_(0x45, d >> 8)
            l = rnd.randrange(2, 0x400, 2); out_(0x46, l); out_(0x47, l >> 8)
            out_(0x48, 0x80)
    c += bytes([0xEA]) + struct.pack('<HH', loop, 0xF000)
    assert len(c) < 0xFF00
    rom[0x10000:0x10000 + len(c)] = c
    footer(rom, 0xF000, 0, 1 if mode else rnd.randrange(2), rnd)
    return rom

def randomrom(rnd):
    rom = bytearray(rnd.randrange(256) for _ in range(SIZE))
    footer(rom, rnd.choice([0xE000, 0xF000]), rnd.randrange(0xFF00), rnd.randrange(2), rnd)
    return rom

for i in range(n_s):
    open(f'{out}/s{i:03d}.wsc', 'wb').write(structured(random.Random(1000 + i)))
for i in range(n_r):
    open(f'{out}/r{i:03d}.wsc', 'wb').write(randomrom(random.Random(5000 + i)))
