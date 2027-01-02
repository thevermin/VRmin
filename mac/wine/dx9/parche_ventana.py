import struct,hashlib,sys
# dxmt9 0.3.0: que use su camino «winehq-owned-layer» con Wine 11.8 (ver README). Cambia una letra de un nombre y
# rehace el hash de esa página en la firma ad hoc.
p=sys.argv[1];d=bytearray(open(p,'rb').read())
n=b'\0get_win_data\0';assert d.count(n)==1
i=d.find(n)+1;
def firma(d):
    nc=struct.unpack_from('<I',d,16)[0];o=32
    for _ in range(nc):
        c,s=struct.unpack_from('<II',d,o)
        if c==0x1d: sig=struct.unpack_from('<I',d,o+8)[0]
        o+=s
    cnt=struct.unpack_from('>I',d,sig+8)[0];r=[]
    for k in range(cnt):
        t,off=struct.unpack_from('>II',d,sig+12+8*k);b=sig+off
        m=struct.unpack_from('>I',d,b)[0]
        if m==0xfade0c02:
            ho,_,_,ncode,lim,_=struct.unpack_from('>IIIIII',d,b+16);hs,ht,_,pg=d[b+36:b+40]
            r.append((b+ho,ncode,lim,hs,ht,1<<pg))
        else: print('blob',hex(t),hex(m),struct.unpack_from('>I',d,b+4)[0])
    return r
def ok(d):
    for h,nn,lim,hs,ht,pg in firma(d):
        f=hashlib.sha256 if ht==2 else hashlib.sha1
        if any(d[h+k*hs:h+k*hs+hs]!=f(d[k*pg:min(lim,(k+1)*pg)]).digest()[:hs] for k in range(nn)): return False
    return True
assert ok(d)
d[i:i+12]=b'get_win_datX'
assert not ok(d)
for h,nn,lim,hs,ht,pg in firma(d):
    f=hashlib.sha256 if ht==2 else hashlib.sha1;k=i//pg
    d[h+k*hs:h+k*hs+hs]=f(d[k*pg:min(lim,(k+1)*pg)]).digest()[:hs]
assert ok(d);open(p,'wb').write(d);print('bien',hex(i))
