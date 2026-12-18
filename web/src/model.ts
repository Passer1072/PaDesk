import {directFeature} from './direct'
import {Api,ServiceError} from './api'
import {Drive} from './drive'
import {Cache} from './cache'
import {Files,validate} from './files'
import {uuid,validId,type Body,type Conversation,type Device,type Message,type Notification} from './types'

export interface Letter {msg:Message; data?:Body; invalid?:boolean}
export interface Draft {peer:string; text:string; reply?:string}
interface Outgoing {id:string;to:string;body:string}
export function brief(l?:Letter){
  if(!l)return ''
  if(l.msg.retracted)return '已撤回'
  return l.data?.attachment?.name||l.data?.text||(l.invalid?'无法验证此消息':'')
}
export class Model {
  devices=new Map<string,Device>()
  threads=new Map<string,Letter[]>()
  previews=new Map<string,Letter>()
  conversations:Conversation[]=[]
  drafts=new Map<string,Draft>()
  hidden=new Set<string>()
  unsent=new Map<string,Outgoing>()
  readonly pending=new Map<string,'sending'|'discarding'>()
  files:Files
  drive:Drive
  hasMore=new Map<string,boolean>()
  private oldest=new Map<string,number>()
  private olderRequests=new Map<string,Promise<void>>()
  private first=true
  private driveSignature=''
  cache:Cache
  private maxSeq=new Map<string,number>()
  private loading=new Map<string,Promise<void>>()
  private reading=new Set<string>()
  private receipts=new Map<string,Message>()
  private receiptTimer=0
  private cursor=0
  activePeer=''
  private beat=0
  private refreshAt=0
  private polling=false
  private longPoll=true
  private retryMs=1000
  private timer=0
  private offline=false
  public onDevices=()=>{}
  public onThread=(_peer:string)=>{}
  onCapacity=()=>{}
  public onNetwork=(_ok:boolean)=>{}
  public onSignal=(_ev:Notification)=>{}
  public onError=(_error:unknown)=>{}
  get self(){return this.api.me.device}
  get user(){return this.api.me.user}
  constructor(public api:Api){
    this.drive=new Drive(api)
    this.files=new Files(api,this.drive,id=>this.devices.get(id))
    this.files.onSent=m=>this.accept(m)
    this.cache=new Cache(this.self.id,api.identity)
    this.timer=0
    this.api.signal.addEventListener('abort',()=>{
      clearTimeout(this.timer);clearTimeout(this.receiptTimer);this.receipts.clear()
      document.removeEventListener('visibilitychange',this.resume)
      window.removeEventListener('online',this.resume)
    })
  }
  private resume=()=>{if(!document.hidden)void this.poll()}
  async start(){
    for(const id of await this.cache.list<string>('hidden'))this.hidden.add(id)
    for(const draft of await this.cache.list<Draft>('draft'))this.drafts.set(draft.peer,draft)
    for(const out of await this.cache.list<Outgoing>('out'))this.unsent.set(out.id,out)
    await this.refresh()
    await this.files.restore().catch(this.onError)
    document.addEventListener('visibilitychange',this.resume)
    window.addEventListener('online',this.resume)
    void this.poll()
  }
  async heartbeat(){
    await this.api.post('/devices/heartbeat',{capabilities:['chat','files',...(typeof RTCPeerConnection==='function'?['remote-viewer-v1',directFeature]:[])]})
    this.beat=Date.now()
  }
  async refresh(){
    if(Date.now()-this.beat>24000)await this.heartbeat()
    const [devices,inbox]=await Promise.all([
      this.api.devices(),this.api.get<{conversations:Conversation[];event_cursor:number}>('/conversations?compact=1')
    ])
    const next=new Map<string,Device>()
    for(const d of devices){
      if(!validId(d.id)||!validId(d.user_id)||d.id===this.self.id||d.status==='revoked')continue
      if(d.status==='active'){
        try{this.api.identity.pin(d)}catch(e){this.onError(e);continue}
      }
      next.set(d.id,d)
    }
    this.devices=next
    this.files.direct.validate()
    if(this.first){this.cursor=inbox.event_cursor;this.first=false}
    this.conversations=inbox.conversations
    for(const item of this.conversations){
      const last=this.threads.get(item.device_id)?.at(-1)
      if(last&&last.msg.id===item.latest_id&&!this.hidden.has(last.msg.id))this.previews.set(item.device_id,last)
      else this.previews.delete(item.device_id)
    }
    const own=devices.filter(d=>d.user_id===this.user.id)
    const signature=own.map(d=>d.id+d.status).sort().join(',')
    if(!this.drive.ready || this.driveSignature!==signature){
      await this.drive.sync(own).then(()=>{this.driveSignature=signature}).catch(this.onError)
    }
    this.refreshAt=Date.now()
    this.onDevices()
  }
  display(d:Device){
    return d.user_id===this.user.id?d.name:(d.alias||d.username)+' · '+d.name
  }
  ordered(){
    const positions=new Map(this.conversations.map((c,i)=>[c.device_id,i]))
    return [...this.devices.values()].sort((a,b)=>{
      if(a.status!==b.status)return a.status==='pending'?-1:1
      return (positions.get(a.id)??100000)-(positions.get(b.id)??100000)
    })
  }
  decode(d:Device,msg:Message):Letter{
    try{
      const data=this.api.identity.message(d,this.self.id,msg)
      if(data?.attachment)validate(data.attachment,data.kind)
      return {msg,data}
    }catch{return {msg,invalid:true}}
  }
  private upsert(peer:Device,m:Message){
    if(m.from===this.self.id&&m.transfer_id)this.files.confirm(m)
    if(this.hidden.has(m.id))return
    const list=this.threads.get(peer.id)??[]
    const entry=this.decode(peer,m)
    const previous=list.findIndex(x=>x.msg.id===m.id)
    if(previous>=0){
      if(list[previous].msg.retracted&&!m.retracted)return
      if(list[previous].msg.read_at&&!m.read_at)m.read_at=list[previous].msg.read_at
      list[previous]=entry
    }else{
      list.push(entry)
      if(list.length>1&&list[list.length-2].msg.seq>m.seq)list.sort((a,b)=>a.msg.seq-b.msg.seq)
    }
    this.threads.set(peer.id,list)
    if(list.at(-1)?.msg.id===m.id)this.previews.set(peer.id,entry)
    if(m.retracted&&m.transfer_id){
      this.files.direct.forget(m.transfer_id)
      const j=this.files.jobs.get(m.transfer_id)
      if(j?.mode==='down')void this.files.forget(j).catch(this.onError)
    }
  }
  private accept(m:Message){
    const peer=this.devices.get(m.from===this.self.id?m.to:m.from)
    if(!peer)return
    this.upsert(peer,m)
    this.onThread(peer.id)
    this.refreshAt=0
    void this.poll()
  }
  history(peer:string){
    const existing=this.loading.get(peer)
    if(existing)return existing
    const task=this.sync(peer).finally(()=>this.loading.delete(peer))
    this.loading.set(peer,task)
    return task
  }
  private async page(d:Device,query:string){
    const page=await this.api.get<{messages:Message[];has_more:boolean}>('/messages?peer='+d.id+'&'+query+'&limit=40')
    let seq=0
    if(page.messages.length>40)throw Error('无效分页')
    for(const msg of page.messages){
      if(!Number.isSafeInteger(msg.seq)||msg.seq<=seq||!validId(msg.id)||
        !((msg.from===d.id&&msg.to===this.self.id)||(msg.to===d.id&&msg.from===this.self.id)))throw Error('会话次序无效')
      seq=msg.seq
      this.upsert(d,msg)
    }
    if(!this.threads.has(d.id))this.threads.set(d.id,[])
    return page
  }
  private async sync(peer:string){
    const d=this.devices.get(peer)
    if(!d || d.status!=='active')return
    const last=this.maxSeq.get(peer)
    const page=await this.page(d,last===undefined?'before=0':'after='+last)
    if(last===undefined){
      this.oldest.set(peer,page.messages[0]?.seq??0)
      this.hasMore.set(peer,page.has_more)
    }
    this.maxSeq.set(peer,page.messages.at(-1)?.seq??last??0)
    this.onThread(peer)
    // Catch-up after a long disconnect must stay bounded as well. Fetch the
    // most recent window and allow the user to ask for previous pages.
    if(last!==undefined&&page.has_more){
      const current=this.threads.get(peer)??[]
      const recent=await this.page(d,'before=0')
      const earliest=recent.messages.at(0)?.seq
      if(earliest){
        this.threads.set(peer,current.filter(l=>l.msg.seq>=earliest))
        this.oldest.set(peer,earliest)
        this.hasMore.set(peer,recent.has_more)
        this.maxSeq.set(peer,recent.messages.at(-1)!.seq)
        this.onThread(peer)
      }
    }
  }
  older(peer:string){
    const pending=this.olderRequests.get(peer)
    if(pending)return pending
    const d=this.devices.get(peer),before=this.oldest.get(peer)
    if(!d||!before||!this.hasMore.get(peer))return Promise.resolve()
    const p=this.page(d,'before='+before).then(page=>{
      const first=page.messages[0]?.seq
      if(first)this.oldest.set(peer,first)
      this.hasMore.set(peer,!!first&&page.has_more)
    }).finally(()=>this.olderRequests.delete(peer))
    this.olderRequests.set(peer,p)
    return p
  }
  private async poll(){
    if(this.polling||!this.api.signedIn)return
    this.polling=true
    clearTimeout(this.timer)
    let delay=document.hidden?16000:2100
    try{
      if(Date.now()-this.beat>24000)await this.heartbeat()
      const limit=this.longPoll?50:250
      const base='/events?after='+this.cursor+'&limit='+limit
      let page:{events:Notification[];cursor:number}
      try{
        page=await this.api.get(base+(this.longPoll?'&wait_ms=15000&inline=1':''))
      }catch(e){
        if(this.longPoll&&e instanceof ServiceError&&e.status===400){
          this.longPoll=false
          page=await this.api.get(base)
        }else throw e
      }
      this.retryMs=1000
      // Do not delay a consent reply or ICE negotiation behind device and
      // conversation refreshes. Signal payloads have independent authorization.
      for(const e of page.events)if(e.type==='signal'&&validId(e.id)&&validId(e.peer)){
        this.files.direct.receive(e)
        if(!e.signal||e.signal.kind==='remote')this.onSignal(e)
      }
      if(page.events.some(e=>e.type==='quota'&&e.id===this.self.id&&e.peer===this.self.id)){
        await this.api.refresh()
        this.onCapacity()
      }
      if(page.events.some(e=>e.type!=='signal')||Date.now()-this.refreshAt>20000)await this.refresh()
      const changed=new Set<string>()
      const update=new Map<string,string>()
      for(const event of page.events){
        if(!validId(event.id)||!validId(event.peer))continue
        if(event.type==='message'&&this.activePeer===event.peer)changed.add(event.peer)
        if(event.type==='read'){
          const l=this.threads.get(event.peer)?.find(l=>l.msg.id===event.id)
          if(l&&!l.msg.read_at&&!l.msg.retracted){
            l.msg.read_at=Math.floor(Date.now()/1000)
            if(this.activePeer===event.peer)this.onThread(event.peer)
          }
        }else if(event.type==='retract'&&this.threads.get(event.peer)?.some(l=>l.msg.id===event.id))update.set(event.id,event.peer)
      }
      for(const id of changed){await this.loading.get(id);await this.history(id)}
      for(const [id,peer] of update){
        const d=this.devices.get(peer)
        if(!d)continue
        try{
          const m=await this.api.get<Message>('/messages/'+id)
          this.upsert(d,m)
          this.onThread(peer)
        }catch(e){if(!(e instanceof ServiceError&&[404,403].includes(e.status)))throw e}
      }
      if(this.longPoll)delay=35
      else if(page.events.length===limit)delay=100
      this.cursor=page.cursor
      if(this.offline){this.offline=false;this.onNetwork(true)}
    }catch(e){
      if(this.api.signedIn){
        if(!this.offline){this.offline=true;this.onNetwork(false)}
        if(e instanceof ServiceError&&e.status===403)await this.api.refresh().catch(()=>{})
      }
      delay=this.retryMs+Math.floor(Math.random()*200)
      this.retryMs=Math.min(30000,this.retryMs*2)
    }finally{
      this.polling=false
      if(this.api.signedIn)this.timer=window.setTimeout(()=>this.poll(),delay)
    }
  }
  async read(l:Letter){
    const m=l.msg
    if(m.to!==this.self.id||!l.data||m.retracted||m.read_at||document.hidden||this.reading.has(m.id)||this.receipts.has(m.id))return
    this.receipts.set(m.id,m)
    if(!this.receiptTimer)this.receiptTimer=window.setTimeout(()=>void this.flushRead(),100)
  }
  private async flushRead(){
    this.receiptTimer=0
    if(!this.api.signedIn)return
    const batch=Array.from(this.receipts.values()).slice(0,40)
    const ids=batch.map(m=>m.id)
    for(const id of ids){this.receipts.delete(id);this.reading.add(id)}
    if(this.receipts.size)this.receiptTimer=window.setTimeout(()=>void this.flushRead(),100)
    if(!ids.length)return
    try{
      await this.api.post('/messages/read',{ids})
      for(const m of batch){
        if(m.read_at)continue
        m.read_at=Math.floor(Date.now()/1000)
        const conversation=this.conversations.find(c=>c.device_id===m.from)
        if(conversation)conversation.unread=Math.max(0,conversation.unread-1)
      }
      this.onDevices()
    }catch{
      // Keep failed receipts unread. The next viewport observation may retry.
    }finally{for(const id of ids)this.reading.delete(id)}
  }
  async saveDraft(id:string,text:string,reply?:string){
    const draft:Draft={peer:id,text,reply}
    this.drafts.set(id,draft)
    if(!text&&!reply)await this.cache.remove('draft',id)
    else await this.cache.set('draft',id,draft)
  }
  async send(peer:Device,text:string,reply?:Letter,queued?:()=>void){
    if(!text.trim() || text.length>32000)throw Error('请输入 1 至 32000 个字符')
    const id=uuid()
    const b:Body={v:1,id,from:this.self.id,to:peer.id,kind:'text',text}
    if(reply){
      const current=this.threads.get(peer.id)?.find(l=>l.msg.id===reply.msg.id)
      if(!current?.data)throw Error('引用的消息已撤回，请取消引用后重试')
      b.reply_to=current.msg.id;b.quote=brief(current).slice(0,256)
    }
    const item={id,to:peer.id,body:this.api.identity.seal(peer,b)}
    await this.cache.set('out',id,item)
    this.unsent.set(id,item)
    queued?.()
    await this.retry(item)
  }
  retry(item:Outgoing){return this.settleOutgoing(item,'sending')}
  discard(item:Outgoing){return this.settleOutgoing(item,'discarding')}
  private async settleOutgoing(item:Outgoing,action:'sending'|'discarding'){
    // A slow ACK must not expose retry/discard controls for a live POST.
    // A second click from an old render cannot act on an already sent item.
    if(this.unsent.get(item.id)!==item||this.pending.has(item.id))return
    this.pending.set(item.id,action)
    this.onThread(item.to)
    try{
      const sent=action==='sending'?await this.api.post<Message>('/messages',item):null
      await this.cache.remove('out',item.id)
      this.unsent.delete(item.id)
      if(sent)this.accept(sent)
    }finally{
      this.pending.delete(item.id)
      this.onThread(item.to)
    }
  }
  async hide(l:Letter){
    await this.cache.set('hidden',l.msg.id,l.msg.id)
    this.hidden.add(l.msg.id)
    const peer=l.msg.from===this.self.id?l.msg.to:l.msg.from
    this.threads.set(peer,this.threads.get(peer)?.filter(item=>item.msg.id!==l.msg.id)??[])
    if(this.previews.get(peer)?.msg.id===l.msg.id)this.previews.delete(peer)
    this.onThread(peer);this.onDevices()
  }
  async retract(l:Letter){
    await this.api.post('/messages/'+l.msg.id+'/retract')
    l.msg.retracted=true;l.msg.body=''
    this.accept(l.msg)
    await this.refresh()
  }
}







