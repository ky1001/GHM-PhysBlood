# GHM PhysBlood: pack the blood-surface map of Cazanu Blood Pools (used with his permission - see THIRD_PARTY.md; the
# textures themselves are not in this repository) into the detail atlas the world surface shaders read (ghmpb_caz.h),
# for the pool detail drawn the way GHM PhysBlood for Arma 3 draws it:
#   python make_caz_atlas.py <folder with Blood_Albedo.dds Blood_Normal.dds> <out.vtf>
# Atlas 2048 x 2048 RGBA8 (Lua copies it into the material-table render target, GPU.MatTable in cl_gpu.lua):
#   blood tile  1920 x 1920 at (64, 64), a 64 texel wrapped gutter round it (his 2048 x 2048 tile, resampled seamlessly)
#   the material table is drawn over the far corner of the gutter at run time (texels [0, 64) x [0, 8))
#   texel: r = albedo luminance / mean / 2.5 (luminance of the stored values, weights .3 .59 .11, as the Arma hook reads it),
#          g = 0.5 (unused), b, a = tangent normal x, y * 0.5 + 0.5
import struct, sys
import numpy as np
from PIL import Image

def load_dds(path):
    d = open(path, 'rb').read()
    assert d[:4] == b'DDS ', path
    h = struct.unpack('<31I', d[4:128])
    H, W = h[2], h[3]
    off = 148 if d[84:88] == b'DX10' else 128
    return np.frombuffer(d[off:off + W * H * 4], dtype=np.uint8).reshape(H, W, 4).astype(np.float64) / 255.0

def resize_wrapped(a, n):
    # resample a seamless tile to n x n keeping the wrap (3 x 3 tiles, resize, take the middle)
    big = np.tile(a, (3, 3))
    out = np.array(Image.fromarray(big.astype(np.float32), mode='F').resize((3 * n, 3 * n), Image.LANCZOS))
    return out[n:2 * n, n:2 * n]

def place(atlas, tile, x0, y0, region):
    n = tile.shape[0]
    rx0, ry0, rx1, ry1 = region
    ys = (np.arange(ry0, ry1) - y0) % n
    xs = (np.arange(rx0, rx1) - x0) % n
    atlas[ry0:ry1, rx0:rx1] = tile[np.ix_(ys, xs)]

def write_vtf(path, rgba8):
    H, W = rgba8.shape[:2]
    flags = 0x1 | 0x4 | 0x8 | 0x100 | 0x200          # point sample, clamp s / t, no mip, no lod (copied texel for texel)
    hdr = b'VTF\0' + struct.pack('<2I I H H I H H 4x 3f 4x f I B I B B H', 7, 2, 80, W, H, flags, 1, 0,
                                 0.1, 0.02, 0.02, 1.0, 12, 1, 0xFFFFFFFF, 0, 0, 1)
    hdr = hdr.ljust(80, b'\0')
    bgra = rgba8[..., [2, 1, 0, 3]]                  # IMAGE_FORMAT_BGRA8888
    open(path, 'wb').write(hdr + bgra.tobytes())

src, out = sys.argv[1], sys.argv[2]
alb, nrm = load_dds(src + '/Blood_Albedo.dds'), load_dds(src + '/Blood_Normal.dds')
N = 1920
lum = alb[..., :3] @ np.array([0.3, 0.59, 0.11])
mean = lum.mean()
lum = resize_wrapped(lum, N)
nx, ny = resize_wrapped(nrm[..., 0] * 2 - 1, N), resize_wrapped(nrm[..., 1] * 2 - 1, N)
tile = np.stack([np.clip(lum / mean / 2.5, 0, 1), np.full_like(lum, 0.5),
                 np.clip(nx * 0.5 + 0.5, 0, 1), np.clip(ny * 0.5 + 0.5, 0, 1)], -1)
atlas = np.empty((2048, 2048, 4))
atlas[...] = (0.4, 0.5, 0.5, 0.5)                    # neutral: luminance ratio 1, flat normal
place(atlas, tile, 64, 64, (0, 0, 2048, 2048))
rgba8 = np.clip(np.round(atlas * 255), 0, 255).astype(np.uint8)
write_vtf(out, rgba8)
print('%s: 2048 x 2048, albedo mean luminance %.4f, tile %d' % (out, mean, N))
