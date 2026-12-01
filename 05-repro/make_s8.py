import struct, zlib, gzip, io
BASE = '/mnt/e/pojia/meizu-note9-bl'
W = BASE + '/pro-channel-patcher/work'
kern_path = W + '/kernel_v26'
d = bytearray(open(kern_path, 'rb').read())
off = 0x3f0bc0
print('sel_write_enforce before', d[off:off + 8].hex())
d[off:off + 8] = bytes.fromhex('00008052c0035fd6')
open(kern_path, 'wb').write(bytes(d))
print('after', bytes(d[off:off + 8]).hex())

kern = bytes(d)
stock = open(BASE + '/skroot/boot_android10.img', 'rb').read()
ks = struct.unpack_from('<I', stock, 8)[0]
dz = zlib.decompressobj(16 + zlib.MAX_WBITS)
dz.decompress(stock[4096:4096 + ks])
dtb = dz.unused_data
buf = io.BytesIO()
with gzip.GzipFile(fileobj=buf, mode='wb', compresslevel=9, mtime=0) as gz:
    gz.write(kern)
k = buf.getvalue() + dtb
img = bytearray(open(BASE + '/boot-patched.img', 'rb').read())
struct.pack_into('<I', img, 8, len(k))
end_apatch = 0xFEA000
assert 4096 + len(k) < end_apatch
img[4096:4096 + len(k)] = k
img[4096 + len(k):end_apatch] = b'\0' * (end_apatch - 4096 - len(k))
cmd = bytes(img[64:64 + 512]).split(b'\0')[0]
if b'enforcing=0' not in cmd:
    cmd = cmd + b' androidboot.selinux=permissive enforcing=0'
    img[64:64 + 512] = cmd + b'\0' * (512 - len(cmd))
open(W + '/boot_pro_S8.img', 'wb').write(bytes(img))
print('boot_pro_S8.img ok kernel=%d' % len(k))
