class Tracker {
    constructor() { this.reset(); }
    reset() { this.base=null; this.previous=null; this.at=0; }
    sample(points,time,ratio) {
        const p=points||[];
        const visible=i=>p[i] && Number.isFinite(p[i].x) && Number.isFinite(p[i].y) && p[i].visibility>.45;
        const clamp=(v,min,max)=>Math.max(min,Math.min(max,v));
        const wrist=i=>visible(i)?[clamp(p[i].x,0,1),clamp(1-p[i].y,0,1),clamp(p[i].visibility,0,1)]:[0,0,0];
        const [lx,ly,lc]=wrist(15),[rx,ry,rc]=wrist(16);
        const hands={type:'vigiahands',lx,ly,lc,rx,ry,rc};
        if(!visible(7)||!visible(8)||!visible(0)) return [{type:'vigiahead',ok:false},hands];
        const l=p[7],r=p[8],width=Math.hypot(l.x-r.x,(l.y-r.y)/ratio);
        if(width<.035 || !Number.isFinite(width)) return [{type:'vigiahead',ok:false},hands];
        const center=[(l.x+r.x)/2,1-(l.y+r.y)/2,width];
        const elapsed=Math.max(1,time-this.at);
        if(this.previous && elapsed<500) center.forEach((v,i)=>{
            const prev=this.previous[i];
            const speed=Math.abs(v-prev)*1000/elapsed;
            const cutoff=i===2?.25+speed:.6+4*speed;
            center[i]=prev+(v-prev)/(1+1000/(2*Math.PI*cutoff*elapsed));
        });
        this.previous=center; this.at=time;
        if(!this.base) this.base=center;
        const dead=(v,z)=>Math.sign(v)*Math.max(0,Math.abs(v)-z);
        const distance=.107/center[2];
        const dx=dead((this.base[0]-center[0])*1.4*distance,.015)*2;
        const dy=dead((center[1]-this.base[1])*1.4*distance/ratio,.015)*2.5;
        const dz=dead(.107/this.base[2]-distance,.05)*.75;
        return [{type:'vigiahead',ok:true,dx:clamp(dx,-1.5,1.5),dy:clamp(dy,-1.2,.6),dz:clamp(dz,-1,1),yaw:0,pitch:0},hands];
    }
}
