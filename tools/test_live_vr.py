"""Check production Quest live controls against delayed and duplicate Host snapshots."""
from pathlib import Path
import tempfile,subprocess
root=Path(__file__).resolve().parents[1]
s=(root/'quest-app/app/src/main/java/org/questvrbridge/client/VrActivity.java').read_text()
code=s[s.index('    private static final String[] LIVE_KEYS'):s.index('    @Override public void setSgsr(')].replace('org.json.JSONObject','Snapshot')
java='''
import java.util.*;
class Probe {
 static class Snapshot extends HashMap<String,Boolean>{
    boolean has(String k){return containsKey(k);}
    boolean optBoolean(String k){return get(k);}
 }
 static class SystemClock{ static long now; static long uptimeMillis(){return now;} }
 static class Link{
    static Link I=new Link();
    ArrayList<String> sent=new ArrayList<>();
    boolean isConnected(){return true;}
    void send(String s){sent.add(s);}
 }
 static class Pref {
    Snapshot map=new Snapshot();
    boolean contains(String key){return map.has(key);}
    boolean getBoolean(String key,boolean d){return map.getOrDefault(key,d);}
    Pref edit(){return this;}
    Pref putBoolean(String key,boolean value){map.put(key,value);return this;}
    void apply(){}
 }
 Pref local=new Pref();
 Pref prefs(){return local;}
 boolean sgsr,locked,mixed,companion;
 void nativeSetSgsr(boolean on){sgsr=on;}
 void nativeLiveVR(boolean l, boolean m, boolean c){locked=l;mixed=m;companion=c;}
'''+code+'''
 void test(){
    Snapshot remote=new Snapshot();
    remote.put("displayLock",true); remote.put("gameSgsr",true);
    remote.put("gameCompanion",true); remote.put("mixedHands",true);
    remote.put("unknown",true);
    syncLiveVR(remote);
    assert sgsr && locked && companion && mixed && !local.contains("unknown");
    assert Link.I.sent.isEmpty();
    liveChange("gameSgsr",false);
    SystemClock.now=400;
    syncLiveVR(remote);
    assert !sgsr && Link.I.sent.size()==1;
    remote.put("gameSgsr",false);
    syncLiveVR(remote);
    remote.put("gameSgsr",true);
    syncLiveVR(remote);
    assert sgsr && Link.I.sent.size()==1;
    liveChange("mixedHands",false);
    SystemClock.now=4100;
    syncLiveVR(remote);
    assert mixed && Link.I.sent.size()==2;
 }
 public static void main(String[] a){new Probe().test();}
}
'''
with tempfile.TemporaryDirectory() as d:
    src=Path(d)/'Probe.java'
    src.write_text(java)
    subprocess.run(['javac',str(src)],check=True)
    subprocess.run(['java','-ea','-cp',d,'Probe'],check=True)
print('Live settings: both directions, old status, acknowledgement and timeout OK')
