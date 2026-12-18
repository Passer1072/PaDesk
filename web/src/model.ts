import {directFeature} from './direct'
import {Api,ServiceError} from './api'
import {Drive} from './drive'
import {Cache} from './cache'
import {Files} from './files'
import {History,matchesIndex,type IndexRow} from './history'
import {HistoryDirect,historyFeature} from './history-direct'
import {Backup} from './backup'
import {uuid,validId,type Body,type Conversation,type Device,type Message,type Notification} from './types'

export interface Letter {
  msg:Message; peer:string; mine:boolean; data?:Body; invalid?:boolean; unavailable?:boolean
  original?:{from:string;to:string}; localOnly?:boolean; verifiedOriginal?:boolean
}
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
  readonly archive:History
  readonly siblings:HistoryDirect
  readonly backup:Backup
  hasMore=new Map<string,boolean>()
  private readonly lastFriendDevice=new Map<string,string>()
  private readonly cloudFriendDevice=new Map<string,string>()
  private readonly savingChoice=new Map<string,string>()
  private readonly writtenAfter=new Map<string,number>()
  private listRequest=0
  private appliedList=0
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
    this.archive=new History(api,this.drive,()=>this.devices)
    this.backup=new Backup(this.archive,this.drive,this.hidden)
    this.siblings=new HistoryDirect(this.archive,()=>this.activePeer,async items=>{
      const trusted=items.filter(l=>!this.hidden.has(l.msg.id)&&this.threads.get(l.peer)?.some(current=>
        current.unavailable&&!current.msg.retracted&&current.msg.id===l.msg.id&&current.msg.seq===l.msg.seq))
      await this.archive.local.put(trusted,false)
      const fresh=await this.archive.local.many(trusted.map(l=>l.msg.id))
      for(const l of fresh.values()){
        const d=this.devices.get(l.peer)
        if(d?.status==='active')this.insert(d,l)
      }
      this.onThread(this.activePeer)
    })
    this.archive.onRegistered=()=>{this.refreshAt=0;this.maxSeq.clear()}
    this.archive.onArchived=ids=>{
      if(!ids.length||!this.activePeer)return
      const shown=this.threads.get(this.activePeer)
      if(shown?.some(l=>ids.includes(l.msg.id)&&!l.msg.archived))void this.history(this.activePeer).catch(this.onError)
    }
    this.files=new Files(api,this.drive,id=>this.devices.get(id),this.archive)
    this.files.onSent=m=>this.accept(m)
    this.cache=new Cache(this.self.id,api.identity)
    this.timer=0
    this.api.signal.addEventListener('abort',()=>{
      clearTimeout(this.timer);clearTimeout(this.receiptTimer);this.receipts.clear()
      document.removeEventListener('visibilitychange',this.resume)
      window.removeEventListener('online',this.resume)
    })
  }
  private resume=()=>{if(!document.hidden){this.archive.request();this.siblings.retry();void this.poll()}}
  async start(){
    for(const id of await this.cache.list<string>('hidden'))this.hidden.add(id)
    for(const draft of await this.cache.list<Draft>('draft'))this.drafts.set(draft.peer,draft)
    for(const out of await this.cache.list<Outgoing>('out'))this.unsent.set(out.id,out)
    for(const {friend,device} of await this.cache.list<{friend:string;device:string}>('friendLast').catch(()=>[])){
      if(validId(friend)&&validId(device))this.lastFriendDevice.set(friend,device)
    }
    await this.refresh()
    void navigator.storage?.persist?.().catch(()=>false)
    await this.files.restore().catch(this.onError)
    document.addEventListener('visibilitychange',this.resume)
    window.addEventListener('online',this.resume)
    void this.poll()
  }
  async heartbeat(){
    const realtime=typeof RTCPeerConnection==='function'?['remote-viewer-v1',directFeature]:[]
    if(this.archive.supported&&realtime.length)realtime.push(historyFeature)
    await this.api.post('/devices/heartbeat',{capabilities:['chat','files',...realtime]})
    this.beat=Date.now()
  }
  async refresh(){
    if(Date.now()-this.beat>24000)await this.heartbeat()
    const request=++this.listRequest
    const [devices,inbox]=await Promise.all([
      this.api.devices(),this.api.get<{conversations:Conversation[];event_cursor:number}>(
        '/conversations?compact=1'+(this.api.historySupported?'&history=1':''))
    ])
    if(request<this.appliedList||this.api.signal.aborted)return
    this.appliedList=request
    const next=new Map<string,Device>()
    for(const d of devices){
      if(!validId(d.id)||!validId(d.user_id)||d.id===this.self.id||d.status==='revoked')continue
      if(d.status==='active'){
        try{this.api.identity.pin(d)}catch(e){this.onError(e);continue}
      }
      next.set(d.id,d)
    }
    this.devices=next
    // Never navigate away on a sync event. Apply the preference the next
    // time the user taps this friend, only if that device is still eligible.
    for(const [friend,id] of this.cloudFriendDevice){
      if(!next.get(id)?.friend_last&&!this.savingChoice.has(friend)&&request>(this.writtenAfter.get(friend)??0))
        this.cloudFriendDevice.delete(friend)
    }
    for(const d of next.values()){
      if(!d.account_friend||!d.friend_last||d.status!=='active'||d.user_id===this.user.id||
        this.savingChoice.has(d.user_id)||request<=(this.writtenAfter.get(d.user_id)??0))continue
      this.cloudFriendDevice.set(d.user_id,d.id)
      this.cacheFriend(d)
    }
    for(const [friend,id] of this.lastFriendDevice){
      const device=next.get(id)
      if(device?.user_id===friend&&device.status==='active')continue
      this.lastFriendDevice.delete(friend)
      this.cloudFriendDevice.delete(friend)
      this.writtenAfter.delete(friend)
      void this.cache.remove('friendLast',friend).catch(this.onError)
    }
    this.files.checkDevices(this.devices)
    if(this.first){this.cursor=inbox.event_cursor;this.first=false}
    this.conversations=inbox.conversations
    for(const item of this.conversations){
      const last=this.threads.get(item.device_id)?.at(-1)
      if(last&&last.msg.id===item.latest_id&&!this.hidden.has(last.msg.id))this.previews.set(item.device_id,last)
      else this.previews.delete(item.device_id)
    }
    const own=devices.filter(d=>d.user_id===this.user.id)
    const signature=own.map(d=>d.id+d.status+d.public_key+(d.history_key_id??'')).sort().join(',')
    if(!this.drive.ready || this.driveSignature!==signature){
      await this.drive.sync(own).then(()=>{this.driveSignature=signature}).catch(this.onError)
    }
    await this.archive.unlock()
    this.siblings.validate()
    this.refreshAt=Date.now()
    this.onDevices()
  }
  private cacheFriend(d:Device){
    if(this.lastFriendDevice.get(d.user_id)===d.id)return
    this.lastFriendDevice.set(d.user_id,d.id)
    void this.cache.set('friendLast',d.user_id,{friend:d.user_id,device:d.id}).catch(this.onError)
  }
  rememberFriend(d:Device){
    if(d.user_id===this.user.id||d.status!=='active')return
    this.cacheFriend(d)
    if(!d.account_friend)return
    const busy=this.savingChoice.has(d.user_id)
    if(!busy&&this.cloudFriendDevice.get(d.user_id)===d.id)return
    this.savingChoice.set(d.user_id,d.id)
    if(!busy)void this.saveChoice(d.user_id)
  }
  private async saveChoice(friend:string){
    // Serialize per friend. When the user clicks quickly, only the last
    // pending destination is sent after the outstanding write finishes.
    try{
      while(!this.api.signal.aborted){
        const id=this.savingChoice.get(friend)!
        const d=this.devices.get(id)
        if(!d?.account_friend||d.user_id!==friend||d.status!=='active')break
        try{
          await this.api.post('/friends/'+friend+'/last-device',{device_id:id},10000)
          this.writtenAfter.set(friend,this.listRequest)
          this.cloudFriendDevice.set(friend,id)
        }catch{
          if(this.api.signedIn&&this.devices.has(id)&&this.savingChoice.get(friend)===id){
            // Use the local choice until a fresh list resolves the cloud value.
            // A list already in flight predates this failed write.
            this.writtenAfter.set(friend,this.listRequest)
            this.cloudFriendDevice.delete(friend)
            this.onError(Error('上次打开的设备未能同步，已保留在本机'))
          }
        }
        if(this.savingChoice.get(friend)===id)break
      }
    }finally{this.savingChoice.delete(friend)}
  }
  friendTarget(friend:string,group:Device[]){
    // Only navigate to a current, paired device in the visible group. New mail,
    // pinning and presence changes must never override an explicit selection.
    const eligible=group.filter(d=>d.user_id===friend&&d.status==='active'&&this.devices.get(d.id)?.public_key===d.public_key)
    const remembered=this.savingChoice.get(friend)??this.cloudFriendDevice.get(friend)??this.lastFriendDevice.get(friend)
    const previous=eligible.find(d=>d.id===remembered)
    if(previous)return previous
    const byId=new Map(eligible.map(d=>[d.id,d]))
    let latest:Conversation|undefined
    for(const c of this.conversations){
      if(byId.has(c.device_id)&&c.latest_id&&(!latest||c.latest_seq>latest.latest_seq))latest=c
    }
    return latest?byId.get(latest.device_id):eligible.find(d=>d.online)??eligible[0]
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
    return this.archive.decode(d,msg)
  }
  private insert(peer:Device,entry:Letter){
    const m=entry.msg
    if(m.offer&&entry.data?.attachment&&!m.retracted)this.files.offers.observe(m.offer,entry.data)
    if(this.hidden.has(m.id))return
    const list=this.threads.get(peer.id)??[]
    const previous=list.findIndex(x=>x.msg.id===m.id)
    if(previous>=0){
      const old=list[previous]
      if(old.msg.retracted&&!m.retracted||old.data&&!m.retracted&&!entry.data)return
      if(old.msg.seq!==m.seq)return
      if(list[previous].msg.read_at&&!m.read_at)m.read_at=list[previous].msg.read_at
      list[previous]=entry
    }else{
      list.push(entry)
      if(list.length>1&&list[list.length-2].msg.seq>m.seq)list.sort((a,b)=>a.msg.seq-b.msg.seq)
    }
    this.threads.set(peer.id,list)
    if(list.at(-1)?.msg.id===m.id)this.previews.set(peer.id,entry)
    if(m.retracted&&m.transfer_id){
      this.files.withdraw(m.transfer_id)
    }
  }
  private upsert(peer:Device,m:Message){
    if(m.from===this.self.id&&m.transfer_id)this.files.confirm(m)
    if(this.hidden.has(m.id))return
    const entry=this.decode(peer,m)
    this.insert(peer,entry)
    if(!entry.invalid)return entry
  }
  private save(items:Letter[]){
    return this.archive.local.put(items.filter(l=>!this.hidden.has(l.msg.id)&&!l.invalid&&!l.unavailable)).catch(this.onError)
  }
  private accept(m:Message){
    const peer=this.devices.get(m.from===this.self.id?m.to:m.from)
    if(!peer)return
    const letter=this.upsert(peer,m)
    if(letter)void this.save([letter])
    this.archive.request()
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
    if(this.archive.ready)return this.indexedPage(d,query)
    const page=await this.api.get<{messages:Message[];has_more:boolean}>('/messages?peer='+d.id+'&'+query+'&limit=40')
    const saved:Letter[]=[]
    let seq=0
    if(page.messages.length>40)throw Error('无效分页')
    for(const msg of page.messages){
      if(!Number.isSafeInteger(msg.seq)||msg.seq<=seq||!validId(msg.id)||
        !((msg.from===d.id&&msg.to===this.self.id)||(msg.to===d.id&&msg.from===this.self.id)))throw Error('会话次序无效')
      seq=msg.seq
      const letter=this.upsert(d,msg)
      if(letter)saved.push(letter)
    }
    await this.save(saved)
    if(!this.threads.has(d.id))this.threads.set(d.id,[])
    return page
  }
  private async indexedPage(d:Device,query:string){
    const page=await this.archive.index(d.id,query)
    const indices=page.messages.filter(m=>!this.hidden.has(m.id))
    const found=await this.archive.local.many(indices.map(m=>m.id)).catch(e=>{this.onError(e);return new Map<string,Letter>()})
    const missing:IndexRow[]=[],save:Letter[]=[]
    for(const m of indices){
      const cached=found.get(m.id)
      if(cached&&matchesIndex(cached,m)){
        const changed=cached.localOnly||cached.msg.read_at!==m.read_at||cached.msg.retracted!==m.retracted||
          cached.msg.archived!==m.archived||cached.msg.available!==m.available
        cached.localOnly=false
        if(m.retracted)cached.data=undefined
        cached.msg={...cached.msg,...m,read_at:m.read_at??cached.msg.read_at,retracted:cached.msg.retracted||m.retracted}
        this.insert(d,cached)
        if(changed)save.push(cached)
      }else if(m.retracted){
        const l=this.decode(d,{...m,body:''})
        this.insert(d,l);save.push(l)
      }else if(m.available)missing.push(m)
      else this.insert(d,{msg:{...m,body:''},mine:m.to===d.id,peer:d.id,unavailable:true})
    }
    if(missing.length){
      const data=await this.archive.fetch(missing)
      for(const l of data){
        if(l.mine&&l.msg.transfer_id)this.files.confirm(l.msg)
        this.insert(d,l)
        if(!l.invalid)save.push(l)
      }
    }
    await this.save(save)
    if(!this.threads.has(d.id))this.threads.set(d.id,[])
    return page
  }
  private async localPage(d:Device,before=0){
    const p=await this.archive.local.page(d.id,before)
    for(const l of p.entries)this.insert(d,l)
    if(p.damaged)this.onError(Error('部分本机记录无法验证，将尝试从云端补齐'))
    return p
  }
  private async sync(peer:string){
    const d=this.devices.get(peer)
    if(!d || d.status!=='active')return
    const last=this.maxSeq.get(peer)
    let local
    if(last===undefined){
      local=await this.localPage(d).catch(this.onError)
      if(local?.entries.length){
        this.hasMore.set(peer,local.more)
        this.oldest.set(peer,local.before)
        this.onThread(peer)
      }
    }
    let page
    try{page=await this.page(d,last===undefined||this.archive.ready?'before=0':'after='+last)}
    catch(e){
      if(this.api.signedIn&&!(e instanceof ServiceError)&&this.threads.get(peer)?.length)return
      throw e
    }
    const first=page.messages[0]?.seq??0
    const previous=last??local?.entries.at(-1)?.msg.seq
    // Returning to a busy chat can replace the *entire* 40-row window.
    // Re-anchor paging to this window, keeping the old rows in encrypted
    // storage so the first upward scroll fills the gap in sequence order.
    const gap=this.archive.ready&&page.has_more&&previous!==undefined&&first>previous
    if(gap)this.threads.set(peer,(this.threads.get(peer)??[]).filter(l=>l.msg.seq>=first))
    if(last===undefined||gap){
      this.oldest.set(peer,first)
      this.hasMore.set(peer,page.has_more)
    }
    this.maxSeq.set(peer,page.messages.at(-1)?.seq??last??0)
    this.onThread(peer)
    // Catch-up after a long disconnect must stay bounded as well. Fetch the
    // most recent window and allow the user to ask for previous pages.
    if(last!==undefined&&page.has_more&&!this.archive.ready){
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
    }).catch(async e=>{
      if(!this.api.signedIn||e instanceof ServiceError)throw e
      const local=await this.localPage(d,before)
      if(!local.entries.length)throw e
      this.oldest.set(peer,local.before)
      this.hasMore.set(peer,local.more)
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
      for(const e of page.events){
        if(e.type==='offer'&&validId(e.id))void this.files.refreshOffer(e.id)
        if(e.type==='retract'&&validId(e.id)){
          for(const j of this.files.jobs.values())if(j.task?.message.id===e.id)this.files.withdraw(j.id)
        }
      }
      for(const e of page.events)if(e.type==='signal'&&validId(e.id)&&validId(e.peer)){
        this.files.direct.receive(e)
        this.siblings.receive(e)
        if(!e.signal||e.signal.kind==='remote')this.onSignal(e)
      }
      const quota=page.events.some(e=>e.type==='quota'&&e.id===this.self.id&&e.peer===this.self.id)
      const cleared=page.events.some(e=>e.type==='history_clear'&&e.id===this.user.id)
      if(quota){
        await this.api.refresh()
      }
      if(page.events.some(e=>e.type!=='signal')||Date.now()-this.refreshAt>20000)await this.refresh()
      const changed=new Set<string>()
      const update=new Map<string,string>()
      const read:string[]=[],withdrawn:string[]=[]
      if(cleared){
        if(this.activePeer)changed.add(this.activePeer)
        await this.archive.usage().catch(this.onError)
      }
      if(quota||cleared)this.onCapacity()
      if(quota||cleared||page.events.some(e=>e.type==='message'||e.type==='device'))this.archive.request()
      for(const event of page.events){
        if(!validId(event.id)||!validId(event.peer))continue
        if((event.type==='message'||event.type==='history')&&this.activePeer===event.peer)changed.add(event.peer)
        if(event.type==='read'){
          read.push(event.id)
          const l=this.threads.get(event.peer)?.find(l=>l.msg.id===event.id)
          if(l&&!l.msg.read_at&&!l.msg.retracted){
            l.msg.read_at=Math.floor(Date.now()/1000)
            if(this.activePeer===event.peer)this.onThread(event.peer)
          }
        }else if(event.type==='retract'){
          withdrawn.push(event.id)
          if(this.threads.get(event.peer)?.some(l=>l.msg.id===event.id))update.set(event.id,event.peer)
        }
      }
      if(read.length)await this.archive.local.mark(read,'read').catch(this.onError)
      if(withdrawn.length)await this.archive.local.mark(withdrawn,'retract').catch(this.onError)
      for(const id of changed){await this.loading.get(id);await this.history(id)}
      for(const [id,peer] of update){
        const d=this.devices.get(peer)
        if(!d)continue
        try{
          const m=await this.api.get<Message>('/messages/'+id+(this.archive.ready?'?history=1':''))
          const letter=this.upsert(d,m)
          if(letter)await this.save([letter])
          this.onThread(peer)
        }catch(e){
          if(!(e instanceof ServiceError&&[404,403].includes(e.status)))throw e
          const before=this.threads.get(peer)?.find(l=>l.msg.id===id)
          if(before){
            this.insert(d,{...before,data:undefined,msg:{...before.msg,body:'',retracted:true}})
            this.onThread(peer)
          }
        }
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
    if(l.unavailable){this.siblings.need(l);return}
    const m=l.msg
    if(l.localOnly||m.to!==this.self.id||!l.data||m.retracted||m.read_at||document.hidden||this.reading.has(m.id)||this.receipts.has(m.id))return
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
      await this.archive.local.mark(ids,'read').catch(this.onError)
      for(const m of batch){
        if(m.read_at)continue
        m.read_at=Math.floor(Date.now()/1000)
        const conversation=this.conversations.find(c=>c.device_id===m.from)
        if(conversation)conversation.unread=Math.max(0,conversation.unread-1)
      }
      this.onDevices()
      if(this.activePeer)this.onThread(this.activePeer)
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
      const sent=action==='sending'?await this.api.post<Message>('/messages',this.archive.outgoing(item)):null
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
    await this.archive.local.remove(l.msg.id)
    const peer=l.peer
    this.threads.set(peer,this.threads.get(peer)?.filter(item=>item.msg.id!==l.msg.id)??[])
    if(this.previews.get(peer)?.msg.id===l.msg.id)this.previews.delete(peer)
    this.onThread(peer);this.onDevices()
  }
  async removeLocal(ids?:string[]){
    if(ids)await this.archive.local.removeSelected(ids)
    else await this.archive.local.clear()
    const drop=ids?new Set(ids):undefined
    for(const [peer,stored] of this.threads){
      const keep=drop?stored.filter(l=>!drop.has(l.msg.id)):[]
      this.threads.set(peer,keep)
      this.previews.delete(peer)
      this.maxSeq.delete(peer);this.oldest.delete(peer);this.hasMore.delete(peer)
      this.onThread(peer)
    }
    this.onDevices()
  }
  async afterImport(){
    this.maxSeq.clear()
    for(const [peer,list] of this.threads){
      const d=this.devices.get(peer)
      if(!d)continue
      for(let at=0;at<list.length;at+=40){
        const cached=await this.archive.local.many(list.slice(at,at+40).map(l=>l.msg.id))
        for(const l of cached.values())if(l.msg.retracted)this.insert(d,l)
      }
      if(peer===this.activePeer)await this.localPage(d)
      this.onThread(peer)
    }
    this.onDevices()
  }
  async retract(l:Letter){
    await this.api.post('/messages/'+l.msg.id+'/retract')
    l.msg.retracted=true;l.msg.body=''
    this.accept(l.msg)
    await this.refresh()
  }
}







