"""Abrir un juego directo (con SteamVR real) usa lo mismo que Steam: su ejecutable, sus argumentos y las opciones de inicio escritas ahí."""
import importlib.util,json,os,struct,sys,tempfile
from pathlib import Path
sys.dont_write_bytecode=True
root=Path(__file__).resolve().parents[1]; tmp=Path(tempfile.mkdtemp()); os.environ['QVB_DATA']=str(tmp)
spec=importlib.util.spec_from_file_location('vrjuegos',root/'mac/app/recursos/vrjuegos.py'); v=importlib.util.module_from_spec(spec); spec.loader.exec_module(v)
steam=Path(v.STEAMAPPS).parent; cache=steam/'appcache'; cache.mkdir(parents=True)
W={'oslist':'windows','osarch':64}
ALYX={'0':{'executable':'game/bin/win64/hlvr.exe','arguments':'-vr -steam -noasserts -nopassiveasserts +map startup','type':'vr','config':W},
      '1':{'executable':'game/bin/win64/hlvrcfg.exe','arguments':'-steam -retail','type':'editor','config':dict(W,ownsdlc='1295040')},
      '2':{'executable':'game/hlvr.sh','type':'vr','config':{'oslist':'linux'}}}
DOS={'0':{'executable':'juego.exe','arguments':'--no-vr','type':'default'},'1':{'executable':'Juego.exe','arguments':r'-modo "dos palabras" -d C:\x','type':'vr'},'2':{'executable':'juego.exe','type':'othervr'}}
fichas={546560:ALYX,77:DOS,9:{}}
def bloque(d,k):
    o=b''
    for a,x in d.items():
        t=0 if isinstance(x,dict) else 2 if isinstance(x,int) else 1; o+=bytes([t])+k(a)+(bloque(x,k) if t==0 else struct.pack('<i',x) if t==2 else x.encode()+b'\0')
    return o+b'\x08'
def ficha(n,k): return bloque({'appinfo':{'appid':n,'config':{'installdir':'x','launch':fichas[n]}}},k)
def viejo(version):
    names=[]
    def k(a):
        if version!=0x29: return a.encode()+b'\0'
        if a not in names: names.append(a)
        return struct.pack('<I',names.index(a))
    o=b''
    for n in fichas: x=bytes(40 if version==0x27 else 60)+ficha(n,k); o+=struct.pack('<2I',n,len(x))+x
    o+=bytes(4); head=bytes([version])+b'DV\7'+struct.pack('<I',1)
    if version==0x29: o=struct.pack('<q',16+len(o))+o+struct.pack('<I',len(names))+b''.join(x.encode()+b'\0' for x in names)
    (cache/'appinfo.vdf').write_bytes(head+o)
def nuevo():   # repartido en partes
    (cache/'appinfo').mkdir()
    for parte,ids in ((0,[9]),(105,[77,546560])):
        names=[]
        def k(a):
            if a not in names: names.append(a)
            return struct.pack('<I',names.index(a))
        data=b''; tabla=b''
        for n in ids: x=bytes(20)+ficha(n,k); tabla+=struct.pack('<3I',n,len(data),len(x)).ljust(80,b'\0'); data+=x
        s=b''.join(x.encode()+b'\0' for x in names)
        (cache/f'appinfo/appinfo_{parte:02x}.vdf').write_bytes(b'*DV\7'+struct.pack('<8I',1,parte,256,len(ids),len(tabla),len(names),len(s),len(data))+bytes(8)+tabla+s+data)
alyx=tmp/'a'; (alyx/'game/bin/win64').mkdir(parents=True)
for n,size in (('hlvr.exe',10),('vconsole2.exe',9000),('hlvrcfg.exe',5)): (alyx/'game/bin/win64'/n).write_bytes(bytes(size))
(alyx/'openvr_api.dll').write_bytes(b''); otro=tmp/'b'; otro.mkdir(); (otro/'Juego.exe').write_bytes(b'')
A={'id':'546560','nombre':'Half-Life: Alyx','carpeta':str(alyx)}; B={'id':'77','nombre':'B','carpeta':str(otro)}
want=('game/bin/win64/hlvr.exe',['-vr','-steam','-noasserts','-nopassiveasserts','+map','startup'])
def check():
    assert v.lanzamiento_steam(A)==want
    assert v.lanzamiento_steam(B)==('Juego.exe',['-modo','dos palabras','-d','C:\\x'])   # la de VR
    assert v.lanzamiento_steam(B,plano=True)==('Juego.exe',['--no-vr'])                  # y sin VR, la otra
    assert v.lanzamiento_steam(dict(A,id='9')) is None and v.lanzamiento_steam(dict(A,id='5')) is None
assert v.lanzamiento_steam(A) is None   # sin catálogo no se inventa nada
for version in (0x27,0x28,0x29): viejo(version); check()
(cache/'appinfo.vdf').unlink(); nuevo(); v.catalogo_steam.cache_clear(); check()
# lo que recibe jugar.sh con SteamVR real
v.driver_steamvr_listo=v.steamvr_instalado=lambda: True
u=steam/'userdata/1/config'; u.mkdir(parents=True)
(u/'localconfig.vdf').write_text('"UserLocalConfigStore"\n{\n\t"Software"\n\t{\n\t\t"Valve"\n\t\t{\n\t\t\t"Steam"\n\t\t\t{\n\t\t\t\t"apps"\n\t\t\t\t{\n\t\t\t\t\t"546560"\n\t\t\t\t\t{\n\t\t\t\t\t\t"LaunchOptions"\t\t"X=1 %command% -novid +name \\"a b\\""\n\t\t\t\t\t}\n\t\t\t\t}\n\t\t\t}\n\t\t}\n\t}\n}\n')
det={'exe':'game/bin/win64/vconsole2.exe','recomendado':'openvr','apis':['openvr'],'motor':'otro'}
r=v.resolver_juego(A,det); assert (r['runtime'],r['lanzar'],r['exe'])==('steamvr','directo',want[0]) and r['args']==want[1]+['-novid','+name','a b'],r
# Unreal: el «-Shipping» se abre sin el que lo lanza; lo que se eligió a mano manda
assert v.resolver_juego(A,dict(det,exe='X/Binaries/Win64/X-Win64-Shipping.exe'))['exe'].endswith('Shipping.exe')
(Path(v.PERFILES)).mkdir(parents=True); (Path(v.PERFILES)/'546560.json').write_text(json.dumps({'exe':'game/bin/win64/hlvrcfg.exe'}))
r=v.resolver_juego(A,det); assert r['exe'].endswith('hlvrcfg.exe') and r['args']==['-novid','+name','a b']
print('Abrir directo como Steam: ejecutable, argumentos y opciones de inicio OK')

# VRChat must go through Steam's official launcher even in SteamVR mode.
chat=dict(A,id='438100',nombre='VRChat')
r=v.resolver_juego(chat,dict(det,exe='VRChat.exe',motor='unity'))
assert r['runtime']=='steamvr' and r['lanzar']=='steam' and not r['args'],r
assert 'Easy Anti-Cheat' in r['nota']

# A missing driver or old Vulkan support must never redirect these titles.
v.driver_steamvr_listo=v.steamvr_instalado=v.vulkan_steamvr_listo=lambda: False
hl=dict(A,id="658920",nombre="HL2 VR")
for title in (hl,chat):
    r=v.resolver_juego(title,dict(det,solo_vulkan=True))
    assert r["runtime"]=="steamvr" and r["avisos"],r
wk=Path(v.STEAMAPPS)/"workshop"
wk.mkdir(parents=True,exist_ok=True)
(wk/"appworkshop_658920.acf").write_text('"WorkshopItemsInstalled" { "42" { "size" "14748566821" } } "WorkshopItemDetails" { "43" { "size" "10" } }')
before=v.workshop_faltante("658920")
assert len(before)==1 and "14.75 GB" in before[0] and before[0].endswith("id=42")
(wk/"content/658920/42").mkdir(parents=True)
assert v.workshop_faltante("658920")==before
(wk/"content/658920/42/test.vpk").write_bytes(b"ok")
assert not v.workshop_faltante("658920")
print("SteamVR y diagnóstico de Workshop OK")
for title in (hl,chat):
    (Path(v.PERFILES)/(title["id"]+".json")).write_text(json.dumps({"runtime":"openvr"}))
    assert v.resolver_juego(title,det)["runtime"]=="steamvr"
