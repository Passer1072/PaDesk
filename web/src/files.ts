import sodium from 'libsodium-wrappers-sumo'
import {sha256} from '@noble/hashes/sha2.js'
import {Zip,ZipPassThrough} from 'fflate'
import {Api, friendly, ServiceError} from './api'
import {Drive,type EntryPost,type DriveItem,type DriveDetail} from './drive'
import {Archive,ChannelUnavailable} from './rtc'
import {Cache} from './cache'
import {makeThumb,photoLimit,safeThumb} from './photos'
import {Direct} from './direct'
import {Offers,bodyBinding,ended,canSendNow,readyForDirect,type OfferBinding} from './offers'
import type {History} from './history'
import {raw,b64,chunkEncode,chunkDecode,pieceDigest} from './keys'
import {humanSize,chunkSize,validId,uuid,utf8,type Body,type Kind,type Manifest,type Device,type Transfer,type Message,type Offer} from './types'

type Mode='up'|'down'
type Stage='preparing'|'connecting'|'transferring'|'committing'|'sending'|'verifying'|'offering'|'offered'
interface Pending {
  manifest:Manifest; peer:string; mode:Mode; kind:Kind
  entry?:EntryPost; driveItem?:DriveItem
  from?:string
  video?:boolean
  stage?:Stage; archived?:boolean
  offer?:boolean; published?:boolean; paused?:boolean; publicKey?:string
  message:{id:string; to:string; body:string; transfer_id:string}
}
export interface Job {
  id:string; name:string; mode:Mode; size:number; done:number; peer:string
  phase:'preparing'|'paused'|'busy'|'failed'|'done'|'waiting'|'offered'|'queued'; reason:string
  stage?:Stage; archived?:boolean; confirmed?:boolean; inFlight?:number
  directBytes?:number; quota?:boolean
  offer?:Offer; attempts?:number; retryAt?:number; accepting?:boolean
  route?:'archive'|'device'|'small'
  retry?:()=>Promise<void>
  snapshot?:{file:Blob;hashes:string[]}
  localThumb?:string
  stop:boolean; task?:Pending; output?:Blob; running?:Promise<void>
}

export function safeName(part:string){
  return part.length>0 && part!=='.' && part!=='..' && !/[<>:"/\\|?*\x00-\x1f\x7f\u202a-\u202e\u2066-\u2069]/u.test(part)
    && !/[. ]$/.test(part) && !/^(con|aux|prn|nul|com\d|lpt\d)(\..*)?$/i.test(part)
    && utf8(part).length<=255
}
export function validate(m:Manifest,kind:Kind){
  const invalid=()=>{throw Error('附件名称、路径或校验清单无效，已停止操作')}
  if(!m || typeof m.name!=='string'||!safeName(m.name)||!validId(m.id)||raw(m.key).length!==32||
    !Number.isSafeInteger(m.size)||m.size<0||m.size>50000000000||!Array.isArray(m.entries)||
    !m.entries.length||m.entries.length>10000)invalid()
  const seen=new Set<string>(),files=new Set<string>(),dirs=new Set<string>()
  let sum=0
  for(const e of m.entries){
    if(!e||typeof e.path!=='string'||typeof e.dir!=='boolean'||!Number.isSafeInteger(e.size)||e.size<0||
      e.size>m.size-sum||utf8(e.path).length>4096||typeof e.sha256!=='string'||
      (e.dir?e.size!==0||e.sha256!=='':!/^[0-9a-f]{64}$/.test(e.sha256)))invalid()
    const parts=e.path.split('/')
    if(parts.length>97||parts[0]!==m.name||!parts.every(safeName))invalid()
    const folded=e.path.normalize('NFC').toLowerCase()
    if(seen.has(folded)||files.has(folded)||(!e.dir&&dirs.has(folded)))invalid()
    const path=folded.split('/')
    path.pop()
    while(path.length){
      const d=path.join('/')
      if(files.has(d))invalid()
      dirs.add(d)
      path.pop()
    }
    seen.add(folded)
    if(e.dir)dirs.add(folded)
    else files.add(folded)
    sum+=e.size
  }
  if(sum!==m.size || (kind==='folder')!==(m.entries.length>1||m.entries[0].dir)||
    (kind!=='folder'&&m.entries[0].path!==m.name))invalid()
}
export function mime(kind:Kind,name:string){
  const e=name.toLowerCase().split('.').pop()||''
  const types:Record<string,string>={png:'image/png',jpg:'image/jpeg',jpeg:'image/jpeg',gif:'image/gif',webp:'image/webp',avif:'image/avif',heic:'image/heic',mp4:'video/mp4',mov:'video/quicktime',webm:kind==='voice'?'audio/webm':'video/webm',m4a:'audio/mp4',mp3:'audio/mpeg',wav:'audio/wav',ogg:'audio/ogg',opus:'audio/ogg'}
  return kind==='folder'?'application/zip':Object.hasOwn(types,e)?types[e]:'application/octet-stream'
}
export function fileKind(name:string):Kind{
  const type=mime('file',name)
  return type.startsWith('image/')?'image':type.startsWith('video/')?'video':type.startsWith('audio/')?'voice':'file'
}
function hasVideo(m:Manifest,kind:Kind){
  return kind==='video'||m.entries.some(e=>!e.dir&&
    (/\.(mp4|mp4v|mov|qt|m4v|avi|mkv|wmv|flv|mp[e]?g|mpe|m2v|3gp|3g2|3gpp|ts|mts|m2ts|ogv|asf|vob|rmvb|rm|f4v|divx|hevc|av1|h264|h265|mxf|mjpg|mjpeg|wm|amv|y4m|ivf|dv)$/i.test(e.path)||
      kind!=='voice'&&/\.webm$/i.test(e.path)))
}
function nonceKey(){return b64(sodium.randombytes_buf(32))}
function pieceSize(m:Manifest,i:number){return Math.min(chunkSize,m.size-i*chunkSize)}
function sameManifest(a:Manifest,b:Manifest){
  return a.id===b.id&&a.key===b.key&&a.name===b.name&&a.size===b.size&&a.entries.length===b.entries.length&&
    a.entries.every((e,i)=>{const r=b.entries[i];return e.path===r.path&&e.dir===r.dir&&e.size===r.size&&e.sha256===r.sha256})
}
function checkTransfer(t:Transfer,m:Manifest,from:string,to:string){
  if(t.id!==m.id || t.size!==m.size || t.chunk_size!==chunkSize||t.chunks!==Math.ceil(m.size/chunkSize)||
     !['uploading','committed','deleted'].includes(t.state)||
     t.from!==from||t.to!==to||!Array.isArray(t.received)||t.received.some(i=>!Number.isInteger(i)||i<0||i>=t.chunks))throw Error('附件归档与会话不匹配')
}
function active(j:Job,api:Api){
  if(j.stop||api.signal.aborted||!api.signedIn)throw new DOMException('已暂停','AbortError')
  if(j.offer&&ended(j.offer))throw Error('文件已取消、拒绝或删除')
}
const connectionFailed=(e:unknown)=>e instanceof ChannelUnavailable||e instanceof ServiceError&&e.status>=500||
  e instanceof TypeError||e instanceof DOMException&&e.name==='TimeoutError'
function pendingJob(m:Manifest,peer:string,mode:Mode):Job{
  return {id:m.id,name:m.name,size:m.size,done:0,peer,mode,phase:'preparing',reason:'',stop:false}
}

export class Files {
  jobs=new Map<string,Job>()
  // Local sender originals are short-lived, bounded, and never written to a browser database.
  private sentPhotos=new Map<string,Blob>()
  private async attachPhoto(job:Job,manifest:Manifest,file:Blob){
    const thumb=await makeThumb(file)
    active(job,this.api)
    if(!thumb)return
    manifest.thumb=thumb
    this.sentPhotos.set(job.id,file)
    let total=0
    for(const photo of this.sentPhotos.values())total+=photo.size
    for(const [id,photo] of this.sentPhotos){
      if(total<=64*1024*1024&&this.sentPhotos.size<=16)break
      this.sentPhotos.delete(id)
      total-=photo.size
    }
  }
  localCopy(m:Manifest){
    const job=this.jobs.get(m.id)
    if(job?.task&&sameManifest(job.task.manifest,m)){
      const file=job.output??this.sentPhotos.get(m.id)
      if(file)return {job,file}
    }
  }
  thumbnail(m:Manifest){
    const job=this.jobs.get(m.id)
    if(job?.output&&job.localThumb&&job.task&&sameManifest(job.task.manifest,m))return job.localThumb
    return safeThumb(m.thumb)
  }
  readonly direct:Direct
  readonly offers:Offers
  private watching=new Set<string>()
  private dirty=new Set<string>()
  private watchStart=0
  private viewStart=0
  private archive:Archive
  private cache:Cache
  private queue=Promise.resolve()
  onUpdate=(_job:Job)=>{}
  onQuota=(_job:Job)=>{}
  onSent=(_message:Message)=>{}
  onOffer=(_o:Offer)=>{}
  visibleOffers=():string[]=>[]
  constructor(private api:Api,private drive:Drive,lookup:(id:string)=>Device|undefined,private history:History){
    this.direct=new Direct(api,lookup)
    this.offers=new Offers(api)
    this.offers.onChange=o=>{
      const j=this.jobs.get(o.id)
      if(j?.task?.offer&&j.task.message.id===o.message_id){
        const lostConsent=j.mode==='down'&&j.offer?.accepted&&!o.accepted&&!o.delivered
        j.offer=o
        if(ended(o)){
          j.stop=true
          this.archive.cancel(o.id);this.direct.forget(o.id)
          if(!j.running&&!j.output)this.finishOffer(j)
        }else if(lostConsent&&j.accepting){
          this.pause(j)
        }else if(j.mode==='up'){
          if(o.stage==='waiting'||o.stage==='accepted')this.share(j)
          else this.direct.forget(o.id)
        }
        this.onUpdate(j)
      }
      this.onOffer(o)
    }
    this.archive=new Archive(api)
    this.cache=new Cache(api.me.device.id,api.identity)
    const timer=setInterval(()=>this.tick(),10000)
    api.signal.addEventListener('abort',()=>{clearInterval(timer);this.sentPhotos.clear()},{once:true})
  }
  async restore(){
    const tasks=await this.cache.list<Pending>('jobs')
    const check:Job[]=[]
    for(const task of tasks){
      validate(task.manifest,task.kind)
      const job=pendingJob(task.manifest,task.peer,task.mode)
      if(this.jobs.has(job.id))continue
      job.task=task
      job.phase='paused'
      job.stage=task.stage
      job.archived=task.archived
      job.confirmed=task.published
      if(task.offer&&task.published&&!task.paused&&task.mode==='up'&&this.offers.enabled)job.phase='offered'
      if(job.archived||task.stage==='committing')job.done=job.size
      this.jobs.set(job.id,job)
      this.onUpdate(job)
      // A lost POST response can predate the latest page of messages. Older
      // pending records did not carry a stage. Never send on app startup.
      if(task.offer){
        if(this.offers.enabled)void this.refreshOffer(job.id)
      }else if(task.mode==='up'&&task.peer!==this.api.me.device.id&&
          (!task.stage||task.stage==='sending'||task.stage==='committing'))check.push(job)
    }
    void this.reconcile(check)
  }
  private async reconcile(jobs:Job[]){
    for(const j of jobs){
      if(this.api.signal.aborted)return
      if(this.jobs.get(j.id)!==j||j.running||j.confirmed)continue
      try{
        const task=j.task!
        if(task.stage!=='sending'){
          const t=await this.api.get<Transfer>('/transfers/'+j.id)
          if(this.jobs.get(j.id)!==j||j.running||j.confirmed)continue
          checkTransfer(t,task.manifest,this.api.me.device.id,j.peer)
          if(t.state==='committed'){
            j.archived=true;j.done=j.size
            this.onUpdate(j)
          }
          if(t.message_id!==task.message.id)continue
        }
        const msg=await this.findMessage(task.message.id)
        if(this.jobs.get(j.id)===j&&!j.running)this.confirm(msg)
      }catch{/* Leave the task available for a manual retry. */}
    }
  }
  private findMessage(id:string){
    return this.api.get<Message>('/messages/'+id+(this.history.ready?'?history=1':''))
  }
  // Called by the ACK, the event feed, and the read-only restoration check.
  // A transfer number alone is never proof that its message was delivered.
  confirm(sent:Message){
    const j=sent.transfer_id&&this.jobs.get(sent.transfer_id)
    if(!j||j.mode!=='up'||!j.task||j.peer===this.api.me.device.id)return false
    const msg=j.task.message
    if(sent.id!==msg.id||sent.from!==this.api.me.device.id||sent.to!==j.peer||msg.to!==j.peer||
       msg.transfer_id!==j.id||!Number.isSafeInteger(sent.seq)||sent.seq<=0)return false
    if(!sent.retracted&&sent.body!==msg.body){
      const d=this.history.devices().get(j.peer)
      if(!d||!sent.history||sent.history.from!==this.api.me.device.id||sent.history.to!==j.peer)return false
      const b=this.history.decode(d,sent).data
      if(!b?.attachment||b.kind!==j.task.kind||!sameManifest(b.attachment,j.task.manifest))return false
    }
    if(j.task.offer){
      if(!sent.retracted){
        j.confirmed=j.task.published=true
        if(sent.offer){
          this.offers.observe(sent.offer,{id:msg.id,to:msg.to,from:sent.from,attachment:j.task.manifest,kind:j.task.kind,v:1,text:''})
          j.offer=this.offers.state(j.id)
        }
        this.share(j)
      }else this.withdraw(j.id)
      return true
    }
    if(!j.confirmed){
      j.archived=j.confirmed=true
      j.done=j.size;j.inFlight=0;j.reason='';j.phase='done'
      if(!sent.retracted&&j.snapshot)
        this.direct.remember(j.peer,msg.id,j.task.manifest,j.snapshot.file,j.snapshot.hashes)
      j.snapshot=undefined
      if(!j.running){
        void this.clearLocal(j.id)
        this.onUpdate(j)
      }
    }
    return true
  }
  private async clearLocal(id:string){
    // Both deletions start together before a later download can reuse the ID.
    // A local cleanup error must not turn an acknowledged send into a retry.
    await Promise.allSettled([this.cache.remove('jobs',id),this.cache.trim(id)])
  }
  // Only ciphertext and encrypted manifests are persisted. At most one chunk is on the wire.
  private schedule(job:Job,run:()=>Promise<void>){
    if(job.running)return job.running
    this.jobs.set(job.id,job)
    job.phase='waiting';job.reason='';job.stop=false;job.quota=false;job.retry=undefined
    job.running=this.queue.then(async()=>{
      if(job.confirmed&&!job.task?.offer)return
      active(job,this.api)
      await run()
      if(job.phase!=='offered'){
        job.phase='done';job.done=job.size
      }
    }).catch(async e=>{
      if(job.confirmed&&!job.task?.offer)return
      if(job.offer&&ended(job.offer))return this.finishOffer(job)
      job.phase=job.stop?'paused':'failed'
      job.reason=job.stop?'':friendly(e)
      if(job.task?.offer){
        const retryCloud=job.mode==='up'?job.confirmed:job.accepting&&job.offer?.stage==='cloud'
        if(!job.stop&&connectionFailed(e)&&retryCloud&&(job.attempts??0)<4&&job.stage!=='offering'){
          job.phase='queued'
          job.attempts=(job.attempts??0)+1
          job.retryAt=Date.now()+5000*2**job.attempts
        }else{
          if(job.mode==='down')job.accepting=false
          job.task.paused=true
          this.direct.forget(job.id)
        }
        await this.cache.set('jobs',job.id,job.task).catch(()=>{})
        return
      }
      if(!job.stop&&e instanceof ServiceError&&e.code==='quota_exceeded'){
        // A preflight failure has no persistent state. Keep only the original
        // File handles in memory so cleanup + retry works without reselecting.
        job.quota=true
        if(!job.task)job.retry=run
        this.onQuota(job)
      }else if(!job.task){
        await this.cache.trim(job.id).catch(()=>{})
        job.reason='请重新选择原件 · '+friendly(e);job.phase='failed'
      }
    }).finally(async()=>{
      this.direct.stop(job.id)
      if(job.confirmed&&!job.task?.offer)await this.clearLocal(job.id)
      job.inFlight=0;job.running=undefined;this.onUpdate(job)
      if(job.phase==='offered'&&job.offer?.stage==='cloud'&&!job.stop)void this.refreshOffer(job.id)
    })
    this.queue=job.running
    this.onUpdate(job)
    return job.running
  }
  private async checkSpace(j:Job){
    const user=this.api.me.user
    // Keep small sends at one round trip. PaCore always performs the final
    // atomic reservation even if an optional capacity probe is unavailable.
    const free=user.available_bytes??Math.max(0,user.quota_bytes-user.used_bytes)
    if(!j.size||j.size<Math.min(chunkSize,free/2))return
    const page=await this.drive.page('all',0,1).catch(e=>{
      if(e instanceof ServiceError&&e.status<500)throw e
      return undefined
    })
    active(j,this.api)
    if(!page)return
    if(j.size>page.quota_bytes)throw Error('文件超过账号总配额，请拆分文件或调整配额')
    if(j.size>page.available_bytes)
      throw new ServiceError(409,'quota_exceeded','需要 '+humanSize(j.size)+'，云盘可用 '+humanSize(page.available_bytes))
  }
  private checkDownload(m:Manifest,kind:Kind){
    if(kind==='folder' && m.size>=0xf0000000)
      throw Error('此文件夹超出网页 ZIP 容量，请用桌面端保存')
  }
  upload(peer:Device,files:File[],folder=false,voice=false){
    if(!files.length)throw Error('请选择文件')
    if(!folder&&files.length!==1)throw Error('请逐个归档文件')
    this.api.identity.pin(peer)
    const name=folder?files[0].webkitRelativePath.split('/')[0]:files[0].name
    const kind=folder?'folder':voice?'voice':fileKind(name)
    const m:Manifest={name,id:uuid(),size:files.reduce((sum,f)=>sum+f.size,0),entries:[],key:nonceKey()}
    if(!safeName(name)||files.length>10000)throw Error('文件名不兼容或条目超过 10000 个')
    if(!Number.isSafeInteger(m.size)||m.size>50000000000)throw Error('文件过大，请拆分后再试')
    if(peer.id===this.api.me.device.id&&!this.drive.ready)throw Error('请先等待云盘密钥同步')
    const j=pendingJob(m,peer.id,'up')
    return this.schedule(j,async()=>{
      const offer=peer.id!==this.api.me.device.id&&this.offers.enabled
      if(!offer)await this.checkSpace(j)
      j.phase='preparing';j.stage='preparing';this.onUpdate(j)
      const dirs=new Set<string>()
      const hashes:string[]=[]
      const photo:Blob[]|undefined=peer.id!==this.api.me.device.id&&kind==='image'&&m.size<=photoLimit?[]:undefined
      const canServe=!offer&&peer.id!==this.api.me.device.id&&typeof RTCPeerConnection==='function'&&m.size>0
      let block=new Uint8Array(Math.min(chunkSize,m.size)),fill=0,index=0,prepared=0
      for(const f of files){
        active(j,this.api)
        const path=folder?f.webkitRelativePath:f.name
        const parts=path.split('/')
        if(!parts.every(safeName)||parts[0]!==name||parts.length>97)throw Error('有不支持的文件路径')
        for(let n=1;n<parts.length;n++){
          const parent=parts.slice(0,n).join('/')
          if(!dirs.has(parent)){m.entries.push({path:parent,dir:true,size:0,sha256:''});dirs.add(parent)}
        }
        const hash=sha256.create()
        for(let offset=0;offset<f.size;){
          active(j,this.api)
          const count=Math.min(block.length-fill,f.size-offset)
          const bytes=new Uint8Array(await f.slice(offset,offset+count).arrayBuffer())
          if(bytes.length!==count || !count)throw Error('原文件读取不完整')
          hash.update(bytes);block.set(bytes,fill)
          photo?.push(new Blob([bytes]))
          fill+=count;offset+=count;prepared+=count
          if(fill===block.length){
            if(canServe)hashes.push(await pieceDigest(block))
            active(j,this.api)
            await this.cache.piece(m.id,index,chunkEncode(m.id,index,m.key,block))
            index++;fill=0
            block=new Uint8Array(Math.min(chunkSize,m.size-prepared))
            j.done=prepared;this.onUpdate(j)
          }
        }
        m.entries.push({path,size:f.size,dir:false,sha256:sodium.to_hex(hash.digest())})
      }
      if(prepared!==m.size||fill!==0)throw Error('文件大小发生改变')
      if(photo)await this.attachPhoto(j,m,new Blob(photo,{type:mime(kind,name)}))
      await this.prepare(j,peer,m,kind,files.some(f=>/^video\//i.test(f.type)),offer)
      if(canServe)j.snapshot={file:files.length===1?files[0]:new Blob(files),hashes}
      await this.run(j)
    })
  }
  private async prepare(j:Job,peer:Device,m:Manifest,kind:Kind,video=false,offer=false){
    validate(m,kind)
    const id=uuid(),to=peer.id
    const body:Body={v:1,id,to,from:this.api.me.device.id,kind,text:'',attachment:m}
    const message={id,to,body:this.api.identity.seal(peer,body),transfer_id:m.id}
    if(message.body.length>8300000)throw Error('文件夹清单过大，请拆分文件夹')
    const task:Pending={peer:to,manifest:m,mode:'up',kind,message,video,stage:'connecting',entry:this.drive.ready?this.drive.pack(kind,m):undefined}
    if(offer){task.offer=true;task.stage='offering';task.publicKey=peer.public_key}
    await this.cache.set('jobs',m.id,task)
    j.task=task
  }
  driveDownload(item:DriveItem,d:DriveDetail){
    const m=d.attachment
    validate(m,d.kind)
    this.checkDownload(m,d.kind)
    if(m.size!==item.size||m.id!==item.id||d.id!==item.id)throw Error('云盘清单与归档不一致')
    const previous=this.jobs.get(m.id)
    if(previous?.running)return previous.running
    const job=pendingJob(m,this.api.me.device.id,'down')
    job.task={mode:'down',peer:job.peer,manifest:m,kind:d.kind,driveItem:item,message:{id:m.id,to:item.to,body:'',transfer_id:m.id}}
    return this.schedule(job,async()=>{
      await this.cache.set('jobs',m.id,job.task)
      await this.run(job)
    })
  }
  receive(peer:Device,b:Body){
    const m=b.attachment!
    validate(m,b.kind)
    this.checkDownload(m,b.kind)
    this.history.checkAttachment(peer,b)
    const old=this.jobs.get(m.id)
    if(old?.mode==='up'&&old.task?.offer&&old.phase!=='done')throw Error('请在传输记录中管理这份邀请')
    if(old?.running)return old.running
    if(old?.mode==='down'&&!old.output&&old.peer===peer.id&&old.task?.message.id===b.id&&sameManifest(old.task.manifest,m))
      return this.resume(old)
    const job=pendingJob(m,peer.id,'down')
    job.task={mode:'down',peer:peer.id,manifest:m,kind:b.kind,from:b.from,publicKey:peer.public_key,message:{id:b.id,to:b.to,body:'',transfer_id:m.id}}
    job.offer=this.offers.state(m.id)
    if(job.offer)job.task.offer=true
    job.accepting=true
    return this.schedule(job,async()=>{
      await this.cache.set('jobs',m.id,job.task)
      await this.run(job)
    })
  }
  forward(peer:Device,source:Device,body:Body){
    const original=body.attachment!
    validate(original,body.kind)
    const m:Manifest={...original,id:uuid(),key:nonceKey()}
    // Re-generate a preview from the verified forwarded bytes. Never replay
    // untrusted display metadata supplied by the original sender.
    delete m.thumb
    this.api.identity.pin(peer)
    const job=pendingJob(m,peer.id,'up')
    return this.schedule(job,async()=>{
      if(!this.offers.enabled)await this.checkSpace(job)
      job.phase='preparing';job.stage='preparing';this.onUpdate(job)
      const t=await this.api.get<Transfer>('/transfers/'+original.id)
      this.history.checkAttachment(source,body)
      checkTransfer(t,original,body.from,body.to)
      if(t.state!=='committed')throw Error('原件已不可用')
      for(let i=0;i<t.chunks;i++){
        active(job,this.api)
        const data=await this.archive.request(original.id,i,pieceSize(original,i)+40)
        const plain=chunkDecode(original.id,i,original.key,data)
        await this.cache.piece(m.id,i,chunkEncode(m.id,i,m.key,plain))
        job.done+=plain.length;this.onUpdate(job)
      }
      const image=body.kind==='image'&&peer.id!==this.api.me.device.id&&m.size<=photoLimit
      const verified=await this.assemble(m,body.kind,job,!image)
      if(image)await this.attachPhoto(job,m,verified)
      await this.prepare(job,peer,m,body.kind,false,this.offers.enabled)
      await this.run(job)
    })
  }
  pause(job:Job){
    if(job.task&&(job.running||job.phase==='offered'||job.phase==='queued')){
      job.stop=true
      this.archive.cancel(job.id)
      if(job.task.offer){
        job.task.paused=true;job.accepting=false
        this.direct.forget(job.id)
        if(!job.running)job.phase='paused'
        void this.cache.set('jobs',job.id,job.task).catch(()=>{})
      }else this.direct.stop(job.id)
      this.onUpdate(job)
    }
  }
  resume(job:Job){
    if(this.jobs.get(job.id)!==job||job.running||job.confirmed&&!job.task?.offer||job.phase==='done')return
    job.attempts=0
    if(job.mode==='down')job.accepting=true
    if(job.retry)return this.schedule(job,job.retry)
    if(job.task)return this.schedule(job,()=>this.run(job))
  }
  async forget(job:Job,discardReservation=false){
    if(this.jobs.get(job.id)!==job)return
    job.stop=true
    this.archive.cancel(job.id)
    this.direct.forget(job.id)
    await job.running
    if(job.mode==='up'&&discardReservation&&job.task&&job.phase!=='done'){
      try{
        const o=job.task.offer?await this.offers.require(this.binding(job)):undefined
        if(o&&!ended(o)&&o.stage!=='cloud'&&o.stage!=='uploading'){
          await this.offers.require(o,'cancel')
        }else if(!o||o.stage==='uploading'){
          const t=await this.api.get<Transfer>('/transfers/'+job.id)
          checkTransfer(t,job.task.manifest,this.api.me.device.id,job.peer)
          // Only a reservation may be released here. A committed file could
          // already be referenced by a message whose response was lost.
          if(t.state==='uploading')await this.api.remove('/transfers/'+job.id)
        }
      }catch(e){if(!(e instanceof ServiceError&&e.status===404))throw e}
    }
    await this.cache.trim(job.id)
    await this.cache.remove('jobs',job.id)
    job.output=undefined;job.retry=undefined;job.snapshot=undefined;job.localThumb=undefined
    this.sentPhotos.delete(job.id)
    this.jobs.delete(job.id)
    this.onUpdate(job)
  }
  withdraw(id:string){
    this.sentPhotos.delete(id)
    this.direct.forget(id)
    const j=this.jobs.get(id)
    if(j?.mode==='down'||j?.task?.offer)void this.forget(j).catch(()=>{})
  }
  checkDevices(devices:Map<string,Device>){
    this.direct.validate()
    for(const j of this.jobs.values()){
      const t=j.task
      if(!t?.offer||!t.publicKey||j.stop||j.phase==='done')continue
      const d=devices.get(t.peer)
      if(!d||d.status!=='active'||d.public_key!==t.publicKey)this.pause(j)
    }
  }
  async decline(b:Body){
    const r=bodyBinding(b)
    if(r.to!==this.api.me.device.id)throw Error('请在原接收设备处理邀请')
    const o=await this.offers.require(r)
    if(o.stage!=='waiting'&&o.stage!=='accepted')throw Error('接收邀请已变更')
    await this.offers.require(r,'decline')
  }
  private binding(j:Job):OfferBinding{
    const t=j.task!
    return {id:j.id,message_id:t.message.id,from:t.from??this.api.me.device.id,to:t.message.to,size:j.size}
  }
  private share(j:Job){
    const t=j.task!
    if(!t.offer||!t.publicKey||!j.confirmed||j.mode!=='up'||j.stop||t.paused||
      j.phase==='paused'||j.phase==='failed'||j.phase==='done')return
    this.direct.offer(j.peer,t.message.id,t.manifest,t.publicKey,i=>this.cache.piece(j.id,i),
      ()=>!j.stop&&!t.paused&&this.jobs.get(j.id)===j&&!!j.confirmed&&
        (!j.offer||j.offer.stage==='waiting'||readyForDirect(j.offer)))
  }
  private finishOffer(j:Job){
    this.direct.forget(j.id)
    j.phase='done';j.stop=false;j.reason=''
    void this.clearLocal(j.id)
  }
  private tick(){
    if(!this.api.signedIn||!this.offers.enabled)return
    // Sibling devices don't receive per-file consent events. Only check the
    // unfinished cards actually visible in the open conversation.
    if(!document.hidden){
      const visible=this.visibleOffers().filter(id=>{
        const o=this.offers.state(id)
        return o&&!ended(o)&&o.stage!=='cloud'&&!this.jobs.has(id)&&!(o.delivered&&!o.can_cloud)
      })
      for(let n=0;n<Math.min(visible.length,6);n++){
        this.viewStart%=visible.length
        void this.refreshOffer(visible[this.viewStart++])
      }
    }
    const jobs=[...this.jobs.values()].filter(j=>j.task?.offer&&!j.running&&!j.stop&&
      (j.phase==='offered'||j.phase==='queued'&&Date.now()>=(j.retryAt??0)))
    if(!jobs.length)return
    // Only active offers are probed. Never walk the conversation archive.
    for(let n=0;n<Math.min(jobs.length,12);n++){
      this.watchStart%=jobs.length
      void this.refreshOffer(jobs[this.watchStart++].id)
    }
  }
  async refreshOffer(id:string){
    const j=this.jobs.get(id)
    const r=j?.task?.offer?this.binding(j):this.offers.state(id)
    if(!this.offers.enabled||!r)return
    if(this.watching.has(id)){this.dirty.add(id);return}
    this.watching.add(id)
    try{
      const o=await this.offers.require(r)
      if(!j||!j.task?.offer||j.running||this.jobs.get(id)!==j||j.stop||ended(o))return
      j.offer=o
      if(j.mode==='up'){
        if(!j.confirmed){
          const msg=await this.findMessage(r.message_id)
          if(!this.confirm(msg))throw Error('邀请回执不匹配')
          this.onSent(msg)
        }
        if(j.phase==='offered'||j.phase==='queued'&&Date.now()>=(j.retryAt??0)){
          if(o.stage==='waiting'||o.stage==='accepted')this.share(j)
          if(this.needsArchive(o)||o.stage==='received')void this.schedule(j,()=>this.run(j))
        }
      }else if((j.phase==='offered'||j.phase==='queued'&&Date.now()>=(j.retryAt??0))&&j.accepting&&o.stage==='cloud'){
        void this.schedule(j,()=>this.run(j))
      }
      this.onUpdate(j)
    }catch(e){
      if(j?.task?.offer&&!j.running&&j.phase==='offered'&&e instanceof ServiceError&&e.status<500){
        j.stop=true;j.task.paused=true;j.phase='failed';j.reason=friendly(e)
        this.direct.forget(id)
        void this.cache.set('jobs',id,j.task).catch(()=>{})
        this.onUpdate(j)
      }
    }finally{
      this.watching.delete(id)
      if(this.dirty.delete(id)&&this.api.signedIn)void this.refreshOffer(id)
    }
  }
  private needsArchive(o:Offer){
    return o.stage==='cloud_requested'||o.stage==='uploading'||o.stage==='cloud'||
      o.can_cloud&&(o.stage==='received'||!o.peer_online)
  }
  sendNow(j:Job){
    if(this.jobs.get(j.id)!==j||!j.task?.offer||j.mode!=='up'||!j.confirmed||!j.offer||
       !canSendNow(j.offer)||j.running||j.phase==='done')return
    j.attempts=0
    return this.schedule(j,()=>this.run(j,true))
  }
  private async wait(j:Job){
    active(j,this.api)
    j.phase='offered';j.stage=j.task!.stage='offered';j.inFlight=0;j.done=0
    await this.cache.set('jobs',j.id,j.task)
    active(j,this.api)
    this.onUpdate(j)
  }
  private async publish(j:Job){
    const task=j.task!,r=this.binding(j)
    const d=this.history.devices().get(j.peer)
    if(!d||d.status!=='active'||d.public_key!==task.publicKey)throw Error('接收设备已变更，未继续发送')
    if(!j.confirmed){
      j.stage='offering';j.done=0;this.onUpdate(j)
      let sent:Message|undefined
      // On manual resume, verify an ambiguous reply by its original message
      // and transfer IDs before considering the exact same idempotent POST.
      if(task.stage!=='offering'){
        sent=await this.findMessage(task.message.id).catch(e=>{
          if(!(e instanceof ServiceError&&e.status===404))throw e
          return undefined
        })
      }
      if(!sent){
        task.stage='sending'
        await this.cache.set('jobs',j.id,task)
        active(j,this.api)
        try{
          sent=await this.api.post<Message>('/messages',this.history.outgoing({...task.message,offer_size:j.size,offer_direct:true}))
        }catch(e){
          if(e instanceof ServiceError&&e.status<500||j.stop||this.api.signal.aborted)throw e
          sent=await this.findMessage(task.message.id).catch(()=>undefined)
          if(!sent)throw e
        }
      }
      if(!this.confirm(sent)||sent.retracted)throw Error('文件邀请回执不匹配')
      this.onSent(sent)
      await this.cache.set('jobs',j.id,task)
    }
    active(j,this.api)
    j.offer=await this.offers.require(r)
    this.share(j)
    return j.offer
  }
  private async checkpoint(j:Job,stage:'committing'|'sending'){
    active(j,this.api)
    const task=j.task!
    j.stage=task.stage=stage
    task.archived=j.archived
    this.onUpdate(j)
    await this.cache.set('jobs',j.id,task)
    active(j,this.api)
  }
  private async block(j:Job,index:number,size:number,put?:Uint8Array){
    active(j,this.api)
    j.route='archive'
    const t=j.task!
    const eligible=index===0&&j.size>0&&j.size<=this.api.smallFileLimit&&t.manifest.size===j.size&&size===j.size+40&&
      !t.video&&!hasVideo(t.manifest,t.kind)
    if(this.archive.needsChannel){
      j.stage='connecting'
      this.onUpdate(j)
    }
    try{
      return await this.archive.request(j.id,index,size,put,bytes=>{
        active(j,this.api)
        if(!bytes&&j.stage==='connecting')return
        if(j.stage==='transferring'&&j.inFlight===bytes)return
        j.stage='transferring';j.inFlight=bytes
        this.onUpdate(j)
      },eligible?{size:j.size,onStart:()=>{
        active(j,this.api)
        if(!j.running||this.jobs.get(j.id)!==j)throw new DOMException('已暂停','AbortError')
        j.route='small';j.stage='connecting';j.inFlight=0;this.onUpdate(j)
      }}:undefined)
    }finally{j.inFlight=0}
  }
  private async send(j:Job,t:Transfer){
    const {message}=j.task!
    if(t.message_id&&t.message_id!==message.id)throw Error('归档关联的消息不匹配，已停止发送')
    await this.checkpoint(j,'sending')
    if(j.confirmed)return
    let sent:Message
    if(t.message_id){
      sent=await this.findMessage(message.id)
    }else{
      try{sent=await this.api.post<Message>('/messages',this.history.outgoing(message))}
      catch(e){
        if(j.confirmed)return
        if(e instanceof ServiceError&&e.status<500||j.stop||this.api.signal.aborted)throw e
        // The write may have succeeded. Verify its original UUID once, never
        // automatically POST again or create a second message for this file.
        const found=await this.findMessage(message.id).catch(()=>undefined)
        if(!found)throw e
        sent=found
      }
    }
    if(!this.confirm(sent))throw Error('文件消息回执不匹配，请核对会话')
    this.onSent(sent)
  }
  private async requestCloud(j:Job,o:Offer){
    active(j,this.api)
    if(!o.can_cloud)return o
    try{return await this.offers.require(o,'cloud')}
    catch(e){
      if(!(e instanceof ServiceError&&e.status===409))throw e
      return this.offers.require(o)
    }
  }
  private async receiveOffer(j:Job){
    const t=j.task!,me=this.api.me.device.id
    if(!j.accepting)throw Error('请点击接收文件')
    const r=this.binding(j)
    const state=await this.offers.query(r,undefined,!t.offer)
    if(!state)return
    t.offer=true;j.offer=state
    if(ended(state))throw Error('文件已不可用')
    if(state.to!==me){
      if(state.stage!=='cloud')throw Error('请在原接收设备处理邀请，或等待云端副本')
      return state
    }
    const d=this.history.devices().get(j.peer)
    if(!d||d.id!==state.from||d.status!=='active'||t.publicKey&&d.public_key!==t.publicKey)
      throw Error('发送设备已变更，请重新核对')
    active(j,this.api)
    // Only a local click arms this flag, never a server event or restored
    // accepted bit. A cloud download grants no P2P session.
    if(!state.accepted)j.offer=await this.offers.require(state,'accept')
    return j.offer
  }
  private async directUnavailable(j:Job){
    active(j,this.api)
    const current=await this.offers.require(this.binding(j))
    if(current.stage==='accepted'&&!readyForDirect(current)||current.stage==='waiting'||ended(current))
      throw Error('接收授权已变更，请重新接收')
    const o=readyForDirect(current)?await this.requestCloud(j,current):current
    active(j,this.api)
    if(o.stage!=='cloud'&&o.stage!=='cloud_requested'&&o.stage!=='uploading')
      throw Error(o.can_cloud?'未能建立设备直连，请重试':'云盘空间不足，仅支持直连。请在双方在线时重试')
    this.direct.stop(j.id)
    await this.wait(j)
  }
  private async run(j:Job,immediate=false){
    const task=j.task!
    const {manifest:m,mode,peer,message,kind}=task
    const me=this.api.me.device.id
    if(mode==='down')this.checkDownload(m,kind)
    if(j.stage==='preparing'||mode==='down')j.done=0
    j.phase='busy';j.stage=task.stage??'connecting';j.inFlight=0;j.route=undefined
    this.onUpdate(j)
    active(j,this.api)
    const path='/transfers/'+m.id
    let scoped=false
    if(task.offer&&!this.offers.enabled)throw Error('当前服务不支持文件邀请，请检查服务版本')
    if(task.offer&&task.paused){
      task.paused=false
      await this.cache.set('jobs',m.id,task)
      active(j,this.api)
    }
    if(mode==='up'&&task.offer){
      let o=await this.publish(j)
      active(j,this.api)
      if(o.stage==='received'&&!o.can_cloud)return this.finishOffer(j)
      if(!this.needsArchive(o)&&!(immediate&&canSendNow(o)))return this.wait(j)
      if(o.stage==='waiting'||o.stage==='accepted'||o.stage==='received')o=await this.requestCloud(j,o)
      active(j,this.api)
      if(o.stage==='received'&&!o.can_cloud)return this.finishOffer(j)
      if(!['cloud_requested','cloud','uploading'].includes(o.stage))return this.wait(j)
      this.direct.forget(j.id)
      j.stage='connecting'
    }else if(mode==='down'&&!task.driveItem&&this.offers.enabled){
      const o=await this.receiveOffer(j)
      active(j,this.api)
      if(o&&o.stage!=='cloud'){
        if(readyForDirect(o)&&o.to===me)scoped=true
        else if(o.stage==='cloud_requested'||o.stage==='uploading')return this.wait(j)
        else throw Error('没有可用的云端副本')
      }
    }
    active(j,this.api)
    let t:Transfer
    try{
      t=scoped?{id:m.id,from:peer,to:me,message_id:message.id,size:m.size,chunk_size:chunkSize,chunks:Math.ceil(m.size/chunkSize),
        state:'offered',received:[],created_at:0}
        :mode==='up'&&j.offer?.stage!=='cloud'
          ?await this.api.post<Transfer>('/transfers',{id:m.id,to:peer,size:m.size})
          :await this.api.get<Transfer>(path)
    }catch(e){
      if(mode==='up'&&task.offer&&e instanceof ServiceError&&e.code==='quota_exceeded'){
        const o=await this.offers.require(this.binding(j))
        if(!o.can_cloud){
          if(o.delivered)return this.finishOffer(j)
          this.share(j)
          return this.wait(j)
        }
      }
      throw e
    }
    if(!scoped)checkTransfer(t,m,task.driveItem?.from??task.from??(message.to===me?peer:me),message.to)
    if(task.offer&&t.message_id&&t.message_id!==message.id)throw Error('文件邀请与归档不匹配')
    if(j.confirmed&&!task.offer)return
    if(t.state==='deleted'||mode==='down'&&!scoped&&t.state!=='committed')throw Error('附件尚未归档或已被删除')
    const saved=new Set(t.received)
    let direct=false
    if(mode==='up'){
      j.archived=t.state==='committed'
      j.done=j.archived?m.size:[...saved].reduce((n,i)=>n+pieceSize(m,i),0)
      j.stage=j.archived?'committing':'connecting'
      this.onUpdate(j)
      if(j.archived&&peer!==me&&t.message_id&&!task.offer)return this.send(j,t)
    }else if(scoped&&m.size>0){
      active(j,this.api)
      direct=!!this.direct.begin(peer,m.id,message.id,()=>j.accepting===true&&!j.stop&&this.jobs.get(m.id)===j&&
        j.offer!==undefined&&readyForDirect(j.offer)&&j.offer.to===me&&j.offer.from===peer&&j.offer.message_id===message.id)
      if(!direct)return this.directUnavailable(j)
    }else if(!task.offer&&!task.driveItem&&t.from===peer&&t.to===me&&m.size>0&&t.message_id===message.id){
      active(j,this.api)
      direct=!!this.direct.begin(peer,m.id,message.id)
    }
    for(let i=0;i<t.chunks;i++){
      active(j,this.api)
      const n=pieceSize(m,i)
      if(mode==='up'){
        if(t.state==='committed'||saved.has(i))continue
        const box=await this.cache.piece(m.id,i)
        if(!box||box.length!==n+40)throw Error('本机分块缺失，请取消后重新发送')
        chunkDecode(m.id,i,m.key,box)
        await this.block(j,i,box.length,box)
      }else{
        let cached=await this.cache.piece(m.id,i)
        if(cached){
          try{if(chunkDecode(m.id,i,m.key,cached).length!==n)cached=undefined}
          catch{cached=undefined}
        }
        if(!cached){
          const fromDevice=async(wait:number)=>{
            j.route='device';j.stage='connecting';j.inFlight=0;this.onUpdate(j)
            try{
              return await this.direct.fetch(m,i,n,wait,bytes=>{
                if(!bytes||j.stop)return
                j.inFlight=bytes;j.stage='transferring';this.onUpdate(j)
              })
            }finally{j.inFlight=0}
          }
          let data:Uint8Array|undefined
          try{data=direct?await fromDevice(scoped?12500:this.archive.needsChannel||t.chunks===1?900:0):undefined}
          catch(e){
            // The sender may have explicitly moved this same invitation to
            // the cloud while ICE was pending. A bare rejection never does.
            if(!scoped||!j.offer||!['cloud_requested','uploading','cloud'].includes(j.offer.stage))throw e
            active(j,this.api)
            return this.wait(j)
          }
          active(j,this.api)
          if(!data){
            if(scoped)return this.directUnavailable(j)
            try{data=await this.block(j,i,n+40)}
            catch(e){
              active(j,this.api)
              if(j.route==='small')throw e
              if(!(e instanceof ChannelUnavailable||e instanceof ServiceError&&e.status>=500||
                e instanceof TypeError||e instanceof DOMException&&e.name==='TimeoutError'))throw e
              if(direct)data=await fromDevice(4000)
              if(!data)throw e
              j.directBytes=(j.directBytes??0)+n
            }
            if(chunkDecode(m.id,i,m.key,data).length!==n)throw Error('分块长度错误')
          }else j.directBytes=(j.directBytes??0)+n
          await this.cache.piece(m.id,i,data)
        }
        j.stage='transferring';j.route=undefined
      }
      j.done+=n;j.route=undefined;this.onUpdate(j)
    }
    active(j,this.api)
    if(mode==='up'){
      if(t.state!=='committed'){
        await this.checkpoint(j,'committing')
        t=await this.api.post<Transfer>(path+'/commit')
        checkTransfer(t,m,me,peer)
        if(t.state!=='committed')throw Error('归档尚未确认，请继续传输')
      }
      j.archived=true
      this.onUpdate(j)
      active(j,this.api)
      if(this.drive.ready&&task.entry?.key_id!==this.drive.keyId){
        task.entry=this.drive.pack(kind,m)
      }
      await this.checkpoint(j,'committing')
      if(task.entry)await this.drive.save(m,kind,task.entry)
      if(task.offer){
        const o=await this.offers.require(this.binding(j))
        if(o.stage!=='cloud')throw Error('云端副本尚未确认')
        this.direct.forget(j.id)
        await this.clearLocal(m.id)
        return
      }
      if(peer!==me)return this.send(j,t)
      if(!task.entry)throw Error('等待本机云盘密钥')
    }else{
      j.stage='verifying'
      this.onUpdate(j)
      if(j.task!.driveItem){
        await this.drive.get(m.id)
      }else{
        const envelope=await this.findMessage(message.id)
        const source=envelope.history??envelope
        const endpoint=this.history.devices().get(peer)
        if(!endpoint||envelope.id!==message.id||envelope.retracted||envelope.transfer_id!==m.id||
          source.from!==t.from||source.to!==t.to)throw Error('消息已撤回或附件不可用')
        const body=this.history.decode(endpoint,envelope).data
        if(!body?.attachment||!sameManifest(body.attachment,m))throw Error('附件与会话清单不匹配')
      }
      const output=await this.assemble(m,kind,j)
      active(j,this.api)
      if(kind==='image'&&!j.task!.driveItem&&m.size<=photoLimit){
        j.localThumb=await makeThumb(output)
        active(j,this.api)
      }
      if(j.offer?.to===me&&!j.offer.delivered){
        const o=await this.offers.require(this.binding(j),'received')
        if(!o.delivered)throw Error('接收回执尚未确认')
      }
      active(j,this.api)
      j.output=output;j.accepting=false
    }
    await this.clearLocal(m.id)
  }
  private async assemble(m:Manifest,kind:Kind,job:Job,verifyOnly=false){
    // No unverified file is handed to the OS. ZIP entries are streamed without
    // recompressing already-compressed originals or flattening their paths.
    if(!verifyOnly)this.checkDownload(m,kind)
    let block=new Uint8Array(0),pos=0,index=0
    const output:Blob[]=[]
    let zipComplete=false
    const zip=kind==='folder'&&!verifyOnly?new Zip((err,chunk,done)=>{
      if(err)throw err
      output.push(new Blob([Uint8Array.from(chunk)]))
      if(done)zipComplete=true
    }):undefined
    for(const e of m.entries){
      active(job,this.api)
      const entry=zip?new ZipPassThrough(e.path+(e.dir?'/':'')):undefined
      if(entry)zip!.add(entry)
      const h=sha256.create()
      for(let n=e.size;n>0;){
        active(job,this.api)
        if(pos===block.length){
          const box=await this.cache.piece(m.id,index)
          if(!box||box.length!==pieceSize(m,index)+40)throw Error('缓存不完整，请重新接收')
          block=Uint8Array.from(chunkDecode(m.id,index++,m.key,box));pos=0
        }
        const take=Math.min(block.length-pos,n)
        if(take<=0)throw Error('文件长度不符')
        const data=block.subarray(pos,pos+take)
        h.update(data)
        if(entry)entry.push(data)
        else if(!verifyOnly)output.push(new Blob([data]))
        n-=take;pos+=take
      }
      entry?.push(new Uint8Array(),true)
      if(!e.dir && sodium.to_hex(h.digest())!==e.sha256)throw Error('文件 SHA-256 校验失败，未保存')
    }
    zip?.end()
    if((zip&&!zipComplete)||pos!==block.length||index!==Math.ceil(m.size/chunkSize))throw Error('未完成原件校验')
    return new Blob(output,{type:mime(kind,m.name)})
  }
}




