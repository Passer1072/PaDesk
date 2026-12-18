import {type Drive} from './drive'
import {recordOf,type History,type HistoryRecord} from './history'
import {b64,raw} from './keys'
import type {Letter} from './model'
import {utf8,uuid,validId} from './types'

const max=8388608,maxBase64=Math.ceil((max+40)/3)*4
const name='padesk-backup'
type Header={v:1;kind:typeof name;owner:string;key_id:string;id:string}
type Output={write:(text:string)=>Promise<void>;close:()=>Promise<void>;abort:()=>Promise<void>}
type Picker=(options:{suggestedName:string})=>Promise<{createWritable:()=>Promise<Output>}>
type Progress=(count:number,bytes:number)=>void
const invalid=():never=>{throw Error('备份损坏、内容不完整或与本账号不匹配')}
const headerOf=(s:string):Header=>{
  if(s.length>1024)invalid()
  const h=JSON.parse(s)
  if(!h||h.kind!==name||h.v!==1||Object.keys(h).length!==5||!validId(h.owner)||!validId(h.id)||!validId(h.key_id))invalid()
  return h
}

// Splitting chunks at LF rather than decoding the whole file keeps both passes
// bounded. Each encrypted record uses ASCII base64, including required padding.
async function* lines(file:File){
  if(!file.size||!Number.isSafeInteger(file.size))invalid()
  const decoder=new TextDecoder('utf-8',{fatal:true,ignoreBOM:true})
  let tail=''
  for(let start=0;start<file.size;start+=262144){
    const bytes=await file.slice(start,start+262144).arrayBuffer()
    const parts=(tail+decoder.decode(bytes,{stream:true})).split('\n')
    tail=parts.pop()!
    if(tail.length>maxBase64)invalid()
    for(const part of parts){
      if(!part||part.length>maxBase64||part.includes('\r'))invalid()
      yield part
    }
  }
  tail+=decoder.decode()
  if(tail)yield tail
}
function seal(drive:Drive,h:Header,index:number,value:HistoryRecord|{end:true;count:number}){
  const bytes=utf8(JSON.stringify(value))
  if(bytes.length>max){bytes.fill(0);throw Error('单条消息超过 8 MiB，无法导出')}
  try{return b64(drive.backup(h.key_id,h.id,index,true,bytes))+'\n'}
  finally{bytes.fill(0)}
}
function open(drive:Drive,h:Header,index:number,line:string){
  if(!/^[a-zA-Z0-9+/]+={0,2}$/.test(line)||line.length%4)invalid()
  const encrypted=raw(line)
  if(encrypted.length<=40||encrypted.length>max+40)invalid()
  const bytes=drive.backup(h.key_id,h.id,index,false,encrypted)
  try{return JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(bytes))}
  finally{bytes.fill(0)}
}
export class Backup {
  private validated=new WeakSet<File>()
  last?:{bytes:number;count:number}
  constructor(readonly history:History,private drive:Drive,private hidden:Set<string>){}
  private check(){
    if(!this.drive.ready||!this.history.api.signedIn)throw Error('请先解锁本账号的云盘密钥')
  }
  async export(progress:Progress,signal:AbortSignal){
    this.check()
    const h:Header={v:1,kind:name,owner:this.history.api.me.user.id,key_id:this.drive.keyId,id:uuid()}
    const fileName='PaDesk-'+new Date().toISOString().slice(0,10)+'.padesk-backup'
    const picker=(window as Window&{showSaveFilePicker?:Picker}).showSaveFilePicker
    const dest=picker?await (await picker.call(window,{suggestedName:fileName})).createWritable():undefined
    const encrypted:Blob[]=[]
    let count=0,bytes=0,before=0,complete=false
    const write=async(line:string)=>{
      signal.throwIfAborted();this.check()
      if(dest)await dest.write(line)
      else encrypted.push(new Blob([line]))
      bytes+=line.length
    }
    try{
      await write(JSON.stringify(h)+'\n')
      for(;;){
        const page=await this.history.local.page('',before,20)
        if(page.damaged)throw Error('存在损坏的本机记录，已停止导出')
        for(const l of page.entries.reverse()){
          if(this.hidden.has(l.msg.id))continue
          await write(seal(this.drive,h,count,recordOf(l)))
          progress(++count,bytes)
        }
        if(!page.more)break
        before=page.before
      }
      await write(seal(this.drive,h,count,{end:true,count}))
      signal.throwIfAborted()
      if(dest)await dest.close()
      else{
        const a=document.createElement('a')
        const url=URL.createObjectURL(new Blob(encrypted,{type:'application/octet-stream'}))
        a.href=url;a.download=fileName;a.rel='noopener'
        document.body.append(a);a.click();a.remove()
        setTimeout(()=>URL.revokeObjectURL(url),60000)
      }
      complete=true
      return this.last={count,bytes}
    }finally{
      if(dest&&!complete)await dest.abort().catch(()=>{})
      encrypted.length=0
    }
  }
  private async pass(file:File,write:boolean,progress:Progress,signal:AbortSignal){
    let h:Header|undefined,count=0,merged=0,position=0,complete=false
    let pending:Letter[]=[]
    const flush=async()=>{
      if(!pending.length)return
      this.check()
      signal.throwIfAborted()
      merged+=await this.history.local.put(pending,false)
      pending=[]
    }
    for await(const line of lines(file)){
      this.check();signal.throwIfAborted()
      position=Math.min(file.size,position+line.length+1)
      if(complete)invalid()
      if(!h){
        h=headerOf(line)
        if(h.owner!==this.history.api.me.user.id)throw Error('请选择当前账号导出的备份')
        continue
      }
      const item=open(this.drive,h,count,line)
      if(item?.end===true){
        if(item.count!==count||Object.keys(item).length!==2)invalid()
        complete=true
        continue
      }
      if(!item||!Object.hasOwn(item,'message'))invalid()
      const l=this.history.fromRecord(item)
      // No send, upload, read, visibility or device-selection side effects.
      if(write&&!this.hidden.has(l.msg.id)){
        l.localOnly=true
        pending.push(l)
        if(pending.length>=20||line.length>524288)await flush()
      }
      progress(++count,position)
    }
    if(!complete)invalid()
    await flush()
    return {count,merged}
  }
  async validate(file:File,progress:Progress,signal:AbortSignal){
    try{
      const result=await this.pass(file,false,progress,signal)
      this.validated.add(file)
      return result
    }
    catch(e){
      if(e instanceof Error&&e.message.startsWith('请选择当前账号')||signal.aborted)throw e
      return invalid()
    }
  }
  // The File object is an immutable snapshot. Verify all records and the end
  // marker before opening any write transaction, including for empty files.
  async import(file:File,progress:Progress,signal:AbortSignal){
    if(!this.validated.delete(file))await this.validate(file,()=>{},signal)
    return this.pass(file,true,progress,signal)
  }
}
