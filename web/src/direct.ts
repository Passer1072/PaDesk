import {type Api,ServiceError} from './api'
import {type Signal,type Notification,type Device,type Manifest,chunkSize,validId,uuid} from './types'
import {chunkEncode,chunkDecode,localView,pieceDigest} from './keys'
import {PeerIce,filteredSdp,type IceBatch} from './ice'
import {localArchive} from './rtc'

export const directFeature='files-direct-v1'
const label='padesk-files-v1'
const maxFrame=16384
interface Address {tid:string;mid:string;peer:string;offer?:boolean}
interface Source extends Address {
  file?:Blob; hashes?:string[]; key:string; size:number; expires:number
  publicKey:string; granted:boolean
  cached?:(i:number)=>Promise<Uint8Array|undefined>;active?:()=>boolean
}
interface Notice extends Partial<IceBatch> {
  v:number;kind:'files';id:string;from:string;to:string;sid:string;t:string
  at:number;tid:string;mid:string;sdp?:string
}
interface Authorization {id:string;from:string;to:string;message_id:string;size:number}
interface Read {
  index:number;size:number;resolve:(b?:Uint8Array)=>void
  sha?:string;data?:Uint8Array;used:number;progress?:(n:number)=>void;last:number
}
export function description(sdp?:string){
  const clean=filteredSdp(sdp??'')
  if(!/^m=application [1-9]\d* UDP\/DTLS\/SCTP webrtc-datachannel\r?$/im.test(clean)||
    clean.match(/^m=/gm)?.length!==1||!/^a=fingerprint:sha-(?:256|384|512) /im.test(clean)||
    !/^a=sctp-port:\d+/m.test(clean)||!/^a=ice-ufrag:\S{4,256}\r?$/m.test(clean)||
    !/^a=ice-pwd:\S{22,256}\r?$/m.test(clean))throw Error('设备文件连接协商失败')
  return clean
}

// No filesystem paths, credentials or manifests are accepted over this channel.
// One immutable attachment and recipient per connection. PaCore checks each read.
class Connection {
  private pc:RTCPeerConnection
  private ice:PeerIce
  private dc?:RTCDataChannel
  private timer=0
  private reading?:Read
  private busy=false
  private closed=false
  private opened=false
  private wake?:()=>void
  private sent=0
  private supplying?:{data:Uint8Array;pos:number}
  constructor(readonly sid:string,readonly route:Address,readonly client:boolean,
      private book:Direct,private device:Device){
    const pc=this.pc=new RTCPeerConnection({iceServers:localArchive?[]:[{urls:'stun:stun.cloudflare.com:3478'}]})
    this.ice=new PeerIce(pc,b=>this.post('ice',{...b}),()=>this.close(),device.platform==='web')
    pc.onconnectionstatechange=()=>{if(['disconnected','closed','failed'].includes(pc.connectionState))this.close()}
    pc.ondatachannel=({channel})=>{
      if(this.client||this.dc||channel.label!==label||!channel.ordered||
          channel.maxPacketLifeTime!=null||channel.maxRetransmits!=null){channel.close();this.close();return}
      this.bind(channel)
    }
    this.deadline(14000)
  }
  private valid(){
    return !this.closed&&this.book.allowed(this.device.id,this.route)?.public_key===this.device.public_key&&this.book.api.signedIn
  }
  private deadline(ms=27000){clearTimeout(this.timer);this.timer=window.setTimeout(()=>this.close(),ms)}
  get ready(){return this.valid()&&this.opened&&this.dc?.readyState==='open'}
  async waitForOpen(ms:number){
    if(!ms||!this.client||this.ready||!this.valid()||this.wake)return
    await new Promise<void>(resolve=>{
      const finish=()=>{clearTimeout(timer);this.wake=undefined;resolve()}
      const timer=setTimeout(finish,ms)
      this.wake=finish
    })
  }
  private bind(dc:RTCDataChannel){
    this.dc=dc
    dc.binaryType='arraybuffer'
    dc.bufferedAmountLowThreshold=128*1024
    dc.onbufferedamountlow=()=>this.pump()
    dc.onerror=dc.onclose=()=>this.close()
    const opened=()=>{
      if(!this.valid())return this.close()
      this.opened=true
      this.wake?.()
      this.ice.close()
      this.deadline()
    }
    dc.onopen=opened
    dc.onmessage=({data})=>{
      try{
        if(!this.ready)return this.close()
        if(this.client)this.response(data)
        else this.request(data)
      }catch{this.invalid()}
    }
    if(dc.readyState==='open')opened()
  }
  private async post(t:string,extra:Record<string,unknown>){
    if(!this.valid()||++this.sent>66)return this.close()
    const api=this.book.api,id=uuid(),kind='files',to=this.device.id
    const payload=api.identity.seal(this.device,{v:1,id,kind,to,from:api.me.device.id,t,sid:this.sid,
      tid:this.route.tid,mid:this.route.mid,at:Math.floor(Date.now()/1000),...extra})
    if(payload.length>110000)return this.close()
    try{await api.post('/sessions',{id,to,kind,payload,...(this.route.offer?{transfer_id:this.route.tid}:{})})}
    catch(e){
      if(e instanceof ServiceError&&e.status<500)this.invalid()
      throw e
    }
  }
  async start(offer?:string){
    if(!this.valid())return this.close()
    if(this.client){
      this.bind(this.pc.createDataChannel(label,{ordered:true}))
      await this.pc.setLocalDescription(await this.pc.createOffer())
    }else{
      if(!await this.book.authorize(this.route)||!this.valid())return this.deny()
      await this.pc.setRemoteDescription({type:'offer',sdp:description(offer)})
      await this.ice.apply()
      await this.pc.setLocalDescription(await this.pc.createAnswer())
    }
    if(!this.valid()||!this.pc.localDescription)return this.close()
    await this.post(this.client?'offer':'answer',{sdp:filteredSdp(this.pc.localDescription.sdp,false)})
    if(!this.closed)this.ice.startSending()
  }
  async signal(n:Notice){
    if(!this.valid()||this.route.tid!==n.tid||this.route.mid!==n.mid||this.device.id!==n.from)return
    if(n.t==='end')this.invalid()
    if(n.t==='ice'&&!this.opened)await this.ice.receive(n)
    if(n.t==='answer'&&this.client&&!this.pc.remoteDescription){
      await this.pc.setRemoteDescription({type:'answer',sdp:description(n.sdp)})
      await this.ice.apply()
    }
  }
  private request(raw:unknown){
    if(this.busy||typeof raw!=='string'||raw.length>80)return this.close()
    const value=JSON.parse(raw)
    if(!value||Object.keys(value).length!==1||!Number.isSafeInteger(value.get)||value.get<0)return this.close()
    this.busy=true
    this.deadline(20000)
    void this.supply(value.get).catch(e=>this.supplyFailure(e))
  }
  private async deny(){
    if(this.route.offer&&!this.client&&this.valid()){
      // A scoped end is distinct from ICE/network failure. An explicit
      // denial or changed source cannot quietly switch to a cloud upload.
      await this.post('end',{}).catch(()=>{})
    }
    this.close()
  }
  supplyFailure(e:unknown){
    if(e instanceof ServiceError&&e.status<500)return this.deny()
    this.close()
  }
  private async supply(index:number){
    const src=await this.book.authorize(this.route)
    if(!src||!this.ready||index>=Math.ceil(src.size/chunkSize))return this.deny()
    const offset=index*chunkSize
    let data:Uint8Array
    if(src.cached){
      try{
        const box=await src.cached(index)
        if(!box||box.length!==Math.min(chunkSize,src.size-offset)+40||!this.book.current(src))return this.deny()
        chunkDecode(src.tid,index,src.key,box).fill(0)
        data=box
      }catch{return this.deny()}
    }else{
      const bytes=new Uint8Array(await src.file!.slice(offset,offset+chunkSize).arrayBuffer())
      try{
        if(await pieceDigest(bytes)!==src.hashes![index]||!this.ready||!this.book.current(src))return this.close()
        data=chunkEncode(src.tid,index,src.key,bytes)
      }finally{bytes.fill(0)}
    }
    const sha=await pieceDigest(data)
    if(!this.ready||!this.book.current(src))return this.close()
    this.dc!.send(JSON.stringify({index,size:data.length,sha}))
    this.supplying={data,pos:0}
    this.pump()
  }
  private pump(){
    const supply=this.supplying
    if(!supply)return
    if(!this.ready)return this.close()
    try{
      while(supply.pos<supply.data.length&&this.dc!.bufferedAmount<384*1024){
        const stop=Math.min(supply.pos+maxFrame,supply.data.length)
        this.dc!.send(localView(supply.data.subarray(supply.pos,stop)))
        supply.pos=stop
      }
      if(supply.pos===supply.data.length){
        this.supplying=undefined;this.busy=false;this.deadline()
      }
    }catch{this.close()}
  }
  get(index:number,size:number,progress?:(n:number)=>void){
    if(!this.client||!this.ready||this.reading||size<=40||size>chunkSize+40)return
    return new Promise<Uint8Array|undefined>(resolve=>{
      this.reading={index,size,used:0,resolve,progress,last:0}
      this.deadline(12000)
      try{this.dc!.send(JSON.stringify({get:index}))}catch{this.close()}
    })
  }
  private response(data:unknown){
    const r=this.reading
    if(!r)return this.invalid()
    if(!r.sha){
      if(typeof data!=='string'||data.length>256)return this.invalid()
      const head=JSON.parse(data)
      if(head?.index!==r.index||head.size!==r.size||typeof head.sha!=='string'||!/^[0-9a-f]{64}$/.test(head.sha))
        return this.invalid()
      r.sha=head.sha;r.data=new Uint8Array(r.size)
      return
    }
    if(!(data instanceof ArrayBuffer)||!data.byteLength||data.byteLength>maxFrame||data.byteLength>r.size-r.used)
      return this.invalid()
    r.data!.set(new Uint8Array(data),r.used)
    r.used+=data.byteLength
    const now=performance.now()
    if(now-r.last>=160){
      r.last=now
      r.progress?.(Math.max(0,Math.min(r.used-40,r.size-41)))
    }
    this.deadline(12000)
    if(r.used===r.size){
      void pieceDigest(r.data!).then(sha=>{
        if(!this.ready||this.reading!==r)return this.close()
        if(sha!==r.sha)return this.invalid()
        this.reading=undefined;this.deadline()
        r.resolve(r.data)
      },()=>this.invalid())
    }
  }
  invalid(){
    if(!this.closed&&this.client&&this.route.offer)this.book.reject(this.route)
    this.close()
  }
  close(){
    if(this.closed)return
    this.closed=true;clearTimeout(this.timer);this.ice.close()
    this.wake?.()
    this.book.drop(this)
    this.reading?.resolve();this.reading=this.supplying=undefined
    this.dc?.close();this.pc.close()
  }
}

export class Direct {
  private sources=new Map<string,Source>()
  private receiving=new Map<string,{route:Address;active:()=>boolean;failed:boolean}>()
  private links=new Map<string,Connection>()
  private seen=new Map<string,number>()
  private inbound:Promise<void>=Promise.resolve()
  private get self(){return this.api.me.device.id}
  constructor(readonly api:Api,private lookup:(id:string)=>Device|undefined){
    const timer=window.setInterval(()=>this.validate(),30000)
    const stop=()=>{
      for(const link of this.links.values())link.close()
      this.sources.clear();this.receiving.clear();this.seen.clear()
    }
    window.addEventListener('pagehide',stop)
    api.signal.addEventListener('abort',()=>{
      clearInterval(timer);window.removeEventListener('pagehide',stop);stop()
    },{once:true})
  }
  private candidate(id:string){
    const d=this.lookup(id)
    return this.api.signedIn&&d?.status==='active'&&d.capabilities?.includes(directFeature)&&
      typeof RTCPeerConnection==='function' ? d:undefined
  }
  // A single-file grant cannot be reused for a legacy attachment, a new
  // session on a different message, or any device other than its endpoint.
  allowed(id:string,route?:Address){
    const d=this.candidate(id)
    if(!d)return
    if(!route?.offer)return d.direct_allowed?d:undefined
    if(route.peer!==id)return
    const s=this.sources.get(route.tid)
    if(s?.offer&&s.peer===id&&s.publicKey===d.public_key&&s.mid===route.mid&&s.active?.())return d
    const receiver=this.receiving.get(route.tid)
    if(receiver?.route===route&&receiver.active()&&!receiver.failed)return d
  }
  reject(route:Address){
    const r=this.receiving.get(route.tid)
    if(r?.route===route)r.failed=true
  }
  private checked(tid:string){
    const r=this.receiving.get(tid)
    if(r&&(r.failed||!r.active()))throw Error('直连授权或文件校验异常，已停止接收')
  }
  validate(){
    const now=Date.now()
    for(const [id,time] of this.seen)if(time<=now)this.seen.delete(id)
    for(const [tid,source] of this.sources){
      const d=this.lookup(source.peer)
      if(!this.api.signedIn||source.expires<=now||d?.status!=='active'||d.public_key!==source.publicKey||
          (source.offer?!source.active?.():source.granted&&!d.direct_allowed))this.forget(tid)
      else if(!source.offer&&d.direct_allowed)source.granted=true
    }
    for(const link of this.links.values())if(!this.allowed(link.route.peer,link.route))link.close()
  }
  offer(peer:string,mid:string,m:Manifest,publicKey:string,cached:Source['cached'],active:()=>boolean){
    if(!m.size||!active()||!this.api.signedIn||this.lookup(peer)?.public_key!==publicKey)return
    const old=this.sources.get(m.id)
    if(old?.offer&&old.peer===peer&&old.mid===mid&&old.active?.())return
    this.sources.set(m.id,{tid:m.id,mid,peer,size:m.size,key:m.key,expires:Infinity,
      publicKey,granted:false,offer:true,cached,active})
  }
  remember(peer:string,mid:string,m:Manifest,file:Blob,hashes:string[]){
    // Remember selected source handles only in this tab for a short time.
    // Consent can be granted *after* delivery. No ICE or read before both agree.
    const d=this.lookup(peer)
    if(!this.api.signedIn||d?.status!=='active'||!m.size||m.size!==file.size||hashes.length!==Math.ceil(m.size/chunkSize))return
    this.validate()
    const temporary=[...this.sources.values()].filter(s=>!s.offer)
    if(temporary.length>=16)this.forget(temporary[0].tid)
    this.sources.set(m.id,{tid:m.id,mid,peer,file,hashes,size:m.size,key:m.key,expires:Date.now()+1800000,
      publicKey:d.public_key,granted:d.direct_allowed})
  }
  current(src:Source){
    return this.sources.get(src.tid)===src&&Date.now()<src.expires&&this.allowed(src.peer,src)?.public_key===src.publicKey
  }
  forget(tid:string){
    this.sources.delete(tid);this.receiving.delete(tid)
    for(const link of this.links.values())if(link.route.tid===tid)link.close()
  }
  stop(tid:string){
    this.receiving.delete(tid)
    for(const link of this.links.values())if(link.client&&link.route.tid===tid)link.close()
  }
  drop(link:Connection){
    if(this.links.get(link.sid)===link)this.links.delete(link.sid)
  }
  async authorize(route:Address){
    const {tid,mid,peer}=route
    const s=this.sources.get(tid)
    if(!s||s.mid!==mid||s.peer!==peer||!!s.offer!==!!route.offer||!this.current(s))return
    const grant=await this.api.get<Authorization>('/transfers/'+tid+'/direct?message='+mid+'&peer='+peer)
    if(this.current(s)&&grant.id===tid&&grant.message_id===mid&&grant.from===this.self&&grant.to===peer&&grant.size===s.size)return s
  }
  begin(peer:string,tid:string,mid:string,active?:()=>boolean){
    const d=active?this.candidate(peer):this.allowed(peer)
    if(!d||(!active&&!d.online)||!validId(tid)||!validId(mid)||this.links.size>=4)return
    this.stop(tid)
    const route={tid,mid,peer,offer:!!active}
    if(active){
      if(!active())throw Error('文件接收授权已变更')
      this.receiving.set(tid,{route,active,failed:false})
    }
    try{
      const link=new Connection(uuid(),route,true,this,d)
      this.links.set(link.sid,link)
      void link.start().catch(()=>link.close())
      return true
    }catch{/* PaCore archive remains available. */}
  }
  async fetch(m:Manifest,index:number,bytes:number,waitMs=0,progress?:(n:number)=>void){
    this.checked(m.id)
    for(const link of this.links.values()){
      if(!link.client||link.route.tid!==m.id)continue
      // Only wait for a consented connection that the recipient has already
      // initiated. Do not discard a late answer when archive ICE fails early.
      if(!link.ready&&waitMs)await link.waitForOpen(waitMs)
      if(!link.ready)continue
      const data=await link.get(index,bytes+40,progress)
      if(data){
        try{
          if(chunkDecode(m.id,index,m.key,data).length===bytes)return data
        }catch{/* Retry this block from the verified archive. */}
        link.invalid()
      }
    }
    this.checked(m.id)
  }
  receive(e:Notification){
    if(!this.candidate(e.peer)||!validId(e.id)||e.signal&&e.signal.kind!=='files')return
    if(!this.allowed(e.peer)&&!e.signal?.transfer_id&&
      ![...this.sources.values()].some(s=>s.offer&&s.peer===e.peer)&&
      ![...this.receiving.values()].some(s=>s.route.peer===e.peer))return
    this.inbound=this.inbound.then(async()=>{
      const peer=this.candidate(e.peer)
      if(!peer||this.seen.size>=640||this.seen.has(e.id))return
      const s=e.signal??await this.api.get<Signal>('/sessions/'+e.id)
      if(s.kind!=='files'||s.id!==e.id||s.from!==peer.id||s.to!==this.self||
        typeof s.payload!=='string'||s.payload.length>110000||!this.candidate(e.peer))return
      const offer=s.transfer_id!=null
      if(offer?!validId(s.transfer_id):!this.allowed(e.peer))return
      const n=this.api.identity.open<Notice>(peer,s.payload)
      const age=Math.floor(Date.now()/1000)-n.at
      if(n.v!==1||n.kind!==s.kind||n.id!==s.id||n.to!==s.to||n.from!==s.from||!validId(n.tid)||!validId(n.sid)||
          !validId(n.mid)||!Number.isInteger(n.at)||age>45||age< -15||offer&&s.transfer_id!==n.tid)return
      this.seen.set(n.id,Date.now()+125000)
      if(n.t==='offer'){
        const src=this.sources.get(n.tid)
        if(!src||!!src.offer!==offer||!this.current(src)||src.peer!==n.from||src.mid!==n.mid||!n.sdp||this.seen.has(n.sid)||
          this.links.has(n.sid)||this.links.size>=4||[...this.links.values()].some(l=>!l.client&&l.route.tid===n.tid))return
        this.seen.set(n.sid,Date.now()+125000)
        const link=new Connection(n.sid,{tid:n.tid,mid:n.mid,peer:n.from,offer},false,this,peer)
        this.links.set(n.sid,link)
        // This promise is deliberately detached. Records for other transfers
        // and candidates for this one may arrive during the authorization GET.
        void link.start(n.sdp).catch(e=>link.supplyFailure(e))
      }else{
        const link=this.links.get(n.sid)
        if(link&&!!link.route.offer===offer)await link.signal(n).catch(()=>link.invalid())
      }
    }).catch(()=>{/* Invalid or expired signals never break the event feed. */})
  }
}


