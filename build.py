import struct, subprocess, os, hashlib, stat

os.chdir('/workspace/lanix-rockchip/hybrid-boot')

def parse(d):
    off = 0
    ents = []
    while True:
        h = d[off:off+110]
        fl = lambda i: int(h[6+8*i:14+8*i], 16)
        ns = fl(11)
        fsz = fl(6)
        name = d[off+110:off+110+ns-1].decode()
        ds = (off+110+ns+3)//4*4
        data = d[ds:ds+fsz]
        off = (ds+fsz+3)//4*4
        if name == 'TRAILER!!!':
            break
        ents.append([name, fl(1), data])
    return ents

def emit(name, mode, data, ino):
    nb = name.encode() + b'\0'
    fields = [ino, mode, 0, 0, 2 if stat.S_ISDIR(mode) else 1, 0, len(data), 0, 0, 0, 0, len(nb), 0]
    h = b'070701' + b''.join(b'%08X' % f for f in fields)
    out = h + nb
    out += b'\0' * ((4 - len(out) % 4) % 4)
    out += data
    out += b'\0' * ((4 - len(out) % 4) % 4)
    return out

stock_cpio = open('stock/ramdisk.cpio', 'rb').read()
ents = parse(stock_cpio)
bb = open('rd/sbin/busybox_hybrid', 'rb').read()
bm = open('bootmenu/bootmenu', 'rb').read()
ini = open('rd/init', 'rb').read()

has_bin_dir = any(name == 'bin' for name, _, _ in ents)
out = b''
ino = 1
done_init = False
done_bb = False

if not has_bin_dir:
    out += emit('bin', 0o40755, b'', ino); ino += 1
    out += emit('bin/bootmenu', 0o100750, bm, ino); ino += 1

for name, mode, data in ents:
    if name == 'init':
        out += emit('init.android', mode, data, ino); ino += 1
        out += emit('init', 0o100750, ini, ino); ino += 1
        done_init = True
        continue
    out += emit(name, mode, data, ino); ino += 1
    if name == 'bin' and has_bin_dir:
        out += emit('bin/bootmenu', 0o100750, bm, ino); ino += 1
    if name == 'sbin/mkdosfs':
        out += emit('sbin/busybox_hybrid', 0o100750, bb, ino); ino += 1
        done_bb = True

assert done_init, 'stock init not found'
assert done_bb, 'sbin/mkdosfs anchor not found'

out += emit('TRAILER!!!', 0, b'', 0)
out += b'\0' * ((512 - len(out) % 512) % 512)
open('ramdisk_hybrid_v2.1.cpio', 'wb').write(out)

# Verify roundtrip of stock cpio
chk = b''
i = 1
for name, mode, data in ents:
    chk += emit(name, mode, data, i); i += 1
re = parse(chk + emit('TRAILER!!!', 0, b'', 0))
print('stock re-emit identical entries:', [(a[0], a[1], a[2]) for a in re] == [(a[0], a[1], a[2]) for a in ents])

# Verify new cpio parses cleanly and contains required entries
new_ents = {a[0]: (a[1], len(a[2])) for a in parse(out)}
for req in ('init', 'init.android', 'sbin/busybox_hybrid', 'bin', 'bin/bootmenu'):
    assert req in new_ents, f'missing {req} in new ramdisk'
print('verified entries:', {k: (oct(new_ents[k][0]), new_ents[k][1]) for k in ('init', 'init.android', 'sbin/busybox_hybrid', 'bin/bootmenu')})

gz = subprocess.run(['gzip', '-9', '-n', '-c', 'ramdisk_hybrid_v2.1.cpio'], capture_output=True, check=True).stdout
open('ramdisk_hybrid_v2.1.cpio.gz', 'wb').write(gz)

stock = open('../boot.img', 'rb').read()
ps = 2048
def pad(b): return b + b'\0' * ((ps - len(b) % ps) % ps)
k = open('stock/kernel.bin', 'rb').read()
s = open('stock/second.bin', 'rb').read()
hdr = bytearray(stock[:ps])
hdr[16:20] = struct.pack('<I', len(gz))
img = bytes(hdr) + pad(k) + pad(gz) + pad(s)

LIMIT = 32 * 1024 * 1024
assert len(img) <= LIMIT, f'image {len(img)} exceeds 32 MiB boot partition limit'
out_path = 'boot_hybrid_lanix_v2.1.img'
open(out_path, 'wb').write(img)
print('ramdisk gz:', len(gz), 'bytes')
print('image:', out_path, len(img), 'bytes (%.2f MiB / 32 MiB)' % (len(img) / (1024*1024)))
print('sha256:', hashlib.sha256(img).hexdigest())
