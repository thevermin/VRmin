"""Run the shipping screen processor against synthetic inputs on macOS."""
from pathlib import Path
import subprocess,tempfile,os
root=Path(__file__).resolve().parents[1]
src=(root/'mac/renderer/main.swift').read_text()
swift='import Foundation\nimport CoreVideo\nimport CoreImage\nimport Metal\n'
swift+=src[src.index('final class DirectDeskFX {'):src.index('final class DeskEncoder {')]
swift+="""
let W=384,H=256
var tmp:CVPixelBuffer?
precondition(CVPixelBufferCreate(nil,W,H,kCVPixelFormatType_32BGRA,nil,&tmp)==0)
let src=tmp!
CVPixelBufferLockBaseAddress(src,[])
let bytes=CVPixelBufferGetBaseAddress(src)!.assumingMemoryBound(to:UInt8.self)
for y in 0..<H {
 for x in 0..<W {
  let i=y*CVPixelBufferGetBytesPerRow(src)+x*4
  bytes[i]=(y<H/2 ? 0:255);bytes[i+1]=UInt8(x%128);bytes[i+2]=(y<H/2 ? 255:0);bytes[i+3]=255
 }
}
CVPixelBufferUnlockBaseAddress(src,[])
func run(_ device:MTLDevice?) {
 let fx=DirectDeskFX(device:device)
 let done=DispatchSemaphore(value:0)
 func preview(_ d:Data){
    precondition(d.count==24577 && d[0]==75 && d[1]==0 && d[3]==255 && d[d.count-4]==255 && d[d.count-2]==0)
    done.signal()
 }
 func sample(_ pb:CVPixelBuffer,_ x:Int,_ ch:Int) -> Int {
    CVPixelBufferLockBaseAddress(pb,.readOnly);defer{CVPixelBufferUnlockBaseAddress(pb,.readOnly)}
    let ptr=CVPixelBufferGetBaseAddress(pb)!.assumingMemoryBound(to:UInt8.self)
    return Int(ptr[4*x+ch])
 }
 precondition(!fx.configure([]) && !fx.configure([1,1,1,0,0,.nan,0,1]))
 precondition(fx.configure([1,1,1,0,0,0,1,0]))
 let f=fx.frame(src,send:preview)!
 precondition(f.0 === src && !f.1 && done.wait(timeout:.now()+5) == .success)
 precondition(fx.configure([0.5,1,1,0,0,0,0,0]))
 let dim=fx.frame(src,send:preview)!
 precondition(!dim.1 && (120...135).contains(sample(dim.0,0,2)))
 precondition(fx.configure([1,1,1,0,0,0.015,0,1]))
 precondition(!fx.frame(src,send:preview)!.1)
 precondition(fx.acceptDepth(Array(repeating:255,count:96*64),96,64))
 let pair=fx.frame(src,send:preview)!
 precondition(pair.1 && sample(pair.0,50,1)<sample(pair.0,242,1))
 fx.reset()
 precondition(fx.frame(src,send:preview)!.0 === src)
 print("Direct screen preview, controls, 3D, reset OK",device?.name ?? "CPU")
}
run(nil)
if let device=MTLCreateSystemDefaultDevice(){run(device)}
else{print("No Metal device available")}
var yuv:CVPixelBuffer?
precondition(CVPixelBufferCreate(nil,W,H,kCVPixelFormatType_420YpCbCr8BiPlanarVideoRange,nil,&yuv)==0)
let y=yuv!
CVPixelBufferLockBaseAddress(y,[])
for i in 0...1 {
 memset(CVPixelBufferGetBaseAddressOfPlane(y,i)!,i==0 ? 235:128,CVPixelBufferGetBytesPerRowOfPlane(y,i)*CVPixelBufferGetHeightOfPlane(y,i))
}
CVPixelBufferUnlockBaseAddress(y,[])
let pkt=DirectDeskFX.previewBytes(y)!
precondition(pkt[1...4].allSatisfy{$0==255})
print("BT.709 420v preview OK")
"""
with tempfile.TemporaryDirectory() as tmp:
    p=Path(tmp)/'main.swift'
    p.write_text(swift)
    exe=Path(tmp)/'check'
    subprocess.run(['xcrun','swiftc','-module-cache-path',os.environ.get('SWIFT_MODULECACHE_PATH',tmp+'/modules'),str(p),'-o',str(exe)],check=True)
    subprocess.run([exe],check=True)
