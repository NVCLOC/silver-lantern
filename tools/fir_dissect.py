import sys,struct,os
d=open(sys.argv[1],"rb").read(); out=sys.argv[2]; os.makedirs(out,exist_ok=True)
model,=struct.unpack_from("<I",d,0); ver=d[0x10:0x20].split(b"\0")[0]
crc,hsz,doff=struct.unpack_from("<III",d,0x20)
s=0
for i,b in enumerate(d):
    if i not in (0x20,0x21,0x22,0x23): s+=b
print(f"model {model:08x} ver {ver} hdr_crc {crc:08x} calc~ {(~s)&0xffffffff:08x} hsz {hsz:x} data_off {doff:x} size {len(d):x}")
open(f"{out}/flasher.bin","wb").write(d[hsz:doff])
dcrc,items,ssz,hdsz,dsz,datasz=struct.unpack_from("<6I",d,doff)
print(f"data: crc {dcrc:08x} items {items} structsz {ssz:x} hdr+dir {hdsz:x} dir {dsz:x} data {datasz:x}")
for i in range(items):
    t,o,sz=struct.unpack_from("<3I",d,doff+0x18+i*0x28); name=d[doff+0x18+i*0x28+12:doff+0x18+i*0x28+0x28].split(b"\0")[0].decode()
    print(f" item {i} type {t:08x} off {o+doff:08x} size {sz:08x} {name}")
    blob=d[doff+o:doff+o+sz]
    if len(blob)!=sz:
        raise SystemExit(f"item {i} truncated: {len(blob)} of {sz} bytes")
    open(f"{out}/item{i}_{name or 'noname'}.bin","wb").write(blob)
