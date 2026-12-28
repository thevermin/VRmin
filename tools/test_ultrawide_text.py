"""Run the production Mac mode and Quest panel calculations without a headset."""
from pathlib import Path
from tempfile import TemporaryDirectory
import subprocess

root = Path(__file__).resolve().parents[1]
main = root / "quest-app/app/src/main"
client = main / "java/org/questvrbridge/client"
swift = (root/"mac/renderer/main.swift").read_text()
java = (client/"VrActivity.java").read_text()
ui = (client/"Ui.java").read_text()
mode = swift[swift.index("enum UltraTextMode {"):swift.index("final class VirtualMonitor {")]
panel = java[java.index("float a=videoW/"):java.index("boolean sameShape=Math.abs(a-tvAspectNow)")]
measure = next(line for line in ui.splitlines() if "h > 0 && w / (float) h > aspect" in line)
with TemporaryDirectory() as tmp:
    work = Path(tmp)
    (work/"main.swift").write_text(mode + """
let (w,h) = UltraTextMode.size(3.5556)!
precondition(w*9 == h*32 && w%2==0 && h%2==0 && w*h<=3600000)
let wide=UltraTextMode.size(21.0/9.0)!
precondition(wide.0*9==wide.1*21 && wide.0*wide.1<=3600000)
for factor in [1.0,2.0] {
    let exact=UltraTextMode.capture(Double(wide.0)*factor,Double(wide.1)*factor,3600000)!
    precondition(exact.0==2898 && exact.1==1242)
}
precondition(UltraTextMode.capture(2898,1242,2700000)==nil)
precondition(UltraTextMode.size(16.0/9.0) == nil)
for k in [1.0,2.0] {
    let video=UltraTextMode.capture(Double(w)*k,Double(h)*k,3600000)!
    precondition(video.0==Int(w) && video.1==Int(h))
}
precondition(UltraTextMode.capture(3520,990,1920*1920*0.75)==nil)
precondition(UltraTextMode.capture(2560,720,3600000)==nil)
print(w,h)
""")
    size = subprocess.check_output(["swift","-module-cache-path",str(work/"cache"),str(work/"main.swift")],text=True).split()
    (work/"PanelTest.java").write_text("""
class PanelTest {
    int w=2560,h=1600;
    void receive(int videoW,int videoH,boolean expectResize){
        PanelTest tv=this;
        """+panel+"""
        if(resize!=expectResize) throw new AssertionError("panel churn");
        w=wantW; h=wantH;
        if(a>=1.9f && (w!=videoW || h!=videoH)) throw new AssertionError("scaling");
        float aspect=a;
        """+measure+"""
        if(w!=wantW || h!=wantH) throw new AssertionError("lost row or column");
    }
    public static void main(String[] args) {
        int x=Integer.parseInt(args[0]), y=Integer.parseInt(args[1]);
        PanelTest t=new PanelTest();
        t.receive(2560,1600,false);
        t.receive(2898,1242,true);
        t.receive(x,y,true);
        t.receive(x,y,false);
        t.receive(2560,720,true);
        t.receive(x,y,true);
        t.receive(2560,1600,true);
    }
}
""")
    jdk=Path("/opt/homebrew/opt/openjdk@17/bin/java")
    subprocess.run([str(jdk) if jdk.exists() else "java",str(work/"PanelTest.java"),*size],check=True)
    print("Ultrawide",*size,"1x/2x, lower budgets, format changes and panel stability passed")
