"""El Tren: los materiales (los del Estudio, con terciopelo), lo que pasa por la ventana y las luces, comprimidos para el visor.
materia.py CRUDAS SALIDA [luz]   (con «luz», solo lo del horno)"""
import numpy as np, sys, shutil, importlib.util
from pathlib import Path
here=Path(__file__).resolve().parent; sys.path.insert(0,str(here.parent)); from astc import encode, context, SW
import astc_encoder as A
E_=importlib.util.spec_from_file_location('m',here.parent/'estudio/materia.py'); e=importlib.util.module_from_spec(E_); E_.loader.exec_module(e)
def velvet():   # pelo corto, peinado en manchones
    lay=e.soft(2.4,9); fuzz=e.field(np.exp(-((e.r-300)/120)**2)); n=len(e.layers); e.add(lay*7+fuzz*.55,.88+.03*fuzz,.58+.055*lay+.030*fuzz,.45); return e.layers.pop(n)
if __name__=='__main__':
    raw,out=Path(sys.argv[1]),Path(sys.argv[2]); light=sys.argv[3:]==['luz']
    def pack(a,mips,to):
        h,w=a.shape[:2]; a=a.astype('f4'); c=context(); b=[]
        while True:
            b.append(c.compress(A.ASTCImage(A.ASTCType.U8,w,h,1,data=np.uint8(a+.5).tobytes()),SW))
            if not mips or min(w,h)<=4: break
            a=a.reshape(h//2,2,w//2,2,4).mean((1,3)); w//=2; h//=2
        (out/('tren_'+to)).write_bytes(b''.join(b))
    R=lambda n,w,h,k=4: np.frombuffer((raw/n).read_bytes(),'u1').reshape(h,w,k)
    if not light:
        (out/'tren_materia').write_bytes(encode(np.uint8(np.stack(e.layers[:6]+[velvet()])*255+.5).tobytes(),7))
        two=lambda a,b: np.vstack([R(n+'.cruda',4096,512) for n in (a,b)])
        for a,b,to in (('cerca_a','cerca_b','cerca'),('arboles_a','arboles_b','arboles'),('lejos_a','lejos_b','lejos'),('montes','lomas','fondo')): pack(two(a,b),False,to)
        lum=lambda a,b: np.vstack([R(n+'.luz',4096,512,1) for n in (a,b)])[...,0].reshape(512,2,2048,2).mean((1,3))
        s=np.zeros((512,2048,4)); s[...,0]=lum('lejos_a','lejos_b'); s[...,1]=lum('montes','lomas'); s[...,3]=255; pack(s,False,'luces')
        pack(R('suelo.cruda',1024,1024),True,'suelo'); shutil.copy(out/'estudio_gotas',out/'tren_gotas')
    for n in ('cielo','lamparas','rumbo'): pack(R(n+'.cruda',2048,2048),False,n)
    shutil.copy(raw/'tren.malla',out/'tren.malla')
