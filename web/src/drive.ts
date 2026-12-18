import sodium from 'libsodium-wrappers-sumo'
import {Api,ServiceError} from './api'
import {b64,raw,digest} from './keys'
import {type Device,type Kind,type Manifest,type Transfer,type User,utf8,uuid,validId} from './types'
import {Cache} from './cache'

interface Envelope {from:string;to:string;body:string;from_user_id:string;from_public_key:string}
interface State {key_id:string|null;envelope:Envelope|null;missing:string[]}
interface KeyMsg {v:1;kind:'drive-key';user_id:string;key_id:string;from:string;to:string;key:string}
export interface DriveItem extends Transfer {cursor:number;has_entry:boolean;standalone:boolean}
export interface DrivePage {user:User;quota_bytes:number;used_bytes:number;reserved_bytes:number;available_bytes:number;items:DriveItem[];has_more:boolean}
export interface DriveDetail {v:1;id:string;kind:Kind;attachment:Manifest}
export type DriveScope='all'|'uploads'|'drive'|'chat'
export interface EntryPost {key_id:string;body:string}
export class Drive {
  private key?:Uint8Array
  private id=''
  private cache:Cache
  private working?:Promise<void>
  private devices=new Map<string,Device>()
  get ready(){return !!this.key}
  constructor(private api:Api) {
    this.cache=new Cache(this.api.me.device.id,this.api.identity)
    api.signal.addEventListener('abort',()=>{
      if(this.key)sodium.memzero(this.key)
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
    const share=async(key_id:string,key:Uint8Array,device:Device)=>{
      if(!validId(key_id)||device.status!=='active'||device.user_id!==me.user_id)throw Error('拒绝向未受信设备分发云盘密钥')
      const grant:KeyMsg={v:1,kind:'drive-key',key_id,key:b64(key),from:me.id,to:device.id,user_id:me.user_id}
      const body=this.api.identity.seal(device,grant)
      await this.api.post('/drive/key',{key_id,to:device.id,body})
    }
    if(!state.key_id){
      if(this.key)throw Error('云盘密钥记录丢失，请检查服务器恢复状态')
      const candidate=sodium.randombytes_buf(32)
      try{await share(uuid(),candidate,me)}
      catch(e){if(!(e instanceof ServiceError&&e.status===409))throw e}
      finally{sodium.memzero(candidate)}
      const next=await this.api.get<State>('/drive/key')
      if(!next.key_id)throw Error('云盘初始化暂时不可用')
      Object.assign(state,next)
    }
    if(!state.envelope || !state.key_id)return
    const e=state.envelope
    const source=this.devices.get(e.from)
    if(e.to!==me.id||e.from_user_id!==me.user_id||!source||source.public_key!==e.from_public_key||
      !validId(state.key_id)||source.status==='pending')throw Error('无法核实云盘密钥来源')
    // A prior issuer may have been revoked. Only permit decryption of the
    // existing envelope with that identity. It is never a grant target.
    const msg=this.api.identity.open<KeyMsg>({...source,status:'active'},e.body)
    if(msg.v!==1||msg.kind!=='drive-key'||msg.from!==e.from||msg.to!==me.id||msg.user_id!==me.user_id||msg.key_id!==state.key_id)
      throw Error('云盘密钥信封无效')
    const candidate=raw(msg.key)
    if(candidate.length!==32)throw Error('云盘密钥无效')
    const pin=state.key_id+':'+digest(candidate)
    const old=await this.cache.list<string>('drive-pin')
    if(old.some(t=>t!==pin)||this.key&&!sodium.memcmp(this.key,candidate))throw Error('云盘密钥出现变化，已停止访问')
    if(!old.length)await this.cache.set('drive-pin',me.id,pin)
    if(!this.api.signedIn)return
    this.id=state.key_id;this.key=candidate
    for(const missing of state.missing){
      const device=this.devices.get(missing)
      if(!device||device.status!=='active'||device.id===me.id)continue
      try{await share(this.id,candidate,device)}
      catch(e){if(!(e instanceof ServiceError&&e.status===409))throw e}
    }
  }
  private context(id:string){
    if(!validId(id))throw Error('文件编号无效')
    return utf8('drive:'+this.api.me.user.id+':'+id+':'+this.id)
  }
  pack(kind:Kind,m:Manifest):EntryPost{
    if(!this.key)throw Error('请在持有云盘密钥的已批准设备上线后重试')
    const payload:DriveDetail={v:1,id:m.id,kind,attachment:m}
    const nonce=sodium.randombytes_buf(24)
    const cipher=sodium.crypto_aead_xchacha20poly1305_ietf_encrypt(utf8(JSON.stringify(payload)),this.context(m.id),null,nonce,this.key)
    const out=new Uint8Array(24+cipher.length)
    out.set(nonce);out.set(cipher,24)
    return {key_id:this.id,body:b64(out)}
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
    if(r.key_id!==this.id||r.id!==id)throw Error('云盘文件与密钥不匹配')
    const bytes=raw(r.body)
    const plain=sodium.crypto_aead_xchacha20poly1305_ietf_decrypt(null,bytes.subarray(24),this.context(id),bytes.subarray(0,24),this.key)
    const data=JSON.parse(new TextDecoder('utf-8',{fatal:true}).decode(plain)) as DriveDetail
    if(data.v!==1||data.id!==id||data.attachment?.id!==id||!['folder','file','image','video','voice'].includes(data.kind))throw Error('云盘清单与归档不匹配')
    return data
  }
  page(scope:DriveScope='all',before=0,limit=40){
    return this.api.get<DrivePage>('/drive?scope='+scope+'&before='+before+'&limit='+limit)
  }
  preview(selection:DriveScope|string[]){
    return this.api.post<{code:string;count:number;bytes:number;expires_at:number}>('/drive/cleanup/preview',
      typeof selection==='string'?{scope:selection}:{ids:selection})
  }
  confirm(code:string){
    return this.api.post<{ok:boolean;count:number;bytes:number;cleanup_pending:boolean}>('/drive/cleanup/confirm',{code},60000)
  }
}
