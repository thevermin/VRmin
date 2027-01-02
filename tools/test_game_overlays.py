"""Test real game window selection and exit paths without an Android device."""
import subprocess,tempfile
from pathlib import Path
root=Path(__file__).resolve().parents[1]
v=(root/'quest-app/app/src/main/java/org/questvrbridge/client/VrActivity.java').read_text()
m=(root/'mac/renderer/main.swift').read_text()
def part(source,a,b):
    i=source.index(a)
    return source[i:source.index(b,i)]
opening=part(v,'    private void openGameWindow(', '        if (scanNote==null && openGameNote())')
transition=part(v,'        for (Panel p : new java.util.ArrayList<>(panels.values()))','        if (!on) closeGameMenuPanel(false);')
src='''
import java.util.*;
class Probe {
  static class Win {
    int id;boolean overlay,live=true;
    Win(int id){this.id=id;}
    void start(){assert !live;live=true;}
    void overlay(boolean on){overlay=on;}
    void pauseForGame(){assert live;live=false;}
  }
  static class Panel {
    Win win; boolean inGame,gameOnly,paused; Panel root=this;
    void invalidate(){}
  }
  boolean inGameNow;
  int wristPin=-1;
  Map<Integer,Panel> panels=new HashMap<>();
  Set<Integer> visible=new HashSet<>();
  void openWindow(int id,String a,String t,int w,int h){
    Panel p=new Panel(); p.win=new Win(id);panels.put(id,p);
  }
  void closeWindow(int id){panels.remove(id);visible.remove(id);}
  void nativeSetPanelInGame(int id,boolean v){if(v)visible.add(id);else visible.remove(id);}
  void closeGameMenuPanel(boolean tell){}
  void game(boolean on){
    inGameNow=on;
''' + transition + '''
  }
''' + opening + '''
  }
  void test(){
    openWindow(1,"A","",800,600);
    openWindow(2,"B","",800,600);
    for(int n=0;n<3;n++) {
      game(true);
      assert !panels.get(1).win.live && !panels.get(2).win.live;
      openGameWindow(1,"A","",800,600);
      openGameWindow(3,"C","",800,600);
      openGameWindow(3,"C","",800,600);
      assert panels.get(1).win.live && panels.get(1).win.overlay;
      assert !panels.get(2).win.live && panels.get(3).win.overlay;
      assert visible.equals(Set.of(1,3));
      game(false);
      assert panels.size()==2 && visible.isEmpty();
      assert !panels.get(1).win.overlay && panels.get(2).win.live;
    }
    openGameWindow(4,"late","",800,600);
    assert panels.size()==2;
  }
  public static void main(String[] args){ new Probe().test(); }
}
'''
with tempfile.TemporaryDirectory() as d:
    path=Path(d)/'Probe.java'
    path.write_text(src)
    subprocess.run(['javac',str(path)],check=True)
    subprocess.run(['java','-ea','-cp',d,'Probe'],check=True)
for check in ('inGame && !overlays.contains(sid) { pendingWins.insert(sid)',
              'inGame && !overlays.contains(sid) { suspendedDisplays.insert(sid)',
              '(!inGame || overlays.contains(VirtualMonitor.streamId))'):
    assert check in m
print('Game windows: active, paused, reselected, game-only and restored OK')
