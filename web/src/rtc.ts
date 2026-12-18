import {Api, ServiceError} from './api'
import {localArchive,allowHttpChunks} from './archive-policy'
import {chunkSize,validId} from './types'
import {localView,pieceDigest} from './keys'

// Only transport failures are eligible. Rejected authorization, bad SDP,
// data integrity errors and explicit cancellation must remain failures.
export class ChannelUnavailable extends Error {}
interface SmallFile {
  size:number; onStart:()=>void
}

export async function gather(pc:RTCPeerConnection,ms=8000){
  if(pc.iceGatheringState==='complete')return
  await new Promise<void>((resolve,reject)=>{
    const finish=()=>{
      pc.removeEventListener('icegatheringstatechange',changed)
      clearTimeout(timer)
      if(pc.localDescription?.sdp.includes('a=candidate:'))resolve()
      else reject(new ChannelUnavailable('本机没有可用网络路径'))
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
  private fullNext=false
  private pc?:RTCPeerConnection
  private dc?:RTCDataChannel
  private chain=Promise.resolve()
  private active?:{id:string;controller:AbortController}
  constructor(private api:Api) {
    this.api.signal.addEventListener('abort',()=>{this.active?.controller.abort();this.close()})
    if(!allowHttpChunks)idleMedia(api)
  }
  get needsChannel(){return !allowHttpChunks&&this.dc?.readyState!=='open'}
  cancel(id:string){
    if(this.active?.id===id)this.active.controller.abort()
  }
  close(){
    this.dc?.close()
    this.pc?.close()
    this.pc=undefined
    this.dc=undefined
  }
  private async offer(description:RTCSessionDescriptionInit&{trickle?:boolean},signal:AbortSignal){
    try{return await this.api.post<ArchiveAnswer>('/rtc/offer',description,25000,signal)}
    catch(e){
      signal.throwIfAborted()
      if(e instanceof TypeError)throw new ChannelUnavailable('文件通道连接中断，请检查网络')
      throw e
    }
  }
  private async channel(signal:AbortSignal){
    signal.throwIfAborted()
    if(this.dc?.readyState==='open')return this.dc
    this.close()
    if(!window.RTCPeerConnection)throw new ChannelUnavailable('此浏览器无法建立 WebRTC 直连')
    let pc:RTCPeerConnection
    try{pc=this.pc=new RTCPeerConnection({iceServers:localArchive?[]:[{urls:'stun:stun.cloudflare.com:3478'}]})}
    catch{throw new ChannelUnavailable('此浏览器无法建立 WebRTC 直连')}
    const dc=this.dc=pc.createDataChannel('pacore-files-v1',{ordered:true})
    dc.binaryType='arraybuffer'
    dc.bufferedAmountLowThreshold=256*1024
    await pc.setLocalDescription(await pc.createOffer())
    let answer:ArchiveAnswer|undefined
    let complete=false
    // After a failed trickle negotiation, a manual retry can try one complete
    // offer and answer. Never replay file data or initiate a second session
    // automatically on timeout.
    const trickle=this.fast&&!this.fullNext
    this.fullNext=false
    if(trickle){
      await firstHost(pc)
      complete=String(pc.iceGatheringState)==='complete'
      try{
        signal.throwIfAborted()
        answer=await this.offer({...pc.localDescription!.toJSON(),trickle:true},signal)
      }catch(e){
        if(!(e instanceof ServiceError&&e.status===400))throw e
        this.fast=false
      }
    }
    if(!answer){
      await gather(pc)
      signal.throwIfAborted()
      answer=await this.offer(pc.localDescription!.toJSON(),signal)
    }
    if(answer.type!=='answer'||typeof answer.sdp!=='string'||answer.sdp.length>65536||!answer.sdp.startsWith('v=0'))throw Error('PaCore 直连应答无效')
    if(this.pc!==pc||this.api.signal.aborted)throw new DOMException('已退出','AbortError')
    await pc.setRemoteDescription({type:'answer',sdp:answer.sdp})
    // Try the usable local candidates immediately. Waiting for STUN on both
    // peers adds seconds even when they share a wired or Wi-Fi network.
    const sid=answer.sid
    const continuing=sid&&/^[a-f0-9]{64}$/.test(sid)&&(!complete||!answer.complete)
    if(continuing)void this.finishIce(pc,dc,sid,signal).catch(()=>{/* Initial candidates may already work. */})
    try{
      await opened(dc,continuing?22000:15000)
    }catch{
      if(this.pc===pc&&trickle&&!signal.aborted)this.fullNext=true
      throw new ChannelUnavailable('PaCore 已响应，但 WebRTC 文件通道未连通。可切换网络后继续传输。')
    }
    return dc
  }
  private async finishIce(pc:RTCPeerConnection,dc:RTCDataChannel,sid:string,signal:AbortSignal){
    // The bridge accepts a single ICE continuation. Share usable candidates
    // promptly rather than waiting on unrelated interfaces. Even with no
    // visible local candidate we need the bridge's final STUN candidates.
    const ready=()=>pc.iceGatheringState==='complete'||dc.readyState!=='connecting'||
      /^a=candidate:\S+ 1 udp \d+ \S+ \d+ typ srflx\b/im.test(pc.localDescription?.sdp??'')
    if(!ready())await new Promise<void>(resolve=>{
      const finish=()=>{
        clearTimeout(timer)
        pc.removeEventListener('icecandidate',check)
        dc.removeEventListener('open',finish)
        dc.removeEventListener('close',finish)
        resolve()
      }
      const check=()=>{if(ready())finish()}
      const timer=setTimeout(finish,4500)
      pc.addEventListener('icecandidate',check)
      dc.addEventListener('open',finish)
      dc.addEventListener('close',finish)
    })
    if(pc!==this.pc||dc.readyState!=='connecting'||this.api.signal.aborted)return
    const update=await this.api.post<ArchiveAnswer>('/rtc/offer',{type:'ice',sid,sdp:pc.localDescription!.sdp},13000,signal)
    if(pc!==this.pc||update.type!=='ice'||update.sid!==sid||update.complete!==true||
      !Array.isArray(update.candidates)||update.candidates.length>64)return
    for(const c of update.candidates){
      if(pc!==this.pc||dc.readyState!=='connecting')break
      if(!c||typeof c.candidate!=='string'||c.candidate.length>1024||/[\r\n\0]/.test(c.candidate)||
        !/^candidate:\S+ 1 udp \d+ [a-f\d:.]+ \d+ typ (?:host|srflx|prflx)\b/i.test(c.candidate)||c.sdpMLineIndex!==0)continue
      await pc.addIceCandidate({candidate:c.candidate,sdpMLineIndex:0}).catch(()=>{})
    }
  }
  private async connect(signal:AbortSignal,short:boolean){
    if(!short)return this.channel(signal)
    const attempt=new AbortController()
    const cancel=()=>attempt.abort()
    signal.addEventListener('abort',cancel,{once:true})
    let timer=0
    try{
      return await Promise.race([this.channel(attempt.signal),new Promise<never>((_,reject)=>{
        timer=window.setTimeout(()=>{
          reject(new ChannelUnavailable('文件通道连接超时'))
          attempt.abort()
        },4000)
      })])
    }catch(e){
      if(e instanceof DOMException&&['TimeoutError','NetworkError'].includes(e.name))
        throw new ChannelUnavailable('文件通道连接超时')
      throw e
    }finally{
      clearTimeout(timer)
      signal.removeEventListener('abort',cancel)
    }
  }
  private async smallFile(id:string,size:number,signal:AbortSignal,sha:string,put?:Uint8Array,progress?:(bytes:number)=>void){
    if(!this.api.smallFileLimit||size<=40||size>this.api.smallFileLimit+40||put&&put.length!==size)
      throw Error('附件超出备用通道限制')
    const path='/transfers/'+id+'/fallback'
    signal.throwIfAborted()
    return this.api.response(path,put?{
      signal,method:'PUT',body:Uint8Array.from(put),
      headers:{'Content-Type':'application/octet-stream','X-Chunk-SHA256':sha}
    }:{signal,method:'GET'},async r=>{
      if(r.status!==200||r.redirected||new URL(r.url).origin!==location.origin)throw Error('备用通道响应无效')
      if(put){
        if((await r.json())?.ok!==true)throw Error('备用通道未确认归档')
        signal.throwIfAborted()
        return new Uint8Array()
      }
      const digest=r.headers.get('x-chunk-sha256')??''
      const length=r.headers.get('content-length')
      if(!r.body||length!==null&&length!==String(size)||!/^[a-f0-9]{64}$/.test(digest)||
        r.headers.has('content-range')||r.headers.has('content-encoding'))throw Error('备用通道文件头无效')
      const data=new Uint8Array(size),reader=r.body.getReader()
      let pos=0,last=0
      try{
        for(;;){
          signal.throwIfAborted()
          const {done,value}=await reader.read()
          if(done)break
          if(value.length>size-pos)throw Error('备用通道长度不一致')
          data.set(value,pos);pos+=value.length
          const now=performance.now()
          if(now-last>=160){progress?.(Math.max(0,Math.min(pos-40,size-41)));last=now}
        }
      }finally{await reader.cancel().catch(()=>{})}
      if(pos!==size||await pieceDigest(data)!==digest)throw Error('备用通道校验失败，未保存')
      signal.throwIfAborted()
      return data
    },22000)
  }
  request(id:string,index:number,size:number,put?:Uint8Array,progress?:(bytes:number)=>void,small?:SmallFile){
    if(!validId(id)||!Number.isSafeInteger(index)||index<0||!Number.isSafeInteger(size)||size<40||size>chunkSize+40||put&&size!==put.length)
      throw Error('请求分块参数无效')
    const path='/transfers/'+id+'/chunks/'+index
    const work=this.chain.then(async()=>{
      const controller=new AbortController()
      this.active={id,controller}
      const signal=controller.signal
      if(this.api.signal.aborted)throw new DOMException('已退出','AbortError')
      const sha=put?await pieceDigest(put):''
      signal.throwIfAborted()
      if(this.api.signal.aborted)throw new DOMException('已退出','AbortError')
      if(allowHttpChunks){
        progress?.(0)
        return this.api.response(path,put?{
          signal,method:'PUT',body:Uint8Array.from(put),
          headers:{'Content-Type':'application/octet-stream','X-Chunk-SHA256':sha}
        }:{signal},async r=>{
          if(put){await r.arrayBuffer();return new Uint8Array()}
          const length=Number(r.headers.get('content-length')??size)
          if(length!==size)throw Error('分块长度不一致')
          const box=new Uint8Array(await r.arrayBuffer())
          if(box.length!==size||await pieceDigest(box)!==r.headers.get('x-chunk-sha256'))throw Error('分块校验失败')
          return box
        },90000)
      }
      const eligible=!!small&&index===0&&small.size>0&&small.size<=this.api.smallFileLimit&&size===small.size+40
      const transfer=async()=>{
        const dc=await this.connect(signal,eligible)
        signal.throwIfAborted()
        progress?.(0)
        return this.exchange(dc,path,size,sha,put,progress,eligible?14000:90000)
      }
      const cancelled=new Promise<never>((_,reject)=>{
        signal.addEventListener('abort',()=>reject(new DOMException('已暂停','AbortError')),{once:true})
      })
      try{return await Promise.race([transfer(),cancelled])}
      catch(e){
        this.close()
        signal.throwIfAborted()
        if(!eligible||!(e instanceof ChannelUnavailable)||!this.api.smallFileLimit)throw e
        small!.onStart()
        return this.smallFile(id,size,signal,sha,put,progress)
      }
    }).finally(()=>{this.active=undefined})
    this.chain=work.then(()=>{},()=>{})
    return work
  }
  private exchange(dc:RTCDataChannel,path:string,size:number,sha:string,put?:Uint8Array,progress?:(bytes:number)=>void,idle=90000){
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
      const fault=()=>quit(new ChannelUnavailable('PaCore 直连已中断，请续传'))
      let timer=setTimeout(fault,idle),last=performance.now()
      const moving=(bytes:number)=>{
        const now=performance.now()
        if(now-last<200)return
        last=now
        clearTimeout(timer);timer=setTimeout(fault,idle)
        // Local buffering is not an ACK. Leave the final byte unconfirmed
        // until the authenticated PUT result or verified download arrives.
        progress?.(Math.max(0,Math.min(bytes,size-41)))
      }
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
          moving(offset)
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
          if(put)moving(pos-dc.bufferedAmount)
        }catch{fault()}
      }
      dc.onbufferedamountlow=pump
      try{dc.send(JSON.stringify({op:put?'PUT':'GET',path,size:put?size:0,sha}));pump()}catch{fault()}
    })
  }
}








