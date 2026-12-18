// Optional image data is display-only. Never let a malformed preview prevent
// the recipient from accepting and saving the original.
export const photoLimit=32*1024*1024
const byteLimit=16_384
const edgeLimit=384
type Raster={type:string;width:number;height:number}
function raster(type:string,width:number,height:number):Raster|undefined{
  if(width>0&&height>0&&width<=16_384&&height<=16_384&&width*height<=52_000_000)
    return {type,width,height}
}

// Read the frame dimensions before invoking the browser decoder. For thumbnails
// also remove optional APP/COM segments, even if the platform encoder adds them.
function jpeg(bytes:Uint8Array,clean?:number[]){
  if(bytes[0]!==255||bytes[1]!==216)return
  clean?.push(255,216)
  let image:Raster|undefined
  for(let i=2;i+4<=bytes.length;){
    if(bytes[i++]!==255)return
    while(bytes[i]===255)i++
    const marker=bytes[i++],length=bytes[i]*256+bytes[i+1]
    if(!(length>=2&&i+length<=bytes.length))return
    if(marker===0xda){
      if(!image||length<6)return
      if(clean){
        if(bytes.at(-2)!==255||bytes.at(-1)!==217)return
        clean.push(255,marker,...bytes.subarray(i))
      }
      return image
    }
    if(marker>=0xc0&&marker<=0xcf&&marker!==0xc4){
      if(image||![0xc0,0xc1,0xc2].includes(marker)||length<11||bytes[i+2]!==8)return
      image=raster('image/jpeg',bytes[i+5]*256+bytes[i+6],bytes[i+3]*256+bytes[i+4])
      if(!image||clean&&Math.max(image.width,image.height)>edgeLimit)return
    }
    if(clean&&marker!==0xfe&&(marker<0xe0||marker>0xef))clean.push(255,marker,...bytes.subarray(i,i+length))
    i+=length
  }
}

function bits(bytes:Uint8Array){
  if(bytes.length<24)return
  const d=new DataView(bytes.buffer,bytes.byteOffset,bytes.byteLength)
  if(d.getUint16(0)===0xffd8)return jpeg(bytes)
  if(d.getUint32(0)===0x89504e47&&d.getUint32(4)===0x0d0a1a0a&&
     d.getUint32(8)===13&&d.getUint32(12)===0x49484452)
    return raster('image/png',d.getUint32(16),d.getUint32(20))
  if(d.getUint32(0)===0x47494638&&[55,57].includes(bytes[4])&&bytes[5]===97)
    return raster('image/gif',d.getUint16(6,true),d.getUint16(8,true))
  if(bytes.length>=30&&d.getUint32(0)===0x52494646&&d.getUint32(8)===0x57454250){
    const tag=d.getUint32(12)
    if(tag===0x56503820&&bytes[23]===157&&bytes[24]===1&&bytes[25]===42)
      return raster('image/webp',d.getUint16(26,true)&0x3fff,d.getUint16(28,true)&0x3fff)
    if(tag===0x5650384c&&bytes[20]===47){
      const n=d.getUint32(21,true)
      return raster('image/webp',(n&0x3fff)+1,((n>>>14)&0x3fff)+1)
    }
    if(tag===0x56503858&&!(bytes[20]&2))
      return raster('image/webp',(d.getUint32(24,true)&0xffffff)+1,(d.getUint32(26,true)>>>8)+1)
  }
}

export async function inspectPhoto(file:Blob){
  if(!file.size||file.size>photoLimit)return
  return bits(new Uint8Array(await file.slice(0,512*1024).arrayBuffer()))
}

function cleanJPEG(bytes:Uint8Array){
  if(!bytes.length||bytes.length>byteLimit)return
  const data:number[]=[]
  if(jpeg(bytes,data))return btoa(String.fromCharCode(...data))
}

export function safeThumb(value:unknown){
  if(typeof value!=='string'||!value||value.length>21_848||value.length%4||
     !/^[a-zA-Z0-9+/]+={0,2}$/.test(value))return
  try{
    const decoded=atob(value)
    if(decoded.length>byteLimit||btoa(decoded)!==value)return
    return cleanJPEG(Uint8Array.from(decoded,c=>c.charCodeAt(0)))
  }catch{return}
}

// Decode from the inspected bytes only. A file name, MIME type or data URL
// supplied by another client is never a URL for an image element.
export async function photoCanvas(file:Blob,edge=2560){
  const header=await inspectPhoto(file)
  if(!header||typeof createImageBitmap!=='function')return
  const source=file.slice(0,file.size,header.type)
  const {width,height}=header
  const resize=Math.max(width,height)>edge?(width>height?{resizeWidth:edge}:{resizeHeight:edge}):{}
  const bitmap=await createImageBitmap(source,{...resize,resizeQuality:'high',imageOrientation:'from-image'})
  try{
    if(!raster(header.type,bitmap.width,bitmap.height))return
    const scale=Math.min(1,edge/Math.max(bitmap.width,bitmap.height))
    const canvas=document.createElement('canvas')
    canvas.width=Math.max(1,Math.round(bitmap.width*scale))
    canvas.height=Math.max(1,Math.round(bitmap.height*scale))
    const ctx=canvas.getContext('2d',{alpha:false})
    if(!ctx)return
    ctx.fillStyle='#fff';ctx.fillRect(0,0,canvas.width,canvas.height)
    ctx.imageSmoothingQuality='high'
    ctx.drawImage(bitmap,0,0,canvas.width,canvas.height)
    return canvas
  }finally{bitmap.close()}
}

export async function makeThumb(file:Blob){
  // Always rasterize, including tiny source JPEGs. Never embed the original.
  try{
    const canvas=await photoCanvas(file,edgeLimit)
    if(!canvas)return
    try{
      for(const [edge,quality] of [[384,0.75],[288,0.58],[192,0.48],[128,0.4]]){
        const scale=Math.min(1,edge/Math.max(canvas.width,canvas.height))
        const sample:HTMLCanvasElement=scale===1?canvas:document.createElement('canvas')
        if(sample!==canvas){
          sample.width=Math.max(1,Math.round(canvas.width*scale))
          sample.height=Math.max(1,Math.round(canvas.height*scale))
          const ctx=sample.getContext('2d',{alpha:false})
          if(!ctx)return
          ctx.drawImage(canvas,0,0,sample.width,sample.height)
        }
        const blob=await new Promise<Blob|null>(resolve=>sample.toBlob(resolve,'image/jpeg',quality))
        if(sample!==canvas)sample.width=sample.height=0
        if(!blob||blob.size>byteLimit)continue
        const encoded=cleanJPEG(new Uint8Array(await blob.arrayBuffer()))
        if(!encoded)continue
        if(file.size<=byteLimit&&encoded===btoa(String.fromCharCode(...new Uint8Array(await file.arrayBuffer()))))continue
        return encoded
      }
    }finally{canvas.width=canvas.height=0}
  }catch{/* Optional preview only. Continue to send or save the verified file. */}
}
