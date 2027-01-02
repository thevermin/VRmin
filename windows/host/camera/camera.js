const t=(en,es)=>location.hash==='#es'?es:en;
const el=id=>document.getElementById(id);
const video=document.querySelector('video'),tracker=new Tracker();
const say=text=>el('status').textContent=text;
el('heading').textContent=t('Sentinel · Tracking','Centinela · Seguimiento');
el('start').textContent=t('Start camera','Activar cámara');
el('stop').textContent=t('Stop','Detener');
el('center').textContent=t('Recenter','Centrar');
el('privacy').textContent=t('Video stays on this PC. Only head and wrist positions go to your headset.','El video queda en esta PC. Solo se envían al visor las posiciones de cabeza y muñecas.');
const idle=t('Face the game screen and keep both wrists in view.','Mirá la pantalla del juego y dejá ambas muñecas a la vista.');
say(idle);
let run=0,model=null,timer,last=-1;
function stop() {
    ++run;
    clearTimeout(timer);
    if(video.srcObject) video.srcObject.getTracks().forEach(track=>track.stop());
    video.srcObject=null;
    if(model) model.close();
    model=null; last=-1;
    tracker.reset();
    el('start').disabled=false;
    el('center').disabled=el('stop').disabled=true;
    say(idle);
    window.tracking(...tracker.sample([],performance.now(),1)).catch(()=>{});
}
function failed(e) {
    stop();
    say(t('Camera or tracking error. Check camera permissions and the Host folder. ','Error de cámara o seguimiento. Revisá los permisos y la carpeta del Host. ')+e.message);
}
async function frame(id) {
    if(id!==run) return;
    try {
        if(video.readyState>=2 && video.currentTime!==last) {
            last=video.currentTime;
            const now=performance.now(), result=model.detectForVideo(video,now);
            const [head,hands]=tracker.sample(result.landmarks[0],now,video.videoWidth/video.videoHeight);
            say(head.ok?t('Tracking · Recenter while looking straight ahead','Seguimiento activo · Centrá mirando al frente'):t('Move into view','Ponete frente a la cámara'));
            if(!await window.tracking(head,hands)) { stop(); window.close(); return; }
        }
        if(id===run) timer=setTimeout(()=>frame(id),45);
    } catch(e) { if(id===run) failed(e); }
}
el('start').onclick=async()=>{
    const id=++run;
    el('start').disabled=true; el('stop').disabled=false;
    say(t('Preparing tracking…','Preparando seguimiento…'));
    try {
        const {FilesetResolver,PoseLandmarker}=await import('./vision.js');
        const wasm=await FilesetResolver.forVisionTasks('./wasm');
        const detector=await PoseLandmarker.createFromOptions(wasm,{baseOptions:{modelAssetPath:'./pose.task'},runningMode:'VIDEO',numPoses:1});
        if(id!==run) { detector.close(); return; }
        model=detector;
        const capture=await navigator.mediaDevices.getUserMedia({video:{width:{ideal:640},height:{ideal:360},frameRate:{ideal:20,max:24}},audio:false});
        if(id!==run) { capture.getTracks().forEach(track=>track.stop()); return; }
        video.srcObject=capture;
        capture.getVideoTracks()[0].onended=()=>{if(id===run) failed(new Error(t('Camera disconnected','Cámara desconectada')));};
        await video.play();
        if(id===run) { el('center').disabled=false; frame(id); }
    } catch(e) { if(id===run) failed(e); }
};
el('center').onclick=()=>tracker.reset();
el('stop').onclick=stop;
window.addEventListener('pagehide',stop);
