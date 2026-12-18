import sodium from 'libsodium-wrappers-sumo'
import {type Api,friendly} from './api'
import type {Drive} from './drive'
import {validate} from './files'
import {checkedBody,raw} from './keys'
import {LocalHistory} from './local-history'
import type {Letter} from './model'
import {type Body,type Device,type Message,type ChatCapacity,validId} from './types'

export type IndexRow=Omit<Message,'body'|'history'>&{available:boolean;archived:boolean}
export interface IndexPage {messages:IndexRow[];has_more:boolean;history_revision:number}
export interface HistoryUsage extends Required<Omit<ChatCapacity,'history_sync'>> {quota_bytes:number;used_bytes:number}
export interface HistoryRecord {
  id:string;seq:number;from:string;to:string;created_at:number;read_at?:number|null
  transfer_id?:string|null;retracted:boolean;message:Body|null
}
type Target={owner:string;key_id:string;public_key:string}
type Entry=Omit<Target,'public_key'>&{id:string;body:string}
type Envelope=Omit<Target,'public_key'>&{v:1;kind:'chat-history';author:string;message:Body}
type Key={key_id:string;public_key:string;secret:Uint8Array}
type Outgoing={id:string;to:string;body:string;transfer_id?:string}
type Preview={code:string;count:number;bytes:number;chat_quota_bytes?:number}
export interface HistoryScope {ids?:string[];peer?:string;since?:number;until?:number}

function invalid():never{throw Error('聊天记录身份或内容校验失败')}
function meta(m:Omit<HistoryRecord,'message'>){
  if(!validId(m.id)||!validId(m.from)||!validId(m.to)||m.from===m.to||
    !Number.isSafeInteger(m.seq)||m.seq<1||!Number.isSafeInteger(m.created_at)||m.created_at<1||
    m.transfer_id!=null&&!validId(m.transfer_id)||typeof m.retracted!=='boolean'||
    m.read_at!=null&&(!Number.isSafeInteger(m.read_at)||m.read_at<1))invalid()
}
function nested(body:Body,m:Message){
  const value=checkedBody(body,m)
  if(value.attachment)validate(value.attachment,value.kind)
  return value
}
export function matchesIndex(l:Letter,i:IndexRow){
  const m=l.msg
  const original=l.original??l.data??m.history??m
  return m.id===i.id&&m.seq===i.seq&&m.from===i.from&&m.to===i.to&&
    m.created_at===i.created_at&&(m.transfer_id??null)===(i.transfer_id??null)&&
    (!i.original_from||i.original_from===original.from)&&(!i.original_to||i.original_to===original.to)
}
export function recordOf(l:Letter):HistoryRecord{
  if(l.invalid||!l.data&&!l.msg.retracted)invalid()
  const m=l.msg
  const {from,to}=l.original??l.data??m.history??m
  const result={id:m.id,seq:m.seq,from,to,transfer_id:m.transfer_id??null,
    created_at:m.created_at,read_at:m.read_at??null,retracted:m.retracted,message:m.retracted?null:l.data!}
  meta(result)
  return result
}

// Account projection is an extra verified copy. A device delivery, an unsent
// job and a draft never acquire permission merely by sharing an account.
export class History {
  readonly local:LocalHistory
  private key?:Key
  private registering?:Promise<void>
  private background=0
  private next=0
  private working?:Promise<void>
  private again=false
  private cursor=0
  private active=true
  status=''
  error=''
  missing=0
  unreadable=0
  get incomplete(){
    return [this.missing?'原设备缺少 '+this.missing+' 条本机记录':'',
      this.unreadable?this.unreadable+' 条记录未通过验证':''].filter(Boolean).join('，')
  }
  onChange=()=>{}
  onRegistered=()=>{}
  onArchived=(_ids:string[])=>{}
  get ready(){return !!this.key&&this.key.key_id===this.drive.keyId&&this.active&&this.api.historySupported}
  get supported(){return this.api.historySupported}
  get keyId(){return this.key?.key_id}
  private get self(){return this.api.me.device}
  private get user(){return this.api.me.user}
  constructor(readonly api:Api,private drive:Drive,readonly devices:()=>Map<string,Device>){
    this.local=new LocalHistory(api.identity,this.user.id,this.self.id)
    api.signal.addEventListener('abort',()=>{
      this.active=false
      clearTimeout(this.background);clearTimeout(this.next)
      if(this.key)sodium.memzero(this.key.secret)
      this.key=undefined
    },{once:true})
  }
  async unlock(){
    if(!this.supported||!this.drive.ready||!this.active)return
    if(this.ready)return
    this.registering??=this.register().catch(e=>{
      this.error=friendly(e);this.onChange()
    }).finally(()=>{this.registering=undefined})
    await this.registering
  }
  private async register(){
    const key=this.drive.historyIdentity()
    if(!key)return
    try{
      await this.api.post('/history/key',{key_id:key.key_id,public_key:key.public_key})
      if(!this.active)return
      if(this.key)sodium.memzero(this.key.secret)
      this.key=key;this.error=''
      this.onRegistered()
      this.request(100)
    }finally{if(this.key!==key)sodium.memzero(key.secret)}
  }
  private get(id:string,historical=false){
    const d=this.self.id===id?this.self:this.devices().get(id)??(historical?this.drive.knownAuthor(id):undefined)
    if(!d||d.status!=='active'&&!(historical&&d.user_id===this.user.id)||!validId(d.user_id))invalid()
    return d
  }
  private project(from:string,to:string){
    const src=this.get(from,true),dst=this.get(to,true),me=this.self.id
    if(src.id===dst.id||src.id===me&&dst.id===me)invalid()
    if(dst.id!==me&&src.user_id===this.user.id)return {from:me,to:dst.id,peer:dst.id,mine:true}
    if(src.id!==me&&dst.user_id===this.user.id)return {from:src.id,to:me,peer:src.id,mine:false}
    invalid()
  }
  checkAttachment(peer:Device,b:Body){
    const route=this.project(b.from,b.to)
    if(route.peer!==peer.id||!b.attachment)invalid()
  }
  fromRecord(r:HistoryRecord,idx?:IndexRow):Letter{
    meta(r)
    const {peer,mine,from,to}=this.project(r.from,r.to)
    if(r.retracted?r.message!=null:!r.message)invalid()
    const original={from:r.from,to:r.to}
    const msg:Message={id:r.id,seq:r.seq,from,to,body:'',created_at:r.created_at,read_at:r.read_at??null,
      retracted:r.retracted,transfer_id:r.transfer_id??null,archived:idx?.archived}
    const data=r.retracted?undefined:nested(r.message!,{...msg,...original})
    const letter={peer,mine,original,msg,data}
    if(idx){
      if(!matchesIndex(letter,idx)||idx.retracted!==r.retracted)invalid()
      msg.read_at=idx.read_at??msg.read_at
      msg.available=idx.available
    }
    return letter
  }
  decode(d:Device,m:Message):Letter{
    const me=this.self.id
    const letter:Letter={msg:m,peer:d.id,mine:m.to===d.id}
    try{
      meta(m)
      if(!(m.from===me&&m.to===d.id||m.to===me&&m.from===d.id))invalid()
      if(m.retracted){
        if(m.original_from&&m.original_to){
          const p=this.project(m.original_from,m.original_to)
          if(p.from!==m.from||p.to!==m.to)invalid()
          letter.original={from:m.original_from,to:m.original_to}
        }
        m.body='';return letter
      }
      if(!m.history){
        if(m.original_from&&m.original_from!==m.from||m.original_to&&m.original_to!==m.to)invalid()
        const data=this.api.identity.message(d,me,m)
        if(data?.attachment)validate(data.attachment,data.kind)
        return {...letter,data,verifiedOriginal:true}
      }
      const h=m.history,key=this.key
      if(!key||!this.ready||!validId(h.key_id)||!validId(h.from)||!validId(h.to))invalid()
      if(m.original_from&&m.original_from!==h.from||m.original_to&&m.original_to!==h.to)invalid()
      const proj=this.project(h.from,h.to)
      if(proj.from!==m.from||proj.to!==m.to||proj.peer!==d.id)invalid()
      const author=this.get(h.author,true)
      if(h.public_key!==author.public_key||
        !(h.author===h.from||h.author===h.to&&author.user_id===this.user.id))invalid()
      const bytes=raw(m.body)
      const historic=h.key_id===key.key_id?key:this.drive.historyIdentity(h.key_id)
      if(!historic)invalid()
      let plain:Uint8Array
      try{plain=sodium.crypto_box_open_easy(bytes.subarray(24),bytes.subarray(0,24),this.api.identity.pin({...author,status:'active'}),historic.secret)}
      finally{if(historic!==key)sodium.memzero(historic.secret)}
      try{
        const e:Envelope=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(plain))
        if(e.v!==1||e.kind!=='chat-history'||e.owner!==this.user.id||e.key_id!==h.key_id||e.author!==h.author)invalid()
        const original={from:h.from,to:h.to}
        return {...letter,original,data:nested(e.message,{...m,...original})}
      }finally{sodium.memzero(plain)}
    }catch{return {...letter,invalid:true}}
  }
  private target(d:Device):Target|undefined{
    if(d.user_id===this.user.id){
      if(!this.key)return
      return {owner:this.user.id,key_id:this.key.key_id,public_key:this.key.public_key}
    }
    if(d.status==='active'&&validId(d.history_key_id)&&d.history_public_key)
      return {owner:d.user_id,key_id:d.history_key_id,public_key:d.history_public_key}
  }
  private pack(m:Message,targets?:Target[],verified?:Body){
    const me=this.self.id
    if(!this.ready||m.retracted||m.history||m.from!==me&&m.to!==me)return []
    const d=this.get(m.from===me?m.to:m.from)
    const b=verified?checkedBody(verified,m):this.api.identity.message(d,me,m)
    if(!b)return []
    if(b.attachment)validate(b.attachment,b.kind)
    const recipients=[this.target(this.self)]
    if(m.from===me&&d.user_id!==this.user.id)recipients.push(this.target(d))
    const entries:Entry[]=[]
    for(const target of recipients){
      if(!target||targets&&!targets.some(t=>t.owner===target.owner&&t.key_id===target.key_id&&t.public_key===target.public_key))continue
      const {owner,key_id,public_key}=target
      const envelope:Envelope={v:1,kind:'chat-history',owner,key_id,author:me,message:b}
      const body=this.api.identity.sealToKey(raw(public_key),envelope)
      entries.push({id:m.id,owner,key_id,body})
    }
    return entries
  }
  // Optional atomic copies never change the queued device envelope. Oversized
  // messages and accounts without a grant use the independent migration path.
  outgoing<T extends Outgoing>(item:T):T&{history?:Entry[]}{
    if(this.ready&&item.body.length<2500000)try{
      const history=this.pack({...item,from:this.self.id,seq:1,transfer_id:item.transfer_id??null,
        retracted:false,read_at:null,created_at:Math.floor(Date.now()/1000)})
      if(history.length)return {...item,history}
    }catch{/* Preserve normal delivery. */}
    return item
  }
  private takeUsage(r:Partial<HistoryUsage>){
    if(!this.active||(r.history_revision??0)<(this.user.history_revision??0))return
    for(const key of ['chat_bytes','chat_count','chat_paused','chat_quota_bytes','chat_default_bytes','chat_custom',
        'history_revision','file_quota_bytes','file_used_bytes','chat_attachment_bytes','standalone_bytes',
        'used_bytes','reserved_bytes','available_bytes','quota_bytes'] as const){
      if(typeof r[key]==='number'||typeof r[key]==='boolean')Object.assign(this.user,{[key]:r[key]})
    }
    this.onChange()
  }
  async usage(){
    const r=await this.api.get<HistoryUsage>('/history/usage')
    this.takeUsage(r)
    return r
  }
  async index(peer='',query='before=0',cloud=false){
    if(!this.ready||peer&&!validId(peer)||!peer&&!cloud)invalid()
    const p=await this.api.get<IndexPage>('/history/index?'+(peer?'peer='+peer+'&':'')+(cloud?'scope=cloud&':'')+query+'&limit=40')
    let seq=0
    if(!Array.isArray(p.messages)||p.messages.length>40||typeof p.has_more!=='boolean')invalid()
    for(const m of p.messages){
      meta(m)
      if(m.original_from||m.original_to){
        if(!validId(m.original_from)||!validId(m.original_to))invalid()
        const projected=this.project(m.original_from,m.original_to)
        if(projected.from!==m.from||projected.to!==m.to)invalid()
      }
      if(m.seq<=seq||!((m.from===this.self.id&&(!peer||m.to===peer))||(m.to===this.self.id&&(!peer||m.from===peer)))||
        typeof m.available!=='boolean'||typeof m.archived!=='boolean'||cloud&&!m.archived)invalid()
      seq=m.seq
    }
    return p
  }
  async fetch(rows:IndexRow[]){
    const remaining=new Map(rows.filter(i=>i.available&&!i.retracted).map(i=>[i.id,i]))
    if(remaining.size>40)invalid()
    const results:Letter[]=[]
    while(remaining.size&&this.ready){
      const page=await this.api.post<{messages:Message[];has_more:boolean}>('/history/fetch',{ids:[...remaining.keys()]})
      if(!page.messages.length)break
      for(const m of page.messages){
        const expected=remaining.get(m.id)
        if(!expected)invalid()
        remaining.delete(m.id)
        const peer=this.devices().get(m.from===this.self.id?m.to:m.from)
        if(!peer)continue
        const entry=this.decode(peer,m)
        if(!matchesIndex(entry,expected))invalid()
        results.push(entry)
      }
      if(!page.has_more)break
    }
    return results
  }
  request(delay=420){
    if(!this.ready)return
    if(this.working){this.again=true;return}
    if(this.background)return
    this.background=window.setTimeout(()=>{this.background=0;void this.sync()},delay)
  }
  async retry(){
    await this.unlock()
    if(!this.ready)throw Error(this.error||'等待本账号的已授权设备同步密钥')
    await this.usage()
    this.cursor=0
    await this.sync()
    if(this.error)throw Error(this.error)
  }
  private async sync(){
    if(this.working)return this.working
    if(!this.ready)return
    clearTimeout(this.next);clearTimeout(this.background);this.background=0
    this.again=false
    this.working=this.migrate().catch(e=>{this.error=friendly(e);this.cursor=0}).finally(()=>{
      this.working=undefined
      if(!this.ready)return
      this.status=this.cursor?'正在补同步':''
      this.onChange()
      if(this.cursor||this.again)this.request(document.hidden?1800:350)
      else this.next=window.setTimeout(()=>this.request(),this.error?90000:180000)
    })
    return this.working
  }
  private async migrate(){
    this.status='正在补同步'
    this.onChange()
    const result=await this.api.get<{messages:(Message&{targets:Target[];delivery_expired?:boolean})[];has_more:boolean}>(
      '/history/pending?before='+this.cursor+'&limit=24')
    if(result.messages.length>24)invalid()
    if(!this.cursor){this.missing=0;this.unreadable=0}
    let batch:Entry[]=[],size=0
    const flush=async()=>{
      if(!batch.length)return
      const r=await this.api.post<Partial<HistoryUsage>&{results?:{id:string;owner:string;status:string}[]}>('/history/batch',{entries:batch})
      this.takeUsage(r)
      // The server can accept a batch while a particular row is paused or
      // rolled. An older server without per-item results gets an index check.
      this.onArchived(batch.filter(b=>b.owner===this.user.id&&(!r.results||
        r.results.some(row=>row.owner===b.owner&&row.id===b.id&&row.status==='archived'))).map(b=>b.id))
      batch=[];size=0
    }
    let min=this.cursor||Number.MAX_SAFE_INTEGER
    for(const message of result.messages){
      if(!Number.isSafeInteger(message.seq)||message.seq<1||message.seq>=min)invalid()
      min=message.seq
      let entries:Entry[]
      try{
        meta(message)
        if(!Array.isArray(message.targets)||!message.targets.length||message.targets.length>2)invalid()
        let original:Body|undefined
        if(!message.body&&message.delivery_expired===true){
          const cached=await this.local.byId(message.id)
          // Never elevate an import, a sibling copy or a cached projection to
          // an original. Only a validated local delivery to this endpoint can
          // substitute for a retired device packet.
          if(!cached?.verifiedOriginal||cached.invalid||cached.localOnly||cached.msg.retracted||
              !cached.data||cached.msg.history){this.missing++;continue}
          const m=cached.msg
          if(m.id!==message.id||m.seq!==message.seq||m.from!==message.from||m.to!==message.to||
             m.created_at!==message.created_at||m.transfer_id!==message.transfer_id)invalid()
          original=cached.data
        }
        entries=this.pack(message,message.targets,original)
        if(!entries.length)invalid()
      }catch{this.unreadable++;continue}
      for(const e of entries){
        const length=e.body.length+256
        if(length>8388500){this.unreadable++;break}
        if(size+length>8388500||batch.length>=48)await flush()
        batch.push(e);size+=length
      }
    }
    await flush()
    this.cursor=result.has_more&&result.messages.length?min:0
    this.error=''
  }
  preview(scope:HistoryScope){
    return this.api.post<Preview>('/history/cleanup/preview',scope)
  }
  previewQuota(chat_quota_bytes:number,reset=false){
    return this.api.post<Preview>('/history/quota/preview',{chat_quota_bytes,reset})
  }
  async confirm(code:string,kind:'cleanup'|'quota'){
    const result=await this.api.post<{ok:boolean;count:number;bytes:number}&Partial<HistoryUsage>>('/history/'+kind+'/confirm',{code})
    if(!result.ok)throw Error('未能确认修改，请重新预览')
    if(kind==='quota')this.takeUsage(result)
    await this.usage()
    this.request()
    return result
  }
}
