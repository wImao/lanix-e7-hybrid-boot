import struct, subprocess, os, hashlib, stat
os.chdir('/workspace/lanix-rockchip/hybrid-boot')

def parse(d):
    off=0; ents=[]
    while True:
        h=d[off:off+110]
        fl=lambda i:int(h[6+8*i:14+8*i],16)
        ns=fl(11); fsz=fl(6); name=d[off+110:off+110+ns-1].decode()
        ds=(off+110+ns+3)//4*4; data=d[ds:ds+fsz]
        off=(ds+fsz+3)//4*4
        if name=='TRAILER!!!': break
        ents.append([name, fl(1), data])
    return ents

def emit(name, mode, data, ino):
    nb=name.encode()+b'\0'
    fields=[ino, mode, 0, 0, 2 if stat.S_ISDIR(mode) else 1, 0, len(data), 0,0,0,0, len(nb), 0]
    h=b'070701'+b''.join(b'%08X'%f for f in fields)
    out=h+nb
    out+=b'\0'*((4-len(out)%4)%4)
    out+=data
    out+=b'\0'*((4-len(out)%4)%4)
    return out

stock_cpio=open('stock/ramdisk.cpio','rb').read()
ents=parse(stock_cpio)
bb=open('rd/sbin/busybox_hybrid','rb').read()
ini=open('rd/init','rb').read()
out=b''; ino=1; done_init=False
for name, mode, data in ents:
    if name=='init':
        out+=emit('init.android', mode, data, ino); ino+=1
        out+=emit('init', 0o100750, ini, ino); ino+=1
        done_init=True
        continue
    out+=emit(name, mode, data, ino); ino+=1
    if name=='sbin/mkdosfs':
        out+=emit('sbin/busybox_hybrid', 0o100750, bb, ino); ino+=1
assert done_init
out+=emit('TRAILER!!!', 0, b'', 0)
# pad to 512 like typical
out+=b'\0'*((512-len(out)%512)%512)
open('ramdisk_hybrid.cpio','wb').write(out)

# verify roundtrip of stock: re-emit stock unchanged and compare entries
chk=b''; i=1
for name,mode,data in ents:
    chk+=emit(name,mode,data,i); i+=1
re=parse(chk+emit('TRAILER!!!',0,b'',0))
print('stock re-emit identical entries:', [(a[0],a[1],a[2]) for a in re]==[(a[0],a[1],a[2]) for a in ents])

gz=subprocess.run(['gzip','-9','-n','-c','ramdisk_hybrid.cpio'],capture_output=True).stdout
open('ramdisk_hybrid.cpio.gz','wb').write(gz)
stock=open('../boot.img','rb').read()
ps=2048
def pad(b): return b+b'\0'*((ps-len(b)%ps)%ps)
k=open('stock/kernel.bin','rb').read(); s=open('stock/second.bin','rb').read()
hdr=bytearray(stock[:ps]); hdr[16:20]=struct.pack('<I',len(gz))
img=bytes(hdr)+pad(k)+pad(gz)+pad(s)
open('boot_hybrid_lanix.img','wb').write(img)
print('ramdisk gz',len(gz),'image',len(img), hashlib.sha256(img).hexdigest())
