import {Api, ServiceError} from './api'
import {localArchive,allowHttpChunks} from './archive-policy'
import {chunkSize,validId} from './types'
import {localView,pieceDigest} from './keys'

export async function gather(pc:RTCPeerConnection,ms=8000){
  if(pc.iceGatheringState==='complete')return
  await new Promise<void>((resolve,reject)=>{
    const finish=()=>{
      pc.removeEventListener('icegatheringstatechange',changed)
      clearTimeout(timer)
      if(pc.localDescription?.sdp.includes('a=candidate:'))resolve()
      else reject(Error('本机没有可用网络路径'))
    }
    const changed=()=>{if(pc.iceGatheringState==='complete')finish()}
    const timer=setTimeout(finish,ms)
    pc.addEventListener('icegatheringstatechange',changed)
    changed()
  })
}
export function opened(channel:RTCDataChannel,ms=15000){
  return new Promise<void>((resolve,reject)=>{
    function finish(){
      clearTimeout(timer)
      channel.removeEventListener('open',finish)
      channel.removeEventListener('close',finish)
      channel.removeEventListener('error',finish)
      if(channel.readyState==='open')resolve()
      else reject(Error('当前网络无法直连 PaCore，进度已保留。可切换网络后重试。'))
    }
    const timer=setTimeout(finish,ms)
    channel.addEventListener('open',finish)
    channel.addEventListener('close',finish)
    channel.addEventListener('error',finish)
    if(channel.readyState!=='connecting')finish()
  })
}

export {localArchive}

// A first WebRTC call can synchronously start the platform's media engine.
// Run the local capability query at most once, only after an idle interval.
// No PeerConnection, ICE, user media, SDP or network request is created here.
let prepared=false
function idleMedia(api:Api){
  if(prepared||typeof window.requestIdleCallback!=='function'||!window.RTCRtpReceiver?.getCapabilities||
     !window.RTCPeerConnection||api.signal.aborted)return
  let idle=0,timer=0,attempts=0
  const guard=new AbortController()
  const finish=()=>{
    clearTimeout(timer)
    if(idle)cancelIdleCallback(idle)
    guard.abort();api.signal.removeEventListener('abort',finish)
  }
  const defer=()=>{
    clearTimeout(timer)
    if(idle)cancelIdleCallback(idle)
    idle=0
    timer=window.setTimeout(()=>{
      idle=requestIdleCallback(deadline=>{
        idle=0
        if(prepared||!api.signedIn||api.signal.aborted)return finish()
        if(document.hidden||document.querySelector('dialog[open],.viewer')||
           document.activeElement?.matches('input,textarea,[contenteditable=true]'))return
        if(deadline.timeRemaining()<25){if(++attempts<5)defer();else finish();return}
        prepared=true;finish()
        try{RTCRtpReceiver.getCapabilities('video')}catch{/* Feature detection at use time still applies. */}
      })
    },1500)
  }
  api.signal.addEventListener('abort',finish,{once:true})
  for(const type of ['pointerdown','pointermove','keydown','wheel','scroll','focusout','visibilitychange','close'])
    document.addEventListener(type,defer,{capture:true,passive:true,signal:guard.signal})
  defer()
}

interface ArchiveAnswer {
  type:string;sdp:string;complete?:boolean;sid?:string;candidates?:RTCIceCandidateInit[]
}
export function firstHost(pc:RTCPeerConnection,ms=30){
  if(pc.iceGatheringState==='complete'||pc.localDescription?.sdp.includes('a=candidate:'))return Promise.resolve()
  return new Promise<void>(resolve=>{
    const done=()=>{clearTimeout(timer);pc.removeEventListener('icecandidate',done);resolve()}
    const timer=setTimeout(done,ms)
    pc.addEventListener('icecandidate',done)
  })
}
export class Archive {
  private fast=true
  private pc?:RTCPeerConnection
  private dc?:RTCDataChannel
  private chain=Promise.resolve()
  constructor(private api:Api) {
    this.api.signal.addEventListener('abort',()=>this.close())
    if(!allowHttpChunks)idleMedia(api)
  }
  close(){
    this.dc?.close()
    this.pc?.close()
    this.pc=undefined
    this.dc=undefined
  }
  private async channel(){
    if(this.dc?.readyState==='open')return this.dc
    this.close()
    if(!window.RTCPeerConnection)throw Error('此浏览器无法建立 WebRTC 直连')
    const pc=this.pc=new RTCPeerConnection({iceServers:localArchive?[]:[{urls:'stun:stun.cloudflare.com:3478'}]})
    const dc=this.dc=pc.createDataChannel('pacore-files-v1',{ordered:true})
    dc.binaryType='arraybuffer'
    dc.bufferedAmountLowThreshold=256*1024
    await pc.setLocalDescription(await pc.createOffer())
    let answer:ArchiveAnswer|undefined
    let complete=false
    if(this.fast){
      await firstHost(pc)
      complete=String(pc.iceGatheringState)==='complete'
      try{
        answer=await this.api.post<ArchiveAnswer>('/rtc/offer',{...pc.localDescription!.toJSON(),trickle:true},25000)
      }catch(e){
        if(!(e instanceof ServiceError&&e.status===400))throw e
        this.fast=false
      }
    }
    if(!answer){
      await gather(pc)
      answer=await this.api.post<ArchiveAnswer>('/rtc/offer',pc.localDescription!.toJSON(),25000)
    }
    if(answer.type!=='answer'||typeof answer.sdp!=='string'||answer.sdp.length>65536||!answer.sdp.startsWith('v=0'))throw Error('PaCore 直连应答无效')
    if(this.pc!==pc||this.api.signal.aborted)throw new DOMException('已退出','AbortError')
    await pc.setRemoteDescription({type:'answer',sdp:answer.sdp})
    // Try the usable local candidates immediately. Waiting for STUN on both
    // peers adds seconds even when they share a wired or Wi-Fi network.
    const sid=answer.sid
    if(sid&&/^[a-f0-9]{64}$/.test(sid)&&(!complete||!answer.complete))
      void this.finishIce(pc,dc,sid).catch(()=>{/* The initial candidates may already have connected. */})
    await opened(dc)
    return dc
  }
  private async finishIce(pc:RTCPeerConnection,dc:RTCDataChannel,sid:string){
    await gather(pc,7000)
    if(pc!==this.pc||dc.readyState!=='connecting'||this.api.signal.aborted)return
    const update=await this.api.post<ArchiveAnswer>('/rtc/offer',{type:'ice',sid,sdp:pc.localDescription!.sdp},9000)
    if(pc!==this.pc||update.type!=='ice'||update.sid!==sid||update.complete!==true||
      !Array.isArray(update.candidates)||update.candidates.length>64)return
    for(const c of update.candidates){
      if(pc!==this.pc||dc.readyState!=='connecting')break
      if(!c||typeof c.candidate!=='string'||c.candidate.length>1024||/[\r\n\0]/.test(c.candidate)||
        !/^candidate:\S+ 1 udp \d+ [a-f\d:.]+ \d+ typ (?:host|srflx|prflx)\b/i.test(c.candidate)||c.sdpMLineIndex!==0)continue
      await pc.addIceCandidate({candidate:c.candidate,sdpMLineIndex:0}).catch(()=>{})
    }
  }
  request(id:string,index:number,size:number,put?:Uint8Array){
    if(!validId(id)||!Number.isSafeInteger(index)||index<0||!Number.isSafeInteger(size)||size<40||size>chunkSize+40||put&&size!==put.length)
      throw Error('请求分块参数无效')
    const path='/transfers/'+id+'/chunks/'+index
    const work=this.chain.then(async()=>{
      if(this.api.signal.aborted)throw new DOMException('已退出','AbortError')
      const sha=put?await pieceDigest(put):''
      if(this.api.signal.aborted)throw new DOMException('已退出','AbortError')
      if(allowHttpChunks){
        return this.api.response(path,put?{
          method:'PUT',body:Uint8Array.from(put),
          headers:{'Content-Type':'application/octet-stream','X-Chunk-SHA256':sha}
        }:{},async r=>{
          if(put){await r.arrayBuffer();return new Uint8Array()}
          const length=Number(r.headers.get('content-length')??size)
          if(length!==size)throw Error('分块长度不一致')
          const box=new Uint8Array(await r.arrayBuffer())
          if(box.length!==size||await pieceDigest(box)!==r.headers.get('x-chunk-sha256'))throw Error('分块校验失败')
          return box
        },90000)
      }
      try{
        const dc=await this.channel()
        return await this.exchange(dc,path,size,sha,put)
      }catch(e){this.close();throw e}
    })
    this.chain=work.then(()=>{},()=>{})
    return work
  }
  private exchange(dc:RTCDataChannel,path:string,size:number,sha:string,put?:Uint8Array){
    return new Promise<Uint8Array>((resolve,reject)=>{
      let pos=0,offset=0,hash='',finished=false
      const data=new Uint8Array(put?0:size)
      const quit=(error?:Error)=>{
        if(finished)return
        finished=true
        clearTimeout(timer)
        dc.onmessage=dc.onbufferedamountlow=dc.onclose=dc.onerror=null
        if(error)reject(error)
        else resolve(data)
      }
      const fault=()=>quit(Error('PaCore 直连已中断，请续传'))
      const timer=setTimeout(fault,90000)
      dc.onerror=dc.onclose=fault
      dc.onmessage=event=>{
        try{
          if(!hash&&typeof event.data==='string'&&event.data.length<4096){
            const header=JSON.parse(event.data)
            if(!Number.isInteger(header.status)||header.status<200||header.status>299){
              if(header.status===401)this.api.onExpired()
              quit(new ServiceError(header.status,'rtc','归档传输未完成 · '+(header.status||'应答无效')))
              return
            }
            if(header.size!==data.length)throw Error()
            if(put){if(pos!==size)throw Error();quit();return}
            if(!/^[a-f0-9]{64}$/.test(header.sha))throw Error()
            hash=header.sha
            return
          }
          if(!hash||!(event.data instanceof ArrayBuffer)||!event.data.byteLength||event.data.byteLength>16384)throw Error()
          data.set(new Uint8Array(event.data),offset)
          offset+=event.data.byteLength
          if(offset===size){
            // Refuse extra data while the native digest is in flight. A
            // late completion after close/timeout cannot fulfill the request.
            void pieceDigest(data).then(actual=>{
              quit(actual===hash?undefined:Error('分块应答校验失败'))
            },()=>quit(Error('无法校验分块')))
          }
        }catch{quit(Error('分块应答校验失败'))}
      }
      const pump=()=>{
        try{
          while(put&&pos<put.length&&dc.bufferedAmount<524288){
            const end=Math.min(pos+16384,put.length)
            dc.send(localView(put.subarray(pos,end)))
            pos=end
          }
        }catch{fault()}
      }
      dc.onbufferedamountlow=pump
      try{dc.send(JSON.stringify({op:put?'PUT':'GET',path,size:put?size:0,sha}));pump()}catch{fault()}
    })
  }
}








