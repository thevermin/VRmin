#!/usr/bin/env python3
"""Los sonidos de los espacios, hechos acá de cero (nada grabado ni bajado): ruido con forma, burbujas,
gotas y notas. Cada uno es un tramo en mono que vuelve a empezar sin que se note, porque todo se calcula en círculo.
Dónde suena cada uno en el lugar está en quest-app/app/src/main/cpp/ambiente.h.

  python3 tools/sonido/ambiente.py          # necesita numpy, scipy y ffmpeg con libvorbis
"""
import subprocess,sys,zlib
from pathlib import Path
import numpy as np
from scipy import signal
R=48000; OUT=Path(__file__).resolve().parents[2]/'quest-app/app/src/main/assets/sonidos'
rng=None
def semilla(n):
    global rng; rng=np.random.default_rng(zlib.crc32(n.encode()))
def largo(s): return int(round(s*R))
def forma(n,curva):   # ruido con ese espectro; al salir de una FFT ya es un círculo
    f=np.fft.rfftfreq(n,1/R); a=curva(np.maximum(f,1e-3)); a[0]=0
    x=np.fft.irfft(a*np.exp(2j*np.pi*rng.random(len(f))),n); return x/np.std(x)
def banda(lo,hi,orden=4,caida=0.):   # pasabanda suave, con pendiente (0 blanco, .5 rosa, 1 marrón)
    return lambda f: f**-caida/np.sqrt(1+(lo/f)**orden)/np.sqrt(1+(f/hi)**orden)
def vaiven(n,seg,lo=0.,hi=1.,filo=1.):   # algo que sube y baja solo, cada tantos segundos
    x=forma(n,lambda f:np.exp(-(f*seg)**2)); x=.5+.5*np.tanh(x*.9*filo); return lo+(hi-lo)*x
def filtro(x,curva):
    f=np.fft.rfftfreq(len(x),1/R); return np.fft.irfft(np.fft.rfft(x)*curva(np.maximum(f,1e-3)),len(x))
def poner(x,y,t,g=1.):   # suma y en el segundo t, dando la vuelta al final
    i=(int(t*R)+np.arange(len(y)))%len(x); np.add.at(x,i,y*g)
def eco(x,seg,brillo=4000.,previo=.02,mezcla=.5):   # una sala: ruido que se apaga, más rápido en los agudos
    n=len(x); m=min(n,largo(seg*1.4)); t=np.arange(m)/R; h=np.zeros(n)
    for lo,hi,k in((60,500,1.),(500,2000,.8),(2000,9000,.42)):
        z=signal.sosfilt(signal.butter(2,[lo,hi],'band',fs=R,output='sos'),rng.standard_normal(m)); h[:m]+=z*np.exp(-6.9*t/(seg*k))*(1 if hi<=brillo*2 else .35)
    h=np.roll(h,largo(previo)); h/=np.sqrt(np.sum(h*h))
    return x*(1-mezcla)+np.fft.irfft(np.fft.rfft(x)*np.fft.rfft(h),n)*mezcla
def barrido(f): return np.sin(2*np.pi*np.cumsum(f)/R)
def suave(n,sube,baja):   # sube y baja sin clics
    t=np.arange(n)/R; return np.clip(t/sube,0,1)**.7*np.exp(-t/baja)*np.clip((n/R-t)/.01,0,1)
def burbuja(f,seg=.06,sube=.35):   # una gota en el agua: un tono que sube y se apaga
    n=largo(seg); t=np.arange(n)/R; return barrido(f*(1+sube*(t/seg)**1.5))*suave(n,.0015,seg*.28)

SONIDOS={}
def sonido(seg,nivel=-24.,calidad=3,suelto=False):   # (suelto: casi todo silencio; el nivel es el del golpe más fuerte)
    def d(fn): SONIDOS[fn.__name__]=(fn,seg,nivel,calidad,suelto); return fn
    return d

# --- Siroco (y el viento de los demás)
@sonido(47)
def viento(n):
    soplo=vaiven(n,5,.12,1.,1.3)*vaiven(n,1.3,.75,1.)
    x=forma(n,banda(50,420,4,.6))*soplo+.34*forma(n,banda(400,1500,4,.5))*soplo**2.2
    for f0,ancho,g in((310,45,.16),(520,60,.10),(790,80,.05)):   # los filos de las rocas, que apenas silban
        x+=forma(n,lambda f:np.exp(-((f-f0)/ancho)**2))*g*soplo**2.5*vaiven(n,3.,0,1,1.8)
    return x
@sonido(31)
def arena(n):   # la arena que corre a ras del piso
    soplo=vaiven(n,3.5,.05,1.,1.6)*vaiven(n,.5,.6,1.); x=forma(n,banda(2600,9000,4,.2))*soplo**1.6
    granos=np.zeros(n); k=rng.integers(0,n,n//420); granos[k]=rng.standard_normal(len(k))*rng.random(len(k))**3
    return x+9*filtro(granos,banda(3000,11000,4))*soplo
@sonido(89,-20,3,True)
def grillos(n):   # uno cada tanto, y se calla
    x=np.zeros(n); t=4.
    while t<n/R-4:
        f=(4350,4720,3980)[int(rng.integers(3))]; g=.4+.6*rng.random()
        for i in range(int(rng.integers(2,5))):
            for p in range(3):
                m=largo(.021); u=np.arange(m)/R; poner(x,np.sin(2*np.pi*f*(1+.004*rng.standard_normal())*u)*np.sin(np.pi*u/u[-1])**2,t+i*.85+rng.normal(0,.03)+p*.034,g*(.7+.3*rng.random()))
        t+=11+17*rng.random()
    return eco(x,.9,5000,.02,.45)

# --- la Cueva
def gotear(n,cada,lo,hi):
    x=np.zeros(n); t=rng.random()*cada
    while t<n/R:
        f=lo*(hi/lo)**rng.random(); g=rng.random()**1.5*.85+.15
        poner(x,burbuja(f,.05+.05*rng.random(),.2+.5*rng.random()),t,g)
        if rng.random()<.35: poner(x,burbuja(f*(1.25+.6*rng.random()),.03,.6),t+.018+.05*rng.random(),g*.45)
        m=largo(.004); poner(x,rng.standard_normal(m)*np.linspace(1,0,m)**2,t,g*.10)
        t+=cada*(.25+1.5*rng.random())
    return x
@sonido(97,-16,3,True)
def gotas_cueva(n): return eco(gotear(n,19,650,1700),2.6,3500,.035,.62)
@sonido(37,-26)
def cueva(n):   # el aire que entra y sale por la boca: la gruta resuena muy grave
    x=np.zeros(n)
    for f0,ancho,g in((62,9,1.),(97,12,.75),(148,18,.45),(233,30,.22)): x+=forma(n,lambda f:np.exp(-((f-f0)/ancho)**2))*g*vaiven(n,4,.25,1)
    return x+.30*forma(n,banda(180,900,4,.6))*vaiven(n,6,.1,1,1.4)
@sonido(29,-26)
def arroyo(n):   # el agua que rebalsa de la pileta
    x=np.zeros(n); vivo=vaiven(n,.7,.35,1.)
    for _ in range(int(n/R*85)):
        t=rng.random()*n/R; f=420*(2600/420)**(rng.random()**1.2); poner(x,burbuja(f,.018+26/f*rng.random(),.15+.5*rng.random()),t,rng.random()**2.2*vivo[int(t*R)%n]*(700/f)**.35)
    return eco(x/np.std(x)+.10*forma(n,banda(700,4500,4,.4))*vivo,1.1,4000,.01,.30)
@sonido(34,-24)
def cascada(n):   # lejos: el aire se comió los agudos
    return forma(n,banda(45,520,3,.55))*vaiven(n,1.6,.82,1.)+.22*forma(n,banda(500,1800,4,.5))*vaiven(n,.8,.6,1.)
@sonido(83,-15,3,True)
def aves(n):   # de día, afuera, lejos
    x=np.zeros(n)
    def canto(t,tipo,g):
        if tipo==0:   # tres silbidos que bajan
            for i,f in enumerate((3400,3000,2650)): m=largo(.16); u=np.linspace(0,1,m); poner(x,barrido(f*(1-.10*u))*np.sin(np.pi*u)**1.2,t+i*.23,g)
        elif tipo==1:   # un trino
            for i in range(9): m=largo(.05); u=np.linspace(0,1,m); poner(x,barrido(4100+900*np.sin(np.pi*u))*np.sin(np.pi*u),t+i*.074,g*(.5+.5*np.sin(np.pi*(i+1)/10)))
        else:   # dos notas largas
            for i,f in enumerate((2150,2580)): m=largo(.34); u=np.linspace(0,1,m); poner(x,barrido(f*(1+.012*np.sin(2*np.pi*6*u)))*np.sin(np.pi*u)**.8,t+i*.40,g*.8)
    t=1.
    while t<n/R-1.5:
        tipo=int(rng.integers(3)); g=.25+.75*rng.random()**2
        for i in range(int(rng.integers(1,4))): canto(t,tipo,g); t+=1.1+.5*rng.random()
        t+=8+13*rng.random()
    return eco(filtro(x,banda(300,5200,4)),1.7,3500,.05,.66)

# --- Aurora
@sonido(67,-29)
def olas(n):   # el lago, muy quieto, que apenas roza el casco (puro roce: las burbujas sonaban a «tut, tut»)
    x=np.zeros(n); t=.4
    while t<n/R:
        g=.35+.65*rng.random(); m=largo(3.2+2.4*rng.random()); u=np.arange(m)/m
        poner(x,rng.standard_normal(m)*np.sin(np.pi*u**.7)**2.2,t,g); t+=3.2+3.2*rng.random()
    return filtro(x,banda(120,850,3,.45))+.10*forma(n,banda(90,500,3,.6))
def acorde(n,notas,voz):   # notas que se acercan y se van, cada una a su tiempo
    x=np.zeros(n)
    for f,g in notas: x+=voz(f)*g*vaiven(n,7+5*rng.random(),0,1,1.5)
    return x
@sonido(97,-28)
def calma(n):   # casi nada: un acorde abierto, muy lejos
    seg=n/R; t=np.arange(n)/R; k=lambda f:round(f*seg)/seg
    voz=lambda f:np.sin(2*np.pi*k(f*.9986)*t+rng.random()*6)+np.sin(2*np.pi*k(f*1.0014)*t+rng.random()*6)+.18*np.sin(2*np.pi*k(2*f)*t+rng.random()*6)
    return eco(acorde(n,((73.4,.55),(110,.8),(146.8,1.),(220,.7),(277.2,.42),(329.6,.34),(440,.16)),voz),4.5,1800,.05,.6)
@sonido(83,-27)
def gruta(n):   # el aire que hace cantar la piedra, muy grave
    return eco(acorde(n,((55,.6),(82.4,.8),(110,1.),(164.8,.6),(246.9,.28),(329.6,.14)),lambda f:forma(n,lambda q:np.exp(-((q-f)/(1.2+f*.006))**2))),3.5,1500,.04,.5)

# --- Órbita
@sonido(41,-28)
def estacion(n):   # los equipos: zumbidos que se acercan y se van, y una bomba lenta. Nada de aire: en el espacio no hay viento
    seg=n/R; t=np.arange(n)/R; k=lambda f:round(f*seg)/seg; x=np.zeros(n)
    for f,g in((55,.80),(110,.55),(164.8,.30),(220,.20),(329.6,.10),(440,.045)):
        x+=g*(np.sin(2*np.pi*k(f)*t+rng.random()*6)+.7*np.sin(2*np.pi*(k(f)+2/seg)*t+rng.random()*6))*vaiven(n,6,.35,1.)
    bomba=.5+.5*np.sin(2*np.pi*k(.34)*t); return x+.34*np.sin(2*np.pi*k(73)*t)*bomba**6+.12*np.sin(2*np.pi*k(146)*t)*bomba**8
@sonido(103,-19,3,True)
def consola(n):   # los instrumentos, de a uno: avisos cortos, un relé, un motorcito que acomoda algo, el casco que cruje con el sol
    x=np.zeros(n); t=3.; antes=-1
    while t<n/R-5:
        q=int(rng.integers(5)); q=(q+1)%5 if q==antes else q; antes=q; g=.5+.5*rng.random()
        if q==0:
            for i in range(2): m=largo(.09); u=np.linspace(0,1,m); poner(x,np.sin(2*np.pi*988*np.arange(m)/R)*np.sin(np.pi*u)**.6,t+i*.16,g*.40)
        elif q==1:   # tres notas que suben
            for i,f in enumerate((659,784,988)): m=largo(.20); u=np.arange(m)/R; poner(x,np.sin(2*np.pi*f*u)*np.clip(u/.006,0,1)*np.exp(-u/.055),t+i*.13,g*.38)
        elif q==2:   # relés
            for i in range(int(rng.integers(1,4))): m=largo(.02); u=np.arange(m)/R; poner(x,(np.sin(2*np.pi*1900*u)+np.sin(2*np.pi*710*u))*np.exp(-u/.0028),t+i*(.11+.2*rng.random()),g*.45)
        elif q==3:   # un motor chico
            m=largo(1.1); u=np.linspace(0,1,m); f=210+70*np.clip(np.minimum(u,1-u)*6,0,1); poner(x,(barrido(f)+.5*barrido(2*f)+.25*barrido(3*f))*np.clip(np.minimum(u,1-u)*9,0,1),t,g*.13)
        else:   # el casco
            for i in range(int(rng.integers(1,3))):
                m=largo(.7); u=np.arange(m)/R; f=150+90*rng.random(); y=sum(np.sin(2*np.pi*f*r*u*(1-.02*u))*np.exp(-u/(.16/r**.6))*a for r,a in((1,1.),(2.32,.45),(3.9,.2))); poner(x,y*np.clip(u/.003,0,1),t+i*.5,g*.40)
        t+=6+9*rng.random()
    return eco(x,.7,3500,.008,.40)

# --- el Estudio con lluvia
def repique(n,por_seg,lo,hi,seg):   # miles de golpecitos blandos: ninguno se distingue de los demás
    x=np.zeros(n); k=rng.integers(0,n,int(n/R*por_seg)); np.add.at(x,k,rng.standard_normal(len(k))*rng.random(len(k))**2); m=largo(seg*6); t=np.arange(m)/R; h=np.zeros(n); h[:m]=np.exp(-t/seg)*rng.standard_normal(m)
    y=filtro(np.fft.irfft(np.fft.rfft(x)*np.fft.rfft(h),n),banda(lo,hi,4,.3)); y=np.tanh(y/np.std(y)/2.2); return y/np.std(y)   # (sin golpes sueltos: molestan)
@sonido(61,-27)
def lluvia(n):   # contra el vidrio y sobre las hojas del jardín
    suave_=vaiven(n,9,.72,1.); return (forma(n,banda(350,5200,3,.55))+.55*repique(n,420,700,5200,.004))*suave_+.30*forma(n,banda(110,420,3,.5))
@sonido(53,-28)
def lluvia_techo(n):   # sobre las tablas, más grave
    return (forma(n,banda(120,900,3,.5))+.60*repique(n,260,180,1500,.009))*vaiven(n,7,.75,1.)
@sonido(71,-31)
def fuego(n):   # la salamandra cerrada: el tiro y algún chasquido muy bajito
    x=forma(n,banda(55,300,4,.5))*vaiven(n,1.4,.6,1.); t=1.
    while t<n/R-1:
        for _ in range(int(rng.integers(1,5))): m=largo(.004+.010*rng.random()); poner(x,filtro(rng.standard_normal(m),banda(500,3000,4))*np.linspace(1,0,m)**2,t+.35*rng.random(),2.2*rng.random()**1.5)
        t+=1.2+3.5*rng.random()
    return eco(x,.4,3000,.006,.25)

# --- el Tren
@sonido(43,-22)
def tren(n):   # el motor, de adentro del coche: un zumbido parejo, con su tono, y las ruedas rodando. (Los parlantes del visor casi no dan
    # por debajo de 120 Hz: lo que se tiene que oír va de 120 a 500. Ruido más agudo que eso ya parece viento)
    seg=n/R; t=np.arange(n)/R; k=lambda f:round(f*seg)/seg; mece=vaiven(n,3.,.84,1.); x=.34*forma(n,banda(70,240,5,.5))*mece
    for f,g in((61.5,.22),(82,.26),(123,.40),(164,.36),(205,.24),(246,.20),(328,.13),(410,.075),(492,.040)):   # (cada uno, doble y apenas desafinado: late despacio)
        for d in(-.13,.17): x+=g*np.sin(2*np.pi*k(f+d*f/82)*t+rng.random()*6)*mece
    return x
@sonido(7,-19)
def bocina_tren(n):   # la bocina de la locomotora, allá adelante: un acorde de tres notas, dos toques, y el valle que contesta
    x=np.zeros(n)
    for t0,dur,g in((.15,1.1,.8),(1.75,1.9,1.)):
        m=largo(dur); u=np.arange(m)/R; sube=np.clip(u/.09,0,1)**.7*np.clip((dur-u)/.22,0,1)
        for f in(277.2,349.2,440.):
            tono=f*(1-.018*np.exp(-u/.07)-.012*np.clip((u-dur+.25)/.25,0,1)); fase=2*np.pi*np.cumsum(tono)/R
            poner(x,sum(np.sin(h*fase+h)*h**-1.25 for h in range(1,8))*sube*(1+.05*np.sin(2*np.pi*5.3*u)),t0,g*.33)
    return filtro(eco(x,2.6,1800,.05,.42),lambda f:1/np.sqrt(1+(f/1700)**3))
@sonido(30*1.2,-17,3,True)
def vias(n):   # las juntas de los rieles: cada una, los dos ejes de un bogie y después los del otro
    x=np.zeros(n)
    for j in range(30):
        for d,g in((0,1.),(.118,.86),(.47,.62),(.588,.52)):
            m=largo(.24); u=np.arange(m)/R; a=g*(.80+.28*rng.random()); f=66+7*rng.random()
            golpe=np.sin(2*np.pi*f*u*(1-.25*u))*np.exp(-u/.045)+.40*np.sin(2*np.pi*(171+16*rng.random())*u)*np.exp(-u/.022)
            roce=signal.sosfilt(signal.butter(2,[260,1300],'band',fs=R,output='sos'),rng.standard_normal(m))*np.exp(-u/.016)*.55
            poner(x,(golpe+roce)*np.clip(u/.0025,0,1),j*1.2+d+.006*rng.standard_normal(),a)
    return filtro(eco(x,.35,1500,.006,.28),lambda f:1/np.sqrt(1+(f/1500)**3))
@sonido(67,-21,3,True)
def coche(n):   # el coche que trabaja: maderas que crujen, copas que se rozan
    x=np.zeros(n); t=1.5
    while t<n/R-2:
        g=.4+.6*rng.random()
        if rng.random()<.62:   # madera
            m=largo(.10+.22*rng.random()); u=np.linspace(0,1,m); paso=np.cumsum((26+46*u*rng.random()+10*rng.random())/R); y=(np.diff(np.floor(paso),prepend=0)>0)*(.5+.5*rng.random(m)); y=signal.sosfilt(signal.butter(2,[240+200*rng.random(),1500],'band',fs=R,output='sos'),y); poner(x,y*np.sin(np.pi*u)**.5,t,g*9)
        else:   # cristal
            for i in range(int(rng.integers(1,4))): m=largo(.5); u=np.arange(m)/R; f=2100+900*rng.random(); poner(x,(np.sin(2*np.pi*f*u)+.5*np.sin(2*np.pi*f*2.71*u))*np.exp(-u/.07)*np.clip(u/.001,0,1),t+i*(.05+.10*rng.random()),g*.16)
        t+=1.6+4.2*rng.random()
    return eco(x,.4,3500,.006,.30)

# --- la Ciudad
@sonido(59,-24)
def ciudad(n):   # el tránsito, allá abajo: motores que pasan, con su tono (el ruido solo parecía viento)
    x=.30*forma(n,banda(32,120,4,.55))*vaiven(n,4,.8,1.); t=0.
    while t<n/R:
        seg=3.5+4*rng.random(); m=largo(seg); u=np.linspace(-1,1,m); tipo=rng.random(); f0=(38 if tipo<.22 else 52+34*rng.random() if tipo<.85 else 95+50*rng.random())   # camiones, autos, motos
        f=f0*(1-.055*np.tanh(u*3))*(1+(.22*np.clip(((u*1.7+rng.random())%1.),0,1) if rng.random()<.45 else 0)); fase=2*np.pi*np.cumsum(f)/R; y=np.zeros(m)
        for h in range(1,15): y+=np.sin(h*fase+rng.random()*6)*h**-.72*(1 if h%2==0 else .72)
        y=y/np.std(y)+.30*signal.sosfilt(signal.butter(2,[350,1500],'band',fs=R,output='sos'),rng.standard_normal(m))*2   # (y las ruedas)
        poner(x,y*np.exp(-(u*2.1)**2)*np.clip((1-np.abs(u))*8,0,1),t+rng.random(),.35+.65*rng.random()**1.5); t+=.55+.9*rng.random()
    return filtro(eco(x,2.2,1600,.06,.45),lambda f:1/np.sqrt(1+(f/900)**3))
@sonido(127,-20,3,True)
def bocinas(n):   # cada tanto, lejos, y nunca iguales; una sola sirena
    x=np.zeros(n); t=9.
    while t<n/R-14:
        f=(349,392,440,311)[int(rng.integers(4))]; g=.35+.65*rng.random()
        for i in range(1+(rng.random()<.4)):
            m=largo(.16+(.40 if i else .25)*rng.random()); u=np.linspace(0,1,m); y=sum((np.sin(2*np.pi*f*h*np.arange(m)/R)+.8*np.sin(2*np.pi*f*1.26*h*np.arange(m)/R))*h**-1.1 for h in range(1,7)); poner(x,y*np.clip(np.minimum(u,1-u)*14,0,1),t+i*.42,g*.5)
        t+=14+17*rng.random()
    m=largo(9.); u=np.linspace(0,1,m); poner(x,barrido(690+190*np.sin(2*np.pi*np.arange(m)/R/3.1))*np.sin(np.pi*u)**2,n/R-11.5,.22)
    return eco(filtro(x,banda(200,1800,3)),2.6,1800,.09,.70)
@sonido(17,-24)
def ventilador(n):   # los equipos de aire: el motor y las aspas
    seg=n/R; k=lambda f:round(f*seg)/seg; t=np.arange(n)/R; x=.55*forma(n,banda(160,1500,3,.55))
    for f,g in((50,.30),(100,.34),(147,.16),(200,.10),(294,.06),(441,.03)): x+=g*np.sin(2*np.pi*k(f)*t+rng.random()*6)*(1+.12*np.sin(2*np.pi*k(1.7)*t))
    return x*(1+.10*np.sin(2*np.pi*k(24.5)*t))+.05*np.sin(2*np.pi*k(1180)*t)*vaiven(n,2,0,1)
@sonido(19,-30)
def neon(n):   # el zumbido del cartel, que cada tanto chisporrotea
    seg=n/R; t=np.arange(n)/R; f0=round(100*seg)/seg; x=np.zeros(n)
    for h in range(1,26): x+=np.sin(2*np.pi*f0*h*t+h*h*.7)*(1. if h%2==0 else .35)/h**.75*np.exp(-((h-7)/11)**2)
    x*=vaiven(n,.35,.75,1.); x/=np.std(x)
    for t0 in (3.1,3.22,3.5,11.8,11.95,16.4):
        m=largo(.03+.04*rng.random()); poner(x,signal.sosfilt(signal.butter(2,[1500,8000],'band',fs=R,output='sos'),rng.standard_normal(m))*np.linspace(1,0,m)**2*(rng.random(m)<.25),t0,2.6)
    return x
@sonido(48,-24,4)
def bar(n):   # la música del bar, a través del vidrio: 80 pulsos por minuto, 16 compases
    x=np.zeros(n); b=.75; nota=lambda k:440*2**((k-69)/12)
    acordes=((57,60,64,67,71),(53,57,60,64,67),(50,57,60,65,69),(52,56,59,62,67))   # Am9, Fmaj9, Dm9, E7
    for c in range(16):
        A=acordes[c%4]; t0=c*4*b
        for k in A:   # colchón
            m=largo(4*b+1.2); u=np.arange(m)/R; e=np.clip(u/.7,0,1)*np.clip((m/R-u)/1.2,0,1)
            for d in(-.0022,.0017): poner(x,signal.sawtooth(2*np.pi*nota(k)*(1+d)*u+rng.random()*6)*e,t0,.055)
        for i,(p,l,s) in enumerate(((0,1.1,-24),(1.5,.4,-24),(2.5,.9,-12 if c%2 else -24),(3.5,.4,-17))):   # bajo
            m=largo(l*b); u=np.arange(m)/R; f=nota(A[0]+s+(12 if A[0]+s<33 else 0)); poner(x,(np.sin(2*np.pi*f*u)+.3*np.sin(4*np.pi*f*u))*np.clip(u/.01,0,1)*np.clip((m/R-u)/.06,0,1)*np.exp(-u*1.2),t0+p*b,.55)
        for p in(0,2): m=largo(.32); u=np.arange(m)/R; poner(x,np.sin(2*np.pi*(47*u+38*.035*(1-np.exp(-u/.035))))*np.exp(-u/.10),t0+p*b,.95)
        for p in(1,3): m=largo(.2); u=np.arange(m)/R; poner(x,signal.sosfilt(signal.butter(2,[700,3500],'band',fs=R,output='sos'),rng.standard_normal(m))*np.exp(-u/.05),t0+p*b+.012,.30)
        for p in np.arange(0,4,.5): m=largo(.05); poner(x,np.diff(rng.standard_normal(m+1))*np.exp(-np.arange(m)/R/.012),t0+p*b+(.05 if p%1 else 0),.05)
        if c%4>0:   # un piano eléctrico, pocas notas
            for _ in range(int(rng.integers(1,4))):
                k=A[int(rng.integers(2,5))]+12; p=rng.integers(0,8)*.5; m=largo(1.6); u=np.arange(m)/R; f=nota(k)
                poner(x,np.sin(2*np.pi*f*u+1.4*np.exp(-u/.25)*np.sin(2*np.pi*f*u))*np.exp(-u/.55)*np.clip(u/.004,0,1)*np.clip((m/R-u)/.1,0,1),t0+p*b,.16)
    x=x/np.std(x); gente=forma(n,banda(220,1100,4,.5))*vaiven(n,.14,.1,1.,1.8)*vaiven(n,2.5,.3,1.)
    return filtro(eco(x+.35*gente,.9,2500,.015,.35),lambda f:1/np.sqrt(1+(f/430)**3.2)+.05/np.sqrt(1+(f/2500)**4))
@sonido(9,-24)
def vuelo(n):   # un auto que vuela: turbina y aire
    seg=n/R; k=lambda f:round(f*seg)/seg; t=np.arange(n)/R; x=1.*forma(n,banda(140,1100,3,.6))
    for f,g in((82,.55),(123,.34),(164,.28),(246,.16),(492,.07),(738,.05)): x+=g*np.sin(2*np.pi*k(f)*t+.5*np.sin(2*np.pi*k(5.3)*t)+rng.random()*6)
    return x*(1+.10*np.sin(2*np.pi*k(11)*t))
@sonido(3,-16,3,True)
def gota_charco(n):   # una sola: suena justo cuando se ve el anillo en el piso mojado
    x=np.zeros(n); poner(x,burbuja(1150,.055,.5),.002); poner(x,burbuja(1900,.03,.7),.024,.4); m=largo(.006); poner(x,rng.standard_normal(m)*np.linspace(1,0,m)**2,0.,.25)
    return eco(x,.35,5000,.006,.12)

def hacer(nombre):
    fn,seg,nivel,calidad,suelto=SONIDOS[nombre]; semilla(nombre); n=largo(seg); x=filtro(fn(n),lambda f:1/np.sqrt(1+(28/f)**6))
    x*=10**(nivel/20)/(np.max(np.abs(x)) if suelto else np.sqrt(np.mean(x*x))); pico=np.max(np.abs(x))
    if pico>.89: x=np.tanh(x*1.1/.89)*.89 if pico<1.6 else x*.89/pico
    return x.astype('f4')
if __name__=='__main__':
    OUT.mkdir(parents=True,exist_ok=True)
    for nombre in sys.argv[1:] or SONIDOS:
        x=hacer(nombre); f=OUT/(nombre+'.ogg')
        subprocess.run(['ffmpeg','-v','error','-y','-f','f32le','-ar',str(R),'-ac','1','-i','-','-c:a','libvorbis','-q:a',str(SONIDOS[nombre][3]),'-map_metadata','-1','-fflags','+bitexact',str(f)],input=x.tobytes(),check=True)
        s=np.sqrt(np.mean(x*x)); print(f'{nombre:12} {len(x)/R:4.0f} s · {20*np.log10(s):.0f} dB, pico {20*np.log10(np.max(np.abs(x))):.0f} dB · salto al dar la vuelta {abs(x[0]-x[-1])/(np.std(np.diff(x))+1e-9):.1f} · {f.stat().st_size//1024} KB')
