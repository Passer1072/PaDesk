import type {Identity} from './keys'
import {validId} from './types'

const database=new Promise<IDBDatabase>((resolve,reject)=>{
  const open=indexedDB.open('PaDesk-v1',1)
  open.onupgradeneeded=()=>open.result.createObjectStore('archive')
  open.onerror=()=>reject(open.error)
  open.onsuccess=()=>resolve(open.result)
})
async function request<T>(mode:IDBTransactionMode,op:(store:IDBObjectStore)=>IDBRequest<T>){
  const db=await database
  return new Promise<T>((resolve,reject)=>{
    const tx=db.transaction('archive',mode)
    const req=op(tx.objectStore('archive'))
    tx.oncomplete=()=>resolve(req.result)
    tx.onabort=()=>reject(tx.error||req.error||Error('本机缓存不可用'))
  })
}

export class Cache {
  constructor(private device:string,private keys:Identity){
    if(!validId(device))throw Error('设备错误')
  }
  private key(group:string,id:string){
    if(!validId(id))throw Error('记录编号无效')
    return this.device+':'+group+':'+id
  }
  async list<T>(group:string){
    const prefix=this.device+':'+group+':'
    const ids=await request('readonly',s=>s.getAllKeys(IDBKeyRange.bound(prefix,prefix+'\uffff')))
    const objects:T[]=[]
    for(const k of ids){
      if(typeof k!=='string')continue
      const box=await request('readonly',s=>s.get(k))
      if(box)objects.push(this.keys.localOpen<T>(k,box))
    }
    return objects
  }
  async set(group:string,id:string,value:unknown){
    const key=this.key(group,id)
    const box=this.keys.localSeal(key,value)
    await request('readwrite',s=>s.put(box,key))
  }
  async remove(group:string,id:string){
    await request('readwrite',s=>s.delete(this.key(group,id)))
  }
  async piece(id:string,index:number,box?:Uint8Array):Promise<Uint8Array|undefined>{
    const key=this.key('piece',id)+':'+index
    if(!box)return request('readonly',s=>s.get(key))
    await request('readwrite',s=>s.put(box,key))
  }
  async trim(id:string){
    const prefix=this.key('piece',id)+':'
    await request('readwrite',s=>s.delete(IDBKeyRange.bound(prefix,prefix+'\uffff')))
  }
  async storage(){
    const db=await database,prefix=this.device+':'
    return new Promise<{outbox:number;transfers:number}>((resolve,reject)=>{
      const tx=db.transaction('archive','readonly')
      const req=tx.objectStore('archive').openCursor(IDBKeyRange.bound(prefix,prefix+'\uffff'))
      let outbox=0,transfers=0
      req.onsuccess=()=>{
        const c=req.result
        if(!c)return
        const kind=String(c.key).slice(prefix.length).split(':',1)[0]
        if(kind==='jobs'||kind==='piece')transfers+=c.value.byteLength||0
        if(kind==='draft'||kind==='out')outbox+=c.value.byteLength||0
        c.continue()
      }
      tx.oncomplete=()=>resolve({outbox,transfers})
      tx.onabort=()=>reject(tx.error||Error('传输缓存暂时不可用'))
    })
  }
}
