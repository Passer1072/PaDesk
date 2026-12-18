import sodium from 'libsodium-wrappers-sumo'
import {Api,ServiceError} from './api'
import {b64,raw,digest,type Recovery} from './keys'
import {type ChatCapacity,type Device,type Kind,type Manifest,type Transfer,type User,utf8,uuid,validId} from './types'
import {Cache} from './cache'

interface Envelope {from:string;to:string;body:string;from_user_id:string;from_public_key:string}
interface State {
  key_id:string|null;envelope:Envelope|null;missing:string[];history_sync?:number;history_public_key?:string|null
  epochs?:{key_id:string;secret:string}[]
  recovery?:Recovery|null
}
interface KeyMsg {v:1;kind:'drive-key';user_id:string;key_id:string;from:string;to:string;key:string}
export interface DriveItem extends Transfer {cursor:number;has_entry:boolean;standalone:boolean}
export interface DrivePage extends ChatCapacity {
  user:User; quota_bytes:number; used_bytes:number; reserved_bytes:number; available_bytes:number
  items:DriveItem[]; has_more:boolean
}
export interface DriveDetail {v:1;id:string;kind:Kind;attachment:Manifest}
export type DriveScope='all'|'uploads'|'drive'|'chat'
export interface EntryPost {key_id:string;body:string}
export class Drive {
  private key?:Uint8Array
  private id=''
  private epochs=new Map<string,Uint8Array>()
  get keyId(){return this.epochs.keys().next().value??this.id}
  private useKey(id:string){
    const key=id===this.id?this.key:this.epochs.get(id)
    if(!validId(id)||!key||!this.api.signedIn)throw Error('尚未取得此版本的账号密钥')
    return key
  }
  knownAuthor(id:string){
    const d=this.devices.get(id)
    if(!d||d.user_id!==this.api.me.user.id)return
    // A revoked or reapplying device is never a grant destination. Its
    // pinned key may still verify historical account ciphertexts.
    this.api.identity.pin({...d,status:'active'})
    return d
  }
  private cache:Cache
  private working?:Promise<void>
  private registeredHistoryKey?:string|null
  private devices=new Map<string,Device>()
  get ready(){return !!this.key}
  constructor(private api:Api) {
    this.cache=new Cache(this.api.me.device.id,this.api.identity)
    api.signal.addEventListener('abort',()=>{
      if(this.key)sodium.memzero(this.key)
      for(const epoch of this.epochs.values())sodium.memzero(epoch)
      this.epochs.clear()
      this.key=undefined
    })
  }
  async sync(own:Device[]){
    this.devices=new Map(own.filter(d=>d.user_id===this.api.me.user.id).map(d=>[d.id,d]))
    this.devices.set(this.api.me.device.id,this.api.me.device)
    if(!this.working)this.working=this.load().finally(()=>{this.working=undefined})
    return this.working
  }
  private async load(){
    const me=this.api.me.device
    const state=await this.api.get<State>('/drive/key')
    this.api.capabilities(state)
    this.registeredHistoryKey=state.history_public_key
    const share=async(key_id:string,key:Uint8Array,device:Device,recover=false)=>{
      if(!validId(key_id)||device.status!=='active'||device.user_id!==me.user_id)throw Error('拒绝向未受信设备分发云盘密钥')
      const grant:KeyMsg={v:1,kind:'drive-key',key_id,key:b64(key),from:me.id,to:device.id,user_id:me.user_id}
      const body=this.api.identity.seal(device,grant)
      if(recover)await this.api.post('/drive/recover',{key_id,body})
      else await this.api.post('/drive/key',{key_id,to:device.id,body})
    }
    if(!state.key_id){
      if(state.recovery||state.envelope||state.epochs?.length)throw Error('账号已有密钥记录，已阻止重新初始化')
      if(this.key)throw Error('云盘密钥记录丢失，请检查服务器恢复状态')
      const candidate=sodium.randombytes_buf(32)
      try{await share(uuid(),candidate,me)}
      catch(e){if(!(e instanceof ServiceError&&e.status===409))throw e}
      finally{sodium.memzero(candidate)}
      const next=await this.api.get<State>('/drive/key')
      if(!next.key_id)throw Error('云盘初始化暂时不可用')
      Object.assign(state,next)
    }
    const old=await this.cache.list<string>('drive-pin')
    if(state.key_id&&state.recovery&&this.api.identity.hasAccountKey&&!state.envelope){
      if(me.status!=='active'||state.recovery.key_id!==state.key_id)throw Error('账号密钥恢复条件不符')
      const candidate=this.api.identity.unwrap(me.user_id,state.recovery)
      try{
        const pin=state.key_id+':'+digest(candidate)
        if(old.some(t=>t!==pin))throw Error('恢复密钥与本机记录不符，已停止访问')
        try{await share(state.key_id,candidate,me,true)}
        catch(e){if(!(e instanceof ServiceError&&e.status===409))throw e}
      }finally{sodium.memzero(candidate)}
      Object.assign(state,await this.api.get<State>('/drive/key'))
    }
    if(!state.envelope || !state.key_id)return
    const e=state.envelope
    const source=this.knownAuthor(e.from)
    if(e.to!==me.id||e.from_user_id!==me.user_id||!source||source.public_key!==e.from_public_key||
      !validId(state.key_id))throw Error('无法核实云盘密钥来源')
    // A prior issuer may have been revoked. Only permit decryption of the
    // existing envelope with that identity. It is never a grant target.
    const msg=this.api.identity.open<KeyMsg>({...source,status:'active'},e.body)
    if(msg.v!==1||msg.kind!=='drive-key'||msg.from!==e.from||msg.to!==me.id||msg.user_id!==me.user_id||msg.key_id!==state.key_id)
      throw Error('云盘密钥信封无效')
    const candidate=raw(msg.key)
    if(candidate.length!==32)throw Error('云盘密钥无效')
    const pin=state.key_id+':'+digest(candidate)
    if(old.some(t=>t!==pin)||this.key&&!sodium.memcmp(this.key,candidate))throw Error('云盘密钥出现变化，已停止访问')
    if(!old.length)await this.cache.set('drive-pin',me.id,pin)
    if(this.api.identity.hasAccountKey){
      if(!state.recovery){
        const backup=this.api.identity.wrap(me.user_id,state.key_id,candidate)
        try{await this.api.post('/drive/recovery',backup)}
        catch(e){
          if(!(e instanceof ServiceError&&e.status===409))throw e
          const next=await this.api.get<State>('/drive/key')
          if(!next.recovery)throw Error('无法确认恢复密钥，请重试')
          state.recovery=next.recovery
        }
      }
      if(state.recovery){
        const check=this.api.identity.unwrap(me.user_id,state.recovery)
        const matches=state.recovery.key_id===state.key_id&&sodium.memcmp(check,candidate)
        sodium.memzero(check)
        if(!matches){sodium.memzero(candidate);throw Error('恢复密钥与云盘不一致，已停止访问')}
      }
    }
    if(!this.api.signedIn){sodium.memzero(candidate);return}
    const epochs=new Map<string,Uint8Array>()
    try{
      for(const item of state.epochs??[]){
        if(!validId(item.key_id)||item.key_id===state.key_id||epochs.has(item.key_id)||
            typeof item.secret!=='string'||raw(item.secret).length!==32)throw Error('云盘密钥版本无效')
        const tag='padesk/epoch/v1:'+me.user_id+':'+item.key_id+':'+item.secret
        const key=sodium.crypto_generichash(32,utf8(tag),candidate)
        const old=this.epochs.get(item.key_id)
        if(old&&!sodium.memcmp(old,key))throw Error('历史密钥版本出现冲突')
        epochs.set(item.key_id,key)
      }
      for(const id of this.epochs.keys())if(!epochs.has(id))throw Error('历史密钥版本丢失，请检查服务器')
    }catch(error){
      for(const k of epochs.values())sodium.memzero(k)
      sodium.memzero(candidate);throw error
    }
    if(this.key)sodium.memzero(this.key)
    for(const k of this.epochs.values())sodium.memzero(k)
    this.epochs=epochs
    this.id=state.key_id;this.key=candidate
    for(const missing of state.missing){
      const device=this.devices.get(missing)
      if(!device||device.status!=='active'||device.id===me.id)continue
      try{await share(this.id,candidate,device)}
      catch(e){if(!(e instanceof ServiceError&&e.status===409))throw e}
    }
  }
  historyIdentity(key_id=this.keyId){
    if(!this.ready||!this.key||!this.api.historySupported||!this.api.signedIn)return
    const owner=this.api.me.user.id
    const seed=sodium.crypto_generichash(32,utf8('padesk/history/v1:'+owner+':'+key_id),this.useKey(key_id))
    try{
      const pair=sodium.crypto_box_seed_keypair(seed)
      const publicKey=b64(pair.publicKey)
      if(key_id===this.keyId&&this.registeredHistoryKey&&this.registeredHistoryKey!==publicKey){
        sodium.memzero(pair.privateKey)
        throw Error('聊天记录密钥与账号不匹配，已暂停同步')
      }
      return {key_id,public_key:publicKey,secret:pair.privateKey}
    }finally{sodium.memzero(seed)}
  }
  recovery(next:string){
    return this.api.identity.wrap(this.api.me.user.id,this.id,this.useKey(this.id),next)
  }
  backup(id:string,backup:string,line:number,seal:boolean,data:Uint8Array){
    if(!validId(backup)||!Number.isSafeInteger(line)||line<0)throw Error('备份编号无效')
    const key=this.useKey(id)
    const aad=utf8('padesk/backup/v1:'+this.api.me.user.id+':'+id+':'+backup+':'+line)
    if(!seal)return sodium.crypto_aead_xchacha20poly1305_ietf_decrypt(null,data.subarray(24),aad,data.subarray(0,24),key)
    const nonce=sodium.randombytes_buf(24)
    const cipher=sodium.crypto_aead_xchacha20poly1305_ietf_encrypt(data,aad,null,nonce,key)
    const blob=new Uint8Array(24+cipher.length)
    blob.set(nonce);blob.set(cipher,24)
    return blob
  }
  private context(id:string,keyId=this.keyId){
    if(!validId(id))throw Error('文件编号无效')
    return utf8('drive:'+this.api.me.user.id+':'+id+':'+keyId)
  }
  pack(kind:Kind,m:Manifest):EntryPost{
    if(!this.key)throw Error('请在持有云盘密钥的已批准设备上线后重试')
    const payload:DriveDetail={v:1,id:m.id,kind,attachment:m}
    const nonce=sodium.randombytes_buf(24)
    const cipher=sodium.crypto_aead_xchacha20poly1305_ietf_encrypt(utf8(JSON.stringify(payload)),this.context(m.id),null,nonce,this.useKey(this.keyId))
    const out=new Uint8Array(24+cipher.length)
    out.set(nonce);out.set(cipher,24)
    return {key_id:this.keyId,body:b64(out)}
  }
  async save(m:Manifest,kind:Kind,record:EntryPost){
    try{await this.api.post('/drive/entries/'+m.id,record)}
    catch(e){
      if(!(e instanceof ServiceError&&e.status===409))throw e
      const prev=await this.get(m.id)
      if(prev.kind!==kind||JSON.stringify(prev.attachment)!==JSON.stringify(m))throw Error('同一归档已有不同加密清单')
    }
  }
  async get(id:string){
    if(!this.key)throw Error('等待可信设备同步云盘密钥')
    const r=await this.api.get<EntryPost&{id:string}>('/drive/entries/'+id)
    if(r.id!==id)throw Error('云盘文件与密钥不匹配')
    const bytes=raw(r.body)
    const plain=sodium.crypto_aead_xchacha20poly1305_ietf_decrypt(null,bytes.subarray(24),this.context(id,r.key_id),bytes.subarray(0,24),this.useKey(r.key_id))
    const data=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(plain)) as DriveDetail
    if(data.v!==1||data.id!==id||data.attachment?.id!==id||!['folder','file','image','video','voice'].includes(data.kind))throw Error('云盘清单与归档不匹配')
    return data
  }
  async page(scope:DriveScope='all',before=0,limit=40){
    const page=await this.api.get<DrivePage>('/drive?scope='+scope+'&before='+before+'&limit='+limit)
    this.api.capabilities(page)
    return page
  }
  preview(selection:DriveScope|string[]){
    return this.api.post<{code:string;count:number;bytes:number;expires_at:number}>('/drive/cleanup/preview',
      typeof selection==='string'?{scope:selection}:{ids:selection})
  }
  confirm(code:string){
    return this.api.post<{ok:boolean;count:number;bytes:number;cleanup_pending:boolean}>('/drive/cleanup/confirm',{code},60000)
  }
}
