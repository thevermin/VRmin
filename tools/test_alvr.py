"""Run the renderer's real IPC adapter against a local stand-in for the ALVR sidecar."""
import os, subprocess, tempfile, sys
from pathlib import Path
root=Path(__file__).resolve().parents[1]
source=(root/'mac/renderer/main.swift').read_text()
adapter=source[source.index("import Network\nenum ALVRWire"):source.index('final class NativeLink {')]
program='''
import Foundation
let EYE=1024,FPS=90,BITRATE=70_000_000,CODEC_HEVC=true
class State {
    var on=false, gameActive=true
    var isConnected=false
    func requestKey() {}
}
let shared=State(),native=State(),FOVEA=State()
func handleQuestMessage(_ data:Data,fromWeb:Bool) {
    precondition(fromWeb)
    if String(decoding:data,as:UTF8.self).contains("pose") {
        bridge.send(Data([1,0,0,0,4,0,9,9,1]))
        bridge.send(Data([1,0,0,0,5,1,9,8,0,0,0,1,6]))
        bridge.send(Data([2,0,0,0,0,0,187,128,1,2,3,4]))
    }
}
''' +adapter+'''
for ip in ["127.0.0.1","192.168.3.256","192.168.3","10.0.0.01","172.32.0.2","8.8.8.8",""] {
    precondition(!ALVRWire.lan(ip))
}
precondition(ALVRWire.lan("10.0.0.7") && ALVRWire.lan("172.31.0.8"))
precondition(ALVRWire.frame(Data(repeating:3,count:20)) == nil)
let bridge=LabALVR("192.168.1.77") { handleQuestMessage($0,fromWeb:true) }
bridge.start()
DispatchQueue.global().async {
    for _ in 0..<150 {
        if FileManager.default.fileExists(atPath:"passed") {exit(0)}
        usleep(50000)
    }
    exit(1)
}
dispatchMain()
'''
with tempfile.TemporaryDirectory() as tmp:
    d=Path(tmp)
    (d/'main.swift').write_text(program)
    sidecar=d/'VRminALVR'
    sidecar.write_text('#!'+sys.executable+'\n'+r'''
import sys,socket,struct,json
assert '--no-auto-trust' in sys.argv
def arg(name):return sys.argv[sys.argv.index(name)+1]
s=socket.create_connection(('127.0.0.1',int(arg('--ipc-port'))),timeout=3)
def send(tag,obj):
    b=bytes([tag])+json.dumps(obj).encode()
    s.sendall(struct.pack('!I',len(b))+b)
def read(n):
    b=b''
    while len(b)<n:
        p=s.recv(n-len(b))
        assert p
        b+=p
    return b
def packet():return read(struct.unpack('!I',read(4))[0])
send(17,dict(event="connected",ip=arg('--target-ip'),fps=90))
send(16,dict(type="pose"))
assert packet()==bytes([1,0,0,0,5,1,0,0,0,1,6])
assert packet()==bytes([2,0,0,187,128,1,2,3,4])
send(17,dict(event="disconnected"))
open('passed','w').close()
''')
    sidecar.chmod(0o755)
    subprocess.run(['xcrun','swiftc','-module-cache-path',os.getenv('SWIFT_MODULECACHE_PATH',tmp+'/cache'),'main.swift','-o','probe'],cwd=d,check=True)
    subprocess.run(['./probe'],cwd=d,check=True,timeout=12)
print('ALVR IPC: local-only, explicit IP, poses, keyframe gate, video and PCM OK')
