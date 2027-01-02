#include "../deskfx.h"
#include "../game_target.h"
#include "../notes.h"
#include <cassert>
#include <iostream>

int main() {
    Json db=Json::array();
    Json msg=Json::object().set("lid","local").set("noteToken","one").set("text","¡Hola!");
    auto r=updateNote(db,msg,"win-1",100);
    assert(db.a.size()==1 && r["saved"]["id"].str()=="win-1");
    assert(updateNote(db,msg,"win-2",101).dump()==r.dump() && db.a.size()==1);
    auto edit=msg;
    edit.set("noteToken","two").set("nid","win-1").set("text","Edited").set("noteBase",90);
    assert(updateNote(db,edit,"",101)["err"].str()=="conflict" && db.a[0]["text"].str()=="¡Hola!");
    edit.set("noteBase",100);
    assert(updateNote(db,edit,"",100)["saved"]["at"].num()==101);
    assert(updateNote(db,msg,"win-2",102)["err"].str()=="conflict");
    assert(Json::parse(db.dump()).a[0]["text"].str()=="Edited");
    assert(chooseGame({"vrchat","hl2vr"},"").empty());
    assert(chooseGame({"vrchat","hl2vr"},"VRChat")=="vrchat");
    assert(chooseGame({"vrchat"},"hl2vr").empty());
    assert(chooseGame({"vrchat"},"")=="vrchat");
    ScreenFX fx;
    std::vector<uint8_t> frame(96*64*4),out;
    for(int y=0;y<64;y++) for(int x=0;x<96;x++) {
        int i=(y*96+x)*4;
        frame[i]=x; frame[i+1]=y; frame[i+2]=127; frame[i+3]=255;
    }
    const uint8_t *src=frame.data();
    auto p=fx.preview(src,96,64);
    assert(p.size()==24577 && p[0]==75 && p[1]==127 && p[2]==63 && p[3]==0 && p[p.size()-2]==95);
    assert(!fx.apply(src,96,64,500,out) && src==frame.data());
    fx.active=true; fx.v[6]=2;
    assert(fx.needsPreview() && fx.interval()==62000000);
    fx.v[7]=1; fx.v[5]=.04f; fx.dw=4; fx.dh=2; fx.depth.assign(8,255); fx.depthAt=450;
    assert(fx.apply(src,96,64,500,out));
    assert(out[24*4]<48 && out[72*4]>48);
    src=frame.data();
    assert(!fx.apply(src,96,64,3000000000ull,out) && src==frame.data());
    fx.v[3]=1; fx.v[0]=0;
    assert(!fx.apply(src,96,64,3000000000ull,out) && src[0]==0 && src[2]==0);
    std::cout<<"Windows Host protocol tests passed\n";
}
