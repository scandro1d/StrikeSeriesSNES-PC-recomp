r"""Stages the 3D viewer's files (Settings > Extras) from 'box art\' into 'extras\'.

Shared by the three games (the cartridge model, box art\3D_model_SNES_cartridge.blend):
  extras\cart.mesh, cart_normal.jpg, cart_orm.jpg
Per game (extras\desertstrike, extras\junglestrike, extras\urbanstrike):
  box_front/back/left/right/top/bottom.jpg   the six box faces (box art\<game>\box)
  manual_01..NN.jpg                          the manual's pages, taken as-is from box art\<game>\manual.pdf
  cart_color.jpg                             the model's colour texture with box art\<game>\cartridge\label.png
                                             pasted over its own (placeholder) label

Needs Python 3.14+ (compression.zstd: the .blend is zstd-compressed), Pillow, numpy and pypdf.
usage: python tools\prepare_extras.py [source dir] [output dir]
       STRIKE_EXTRAS=box,manual,cart  picks what to make (default: all)
"""
import io, os, struct, sys
_here = os.path.dirname(os.path.abspath(__file__))
sys.path[:] = [p for p in sys.path if os.path.abspath(p or '.') != _here]
import importlib.util
import numpy as np
from PIL import Image
_spec = importlib.util.spec_from_file_location('blendfile', os.path.join(_here, 'blendfile.py'))
_bf = importlib.util.module_from_spec(_spec); _spec.loader.exec_module(_bf)
Blend = _bf.Blend

ROOT = os.path.dirname(_here)
SRC = sys.argv[1] if len(sys.argv) > 1 else os.path.join(ROOT, 'box art')
OUT = sys.argv[2] if len(sys.argv) > 2 else os.path.join(ROOT, 'extras')
GAMES = ('desertstrike', 'junglestrike', 'urbanstrike')

# box faces: output name, source names (first one found), degrees to turn it (counter-clockwise).
# The right side and the top are scanned upside down compared with how the viewer maps them
# (the right side's grey stripes must meet the front's at the bottom; the top reads from the front,
# the bottom from below with the front edge at the top).
BOX = (('box_front', ('front', 'cover'), 0), ('box_back', ('back',), 0), ('box_left', ('side_left',), 0),
       ('box_right', ('side_right',), 180), ('box_top', ('top',), 180), ('box_bottom', ('bottom',), 0))


def save_jpg(im, path, cap=None, q=92):
    im = im.convert('RGB')
    if cap and max(im.size) > cap:
        s = cap / max(im.size)
        im = im.resize((max(1, round(im.width * s)), max(1, round(im.height * s))), Image.LANCZOS)
    im.save(path, quality=q, subsampling=0 if q >= 95 else 2)
    print('  %s %dx%d' % (os.path.relpath(path, OUT), im.width, im.height))


def do_box(game):
    src = os.path.join(SRC, game, 'box')
    for dst, names, rot in BOX:
        path = next(os.path.join(src, n + '.jpg') for n in names if os.path.exists(os.path.join(src, n + '.jpg')))
        im = Image.open(path)
        if rot: im = im.rotate(rot, expand=True)
        save_jpg(im, os.path.join(OUT, game, dst + '.jpg'), cap=4096)


def do_manual(game):
    import pypdf
    r = pypdf.PdfReader(os.path.join(SRC, game, 'manual.pdf'))
    d = os.path.join(OUT, game)
    for f in os.listdir(d):   # a manual from an earlier run may have had more pages
        if f.startswith('manual_') and f.endswith('.jpg'): os.remove(os.path.join(d, f))
    for i, p in enumerate(r.pages):
        ims = list(p.images)
        assert len(ims) == 1, 'page %d: expected one scanned image' % (i + 1)
        data = ims[0].data
        name = os.path.join(d, 'manual_%02d.jpg' % (i + 1))
        if data[:2] == b'\xff\xd8':
            open(name, 'wb').write(data)   # the scan itself, not re-encoded
        else:
            save_jpg(ims[0].image, name, q=95)
    print('  %s: %d pages' % (game, len(r.pages)))


def load_cart():
    from compression import zstd
    raw = open(os.path.join(SRC, '3D_model_SNES_cartridge.blend'), 'rb').read()
    if raw[:4] == b'\x28\xb5\x2f\xfd':
        raw = zstd.decompress(raw)
    tmp = os.path.join(OUT, '_cart.blend')
    open(tmp, 'wb').write(raw)
    try:
        return Blend(tmp)
    finally:
        os.remove(tmp)


def do_cart():
    print('cartridge')
    B = load_cart()
    tex = {}
    for b in B.blocks:
        if b[0][:2] != b'IM': continue
        o = b[5]
        name = B.get('ID', B.get('Image', o, 'id'), 'name')[2:]
        ipf = B.blk(B.get('ListBase', B.get('Image', o, 'packedfiles'), 'first'))
        pf = B.blk(B.get('ImagePackedFile', ipf[5], 'packedfile'))
        size = B.get('PackedFile', pf[5], 'size')
        db = B.blk(B.get('PackedFile', pf[5], 'data'))
        tex[name] = Image.open(io.BytesIO(B.d[db[5]:db[5] + size]))
    color = next(v for k, v in tex.items() if 'BaseColor' in k).convert('RGB')
    normal = next(v for k, v in tex.items() if 'Normal' in k).convert('RGB')
    orm = next(v for k, v in tex.items() if 'Occlusion' in k).convert('RGB')

    me = [b for b in B.blocks if b[0][:2] == b'ME'][0]
    o = me[5]
    lsz = B.tlen[B.types.index('CustomDataLayer')]

    def layer(cd, name):
        c = B.get('Mesh', o, cd)
        lb = B.blk(B.get('CustomData', c, 'layers'))
        for i in range(B.get('CustomData', c, 'totlayer')):
            lo = lb[5] + i * lsz
            if B.get('CustomDataLayer', lo, 'name') == name:
                db = B.blk(B.get('CustomDataLayer', lo, 'data'))
                return B.d[db[5]:db[5] + db[1]]
        raise KeyError(name)
    P = np.frombuffer(layer('vdata', 'position'), np.float32).reshape(-1, 3).astype(np.float64)
    corner_vert = np.frombuffer(layer('ldata', '.corner_vert'), np.int32)
    uvs = np.frombuffer(layer('ldata', 'UVMap'), np.float32).reshape(-1, 2).astype(np.float64)
    db = B.blk(B.get('Mesh', o, 'poly_offset_indices'))
    offs = np.frombuffer(B.d[db[5]:db[5] + db[1]], np.int32)

    # Blender Z-up -> Y-up, centred, in metres
    P = np.stack([P[:, 0], P[:, 2], -P[:, 1]], axis=1)
    P -= (P.min(0) + P.max(0)) / 2
    uvs = np.stack([uvs[:, 0], 1 - uvs[:, 1]], axis=1)   # image rows top first

    tris, face_of_tri = [], []
    for f in range(len(offs) - 1):
        a, b = offs[f], offs[f + 1]
        for k in range(a + 1, b - 1):
            tris.append((a, k, k + 1))
            face_of_tri.append(f)
    tris = np.array(tris)
    nf = len(offs) - 1
    fn = np.zeros((nf, 3))
    for t, f in zip(tris, face_of_tri):
        p0, p1, p2 = P[corner_vert[t]]
        fn[f] += np.cross(p1 - p0, p2 - p0)
    fn_u = fn / np.maximum(np.linalg.norm(fn, axis=1, keepdims=True), 1e-20)
    face_of_corner = np.zeros(len(corner_vert), np.int64)
    for f in range(nf): face_of_corner[offs[f]:offs[f + 1]] = f
    faces_at = [[] for _ in range(len(P))]
    for f in range(nf):
        for c in range(offs[f], offs[f + 1]): faces_at[corner_vert[c]].append(f)
    cosl = np.cos(np.radians(40))
    cn = np.zeros((len(corner_vert), 3))
    for c in range(len(corner_vert)):
        f = face_of_corner[c]
        acc = np.zeros(3)
        for g in set(faces_at[corner_vert[c]]):
            if fn_u[g] @ fn_u[f] >= cosl: acc += fn[g]
        n = np.linalg.norm(acc)
        cn[c] = acc / n if n > 0 else fn_u[f]
    key_index, verts, idx = {}, [], []
    for t in tris:
        p = P[corner_vert[t]]; w = uvs[t]
        e1, e2 = p[1] - p[0], p[2] - p[0]
        d1, d2 = w[1] - w[0], w[2] - w[0]
        r = d1[0] * d2[1] - d2[0] * d1[1]
        if abs(r) > 1e-20:
            T = (e1 * d2[1] - e2 * d1[1]) / r
            Bt = (e2 * d1[0] - e1 * d2[0]) / r
        else:
            T = np.zeros(3); Bt = np.zeros(3)
        for c in t:
            k = (int(corner_vert[c]), round(uvs[c][0] * 65536), round(uvs[c][1] * 65536),
                 round(cn[c][0] * 1000), round(cn[c][1] * 1000), round(cn[c][2] * 1000))
            i = key_index.get(k)
            if i is None:
                i = key_index[k] = len(verts)
                verts.append([P[corner_vert[c]], cn[c], uvs[c], np.zeros(3), np.zeros(3)])
            verts[i][3] += T; verts[i][4] += Bt
            idx.append(i)
    out = np.zeros((len(verts), 12), np.float32)
    for i, (p, n, w, T, Bt) in enumerate(verts):
        T = T - n * (n @ T)
        l = np.linalg.norm(T)
        if l < 1e-12:
            T = np.cross(n, [0, 1, 0] if abs(n[1]) < 0.9 else [1, 0, 0]); l = np.linalg.norm(T)
        T /= l
        hand = -1.0 if np.cross(n, T) @ -Bt < 0 else 1.0
        out[i] = [*p, *n, *w, *T, hand]
    with open(os.path.join(OUT, 'cart.mesh'), 'wb') as f:
        f.write(b'PWMS' + struct.pack('<II', len(out), len(idx)))
        f.write(out.tobytes())
        f.write(np.array(idx, np.uint32).tobytes())
    print('  cart.mesh %d vertices, %d triangles' % (len(out), len(idx) // 3))
    save_jpg(normal, os.path.join(OUT, 'cart_normal.jpg'), cap=2048, q=95)
    save_jpg(orm, os.path.join(OUT, 'cart_orm.jpg'), cap=2048, q=90)

    # the model's label (a placeholder) is replaced by each game's label.png
    a = np.asarray(color).astype(np.float64)
    W, H = color.size
    region = a[int(H * 0.2):int(H * 0.62), 0:int(W * 0.22)]
    ys, xs = np.nonzero(region.sum(axis=2) < 120)
    y0, y1 = ys.min() + int(H * 0.2), ys.max() + int(H * 0.2) + 1
    x0, x1 = xs.min(), xs.max() + 1
    print('  label area %d,%d-%d,%d of the texture' % (x0, y0, x1, y1))
    rad = (x1 - x0) / 20.0
    yy, xx = np.mgrid[0:y1 - y0, 0:x1 - x0].astype(np.float64) + 0.5
    cx = np.clip(xx, rad, (x1 - x0) - rad); cy = np.clip(yy, rad, (y1 - y0) - rad)
    corner = np.clip(rad - np.hypot(xx - cx, yy - cy) + 0.5, 0, 1)[..., None]
    for game in GAMES:
        lab = Image.open(os.path.join(SRC, game, 'cartridge', 'label.png')).convert('RGBA')
        # the scans are cut out with a transparent surround: keep the label itself
        lab = lab.crop(lab.getchannel('A').point(lambda v: 255 if v > 128 else 0).getbbox())
        lab = lab.rotate(90, expand=True).resize((x1 - x0, y1 - y0), Image.LANCZOS)
        la = np.asarray(lab, np.float64)
        m = corner * (la[..., 3:4] / 255.0)
        c = a.copy()
        c[y0:y1, x0:x1] = la[..., :3] * m + c[y0:y1, x0:x1] * (1 - m)
        save_jpg(Image.fromarray(c.astype(np.uint8)), os.path.join(OUT, game, 'cart_color.jpg'), cap=4096, q=92)


if __name__ == '__main__':
    what = set(os.environ.get('STRIKE_EXTRAS', 'box,manual,cart').split(','))
    for g in GAMES: os.makedirs(os.path.join(OUT, g), exist_ok=True)
    for g in GAMES:
        if 'box' in what: print('box', g); do_box(g)
        if 'manual' in what: print('manual', g); do_manual(g)
    if 'cart' in what: do_cart()
