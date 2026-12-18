import {localArchive} from './archive-policy'
import {description} from './direct'
import {type History,type HistoryRecord,type IndexRow,recordOf} from './history'
import {PeerIce,filteredSdp,type IceBatch} from './ice'
import type {Letter} from './model'
import {type Device,type Notification,type Signal,utf8,uuid,validId} from './types'

export const historyFeature='history-direct-v1'
const label='padesk-history-v1'
const frame=16384,recordLimit=8*1024*1024,pageLimit=2*recordLimit
interface Notice extends Partial<IceBatch>{
  v:1;kind:'history';id:string;sid:string;from:string;to:string;at:number
  t:'offer'|'answer'|'end'|'ice';sdp?:string
}
const decode=(bytes:Uint8Array)=>JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(bytes))

// This channel cannot carry arbitrary SQL, file data, direct-control commands
// or paths. It accepts a single request for up to 40 immutable message IDs.
class Link {
  private pc:RTCPeerConnection
  private ice:PeerIce
  private dc?:RTCDataChannel
  private timer=0
  private stopped=false
  private used=false
  private sent=0
  private total=0
  private n=0
  private pieces:Uint8Array[]=[]
  private records:Letter[]=[]
  private ended=false
  private pump?:()=>void
  constructor(readonly owner:HistoryDirect,readonly sid:string,readonly peer:Device,
    readonly request?:Map<string,IndexRow>){
    const pc=this.pc=new RTCPeerConnection({iceServers:localArchive?[]:[{urls:'stun:stun.cloudflare.com:3478'}]})
    this.ice=new PeerIce(pc,b=>this.post('ice',{...b}),()=>this.close(),peer.platform==='web')
    pc.onconnectionstatechange=()=>{if(['disconnected','failed','closed'].includes(pc.connectionState))this.close()}
    pc.ondatachannel=({channel})=>{
      if(this.request||this.dc||channel.label!==label||!channel.ordered||
        channel.maxPacketLifeTime!=null||channel.maxRetransmits!=null){channel.close();this.close();return}
      this.bind(channel)
    }
    this.reset(15000)
  }
  valid(){return !this.stopped&&this.owner.allowed(this.peer.id)?.public_key===this.peer.public_key}
  private reset(ms=20000){clearTimeout(this.timer);this.timer=window.setTimeout(()=>this.close(),ms)}
  private async post(t:Notice['t'],extra:Partial<IceBatch>&{sdp?:string}){
    if(!this.valid()||++this.sent>66)return this.close()
    const id=uuid(),kind='history',to=this.peer.id,api=this.owner.history.api
    const payload=api.identity.seal(this.peer,{v:1,kind,id,from:api.me.device.id,to,
      at:Math.floor(Date.now()/1000),sid:this.sid,t,...extra})
    if(payload.length>110000)return this.close()
    await api.post('/sessions',{id,to,kind,payload})
  }
  async start(sdp?:string){
    if(!await this.owner.authorized(this.peer.id)||!this.valid())return this.close()
    if(this.request){
      this.bind(this.pc.createDataChannel(label,{ordered:true}))
      await this.pc.setLocalDescription(await this.pc.createOffer())
    }else{
      await this.pc.setRemoteDescription({type:'offer',sdp:description(sdp)})
      await this.ice.apply()
      await this.pc.setLocalDescription(await this.pc.createAnswer())
    }
    if(!this.valid()||!this.pc.localDescription)return this.close()
    await this.post(this.request?'offer':'answer',{sdp:filteredSdp(this.pc.localDescription.sdp,false)})
    if(!this.stopped)this.ice.startSending()
  }
  async signal(n:Notice){
    if(!this.valid()||n.from!==this.peer.id)return
    if(n.t==='end')this.close()
    else if(n.t==='ice')await this.ice.receive(n)
    else if(n.t==='answer'&&this.request&&!this.pc.remoteDescription){
      await this.pc.setRemoteDescription({type:'answer',sdp:description(n.sdp)})
      await this.ice.apply()
    }
  }
  private bind(dc:RTCDataChannel){
    this.dc=dc
    dc.binaryType='arraybuffer'
    dc.bufferedAmountLowThreshold=128*1024
    dc.onbufferedamountlow=()=>this.pump?.()
    dc.onerror=dc.onclose=()=>this.close()
    const opened=()=>{
      if(!this.valid())return this.close()
      this.ice.close();this.reset()
      if(!this.request||this.used)return
      this.used=true
      try{dc.send(utf8(JSON.stringify({v:1,sid:this.sid,ids:[...this.request.keys()]})))}
      catch{this.close()}
    }
    dc.onopen=opened
    dc.onmessage=({data})=>{
      try{
        if(!this.valid()||this.ended||!(data instanceof ArrayBuffer)||!data.byteLength||data.byteLength>frame)return this.close()
        this.reset()
        if(this.request)this.take(new Uint8Array(data))
        else{
          if(this.used)return this.close()
          this.used=true
          const r=decode(new Uint8Array(data))
          if(!r||Object.keys(r).length!==3||r.v!==1||r.sid!==this.sid||!Array.isArray(r.ids)||!r.ids.length||
            r.ids.length>40||!r.ids.every(validId)||new Set(r.ids).size!==r.ids.length)return this.close()
          void this.supply(r.ids).catch(()=>this.close())
        }
      }catch{this.close()}
    }
    if(dc.readyState==='open')opened()
  }
  private async supply(ids:string[]){
    if(!await this.owner.authorized(this.peer.id)||!this.valid())return this.close()
    const dc=this.dc!
    for(const id of ids){
      const l=await this.owner.history.local.byId(id)
      if(!this.valid())return this.close()
      if(!l||l.invalid||l.unavailable)continue
      const record=recordOf(l)
      // Active requesters must not regain records for an unbound friend.
      try{this.owner.history.fromRecord(record)}catch{continue}
      const bytes=utf8(JSON.stringify(record))
      if(bytes.length>recordLimit||this.total+bytes.length>pageLimit)continue
      this.total+=bytes.length
      for(let offset=0;offset<bytes.length;offset+=frame-1){
        if(dc.bufferedAmount>384*1024)await new Promise<void>(wake=>{this.pump=()=>{this.pump=undefined;wake()}})
        if(!this.valid()||dc.readyState!=='open')return this.close()
        const stop=Math.min(offset+frame-1,bytes.length)
        const packet=new Uint8Array(1+stop-offset)
        packet[0]=stop===bytes.length?2:1;packet.set(bytes.subarray(offset,stop),1)
        dc.send(packet);this.reset()
      }
      bytes.fill(0)
    }
    if(!this.valid())return this.close()
    this.ended=true
    dc.send(Uint8Array.of(3))
  }
  private take(data:Uint8Array){
    if(data[0]===3){
      if(data.length!==1||this.n)return this.close()
      this.ended=true
      const records=this.records
      this.records=[]
      void this.owner.accept(this,records).catch(()=>{}).finally(()=>this.close())
      return
    }
    if(data.length<2||data[0]!==1&&data[0]!==2||!this.request?.size)return this.close()
    this.total+=data.length-1;this.n+=data.length-1
    if(this.total>pageLimit||this.n>recordLimit)return this.close()
    this.pieces.push(data.subarray(1))
    if(data[0]===1)return
    const bytes=new Uint8Array(this.n)
    let offset=0
    for(const part of this.pieces){bytes.set(part,offset);offset+=part.length;part.fill(0)}
    this.n=0;this.pieces=[]
    const r:HistoryRecord=decode(bytes)
    bytes.fill(0)
    const index=this.request.get(r.id)
    if(!index||index.available||index.retracted||r.retracted)return this.close()
    this.records.push(this.owner.history.fromRecord(r,index))
    this.request.delete(r.id)
  }
  close(){
    if(this.stopped)return
    this.stopped=true;clearTimeout(this.timer)
    this.pump?.();this.ice.close()
    this.records.length=0;this.pieces.length=0
    this.dc?.close();this.pc.close()
    this.owner.drop(this)
  }
}

export class HistoryDirect {
  private links=new Map<string,Link>()
  private seen=new Map<string,number>()
  private inbound=Promise.resolve()
  private queued=new Map<string,IndexRow>()
  private attempted=new Map<string,Set<string>>()
  private timer=0
  private roster=''
  constructor(readonly history:History,private current:()=>string,private merge:(letters:Letter[])=>Promise<void>){
    const stop=()=>{
      for(const l of this.links.values())l.close()
      clearTimeout(this.timer);this.timer=0
      this.queued.clear();this.attempted.clear();this.seen.clear()
    }
    window.addEventListener('pagehide',stop)
    history.api.signal.addEventListener('abort',()=>{
      window.removeEventListener('pagehide',stop)
      stop()
    },{once:true})
  }
  allowed(id:string){
    const api=this.history.api
    const d=this.history.devices().get(id)
    return this.history.ready&&api.signedIn&&api.me.device.status==='active'&&
      d?.status==='active'&&d.user_id===api.me.user.id&&d.id!==api.me.device.id&&
      d.capabilities?.includes(historyFeature)&&typeof RTCPeerConnection==='function' ? d:undefined
  }
  async authorized(id:string){
    if(!this.allowed(id))return false
    const r=await this.history.api.get<{ok:boolean}>('/history/peer/'+id)
    return r.ok===true&&!!this.allowed(id)
  }
  async accept(link:Link,items:Letter[]){
    if(!items.length||!await this.authorized(link.peer.id))return
    await this.merge(items)
    for(const l of items){this.queued.delete(l.msg.id);this.attempted.delete(l.msg.id)}
  }
  drop(l:Link){
    this.links.delete(l.sid)
    if(l.request)this.queue()
  }
  validate(){
    for(const [id,expires] of this.seen)if(expires<Date.now())this.seen.delete(id)
    for(const l of this.links.values())if(!l.valid())l.close()
    const online=this.online().map(d=>d.id).sort().join(',')
    if(online!==this.roster){
      this.roster=online
      this.attempted.clear();this.queue()
    }
  }
  private online(){return [...this.history.devices().values()].filter(d=>d.online&&this.allowed(d.id))}
  need(l:Letter,retry=false){
    if(!this.history.ready||document.hidden||!l.unavailable||l.peer!==this.current()||
       l.msg.available!==false||l.msg.retracted||typeof l.msg.archived!=='boolean')return
    if(retry)this.attempted.delete(l.msg.id)
    if(this.queued.size>=80&&!this.queued.has(l.msg.id)){
      const first=this.queued.keys().next().value!
      this.queued.delete(first);this.attempted.delete(first)
    }
    this.queued.set(l.msg.id,l.msg as IndexRow)
    this.queue()
  }
  private queue(){
    if(this.timer||!this.queued.size||!this.history.ready)return
    this.timer=window.setTimeout(()=>{this.timer=0;this.begin()},220)
  }
  retry(){
    this.attempted.clear();this.queue()
  }
  private begin(){
    if(document.hidden||!this.history.ready||[...this.links.values()].some(l=>l.request)||this.links.size>=4)return
    for(const [id,m] of this.queued)if(m.retracted||![m.from,m.to].includes(this.current())){
      this.queued.delete(id);this.attempted.delete(id)
    }
    for(const d of this.online()){
      const indices=new Map<string,IndexRow>()
      for(const [id,m] of this.queued){
        const tried=this.attempted.get(id)??new Set<string>()
        if(tried.has(d.id)||tried.size>=3)continue
        tried.add(d.id);this.attempted.set(id,tried)
        indices.set(id,m)
        if(indices.size===40)break
      }
      if(!indices.size)continue
      try{
        const link=new Link(this,uuid(),d,indices)
        this.links.set(link.sid,link)
        void link.start().catch(()=>link.close())
      }catch{this.queue()}
      return
    }
  }
  receive(e:Notification){
    if(!this.allowed(e.peer)||!validId(e.id)||e.signal&&e.signal.kind!=='history')return
    this.inbound=this.inbound.then(async()=>{
      const d=this.allowed(e.peer),api=this.history.api
      if(!d||this.seen.size>=640||this.seen.has(e.id))return
      const s=e.signal??await api.get<Signal>('/sessions/'+e.id)
      if(s.kind!=='history'||s.id!==e.id||s.from!==d.id||s.to!==api.me.device.id||
         typeof s.payload!=='string'||s.payload.length>110000||!this.allowed(d.id))return
      const n=api.identity.open<Notice>(d,s.payload)
      const age=Math.floor(Date.now()/1000)-n.at
      if(n.v!==1||n.kind!==s.kind||n.id!==s.id||n.from!==s.from||n.to!==s.to||!validId(n.sid)||
        !Number.isInteger(n.at)||age>45||age< -15||'tid' in n||'mid' in n)return
      this.seen.set(n.id,Date.now()+125000)
      if(n.t==='offer'){
        if(!n.sdp||this.seen.has(n.sid)||this.links.has(n.sid)||this.links.size>=4||
            [...this.links.values()].some(l=>!l.request&&l.peer.id===d.id))return
        this.seen.set(n.sid,Date.now()+125000)
        const link=new Link(this,n.sid,d)
        this.links.set(link.sid,link)
        void link.start(n.sdp).catch(()=>link.close())
      }else{
        const link=this.links.get(n.sid)
        if(link)await link.signal(n).catch(()=>link.close())
      }
    }).catch(()=>{/* Invalid or expired signals never disturb normal messages. */})
  }
}
