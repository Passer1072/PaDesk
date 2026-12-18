// PaDesk JPEG transport. Bound allocation before reaching a platform decoder.
interface Frame {
  n:number; time:number; w:number; h:number; arrived:number; got:Set<number>; data:Uint8Array<ArrayBuffer>
}
export function jpegDimensions(b:Uint8Array){
  if(b[0]!==255||b[1]!==216||b.at(-2)!==255||b.at(-1)!==217)return
  for(let p=2;p<b.length-7;){
    if(b[p++]!==255)return
    while(b[p]===255)p++
    const kind=b[p++]
    if(kind===0xda||kind===0xd9)return
    const len=b[p]*256+b[p+1]
    if(len<2||len>b.length-p)return
    if((kind===0xc0||kind===0xc1||kind===0xc2)&&len>=8)return {h:b[p+3]*256+b[p+4],w:b[p+5]*256+b[p+6]}
    p+=len
  }
}

export class Frames {
  private recent=0
  private frames=new Map<number,Frame>()
  add(src:ArrayBuffer){
    if(src.byteLength<=24||src.byteLength>16384)return
    const header=new DataView(src)
    if(header.getUint32(0)!==0x50444a31)return
    const n=header.getUint32(4),time=header.getUint32(8),w=header.getUint16(12),h=header.getUint16(14)
    const i=header.getUint16(16),count=header.getUint16(18),size=header.getUint32(20)
    if(!n||n<=this.recent||!w||!h||w>1920||h>1080||size>1048576||!size||
      i>=count||count!==Math.ceil(size/16360)||src.byteLength!==24+Math.min(16360,size-i*16360))return
    const now=performance.now()
    for(const [id,f] of this.frames)if(now-f.arrived>800)this.frames.delete(id)
    let f=this.frames.get(n)
    if(!f){
      if(this.frames.size>=2){
        const min=Math.min(...this.frames.keys())
        if(n<min)return
        this.frames.delete(min)
      }
      f={n,time,w,h,arrived:now,got:new Set(),data:new Uint8Array(size)}
      this.frames.set(n,f)
    }
    if(f.w!==w||f.h!==h||f.time!==time||f.data.length!==size||f.got.has(i))return
    f.data.set(new Uint8Array(src,24),i*16360)
    f.got.add(i)
    if(f.got.size!==count)return
    this.frames.delete(n)
    const dims=jpegDimensions(f.data)
    if(dims?.w!==w||dims.h!==h)return
    this.recent=n
    for(const id of this.frames.keys())if(id<n)this.frames.delete(id)
    return f
  }
  clear(){this.frames.clear();this.recent=0}
}
