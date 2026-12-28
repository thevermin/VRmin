"""Texturas comprimidas para la placa del visor (ASTC 4×4: la cuarta parte de memoria y de lectura), con todas sus copias chicas.
Un archivo es: por cada tamaño, de 1024 a 4, los bloques de cada capa. astc.py ENTRADA SALIDA capas"""
import numpy as np, sys
import astc_encoder as A
SIZE=1024; LEVELS=[SIZE>>k for k in range(9)]   # (1024 … 4)
SW=A.ASTCSwizzle.from_str('RGBA')
def context(): return A.ASTCContext(A.ASTCConfig(A.ASTCProfile.LDR,4,4))
def encode(raw,layers):
    c=context(); a=np.frombuffer(raw,'u1').reshape(layers,SIZE,SIZE,4).astype('f4'); out=[]
    for s in LEVELS:
        for l in a: out.append(c.compress(A.ASTCImage(A.ASTCType.U8,s,s,1,data=np.uint8(l+.5).tobytes()),SW))
        a=a.reshape(layers,s//2,2,s//2,2,4).mean((2,4))
    return b''.join(out)
def decode(b,layers):   # para dibujar en la compu: el tamaño grande
    c=context(); n=SIZE*SIZE; r=[]
    for l in range(layers):
        im=A.ASTCImage(A.ASTCType.U8,SIZE,SIZE,1); r.append(c.decompress(b[l*n:(l+1)*n],im,SW)); r[-1]=getattr(r[-1],'data',None) or im.data
    return b''.join(bytes(x) for x in r)
if __name__=='__main__': open(sys.argv[2],'wb').write(encode(open(sys.argv[1],'rb').read(),int(sys.argv[3])))
