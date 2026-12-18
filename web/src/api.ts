import type {Auth, Device, Me} from './types'
import type {Identity,Recovery} from './keys'
import {accountRun} from './account-engine'
import {validId} from './types'
import {allowHttpChunks} from './archive-policy'
export class ServiceError extends Error {
  constructor(public status:number, public code:string, message:string){super(message)}
}
type Challenge={id:string;box:string;opaque?:number;required?:boolean}
export function friendly(e:unknown){
  if(e instanceof DOMException){
    if(e.name==='QuotaExceededError')return '本机缓存空间不足，请释放空间后重试'
    if(e.name==='NotAllowedError')return '未获得权限，请检查浏览器设置'
    if(e.name==='NotReadableError')return '无法读取所选文件，请重新选择原件'
    if(e.name==='AbortError')return '已暂停'
    if(e.name==='TimeoutError')return '连接超时，请检查网络'
  }
  if(e instanceof TypeError)return '未连接到 PaCore，请检查网络并重试'
  return e instanceof Error?e.message:'操作未完成，请重试'
}

export class Api {
  private token=''
  private controller=new AbortController()
  private locked=false
  public me!:Me
  public identity!:Identity
  private syncVersion=0
  get accountSupported(){return !!this.identity?.hasAccountKey}
  get historySupported(){return this.me?.user?.history_sync===1||this.syncVersion===1}
  capabilities(result:{history_sync?:number}){
    if(typeof result.history_sync==='number')this.syncVersion=result.history_sync
  }
  onExpired=()=>{}
  get signal(){return this.controller.signal}
  get signedIn(){return !!this.token && !this.locked}
  get smallFileLimit(){
    return this.signedIn&&this.me?.device?.status==='active'&&this.me.user.small_file_bytes===2000000&&
      location.protocol==='https:'&&!allowHttpChunks?2000000:0
  }
  async response<T>(path:string,init:RequestInit,consume:(r:Response)=>Promise<T>,timeout=20000){
    if(this.locked)throw new DOMException('已退出','AbortError')
    if(!/^\/[a-zA-Z0-9_/?&=-]+$/.test(path))throw Error('无效的请求')
    const backup=path.match(/^\/transfers\/([0-9a-f-]{36})\/fallback$/)
    if(path.includes('/fallback')){
      const limit=this.smallFileLimit
      const upload=init.method==='PUT'&&init.body instanceof Uint8Array&&init.body.length>40&&init.body.length<=limit+40&&
        /^[0-9a-f]{64}$/.test(new Headers(init.headers).get('x-chunk-sha256')??'')
      if(!limit||!backup||!validId(backup[1])||!upload&&!(init.method==='GET'&&init.body==null))
        throw Error('小文件备用通道未授权')
    }
    if(!allowHttpChunks && (path.includes('/chunks/') || !backup&&init.body!=null&&typeof init.body!=='string'))
      throw Error('当前入口仅允许通过 WebRTC 传输文件')
    const headers=new Headers(init.headers)
    if(this.token)headers.set('Authorization','Bearer '+this.token)
    const guard=new AbortController()
    const parent=this.controller.signal
    const abort=()=>guard.abort()
    parent.addEventListener('abort',abort,{once:true})
    init.signal?.addEventListener('abort',abort,{once:true})
    if(parent.aborted||init.signal?.aborted)abort()
    const timer=setTimeout(()=>guard.abort(new DOMException('超时','TimeoutError')),timeout)
    try {
      // With no-referrer, WebKit sends the literal Origin "null" for
      // same-origin writes. Send only our own origin, never a path or query.
      const r=await fetch('/v1'+path,{...init,mode:'same-origin',credentials:'omit',cache:'no-store',redirect:'error',referrerPolicy:'origin',headers,signal:guard.signal})
      if(!r.ok){
        const body=await r.json().catch(()=>({}))
        if(r.status===401&&this.token&&path!=='/auth/logout'&&!path.startsWith('/auth/opaque/'))this.onExpired()
        throw new ServiceError(r.status,body.error||'network',typeof body.message==='string'?body.message:'PaCore 暂不可用 · '+r.status)
      }
      return await consume(r)
    } finally {
      clearTimeout(timer)
      parent.removeEventListener('abort',abort)
      init.signal?.removeEventListener('abort',abort)
    }
  }
  async get<T>(path:string):Promise<T>{return this.response(path,{},r=>r.json())}
  async post<T=unknown>(path:string,body:unknown={},timeout?:number,signal?:AbortSignal):Promise<T>{
    return this.response(path,{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(body),signal},r=>r.json(),timeout)
  }
  async remove(path:string){await this.response(path,{method:'DELETE'},r=>r.arrayBuffer())}
  private async challenge(identity:Identity){
    const c=await this.post<Challenge>('/auth/challenge',{public_key:identity.publicKey})
    if(c.opaque===1)localStorage.setItem('padesk.account.opaque','1')
    else if(Object.hasOwn(c,'opaque')||c.required||localStorage.getItem('padesk.account.opaque'))
      throw Error('账号验证协议不匹配，请确认服务端版本')
    return c
  }
  private async exchange(c:Challenge,identity:Identity,mode:'login'|'register'|'change',username:string,
      name:string,password:string,code?:string,new_password?:string){
    if(c.opaque!==1)throw Error('请先升级 PaCore')
    const {legacy_salt}=mode==='login'?await this.post<{legacy_salt:string|null}>('/auth/opaque/options',{username}):{legacy_salt:null}
    if(legacy_salt!==null&&typeof legacy_salt!=='string')throw Error('账号验证参数无效')
    const begin=await accountRun({op:'begin',mode,password,new_password,legacy_salt})
    try{
      const result=await this.post<{id:string;reply:Record<string,string>}>('/auth/opaque/start',{
        mode,username,public_key:identity.publicKey,name,platform:'web',challenge_id:c.id,proof:identity.proof(c.box),code,
        request:begin.request
      })
      if(!result.id||!result.reply||this.locked)throw Error('未能完成账号验证')
      const end=await accountRun({op:'finish',state:begin.state,password,new_password,reply:result.reply})
      if(!end.key||this.locked)throw Error('未能确认服务端身份')
      return {id:result.id,proof:end.proof,key:end.key}
    }finally{begin.state='';password='';new_password=undefined}
  }
  async login(username:string,password:string,name:string,code?:string,previous?:string) {
    username=username.trim().toLowerCase()
    const {Identity}=await import('./keys')
    const identity=await Identity.unlock(username,previous||password)
    try{
      const public_key=identity.publicKey
      const c=await this.challenge(identity)
      if(code)identity.stage()
      let auth:Auth
      if(c.opaque===1){
        const {id,proof,key}=await this.exchange(c,identity,code?'register':'login',username,name.trim(),password,code)
        identity.setAccountKey(key)
        auth=await this.post<Auth>('/auth/opaque/finish',{id,proof})
      }else{
        auth=await this.post<Auth>('/auth/'+(code?'register':'login'),{
          username,password,name:name.trim(),platform:'web',public_key,code,challenge_id:c.id,proof:identity.proof(c.box)
        })
      }
      if(!validId(auth.device.id)||!validId(auth.user.id)||auth.device.public_key!==public_key ||
        auth.user.username!==username||auth.user.id!==auth.device.user_id||!auth.token)throw Error('账号或设备密钥与本机不一致')
      if(this.locked)throw Error('登录已经取消')
      identity.commit()
      if(previous&&previous!==password)(await identity.prepareChange(password)).commit()
      this.identity=identity
      this.token=auth.token
      this.me={device:auth.device,user:auth.user,expires_at:auth.expires_at}
      return this.me
    } catch(e){
      if(e instanceof ServiceError&&[400,401,403,422].includes(e.status)&&code)identity.unstage()
      identity.destroy();throw e
    }finally{password='';previous=undefined;code=undefined}
  }
  async changePassword(password:string,next:string,recovery:(key:string)=>Recovery){
    if(!this.accountSupported||!this.signedIn||this.me.device.status!=='active')throw Error('请重新登录后修改密码')
    if(password===next||[...next].length<12)throw Error('新密码需至少 12 个字符且与原密码不同')
    const c=await this.challenge(this.identity)
    const {id,proof,key}=await this.exchange(c,this.identity,'change',this.me.user.username,this.me.device.name,password,undefined,next)
    const wrapped=recovery(key)
    const staged=await this.identity.prepareChange(next)
    try{
      const saved=await this.post<{ok:boolean}>('/auth/opaque/finish',{id,proof,recovery:wrapped})
      if(!saved.ok)throw Error('修改结果待确认，请重新登录')
      staged.commit()
      this.identity.setAccountKey(key)
    }catch(e){
      if(e instanceof ServiceError&&e.status<500)staged.cancel()
      throw e
    }finally{password='';next=''}
  }
  async refresh(){
    const m=await this.get<Me>('/auth/me')
    if(m.device.id!==this.me.device.id||m.user.id!==this.me.user.id||m.device.user_id!==m.user.id||
        m.device.public_key!==this.identity.publicKey||m.device.status==='revoked'||
        this.me.device.status==='active'&&m.device.status!=='active'){
      this.onExpired()
      throw Error('本机授权已失效')
    }
    this.me=m
    return m
  }
  async devices(){
    const result=await this.get<{devices:Device[];history_sync?:number}>('/devices')
    this.capabilities(result)
    return result.devices
  }
  logout(notify=true) {
    if(this.locked)return Promise.resolve()
    const token=this.token
    this.locked=true
    this.token=''
    this.controller.abort()
    this.identity?.destroy()
    if(token&&notify)return fetch('/v1/auth/logout',{method:'POST',headers:{Authorization:'Bearer '+token,'Content-Type':'application/json'},body:'{}',keepalive:true,referrerPolicy:'origin',mode:'same-origin',credentials:'omit',redirect:'error',cache:'no-store'}).then(r=>{if(!r.ok)throw Error('本机已锁定，未能通知服务器退出')})
    return Promise.resolve()
  }
}




