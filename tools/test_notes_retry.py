from pathlib import Path
s=(Path(__file__).resolve().parents[1]/'mac/renderer/main.swift').read_text()
a=s.index('final class MacNotes')
b=s.index('    private func osa(',a)
c=s.index('    private func reply(',b)
d=s.index('\n}',c)+2
program=('''import Foundation
struct InMsg {
 let msg:String
 var text:String?=nil, nid:String?=nil, lid:String?=nil, noteToken:String?=nil, noteBase:Int64?=nil
}
'''+s[a:b]+'''
    var writes=0
    private func osa(_ js:String,_ args:[String])->(String?,String) {
        if args.isEmpty { return (#"[{"id":"A","at":10,"text":"hello"}]"#,"") }
        if args[2]=="9" {return ("conflict","")}
        if args[1]=="denied" {return (nil,"-1743")}
        writes+=1
        return (#"{"id":"A","at":10}"#,"")
    }
'''+s[c:d]+'''
let n=MacNotes.shared
func call(_ m:InMsg)->[String:Any] {
 let done=DispatchSemaphore(value:0)
 var r=[String:Any]()
 n.send={ s in r=try! JSONSerialization.jsonObject(with:Data(s.utf8)) as! [String:Any]; done.signal() }
 n.handle(m)
 precondition(done.wait(timeout:.now()+2) == .success)
 return r
}
let new=InMsg(msg:"save",text:"hello",lid:"local",noteToken:"request")
let saved=call(new)["saved"] as! [String:Any]
assert(saved["token"] as? String=="request")
let list=call(InMsg(msg:"list"))["list"] as! [[String:Any]]
assert(list[0]["creation"] as? String=="request")
_ = call(new)
assert(n.writes==1)
assert(call(InMsg(msg:"save",text:"later",nid:"A",noteBase:9))["err"] as? String=="conflict")
assert(call(InMsg(msg:"save",text:"denied",nid:"A"))["err"] as? String=="permiso")
assert(n.writes==1)
print("PASS simulated save, lost acknowledgement, reconnect, duplicate prevention, conflict and permission denial")
''')

from tempfile import TemporaryDirectory
import subprocess
with TemporaryDirectory() as tmp:
    path=Path(tmp)/'notes.swift'
    path.write_text(program)
    subprocess.run(['swift','-module-cache-path',tmp+'/cache',str(path)],check=True)
