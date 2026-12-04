#!/usr/bin/env python3
# Minimal UEFI FV/FFS/section walker (read-only). Usage: fvparse.py <file> [--dump DIR]
import sys, struct, uuid, lzma, os
def g(b): return str(uuid.UUID(bytes_le=bytes(b)))
SECT={0x01:'COMPRESSION',0x02:'GUID_DEFINED',0x03:'DISPOSABLE',0x10:'PE32',0x11:'PIC',0x12:'TE',0x13:'DXE_DEPEX',0x14:'VERSION',0x15:'USER_INTERFACE',0x16:'COMPAT16',0x17:'FV_IMAGE',0x18:'FREEFORM_SUBTYPE_GUID',0x19:'RAW',0x1B:'PEI_DEPEX',0x1C:'MM_DEPEX'}
FT={1:'RAW',2:'FREEFORM',3:'SEC',4:'PEI_CORE',5:'DXE_CORE',6:'PEIM',7:'DRIVER',8:'COMBINED',9:'APPLICATION',0xa:'MM',0xb:'FV_IMAGE',0xf0:'PAD'}
LZMA_GUID='ee4e5898-3914-4259-9d6e-dc7bd79403cf'
dumpdir=None
out=[]
def p(depth,s): out.append('  '*depth+s)
def sections(buf,depth,ctx):
    off=0
    while off+4<=len(buf):
        sz=int.from_bytes(buf[off:off+3],'little'); t=buf[off+3]; hl=4
        if sz==0xffffff: sz=struct.unpack('<I',buf[off+4:off+8])[0]; hl=8
        if sz<hl: break
        body=buf[off+hl:off+sz]
        name=SECT.get(t,hex(t))
        extra=''
        if t==0x15: extra=' "'+body.decode('utf-16le').rstrip('\0')+'"'; ctx['ui']=body.decode('utf-16le').rstrip('\0')
        p(depth,f'SECT {name} off=0x{off:x} size=0x{sz:x}{extra}')
        if t==0x02:
            sg=g(body[:16]); doff,attr=struct.unpack('<HH',body[16:20])
            data=buf[off+doff:off+sz]
            p(depth+1,f'guid={sg} dataoff={doff} attr={attr}')
            if sg==LZMA_GUID:
                dec=lzma.LZMADecompressor(format=lzma.FORMAT_ALONE).decompress(data)
                p(depth+1,f'LZMA -> {len(dec)} bytes')
                sections(dec,depth+2,ctx)
        elif t==0x17:
            fvs(body,depth+1,0)
        elif t==0x19 and dumpdir:
            fn=os.path.join(dumpdir,f"{ctx.get('file','x')}_{off:x}.raw")
            open(fn,'wb').write(body)
            p(depth+1,f'RAW sig={body[:4]!r} len={len(body)} -> {fn}')
        elif t==0x19:
            p(depth+1,f'RAW sig={body[:4]!r} len={len(body)}')
        off+=sz; off=(off+3)&~3
def ffs(fv,hl,flen,depth):
    off=hl
    while off+24<=flen:
        hdr=fv[off:off+24]
        if hdr==b'\xff'*24: break
        name=g(hdr[:16]); typ=hdr[18]; attr=hdr[19]
        sz=int.from_bytes(hdr[20:23],'little'); fh=24
        if attr&1: sz=struct.unpack('<Q',fv[off+24:off+32])[0]; fh=32
        if sz==0 or sz==0xffffff: break
        p(depth,f'FILE {name} type={FT.get(typ,hex(typ))} off=0x{off:x} size=0x{sz:x} state=0x{hdr[23]:x}')
        if typ not in (0xf0,1):
            ctx={'file':name[:8]}
            sections(fv[off+fh:off+sz],depth+1,ctx)
        elif typ==1 and dumpdir:
            pass
        off+=sz; off=(off+7)&~7
def fvs(buf,depth,base):
    i=0
    while True:
        j=buf.find(b'_FVH',i)
        if j<0: break
        s=j-0x28
        if s<0: i=j+4; continue
        flen=struct.unpack('<Q',buf[s+0x20:s+0x28])[0]; hl=struct.unpack('<H',buf[s+0x30:s+0x32])[0]
        fsg=g(buf[s+0x10:s+0x20])
        if flen>len(buf)-s or flen<hl: i=j+4; continue
        p(depth,f'FV @0x{base+s:x} len=0x{flen:x} hdrlen=0x{hl:x} fs={fsg} attr=0x{struct.unpack("<I",buf[s+0x2c:s+0x30])[0]:x}')
        ffs(buf[s:s+flen],hl if not struct.unpack('<H',buf[s+0x34:s+0x36])[0] else ext(buf,s,hl),flen,depth+1)
        i=s+flen
def ext(buf,s,hl):
    eo=struct.unpack('<H',buf[s+0x34:s+0x36])[0]
    es=struct.unpack('<I',buf[s+eo+16:s+eo+20])[0]
    return (eo+es+7)&~7
if __name__=='__main__':
    data=open(sys.argv[1],'rb').read()
    if len(sys.argv)>3 and sys.argv[2]=='--dump': dumpdir=sys.argv[3]; os.makedirs(dumpdir,exist_ok=True)
    fvs(data,0,0)
    print('\n'.join(out))
