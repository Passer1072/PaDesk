import sodium from 'libsodium-wrappers-sumo'
import {sha256} from '@noble/hashes/sha2.js'
import {Zip,ZipPassThrough} from 'fflate'
import {Api, friendly, ServiceError} from './api'
import {Drive,type EntryPost,type DriveItem,type DriveDetail} from './drive'
import {Archive} from './rtc'
import {Cache} from './cache'
import {Direct} from './direct'
import {raw,b64,chunkEncode,chunkDecode,pieceDigest} from './keys'
import {humanSize,chunkSize,validId,uuid,utf8,type Body,type Kind,type Manifest,type Device,type Transfer,type Message} from './types'

type Mode='up'|'down'
type Stage='preparing'|'connecting'|'transferring'|'committing'|'sending'|'verifying'
interface Pending {
  manifest:Manifest; peer:string; mode:Mode; kind:Kind
  entry?:EntryPost; driveItem?:DriveItem
  stage?:Stage; archived?:boolean
  message:{id:string; to:string; body:string; transfer_id:string}
}
export interface Job {
  id:string; name:string; mode:Mode; size:number; done:number; peer:string
  phase:'preparing'|'paused'|'busy'|'failed'|'done'|'waiting'; reason:string
  stage?:Stage; archived?:boolean; confirmed?:boolean; inFlight?:number
  directBytes?:number; quota?:boolean
  retry?:()=>Promise<void>
  snapshot?:{file:Blob;hashes:string[]}
  stop:boolean; task?:Pending; output?:Blob; running?:Promise<void>
}

function safeName(part:string){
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
function nonceKey(){return b64(sodium.randombytes_buf(32))}
function pieceSize(m:Manifest,i:number){return Math.min(chunkSize,m.size-i*chunkSize)}
function checkTransfer(t:Transfer,m:Manifest,from:string,to:string){
  if(t.id!==m.id || t.size!==m.size || t.chunk_size!==chunkSize||t.chunks!==Math.ceil(m.size/chunkSize)||
     !['uploading','committed','deleted'].includes(t.state)||
     t.from!==from||t.to!==to||!Array.isArray(t.received)||t.received.some(i=>!Number.isInteger(i)||i<0||i>=t.chunks))throw Error('附件归档与会话不匹配')
}
function active(j:Job,api:Api){
  if(j.stop||api.signal.aborted)throw new DOMException('已暂停','AbortError')
}
function pendingJob(m:Manifest,peer:string,mode:Mode):Job{
  return {id:m.id,name:m.name,size:m.size,done:0,peer,mode,phase:'preparing',reason:'',stop:false}
}

export class Files {
  jobs=new Map<string,Job>()
  readonly direct:Direct
  private archive:Archive
  private cache:Cache
  private queue=Promise.resolve()
  onUpdate=(_job:Job)=>{}
  onQuota=(_job:Job)=>{}
  onSent=(_message:Message)=>{}
  constructor(private api:Api,private drive:Drive,lookup:(id:string)=>Device|undefined){
    this.direct=new Direct(api,lookup)
    this.archive=new Archive(api)
    this.cache=new Cache(api.me.device.id,api.identity)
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
      if(job.archived||task.stage==='committing')job.done=job.size
      this.jobs.set(job.id,job)
      this.onUpdate(job)
      // A lost POST response can predate the latest page of messages. Older
      // pending records did not carry a stage. Never send on app startup.
      if(task.mode==='up'&&task.peer!==this.api.me.device.id&&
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
        const msg=await this.api.get<Message>('/messages/'+task.message.id)
        if(this.jobs.get(j.id)===j&&!j.running)this.confirm(msg)
      }catch{/* Leave the task available for a manual retry. */}
    }
  }
  // Called by the ACK, the event feed, and the read-only restoration check.
  // A transfer number alone is never proof that its message was delivered.
  confirm(sent:Message){
    const j=sent.transfer_id&&this.jobs.get(sent.transfer_id)
    if(!j||j.mode!=='up'||!j.task||j.peer===this.api.me.device.id)return false
    const msg=j.task.message
    if(sent.id!==msg.id||sent.from!==this.api.me.device.id||sent.to!==j.peer||msg.to!==j.peer||
       msg.transfer_id!==j.id||(!sent.retracted&&sent.body!==msg.body)||!Number.isSafeInteger(sent.seq)||sent.seq<=0)return false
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
      if(job.confirmed)return
      active(job,this.api)
      await run()
      job.phase='done';job.done=job.size
    }).catch(async e=>{
      if(job.confirmed)return
      job.phase=job.stop?'paused':'failed'
      job.reason=job.stop?'':friendly(e)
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
      if(job.confirmed)await this.clearLocal(job.id)
      job.inFlight=0;job.running=undefined;this.onUpdate(job)
    })
    this.queue=job.running
    this.onUpdate(job)
    return job.running
  }
  private async checkSpace(j:Job){
    const user=this.api.me.user
    // Keep small sends at one round trip. PaCore always performs the final
    // atomic reservation even if an optional capacity probe is unavailable.
    if(!j.size||j.size<chunkSize&&j.size<user.quota_bytes-user.used_bytes)return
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
      await this.checkSpace(j)
      j.phase='preparing';j.stage='preparing';this.onUpdate(j)
      const dirs=new Set<string>()
      const hashes:string[]=[]
      const canServe=peer.id!==this.api.me.device.id&&!!this.direct.allowed(peer.id)&&m.size>0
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
      await this.prepare(j,peer,m,kind)
      if(canServe)j.snapshot={file:files.length===1?files[0]:new Blob(files),hashes}
      await this.run(j)
    })
  }
  private async prepare(j:Job,peer:Device,m:Manifest,kind:Kind){
    validate(m,kind)
    const id=uuid(),to=peer.id
    const body:Body={v:1,id,to,from:this.api.me.device.id,kind,text:'',attachment:m}
    const message={id,to,body:this.api.identity.seal(peer,body),transfer_id:m.id}
    if(message.body.length>8300000)throw Error('文件夹清单过大，请拆分文件夹')
    const task:Pending={peer:to,manifest:m,mode:'up',kind,message,stage:'connecting',entry:this.drive.ready?this.drive.pack(kind,m):undefined}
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
    const me=this.api.me.device.id
    if(!(b.from===me&&b.to===peer.id||b.to===me&&b.from===peer.id))throw Error('无法确认附件收件人')
    const old=this.jobs.get(m.id)
    if(old?.running)return old.running
    const job=pendingJob(m,peer.id,'down')
    job.task={mode:'down',peer:peer.id,manifest:m,kind:b.kind,message:{id:b.id,to:b.to,body:'',transfer_id:m.id}}
    return this.schedule(job,async()=>{
      await this.cache.set('jobs',m.id,job.task)
      await this.run(job)
    })
  }
  forward(peer:Device,source:Device,body:Body){
    const original=body.attachment!
    validate(original,body.kind)
    const m:Manifest={...original,id:uuid(),key:nonceKey()}
    this.api.identity.pin(peer)
    const job=pendingJob(m,peer.id,'up')
    return this.schedule(job,async()=>{
      await this.checkSpace(job)
      job.phase='preparing';job.stage='preparing';this.onUpdate(job)
      const t=await this.api.get<Transfer>('/transfers/'+original.id)
      if(![body.from,body.to].includes(source.id))throw Error('无法确认附件发送方')
      checkTransfer(t,original,body.from,body.to)
      if(t.state!=='committed')throw Error('原件已不可用')
      for(let i=0;i<t.chunks;i++){
        active(job,this.api)
        const data=await this.archive.request(original.id,i,pieceSize(original,i)+40)
        const plain=chunkDecode(original.id,i,original.key,data)
        await this.cache.piece(m.id,i,chunkEncode(m.id,i,m.key,plain))
        job.done+=plain.length;this.onUpdate(job)
      }
      await this.assemble(m,body.kind,job,true)
      await this.prepare(job,peer,m,body.kind)
      await this.run(job)
    })
  }
  pause(job:Job){
    if(job.task&&job.running){
      job.stop=true
      this.archive.cancel(job.id)
      this.direct.stop(job.id)
      this.onUpdate(job)
    }
  }
  resume(job:Job){
    if(this.jobs.get(job.id)!==job||job.running||job.confirmed||job.phase==='done')return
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
        const t=await this.api.get<Transfer>('/transfers/'+job.id)
        checkTransfer(t,job.task.manifest,this.api.me.device.id,job.peer)
        // Only a reservation may be released here. A committed file could
        // already be referenced by a message whose response was lost.
        if(t.state==='uploading')await this.api.remove('/transfers/'+job.id)
      }catch(e){if(!(e instanceof ServiceError&&e.status===404))throw e}
    }
    await this.cache.trim(job.id)
    await this.cache.remove('jobs',job.id)
    job.output=undefined;job.retry=undefined;job.snapshot=undefined
    this.jobs.delete(job.id)
    this.onUpdate(job)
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
    if(this.archive.needsChannel){
      j.stage='connecting'
      this.onUpdate(j)
    }
    try{
      return await this.archive.request(j.id,index,size,put,bytes=>{
        active(j,this.api)
        if(j.stage==='transferring'&&j.inFlight===bytes)return
        j.stage='transferring';j.inFlight=bytes
        this.onUpdate(j)
      })
    }finally{j.inFlight=0}
  }
  private async send(j:Job,t:Transfer){
    const {message}=j.task!
    if(t.message_id&&t.message_id!==message.id)throw Error('归档关联的消息不匹配，已停止发送')
    await this.checkpoint(j,'sending')
    if(j.confirmed)return
    let sent:Message
    if(t.message_id){
      sent=await this.api.get<Message>('/messages/'+message.id)
    }else{
      try{sent=await this.api.post<Message>('/messages',message)}
      catch(e){
        if(j.confirmed)return
        if(e instanceof ServiceError&&e.status<500||j.stop||this.api.signal.aborted)throw e
        // The write may have succeeded. Verify its original UUID once, never
        // automatically POST again or create a second message for this file.
        const found=await this.api.get<Message>('/messages/'+message.id).catch(()=>undefined)
        if(!found)throw e
        sent=found
      }
    }
    if(!this.confirm(sent))throw Error('文件消息回执不匹配，请核对会话')
    this.onSent(sent)
  }
  private async run(j:Job){
    const task=j.task!
    const {manifest:m,mode,peer,message,kind}=task
    const me=this.api.me.device.id
    if(mode==='down')this.checkDownload(m,kind)
    if(j.stage==='preparing'||mode==='down')j.done=0
    j.phase='busy';j.stage=task.stage??'connecting';j.inFlight=0
    this.onUpdate(j)
    active(j,this.api)
    const path='/transfers/'+m.id
    let t=mode==='up'?await this.api.post<Transfer>('/transfers',{id:m.id,to:peer,size:m.size}):await this.api.get<Transfer>(path)
    checkTransfer(t,m,task.driveItem?.from??(message.to===me?peer:me),message.to)
    if(j.confirmed)return
    if(t.state==='deleted'||mode==='down'&&t.state!=='committed')throw Error('附件尚未归档或已被删除')
    const saved=new Set(t.received)
    if(mode==='up'){
      j.archived=t.state==='committed'
      j.done=j.archived?m.size:[...saved].reduce((n,i)=>n+pieceSize(m,i),0)
      j.stage=j.archived?'committing':'connecting'
      this.onUpdate(j)
      if(j.archived&&peer!==me&&t.message_id)return this.send(j,t)
    }else if(!task.driveItem&&t.from===peer&&t.to===me&&m.size>0&&t.message_id===message.id){
      active(j,this.api)
      this.direct.begin(peer,m.id,message.id)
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
          let data=await this.direct.fetch(m,i,n,this.archive.needsChannel?700:0)
          active(j,this.api)
          if(!data){
            try{data=await this.block(j,i,n+40)}
            catch(e){
              active(j,this.api)
              if(e instanceof ServiceError&&[401,403,404,410].includes(e.status))throw e
              data=await this.direct.fetch(m,i,n,4000)
              if(!data)throw e
              j.directBytes=(j.directBytes??0)+n
            }
            if(chunkDecode(m.id,i,m.key,data).length!==n)throw Error('分块长度错误')
          }else j.directBytes=(j.directBytes??0)+n
          await this.cache.piece(m.id,i,data)
        }
        j.stage='transferring'
      }
      j.done+=n;this.onUpdate(j)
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
      if(!task.entry&&this.drive.ready){
        task.entry=this.drive.pack(kind,m)
      }
      await this.checkpoint(j,'committing')
      if(task.entry)await this.drive.save(m,kind,task.entry)
      if(peer!==me)return this.send(j,t)
      if(!task.entry)throw Error('等待本机云盘密钥')
    }else{
      j.stage='verifying'
      this.onUpdate(j)
      if(j.task!.driveItem){
        await this.drive.get(m.id)
      }else{
        const envelope=await this.api.get<Message>('/messages/'+message.id)
        if(envelope.retracted||envelope.transfer_id!==m.id||envelope.from!==t.from||envelope.to!==t.to)throw Error('消息已撤回或附件不可用')
      }
      j.output=await this.assemble(m,kind,j)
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




