import struct, sys, os, glob
PKG_FilterEditorOnly = 0x80000000
class R:
    def __init__(s, b, p=0): s.b=b; s.p=p
    def i32(s): v=struct.unpack_from('<i',s.b,s.p)[0]; s.p+=4; return v
    def u32(s): v=struct.unpack_from('<I',s.b,s.p)[0]; s.p+=4; return v
    def i64(s): v=struct.unpack_from('<q',s.b,s.p)[0]; s.p+=8; return v
    def u16(s): v=struct.unpack_from('<H',s.b,s.p)[0]; s.p+=2; return v
    def skip(s,n): s.p+=n
    def fstr(s):
        n=s.i32()
        if n==0: return ''
        if n>0:
            if n>len(s.b)-s.p: raise ValueError('bad fstring %d'%n)
            v=s.b[s.p:s.p+n]; s.p+=n; return v.rstrip(b'\0').decode('latin-1')
        n=-n
        if 2*n>len(s.b)-s.p: raise ValueError('bad fstring')
        v=s.b[s.p:s.p+2*n]; s.p+=2*n; return v.decode('utf-16-le').rstrip('\0')

def parse(b):
    r=R(b); info={}
    if r.u32()!=0x9E2A83C1: raise ValueError('not a package')
    leg=r.i32(); info['legacy']=leg
    if leg!=-4: r.i32()
    ue4=r.i32(); ue5=0
    if leg<=-8: ue5=r.i32()
    info['ue4']=ue4; info['ue5']=ue5
    lic=r.i32()
    if ue5>=1016: r.skip(20); r.i32()
    if leg<=-2:
        fmt='enums' if leg>-3 else ('guids' if leg>-6 else 'opt')
        n=r.i32()
        if not 0<=n<=4096: raise ValueError('bad custom versions %d'%n)
        for _ in range(n):
            if fmt=='enums': r.skip(8)
            elif fmt=='guids': r.skip(20); r.fstr()
            else: r.skip(20)
    if ue5<1016: r.i32()  # total header size
    info['pkgname']=r.fstr()
    flags=r.u32(); info['flags']=flags; ed=not (flags & PKG_FilterEditorOnly)
    info['cooked']= not ed
    r.i32(); r.i32()  # names
    if ue5>=1008: r.i32(); r.i32()
    if ed and ue4>=516: r.fstr()
    if ue4>=459: r.i32(); r.i32()
    r.i32(); r.i32(); r.i32(); r.i32()
    if ue5>=1015: r.skip(16)
    if ue5>=1014: r.i32()
    r.i32()
    if ue4>=384: r.i32(); r.i32()
    if ue4>=510: r.i32()
    info['thumb_off_pos']=r.p; info['thumb_off']=r.i32()
    if ue5>=1018: r.i32(); r.i32()
    if ue5<1016: r.skip(16)
    if ed:
        if ue4>=518: r.skip(16)
        if 518<=ue4<520: r.skip(16)
    g=r.i32()
    if not 0<=g<=1000: raise ValueError('bad generations %d'%g)
    r.skip(8*g)
    if ue4>=336:
        info['engine']='%d.%d.%d-%d %s'%(r.u16(),r.u16(),r.u16(),r.u32(),r.fstr())
    else: r.u32()
    if ue4>=444: r.skip(10); r.fstr()
    r.u32(); nc=r.i32()
    if nc: raise ValueError('compressed chunks')
    r.u32(); n=r.i32()
    if not 0<=n<=1000: raise ValueError('bad cook list')
    for _ in range(n): r.fstr()
    if leg>-7: r.i32()
    info['ar_off']=r.i32()
    return info

def thumbs(b, off):
    r=R(b,off); n=r.i32(); out=[]
    if not 0<=n<=64: raise ValueError('bad thumb count %d'%n)
    for _ in range(n):
        cls=r.fstr(); path=r.fstr(); fo=r.i32()
        rr=R(b,fo); w=rr.i32(); h=rr.i32(); sz=rr.i32()
        data=b[rr.p:rr.p+sz]
        kind='png' if data[:4]==b'\x89PNG' else ('jpg' if data[:2]==b'\xff\xd8' else ('none' if sz==0 else 'raw?'))
        out.append((cls,path,w,h,sz,kind))
    return out

def assetreg(b, off, info):
    r=R(b,off)
    if not info['cooked'] and info['ue4']>=521: r.i64()
    n=r.i32(); recs=[]
    if not 0<=n<=4096: raise ValueError('bad AR count %d'%n)
    for _ in range(n):
        path=r.fstr(); cls=r.fstr(); t=r.i32(); tags={}
        if not 0<=t<=4096: raise ValueError('bad tag count')
        for _ in range(t): k=r.fstr(); tags[k]=r.fstr()
        recs.append((path,cls,tags))
    return recs

if __name__=='__main__':
    files=sorted(glob.glob(sys.argv[1]+'/**/*.uasset',recursive=True)+glob.glob(sys.argv[1]+'/**/*.umap',recursive=True))
    stats={}
    for f in files:
        b=open(f,'rb').read(); name=f.split('TestAssets/')[-1]
        try:
            i=parse(b)
            t=thumbs(b,i['thumb_off']) if i['thumb_off']>0 else []
            a=assetreg(b,i['ar_off'],i) if i['ar_off']>0 else []
            cls=a[0][1] if a else '?'
            key=('cooked' if i['cooked'] else 'editor', bool(t))
            stats[key]=stats.get(key,0)+1
            print(f"{name[:70]:70} L{i['legacy']} ue4={i['ue4']} ue5={i['ue5']} {'COOKED' if i['cooked'] else 'editor'} eng={i.get('engine','?')[:18]} cls={cls[:40]} thumbs={[(x[0],x[2],x[3],x[4],x[5]) for x in t]}")
        except Exception as e:
            print(f"{name[:70]:70} ERROR {e}")
    print(stats)
