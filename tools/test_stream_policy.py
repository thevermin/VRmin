"""Exercise production transport policies with simulated clocks, no headset required."""
from pathlib import Path
import os, shutil, subprocess, tempfile

root = Path(__file__).resolve().parents[1]
mac = (root/'mac/renderer/main.swift').read_text()
quest = (root/'quest-app/app/src/main/cpp/main.cpp').read_text()
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp)/'policy'
    retry = quest[quest.index('struct CableRetry {'):quest.index('static CableRetry g_retry;')]
    mic = quest[quest.index('struct MicRecovery {'):quest.index('static void micLoop() {')]
    cpp = '#include <algorithm>\n#include <cassert>\n#include <cstdint>\n'+retry+mic+'''
int main() {
    MicRecovery audio;
    assert(!audio.compatibility && audio.stalled(-1,48000));
    audio.failed(100);
    assert(audio.compatibility && audio.nextAttempt == 350);
    for(int i=0;i<4;i++) assert(!audio.stalled(0,48000));
    assert(audio.stalled(0,48000));
    audio.failed(350);
    assert(!audio.compatibility && audio.nextAttempt == 850);
    for(int i=0;i<50;i++) audio.failed(1000);
    assert(audio.nextAttempt == 5000);
    for(int i=0;i<100;i++) assert(!audio.stalled(480,48000));
    assert(!audio.failures && !audio.emptyReads);
    CableRetry r;
    assert(!r.begin(10,0,0,true));
    assert(!r.begin(10,22,23,true));
    assert(!r.begin(10,22,22,false));
    assert(r.begin(10,22,22,true));
    assert(!r.allows(100,false));
    assert(r.allows(8009,true));
    assert(!r.allows(8010,true));
    r = {};
    assert(r.allows(8010,false));
}
'''
    subprocess.run(['c++','-std=c++17','-x','c++','-','-o',exe], input=cpp, text=True, check=True)
    subprocess.run([exe],check=True)
    if shutil.which('xcrun'):
        src = mac[mac.index('struct GameRate {'):mac.index('final class Shared {')]+'''
var rate = GameRate(30_000_000)
var clock: UInt64 = 0
func feed(_ count: Int, _ bytes: Int) {
    for _ in 0..<count {
        rate.sample(bytes: bytes, now: clock)
        clock += 20_000_000
    }
}
feed(1,4_100_000)
feed(25,0)
precondition(rate.target == 30_000_000)
feed(25,900_000)
precondition(rate.target == 24_000_000)
feed(25,0)
precondition(rate.target == 24_000_000)
feed(100,0)
precondition(rate.target > 24_000_000)
feed(500,0)
precondition(rate.target == 30_000_000)
feed(900,3_000_000)
precondition(rate.target == 10_000_000)
clock += 3_000_000_000
feed(1,0)
precondition(rate.target == 30_000_000)
rate = GameRate(3_000_000)
feed(100,3_000_000)
precondition(rate.target == 3_000_000)
var backlog = GameBacklog()
for i in 0...10 {
    backlog.add(bytes:i==0 ? 5_000_000 : 0, target:30_000_000,
                now: UInt64(i)*100_000_000, discarded:i==0)
}
let spike = backlog.snapshot(1_000_000_000)
precondition(spike["networkBusy"] == 0 && spike["networkSkips"] == 1)
for i in 11...20 {
    backlog.add(bytes:512_000, target:24_000_000, now:UInt64(i)*100_000_000, discarded:false)
}
let sustained = backlog.snapshot(2_000_000_000)
precondition(sustained["networkBusy"] == 1 && sustained["queueKiB"] == 500)
precondition(sustained["networkSkips"] == 0 && sustained["targetKbps"] == 24000)
precondition(backlog.snapshot(5_000_000_000).isEmpty)
backlog.add(bytes:0,target:30_000_000,now:5_000_000_000,discarded:false)
precondition(backlog.snapshot(5_000_000_000).isEmpty)
// Exercise the actual message handler with fake captures.
struct Message { let id: UInt32?; let fps: Int? }
enum VirtualMonitor { static let streamId: UInt32 = 100 }
class WindowTear {
    static let shared = WindowTear()
    func isTorn(_ id: UInt32) -> Bool { false }
}
class DesktopCapture {
    var limit = 60
    func refreshRate(limit: Int) { self.limit = limit }
}
class SCWindow {}
class WindowStream {
    var limit = 60, applied = 0
    func update(_ w: SCWindow) { applied = limit }
}
var windowRates = [UInt32:Int]()
let monCapture: Any = DesktopCapture()
let dispStreams: [UInt32:(Any,Int)] = [2:(DesktopCapture(),0)]
let winStreams: [UInt32:Any] = [1:WindowStream()]
let scWins: [UInt32:Any] = [1:SCWindow()]
let pendingWins: Set<UInt32> = [3], pausedDisplays: Set<UInt32> = [4], suspendedDisplays: Set<UInt32> = []
var inGame = false
''' + mac[mac.index('    private func captureLimit'):mac.index('    private var windowRates:')] + '''
func apply(_ sid: UInt32, _ fps: Int) {
    let m = Message(id:sid, fps:fps)
    switch "winfps" {
''' + mac[mac.index('        case "winfps":'):mac.index('        case "deskcfg":',mac.index('        case "winfps":'))] + '''
    default: break
    }
}
apply(0,15); apply(1,90); apply(99,30)
precondition(windowRates.isEmpty)
apply(1,15); apply(2,30); apply(100,15); apply(3,30); apply(4,15)
precondition(windowRates == [1:15,2:30,100:15,3:30,4:15])
precondition((winStreams[1] as! WindowStream).applied == 15)
precondition((dispStreams[2]!.0 as! DesktopCapture).limit == 30)
precondition((monCapture as! DesktopCapture).limit == 15)
apply(1,0)
precondition(windowRates[1] == nil && (winStreams[1] as! WindowStream).applied == 60)
inGame = true
apply(1,60); apply(2,15); apply(100,0)
precondition((winStreams[1] as! WindowStream).applied == 30)
precondition((dispStreams[2]!.0 as! DesktopCapture).limit == 15)
precondition((monCapture as! DesktopCapture).limit == 30)
inGame = false
refreshOverlay(1)
precondition((winStreams[1] as! WindowStream).applied == 60)
'''
        path = Path(tmp)/'rates.swift'
        path.write_text(src)
        subprocess.run(['xcrun','swiftc','-module-cache-path',os.getenv('SWIFT_MODULECACHE_PATH',tmp+'/modules'),path,'-o',exe],check=True)
        subprocess.run([exe],check=True)
print('Microphone, congestion, stream rate, window limits and USB recovery policies passed')
