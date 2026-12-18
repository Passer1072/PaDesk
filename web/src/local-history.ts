import type {Identity} from './keys'
import {digest} from './keys'
import type {Letter} from './model'
import {utf8,validId} from './types'

// This database never owns drafts, attachment data, keys or upload jobs.
// A separate database also lets a pre-0.2.8 tab finish using its v1 outbox.
const dbName='PaDesk-history-v1'
interface RecordRow {scope:string;id:string;peer:string;seq:number;cipher:Uint8Array;terminal:boolean}
export interface LocalUsage {bytes:number;count:number}
let opening:Promise<IDBDatabase>|undefined
function database(){
  if(!opening){
    opening=new Promise<IDBDatabase>((resolve,reject)=>{
      const req=indexedDB.open(dbName,1)
      req.onupgradeneeded=()=>{
        const rows=req.result.createObjectStore('rows',{keyPath:['scope','id']})
        rows.createIndex('thread',['scope','peer','seq'])
        rows.createIndex('order',['scope','seq'])
        req.result.createObjectStore('usage')
      }
      req.onerror=()=>reject(req.error)
      req.onsuccess=()=>{
        const db=req.result
        db.onversionchange=()=>{db.close();opening=undefined}
        resolve(db)
      }
    }).catch(e=>{opening=undefined;throw e})
  }
  return opening
}
async function transaction<T>(mode:IDBTransactionMode,run:(rows:IDBObjectStore,stats:IDBObjectStore)=>()=>T){
  const db=await database()
  return new Promise<T>((resolve,reject)=>{
    const tx=db.transaction(['rows','usage'],mode)
    tx.onabort=()=>reject(tx.error??Error('本机聊天记录暂不可用'))
    try{
      const result=run(tx.objectStore('rows'),tx.objectStore('usage'))
      tx.oncomplete=()=>{try{resolve(result())}catch(e){reject(e)}}
    }catch(e){tx.abort();reject(e)}
  })
}

export class LocalHistory {
  private scope:string
  constructor(private keys:Identity,owner:string,device:string){
    if(!validId(owner)||!validId(device))throw Error('本机身份无效')
    this.scope=digest(utf8('padesk/local-history/v1:'+location.origin+':'+owner+':'+device))
  }
  private aad(r:Pick<RecordRow,'id'|'peer'|'seq'>){return this.scope+':'+r.id+':'+r.peer+':'+r.seq}
  private make(l:Letter){
    if(!validId(l.peer)||!validId(l.msg.id)||!Number.isSafeInteger(l.msg.seq)||l.msg.seq<=0||
       l.invalid||!l.msg.retracted&&!l.data)throw Error('无法保存未验证的聊天记录')
    const row={scope:this.scope,id:l.msg.id,peer:l.peer,seq:l.msg.seq,terminal:l.msg.retracted}
    // Do not cache another full copy of the network ciphertext.
    const local:Letter={peer:l.peer,mine:l.mine,msg:{...l.msg,body:''},original:l.original,localOnly:l.localOnly,
      verifiedOriginal:l.verifiedOriginal,data:l.msg.retracted?undefined:l.data}
    return {...row,cipher:this.keys.localSeal(this.aad(row),local)}
  }
  private open(r:RecordRow){
    const l=this.keys.localOpen<Letter>(this.aad(r),r.cipher)
    if(r.scope!==this.scope||l.msg.id!==r.id||l.peer!==r.peer||l.msg.seq!==r.seq||
        !!l.msg.retracted!==r.terminal||l.mine!==(l.msg.to===r.peer))throw Error('本机聊天记录校验失败')
    return l
  }
  usage(){
    return transaction('readonly',(_,stats)=>{
      const req=stats.get(this.scope)
      return ():LocalUsage=>req.result??{bytes:0,count:0}
    })
  }
  async byId(id:string){
    if(!validId(id))return
    return transaction('readonly',rows=>{
      const req=rows.get([this.scope,id])
      return ()=>req.result?this.open(req.result):undefined
    })
  }
  async many(ids:string[]){
    if(ids.length>100||!ids.every(validId))throw Error('本机读取范围无效')
    return transaction('readonly',rows=>{
      const reads=ids.map(id=>rows.get([this.scope,id]))
      return ()=>{
        const found=new Map<string,Letter>()
        for(const r of reads)if(r.result)try{found.set(r.result.id,this.open(r.result))}catch{/* Fetch a verified copy. */}
        return found
      }
    })
  }
  async page(peer:string,before=0,limit=40){
    if(peer&&!validId(peer)||!Number.isSafeInteger(before)||before<0||!Number.isInteger(limit)||limit<1||limit>100)
      throw Error('无效的本机分页范围')
    const prefix=peer?[this.scope,peer]:[this.scope]
    const result=await transaction('readonly',rows=>{
      const q=IDBKeyRange.bound([...prefix,0],[...prefix,before||Number.MAX_SAFE_INTEGER],true,true)
      const req=rows.index(peer?'thread':'order').openCursor(q,'prev')
      const list:RecordRow[]=[]
      req.onsuccess=()=>{
        const cursor=req.result
        if(cursor){list.push(cursor.value);if(list.length<=limit)cursor.continue()}
      }
      return ()=>list
    })
    const entries:Letter[]=[]
    let damaged=false
    for(const row of result.slice(0,limit))try{entries.push(this.open(row))}catch{damaged=true}
    const sizes=new Map(result.slice(0,limit).map(r=>[r.id,r.cipher.byteLength]))
    return {entries:entries.reverse(),sizes,more:result.length>limit,damaged,before:result[Math.min(limit,result.length)-1]?.seq??0}
  }
  async put(items:Letter[],overwrite=true){
    if(!items.length)return 0
    const records=Array.from(new Map(items.map(l=>[l.msg.id,this.make(l)])).values())
    return this.change(records.map(r=>r.id),(id,old,i)=>{
      const r=records[i]
      if(id!==r.id||old&&(old.terminal||!overwrite&&!r.terminal||old.seq!==r.seq||old.peer!==r.peer))return old
      if(old&&!r.terminal){
        let previous:Letter|undefined
        try{previous=this.open(old)}catch{/* Replace a damaged non-terminal row. */}
        if(previous?.msg.read_at){
          const fresh=this.open(r)
          fresh.msg.read_at=previous.msg.read_at
          return this.make(fresh)
        }
      }
      return r
    })
  }
  private change(ids:string[],update:(id:string,row:RecordRow|undefined,index:number)=>RecordRow|undefined){
    return transaction('readwrite',(rows,stats)=>{
      const usage=stats.get(this.scope)
      let changed=0,count=0,bytes=0
      usage.onsuccess=()=>{if(usage.result){count=usage.result.count;bytes=usage.result.bytes}}
      ids.forEach((id,i)=>{
        const key=[this.scope,id]
        const get=rows.get(key)
        get.onsuccess=()=>{
          const old:RecordRow|undefined=get.result
          const row=update(id,old,i)
          if(old!==row){
            // One transaction owns all the deltas, even across multiple tabs.
            count+=(row?1:0)-(old?1:0)
            bytes+=(row?.cipher.byteLength??0)-(old?.cipher.byteLength??0)
            if(row)rows.put(row)
            else rows.delete(key)
            changed++
          }
          if(i===ids.length-1&&changed)stats.put({count,bytes},this.scope)
        }
      })
      return ()=>changed
    })
  }
  remove(id:string){return this.change([id],()=>undefined)}
  async removeSelected(ids:string[]){
    const unique=[...new Set(ids)]
    for(let at=0;at<unique.length;at+=80)await this.change(unique.slice(at,at+80),()=>undefined)
  }
  mark(ids:string[],action:'read'|'retract'){
    return this.change([...new Set(ids)],(_,row)=>{
      if(!row||row.terminal)return row
      let local:Letter
      try{local=this.open(row)}catch{return row}
      if(action==='retract'){
        local.msg.retracted=true;local.msg.body='';local.data=undefined
      }else{
        if(local.msg.read_at)return row
        local.msg.read_at=Math.floor(Date.now()/1000)
      }
      return this.make(local)
    })
  }
  clear(){
    return transaction('readwrite',(rows,stats)=>{
      rows.delete(IDBKeyRange.bound([this.scope,''],[this.scope,'\uffff']))
      stats.delete(this.scope)
      return ()=>undefined
    })
  }
}
