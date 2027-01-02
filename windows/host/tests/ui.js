const fs=require("fs"),vm=require("vm"),assert=require("assert");
const js=fs.readFileSync(__dirname+"/../ui.html","utf8").split("<script>")[1].split("</script>")[0];
const app={querySelector(){return null}},layer={querySelector(){return null}};
const ctx=vm.createContext({window:{scrollTo(){}},setInterval(){},navigator:{language:"en"},
 document:{addEventListener(){},documentElement:{},getElementById(id){return id==="app"?app:id==="layer"?layer:null}}});
vm.runInContext(js,ctx);
for(const lang of ["es","en"]) for(const os of ["windows","linux"]) {
 const state={lang,os,version:"0.6",pairCode:-1,setup:{},quest:{connected:true},steam:{installed:true},games:[],
 cfg:{eye:1536,fps:72,codec:"hevc",audio:"both",mbps:40,fov:"0"},gpu:{name:"GPU",vram:8192},prof:{all:{scale:1,fovk:1},own:{}},
 mic:{},pc:{},vmon:{},rec:{},upd:{lab:os==="windows",apkAction:true},cable:{adb:true,state:"device",questApp:"1.65"},sentinel:true};
 if(os==="windows") state.liveVR={};
 ctx.state=state;
 for(const page of ["inicio","ajustes","juegos"]) {
    ctx.page=page;
    vm.runInContext("S=state; tab=page; render()",ctx);
    assert(app.innerHTML.includes("shell"));
    if(page==="ajustes") assert.strictEqual(app.innerHTML.includes('data-sw="displayLock"'),os==="windows");
    if(os==="windows") assert(!app.innerHTML.includes("OpenComposite"));
 }
}
console.log("Host UI tests passed");
// File handles must go through the WebView bridge only after an explicit drop.
const handlers={}, panel={}, offers=[];
const browser=vm.createContext({
 window:{chrome:{webview:{
    addEventListener(_,f){handlers.response=f},
    postMessageWithAdditionalObjects(_,files){offers.push(files)}
 }}},
 navigator:{language:"en"},setInterval(){},setTimeout(){},clearTimeout(){},
 document:{documentElement:{},getElementById(){return panel},addEventListener(k,f){handlers[k]=f}}
});
vm.runInContext(js,browser);
const drop=n=>handlers.drop({preventDefault(){},dataTransfer:{files:Array.from({length:n},(_,id)=>({id}))}});
drop(1);
assert.strictEqual(offers.length,0);
vm.runInContext("S={quest:{connected:true}}",browser);
drop(0);drop(17);
assert.strictEqual(offers.length,0);
drop(3);
assert.strictEqual(offers[0].length,3);
handlers.response({data:"files-offered"});
assert(panel.textContent.includes("Transfer requested"));
assert(vm.runInContext("gpuMessage(-2)",browser).includes("stereo"));
assert(vm.runInContext("gpuMessage(4)",browser).includes("passed"));
assert(vm.runInContext('advanced("game",{scale:.775},{})',browser).includes("77.5 %"));
console.log("File drop, GPU status and adaptive scale UI tests passed");
