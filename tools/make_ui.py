r"""Makes strike_ui.bin next to StrikeCollection.exe: the launcher / menu font and click, taken from
the player's own ROMs (nothing from the games is kept in the source). build.bat runs it after
building; without a ROM the collection falls back to its plain 5x7 font / no click.

  font   Desert Strike's menu font: its character table (02:92D8 / 02:937C in the ROM) and the
         letter tiles the game unpacks into VRAM for its title menu (run headless to frame 1200)
  click  Urban Strike's menu blip: its sound chip's voice 7 when an option is chosen (recorded
         headless around frame 1640)

usage: python tools\make_ui.py EXE DESERT_STRIKE_ROM URBAN_STRIKE_ROM [OUT]   (a missing ROM: "-")
       with OUT the file goes there, and what is not made now is kept from the OUT already there
file:  "SUI1", u8 count, chars, then per glyph u8 x0, u8 w, u32 rows[16] (2 bits per pixel,
       leftmost pixel in the top bits); then u32 rate, u32 samples, int16 mono samples
"""
import array, os, shutil, struct, subprocess, sys, tempfile

CHARS = ' #-0123456789:ABCDEFGHIJKLMNOPQRSTUVWXYZ_'


def run(exe, args, env=None):
    e = dict(os.environ)
    if env: e.update(env)
    r = subprocess.run([exe, '--test', '--defaults'] + args, env=e, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL, timeout=600)
    return r.returncode == 0


def rom_body(path):
    d = open(path, 'rb').read()
    return d[512:] if len(d) % 0x8000 == 512 else d


def make_font(exe, rom, tmp):
    out = os.path.join(tmp, 'd')
    if not run(exe, ['--game=1', '--rom=' + rom, '--frames=1200', '--press=Start@700+3,Start@1000+3', '--dump=1200',
                     '--out=' + out], {'STRIKE_DUMPMEM': '1'}):
        return None
    mem = out + '_1200.mem'
    if not os.path.exists(mem): return None
    v = open(mem, 'rb').read()[:65536]
    r = rom_body(rom)
    top, bot = 0x112d8, 0x1137c

    def px(e, x, y):
        t = e & 0x3ff
        if e & 0x4000: x = 7 - x
        if e & 0x8000: y = 7 - y
        b = v[0xe000 + t * 16:0xe000 + t * 16 + 16]
        return ((b[2 * y] >> (7 - x)) & 1) | (((b[2 * y + 1] >> (7 - x)) & 1) << 1)
    data = b''
    for i in range(len(CHARS)):
        ents = struct.unpack('<2H', r[top + i * 4:top + i * 4 + 4]) + struct.unpack('<2H', r[bot + i * 4:bot + i * 4 + 4])
        g = [[0] * 16 for _ in range(16)]
        for k, e in enumerate(ents):
            ox, oy = (k & 1) * 8, (k >> 1) * 8
            for y in range(8):
                for x in range(8): g[oy + y][ox + x] = px(e, x, y)
        cols = [x for x in range(16) if any(g[y][x] for y in range(16))]
        x0, w = (cols[0], cols[-1] - cols[0] + 1) if cols else (0, 0)
        rows = []
        for y in range(16):
            val = 0
            for x in range(16): val = (val << 2) | g[y][x]
            rows.append(val)
        data += struct.pack('<BB16I', x0, w, *rows)
    if not any(data[2:]): return None   # the menu was not on screen
    return data


def make_click(exe, rom, tmp):
    out = os.path.join(tmp, 'u')
    if not run(exe, ['--game=3', '--rom=' + rom, '--voices=80', '--wav', '--frames=1700',
                     '--press=Start@700+3,Start@1000+3,Down@1300+3,Up@1400+3,A@1500+3', '--out=' + out]):
        return None
    d = open(out + '.wav', 'rb').read()
    a = array.array('h', d[44:])
    # the first sound on voice 7 after A was pressed (frame 1500), up to 0.1 s of silence
    seg = a[int(1500 / 60 * 48000) * 2:]
    loud = lambda i: abs(seg[i]) > 30 or abs(seg[i + 1]) > 30
    start = next((i for i in range(0, len(seg), 2) if loud(i)), None)
    if start is None: return None
    end, quiet = start, 0
    for i in range(start, len(seg), 2):
        if loud(i): end, quiet = i, 0
        else:
            quiet += 1
            if quiet > 4800: break
    clip = [(seg[i] + seg[i + 1]) // 2 for i in range(start, end + 2, 2)]
    pk = max(abs(x) for x in clip) or 1
    clip = [int(x * 12000 / pk) for x in clip]
    n = len(clip)
    for i in range(min(240, n)): clip[n - 1 - i] = clip[n - 1 - i] * i // 240   # fade out
    return struct.pack('<II', 48000, n) + array.array('h', clip).tobytes()


def old_parts(path):
    """the font and click of an existing strike_ui.bin (None for one it does not have)"""
    try:
        d = open(path, 'rb').read()
    except OSError:
        return None, None
    if len(d) < 13 or d[:4] != b'SUI1': return None, None
    end = 5 + d[4] * 67
    return (d[5 + d[4]:end] if d[4] == len(CHARS) else None), (d[end:] if len(d) > end + 8 else None)


def main():
    exe, ds, us = sys.argv[1:4]
    exe = os.path.abspath(exe)
    tmp = tempfile.mkdtemp(prefix='strike_ui_')
    try:
        font = make_font(exe, ds, tmp) if ds != '-' and os.path.exists(ds) else None
        click = make_click(exe, us, tmp) if us != '-' and os.path.exists(us) else None
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    path = os.path.join(os.path.dirname(exe), 'strike_ui.bin')
    if len(sys.argv) > 4:
        path = sys.argv[4]
        old_font, old_click = old_parts(path)
        font, click = font or old_font, click or old_click
    with open(path, 'wb') as f:
        f.write(b'SUI1')
        if font:
            f.write(bytes([len(CHARS)]) + CHARS.encode() + font)
        else:
            f.write(b'\0')
        f.write(click if click else struct.pack('<II', 48000, 0))
    print('strike_ui.bin: font %s, click %s' % ('from Desert Strike' if font else 'not made (plain font)',
                                                'from Urban Strike' if click else 'not made (no click)'))


if __name__ == '__main__':
    main()
