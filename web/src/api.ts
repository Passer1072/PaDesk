import type {Auth, Device, Me} from './types'
import type {Identity} from './keys'
import {allowHttpChunks} from './archive-policy'
export class ServiceError extends Error {
  constructor(public status:number, public code:string, message:string){super(message)}
}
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
  onExpired=()=>{}
  get signal(){return this.controller.signal}
  get signedIn(){return !!this.token && !this.locked}
  async response<T>(path:string,init:RequestInit,consume:(r:Response)=>Promise<T>,timeout=20000){
    if(this.locked)throw new DOMException('已退出','AbortError')
    if(!/^\/[a-zA-Z0-9_/?&=-]+$/.test(path))throw Error('无效的请求')
    if(!allowHttpChunks && (path.includes('/chunks/') || init.body!=null&&typeof init.body!=='string'))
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
        if(r.status===401 && this.token && path!=='/auth/logout')this.onExpired()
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
  async login(username:string,password:string,name:string,code?:string) {
    username=username.trim().toLowerCase()
    const {Identity}=await import('./keys')
    const identity=await Identity.unlock(username,password)
    try{
      const public_key=identity.publicKey
      const {id,box}=await this.post<{id:string;box:string}>('/auth/challenge',{public_key})
      if(code)identity.stage()
      const auth=await this.post<Auth>('/auth/'+(code?'register':'login'),{
        username,password,name:name.trim(),platform:'web',public_key,code,challenge_id:id,proof:identity.proof(box)
      })
      if(auth.device.public_key!==public_key || auth.user.username!==username || auth.user.id!==auth.device.user_id || !auth.token)throw Error('账号或设备密钥与本机不一致')
      if(this.locked)throw Error('登录已经取消')
      identity.commit()
      this.identity=identity
      this.token=auth.token
      this.me={device:auth.device,user:auth.user,expires_at:auth.expires_at}
      return this.me
    } catch(e){
      if(e instanceof ServiceError&&[400,401,403,422].includes(e.status)&&code)identity.unstage()
      identity.destroy();throw e
    }
  }
  async refresh(){
    const m=await this.get<Me>('/auth/me')
    if(m.device.id!==this.me.device.id || m.device.public_key!==this.identity.publicKey)throw Error('本机身份发生变化')
    this.me=m
    return m
  }
  async devices(){
    const {devices}=await this.get<{devices:Device[]}>('/devices')
    return devices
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




