"""Hjalti's sphere: new UVs and textures (2026-11-25).

The vanilla Attunement Sphere mesh maps both medallion faces onto one disc of a 2x2 Dwemer atlas, its equator band as
a ring around that disc, and eight shoulder patches onto one small square. This keeps the mesh and rewrites:
  UVs   face +Z and the equator ring stay (disc + ring centred on (0.25, 0.25)); face -Z moves to the top-right
        quadrant (u + 0.5); the shoulder patches move to the bottom-left quadrant.
  _d    Dwemer metal from the vanilla ruins sheet (dwemetalsheet01): plain plate mirror-tiled, its riveted porthole
        on each face, runes engraved darker into it
  _n    flat but for the engraving (alpha = specular, low in the grooves)
  _g    the runes in Hjalti's blue, taken from his own stage glow maps:
          face +Z  the brow rune (stage 3 - 2, mirrored across the head seam to its full shape)
          face -Z  the left front leg rune (stage 1)
          equator  the back rune (stage 4 - 3), three times round the seam

After a build, in the shader (houseCARL nif_set): emissive colour white, multiple 4, specular colour 1,0.8,0.55,
glossiness 45 (bronze). The vanilla magenta
tints the blue glow purple. The deployed build/HjaltiSphere.nif already has it.

Run with: uv run --no-project --with pillow --with numpy python -I build_sphere.py <mesh.npz> <nif in> <nif out>
(mesh.npz: verts/uvs/tris dumped by PyNifly; the UVs are patched straight into the BSTriShape vertex buffer.)
"""
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageFilter

HERE = Path(__file__).parent
OUT = HERE / "build"
GLOW = Path(r"H:\CSVO\tools\HjaltiCanidae\source")
N = 2048

UV_OFFSET, UV_STRIDE = 3107, 32  # vertex 0's UV half-floats in HjaltiSphere.nif, and the vertex size

BASE = np.array([138, 104, 62], np.float32)    # weathered bronze (user's pick, 2026-11-25)
PATINA = np.array([88, 118, 96], np.float32)   # verdigris in the low mottling
GROOVE = np.array([40, 30, 20], np.float32)    # the engraving and seam inlay, near-black bronze
BLUE = np.array([40, 125, 255], np.float32)    # Hjalti's rune blue, deep and saturated (90,185,255 x4 blew out to white in game)
# The equator ridge's outer vertical face, in UV radius from the disc centre (its bevels sit either side:
# 0.153-0.165 below, 0.183-0.191 above). The seam rune goes on this face only.
RUNE_PAINT = np.array([52, 120, 205], np.float32)  # the runes in the colour map: Hjalti's blue, as lit paint
RIDGE_FACE = (0.1668, 0.1812)
SEAM_TWISTS = 9  # full twists round the seam (18 crossings)


def load_glow(stage):
    return np.asarray(Image.open(GLOW / f"stage-{stage}_glow.png").convert("RGB"), np.float32)


def crop(img, x0, y0, x1, y1):
    return img[y0:y1, x0:x1]


def runes():
    g1, g2, g3, g4 = (load_glow(i) for i in (1, 2, 3, 4))
    leg = crop(g1, 58, 484, 134, 661)
    brow_half = np.clip(crop(g3, 569, 582, 624, 673) - crop(g2, 569, 582, 624, 673), 0, 255)
    brow = np.concatenate([brow_half[:, ::-1], brow_half[:, 1:]], axis=1)  # mirrored across the head's UV seam
    back = np.clip(crop(g4, 185, 37, 802, 121) - crop(g3, 185, 37, 802, 121), 0, 255)
    return {k: smooth_up(r) for k, r in {"leg": leg, "brow": brow, "back": back}.items()}


def smooth_up(rune, factor=6):
    """The glow-map runes are small (the brow is ~55 x 90 px): upsampled smoothly so they don't step when enlarged."""
    im = Image.fromarray(np.clip(rune, 0, 255).astype(np.uint8))
    im = im.resize((im.width * factor, im.height * factor), Image.LANCZOS).filter(ImageFilter.GaussianBlur(factor * 0.45))
    return np.asarray(im, np.float32)


def sample(img, x, y):
    """Bilinear sample of img (h, w, c) at float pixel coords; outside = 0."""
    h, w = img.shape[:2]
    x0 = np.floor(x).astype(int)
    y0 = np.floor(y).astype(int)
    fx, fy = (x - x0)[..., None], (y - y0)[..., None]
    out = np.zeros(x.shape + (img.shape[2],), np.float32)
    for dy in (0, 1):
        for dx in (0, 1):
            xi, yi = x0 + dx, y0 + dy
            ok = (xi >= 0) & (xi < w) & (yi >= 0) & (yi < h)
            wgt = (fx if dx else 1 - fx) * (fy if dy else 1 - fy)
            v = np.zeros_like(out)
            v[ok] = img[yi[ok], xi[ok]]
            out += v * wgt
    return out


def place(glow, rune, cx, cy, size):
    """Paints rune centred at (cx, cy) px, its longer side `size` px, into glow (max blend)."""
    h, w = rune.shape[:2]
    s = size / max(h, w)
    ys, xs = np.mgrid[0:N, 0:N].astype(np.float32)
    rx = (xs - cx) / s + w / 2
    ry = (ys - cy) / s + h / 2
    box = (rx > -1) & (rx < w) & (ry > -1) & (ry < h)
    val = np.zeros((N, N, 3), np.float32)
    val[box] = sample(rune, rx[box], ry[box])
    np.maximum(glow, val, out=glow)


def place_ring(glow, rune, cx, cy, r_in, r_out, copies):
    """Paints rune `copies` times round the annulus, along it (its length round, its height across)."""
    ys, xs = np.mgrid[0:N, 0:N].astype(np.float32)
    dx, dy = xs - cx, ys - cy
    r = np.hypot(dx, dy)
    band = (r >= r_in - 2) & (r <= r_out + 2)
    theta = (np.arctan2(dy, dx) / (2 * np.pi)) % 1.0
    h, w = rune.shape[:2]
    across = (r - r_in) / (r_out - r_in)        # 0 inner edge .. 1 outer edge
    along = (theta * copies) % 1.0
    # Keep the rune's own proportions where it fits: inset a little so its tips don't touch the band edges.
    inset = 0.04
    ry = (1 - (across - inset) / (1 - 2 * inset)) * h  # the inner UV edge is the ridge's lower edge: upright
    rx = along * w
    val = np.zeros((N, N, 3), np.float32)
    val[band] = sample(rune, rx[band], ry[band])
    np.maximum(glow, val, out=glow)


def twist(cx, cy, r_in, r_out, twists, amplitude=0.30, core=1.5, halo=3.2):
    """Two mirrored sine lines round the annulus (r_in..r_out px), crossing on its centre line `2 * twists` times.
    Returns a 0..1 glow mask: a bright core with a soft halo, by true distance to each line."""
    ys, xs = np.mgrid[0:N, 0:N].astype(np.float32)
    dx, dy = xs - cx, ys - cy
    r = np.hypot(dx, dy)
    band = (r >= r_in - 3) & (r <= r_out + 3)
    theta = np.arctan2(dy, dx)
    height = r_out - r_in
    mid = (r_in + r_out) / 2
    out = np.zeros((N, N), np.float32)
    rr, th = r[band], theta[band]
    phase = twists * th                         # a whole number of periods round: seamless
    wave = amplitude * height * np.sin(phase)   # px from the centre line
    slope = amplitude * height * twists * np.cos(phase) / mid  # d(across px)/d(along px), for true distance
    norm = np.sqrt(1 + slope * slope)
    best = np.zeros_like(rr)
    for sign in (1, -1):
        d = np.abs(rr - (mid + sign * wave)) / norm
        v = np.maximum(np.clip(1.2 - d / core, 0, 1), 0.55 * np.exp(-(d / halo) ** 2))
        best = np.maximum(best, v)
    # keep it on the ridge face: fade out over the last pixel at each edge
    edge = np.clip(np.minimum(rr - r_in, r_out - rr) + 1, 0, 1)
    out[band] = best * edge
    return out


def twist_mesh(v, uvs, tris, twists, amplitude=0.30, core=1.5, halo=3.2):
    """The seam twist drawn through the ridge face's own triangles (2026-11-25: drawn on a perfect circle it kinked at
    each of the ridge's 20 flat segments). Each face vertex gets its place round the seam (segment / 20) and across it
    (0 lower edge, 1 upper); each triangle is rasterised with those interpolated the way the GPU does, and the two
    mirrored sine lines are drawn in that space. Returns a 0..1 glow mask."""
    r = np.linalg.norm(v[:, :2], axis=1)
    face = (np.abs(r - r.max()) < 0.01) & (np.abs(v[:, 2]) < 0.3)   # the ridge's outer vertical face
    ang = np.arctan2(v[:, 1], v[:, 0])
    seg = np.round((ang % (2 * np.pi)) / (2 * np.pi) * 20).astype(int) % 20
    along_v = seg / 20.0
    across_v = (v[:, 2] > 0).astype(np.float32)
    uv_px = uvs * N
    band_px = float(np.median(np.abs(np.hypot(uvs[face & (across_v > 0), 0] - 0.25, uvs[face & (across_v > 0), 1] - 0.25)).mean()
                    - np.hypot(uvs[face & (across_v == 0), 0] - 0.25, uvs[face & (across_v == 0), 1] - 0.25).mean()) * N)
    round_px = 2 * np.pi * 0.174 * N
    out = np.zeros((N, N), np.float32)
    pad = 1.5
    for tri in tris:
        if not face[tri].all():
            continue
        a = along_v[tri].copy()
        if a.max() - a.min() > 0.5:          # the triangle across the wrap: 19/20 .. 0 -> 19/20 .. 1
            a[a < 0.5] += 1.0
        c = across_v[tri]
        P = uv_px[tri]
        x0, y0 = np.floor(P.min(0) - pad).astype(int)
        x1, y1 = np.ceil(P.max(0) + pad).astype(int)
        ys, xs = np.mgrid[y0:y1 + 1, x0:x1 + 1].astype(np.float64)
        (ax, ay), (bx, by), (cx, cy) = P
        den = (by - cy) * (ax - cx) + (cx - bx) * (ay - cy)
        if abs(den) < 1e-9:
            continue
        w0 = ((by - cy) * (xs - cx) + (cx - bx) * (ys - cy)) / den
        w1 = ((cy - ay) * (xs - cx) + (ax - cx) * (ys - cy)) / den
        w2 = 1 - w0 - w1
        # inside, plus a pixel or so of bleed past the edges so filtering doesn't pull in the bevel colour
        tol = pad / max(np.ptp(P[:, 0]), np.ptp(P[:, 1]), 1.0)
        inside = (w0 >= -tol) & (w1 >= -tol) & (w2 >= -tol)
        along = w0 * a[0] + w1 * a[1] + w2 * a[2]
        across = np.clip(w0 * c[0] + w1 * c[1] + w2 * c[2], -0.1, 1.1)
        phase = 2 * np.pi * twists * along
        wave = amplitude * np.sin(phase)                       # in band heights from the centre line
        slope = amplitude * band_px * 2 * np.pi * twists * np.cos(phase) / round_px
        norm = np.sqrt(1 + slope * slope)
        best = np.zeros_like(along)
        for sign in (1, -1):
            d = np.abs(across - (0.5 + sign * wave)) * band_px / norm
            best = np.maximum(best, np.maximum(np.clip(1.2 - d / core, 0, 1), 0.55 * np.exp(-(d / halo) ** 2)))
        best[~inside] = 0
        sub = out[y0:y1 + 1, x0:x1 + 1]
        np.maximum(sub, best.astype(np.float32), out=sub)
    return out


DWEMER = HERE / "vanilla-source" / "dwemer" / "textures" / "dungeons" / "dwemerruins"
PORT_C, PORT_R = (553.0, 268.0), 168.0   # the riveted porthole in dwemetalsheet01: centre and outer radius (px)
BRIGHTEN = 1.30                          # a little brighter than the ruin walls, so it's easy to spot
SPEC_SCALE = 1.2
PBR_ROUGH_BASE = 0.58   # PBR roughness before wear (was 0.78; lower = shinier)
PBR_METAL_LIFT = 1.15   # PBR albedo lift on the metal, for brighter metallic reflections
PLAIN_SCALE = 1.9                        # the plain metal's scale on the sphere


def upscale(img, f):
    mode = "RGBA" if img.shape[2] == 4 else "RGB"
    im = Image.fromarray(np.clip(img, 0, 255).astype(np.uint8), mode)
    return np.asarray(im.resize((int(im.width * f), int(im.height * f)), Image.BICUBIC), np.float32)


def dwemer_sheet():
    rgb = np.asarray(Image.open(DWEMER / "dwemetalsheet01.png").convert("RGB"), np.float32)
    nrm = np.asarray(Image.open(DWEMER / "dwemetalsheet01_n.png").convert("RGBA"), np.float32)
    return rgb, nrm


def mirror_tile(crop):
    """Fills N x N by tiling crop, mirrored every other tile in each direction, so the tiles meet without seams."""
    h, w = crop.shape[:2]
    row = np.concatenate([crop, crop[:, ::-1]], axis=1)
    blk = np.concatenate([row, row[::-1]], axis=0)
    reps = (N // blk.shape[0] + 1, N // blk.shape[1] + 1) + (1,) * (crop.ndim - 2)
    return np.tile(blk, reps)[:N, :N].astype(np.float32)


def ring_circle(height, cx, cy, radius, width, depth):
    ys, xs = np.mgrid[0:N, 0:N].astype(np.float32)
    r = np.hypot(xs - cx, ys - cy)
    height -= depth * np.clip(1 - np.abs(r - radius) / width, 0, 1)


def main(npz, nif_in, nif_out):
    OUT.mkdir(exist_ok=True)
    d = np.load(npz)
    v, uv, t = d["v"], d["uv"].astype(np.float64), d["t"]

    # --- UV islands (connected by shared vertices) ---
    parent = list(range(len(v)))

    def find(a):
        while parent[a] != a:
            parent[a] = parent[parent[a]]
            a = parent[a]
        return a

    for a, b, c in t:
        for x, y in ((a, b), (b, c)):
            rx, ry = find(x), find(y)
            if rx != ry:
                parent[rx] = ry
    root = np.array([find(i) for i in range(len(v))])
    new = uv.copy()
    ring_vs = None
    for r_id in np.unique(root):
        vs = np.nonzero(root == r_id)[0]
        z = v[vs, 2]
        rad = np.linalg.norm(v[vs, :2], axis=1)
        if z.min() >= 2.4:                      # face +Z: stays
            kind = "face+"
        elif z.max() <= -2.4:                   # face -Z: to the top-right quadrant
            kind = "face-"
            new[vs, 0] += 0.5
        elif np.abs(z).max() <= 0.32:           # the equator ring (the seam): stays
            kind = "ring"
            ring_vs = vs
        else:                                   # a shoulder patch: to the bottom-left quadrant
            kind = "shoulder"
            f = uv[vs, 1] - np.floor(uv[vs, 1].min())
            new[vs, 0] = 0.05 + (uv[vs, 0] - 0.016) / 0.140 * 0.40
            new[vs, 1] = 0.55 + (f - 0.134) / 0.231 * 0.40
        print(f"island {r_id}: {kind}, {len(vs)} verts")
    assert ring_vs is not None
    ring_r = np.hypot(uv[ring_vs, 0] - 0.25, uv[ring_vs, 1] - 0.25)
    r_in, r_out = ring_r.min() * N, ring_r.max() * N
    disc_r = 0.143 * N
    print(f"ring radii {r_in:.0f}..{r_out:.0f} px, disc {disc_r:.0f} px")

    # --- patch the UVs into the NIF ---
    data = bytearray(open(nif_in, "rb").read())
    old = uv.astype(np.float16).view(np.uint16)
    for k in range(len(v)):
        o = UV_OFFSET + UV_STRIDE * k
        assert bytes(data[o:o + 4]) == old[k].tobytes(), f"vertex {k}: UV bytes don't match; the mesh changed"
        data[o:o + 4] = new[k].astype(np.float16).tobytes()
    open(nif_out, "wb").write(bytes(data))
    print("UVs written to", nif_out)

    # --- textures ---
    R = runes()
    c1 = (0.25 * N, 0.25 * N)
    c2 = (0.75 * N, 0.25 * N)

    def to_mask(layer):
        """One rune layer's coverage, 0..1: the faint fringe dropped (compression noise in the source glow maps),
        then a smoothstep for a soft edge and a solid core."""
        cover = layer.max(2)
        if not (cover > 8).any():
            return cover * 0
        m = np.clip(cover / max(np.percentile(cover[cover > 8], 97), 1.0), 0, 1)
        m = np.clip((m - 0.18) / 0.82, 0, 1)
        return m * m * (3 - 2 * m)

    faces = np.zeros((N, N, 3), np.float32)
    place(faces, R["brow"], *c1, size=disc_r * 1.25)
    place(faces, R["leg"], *c2, size=disc_r * 1.45)
    # The seam (user's design, 2026-11-25): two lines twisting round each other along the ridge, crossing on its centre
    # line, a whole number of twists so it ties back into itself. A simplified back rune, which curves on his body.
    seam_mask = twist_mesh(v, new, t, twists=SEAM_TWISTS)
    face_mask = to_mask(faces)
    mask = np.maximum(face_mask, seam_mask)
    # One colour, Hjalti's blue (no whitened cores: those read pale in game). Brightness is the shader's multiplier.
    glow = mask[..., None] * BLUE[None, None, :]

    # Engraving only on the faces: on the thin seam ridge a widened groove smeared dark over its bevels.
    # Every rune, faces and seam alike, is a recessed groove (2026-11-25: the user asked for them imprinted, and the
    # seam didn't match the faces). The faces' groove is widened a little; the seam's stays on its thin ridge face.
    def soften(m, grow):
        im = Image.fromarray((m * 255).astype(np.uint8))
        if grow:
            im = im.filter(ImageFilter.MaxFilter(grow))
        return np.asarray(im.filter(ImageFilter.GaussianBlur(1.6)), np.float32) / 255
    groove = np.maximum(soften(face_mask, 5), soften(seam_mask, 3))

    # height: the rune grooves (the faces get the Dwemer porthole's own rivet ring instead of a drawn circle)
    height = -groove * 1.0

    # Dwemer metal (user, 2026-11-25), from the vanilla Dwemer ruins sheet (dwemetalsheet01): its plain grimy middle
    # column mirror-tiled over everything, and its riveted porthole scaled onto each face disc, the rune over its
    # centre. Colour, normal detail and specular come from the vanilla maps; the rune engraving is blended in.
    sheet, sheet_n = dwemer_sheet()
    # clear of the sheet's small round vent (around 435, 450), and scaled up so the patches show few mirror repeats
    plain = upscale(sheet[520:1010, 480:712], PLAIN_SCALE)
    plain_n = upscale(sheet_n[520:1010, 480:712], PLAIN_SCALE)
    base = mirror_tile(plain)
    base_n = mirror_tile(plain_n)
    ys, xs = np.mgrid[0:N, 0:N].astype(np.float32)
    for c in (c1, c2):
        rr = np.hypot(xs - c[0], ys - c[1])
        inside = rr <= disc_r + 2
        s_ = PORT_R / (disc_r * 0.97)                 # texture px -> source px
        sx = (xs[inside] - c[0]) * s_ + PORT_C[0]
        sy = (ys[inside] - c[1]) * s_ + PORT_C[1]
        blend = np.clip((disc_r + 2 - rr[inside]) / 4, 0, 1)[:, None]
        base[inside] = base[inside] * (1 - blend) + sample(sheet, sx, sy) * blend
        base_n[inside] = base_n[inside] * (1 - blend) + sample(sheet_n, sx, sy) * blend
    base = base * BRIGHTEN
    # The groove's edge is dark (engraved); inside, the rune is painted blue in the colour map too, so it reads blue
    # even where the engine's emissive is weak (2026-11-25: on the faces the glow vanished over a dark groove).
    edge = np.clip(groove - mask, 0, 1)[..., None]
    diffuse = base * (1 - edge) + GROOVE * edge
    diffuse = diffuse * (1 - mask[..., None]) + RUNE_PAINT * mask[..., None]
    Image.fromarray(np.clip(diffuse, 0, 255).astype(np.uint8)).save(OUT / "HjaltiSphere.png")

    # normal: the vanilla map's detail, with the rune grooves' slopes added
    gy, gx = np.gradient(height)
    k = 4.0  # the imprint's depth in the normal map
    src = base_n[..., :3] / 255 * 2 - 1
    nrm = np.dstack([src[..., 0] - gx * k, src[..., 1] - gy * k, np.maximum(src[..., 2], 0.2)])
    nrm /= np.linalg.norm(nrm, axis=2, keepdims=True)
    spec = np.clip(base_n[..., 3] / 255 * SPEC_SCALE - 0.35 * groove, 0, 1)  # the vanilla specular, duller in the grooves
    n_rgba = np.dstack([(nrm * 0.5 + 0.5) * 255, spec * 255])
    Image.fromarray(np.clip(n_rgba, 0, 255).astype(np.uint8), "RGBA").save(OUT / "HjaltiSphere_n.png")

    Image.fromarray(np.clip(glow, 0, 255).astype(np.uint8)).save(OUT / "HjaltiSphere_g.png")

    # --- TruePBR set (Community Shaders), for the Hjalti Canidae Fur Shells PBR override (2026-11-25) ---
    # albedo (slot 0) = the colour map without the engraved edge's darkness doubled into AO; normal (1) the same;
    # emissive (2) = the glow; rmaos (5): R roughness, G metallic, B ambient occlusion, A specular level.
    pbr = OUT / "pbr"
    pbr.mkdir(exist_ok=True)
    edge2 = np.clip(groove - mask, 0, 1)
    # metal reflects its albedo: lifted a little so the highlights read as bronze (user: shinier, 2026-11-25)
    albedo = np.clip(base * PBR_METAL_LIFT, 0, 255) * (1 - mask[..., None]) + RUNE_PAINT * mask[..., None]  # the groove is AO
    Image.fromarray(np.clip(albedo, 0, 255).astype(np.uint8)).save(pbr / "HjaltiSphere.png")
    Image.fromarray(np.clip(n_rgba[..., :3], 0, 255).astype(np.uint8)).save(pbr / "HjaltiSphere_n.png")
    # TruePBR reads the emissive map as linear: the sRGB blue there came out pale cyan, washing to white (2026-11-25).
    # Converted to linear so it stays Hjalti's deep blue; brightness is the PBR mesh's own multiplier (2.5).
    g01 = np.clip(glow / 255, 0, 1)
    glow_lin = np.where(g01 <= 0.04045, g01 / 12.92, ((g01 + 0.055) / 1.055) ** 2.4) * 255
    Image.fromarray(np.clip(glow_lin, 0, 255).astype(np.uint8)).save(pbr / "HjaltiSphere_g.png")
    vspec = base_n[..., 3] / 255                                   # the vanilla specular: worn bright metal is shinier
    rough = np.clip(PBR_ROUGH_BASE - 0.40 * vspec, 0.18, 0.75) * (1 - mask) + 0.45 * mask  # worn bright spots glossiest
    metal = np.clip(1.0 - mask, 0, 1)                              # Dwemer plate is fully metal; the rune inlay isn't
    ao = np.clip(1 - 0.65 * edge2 - 0.25 * groove * (1 - mask), 0.2, 1)
    spec_level = np.full_like(rough, 0.5)
    rmaos = np.dstack([rough, metal, ao, spec_level]) * 255
    Image.fromarray(np.clip(rmaos, 0, 255).astype(np.uint8), "RGBA").save(pbr / "HjaltiSphere_rmaos.png")

    # a preview: diffuse with the glow added, UV wireframe over it
    prev = Image.fromarray(np.clip(diffuse + glow * 1.2, 0, 255).astype(np.uint8)).resize((1024, 1024))
    from PIL import ImageDraw
    dr = ImageDraw.Draw(prev, "RGBA")
    for tri in t:
        p = [(float(new[i, 0]) * 1024, float(new[i, 1] - np.floor(new[tri, 1].min())) * 1024) for i in tri]
        dr.polygon(p, outline=(255, 255, 0, 90))
    prev.save(OUT / "preview_uv.png")
    print("textures written to", OUT)


if __name__ == "__main__":
    main(*sys.argv[1:4])
