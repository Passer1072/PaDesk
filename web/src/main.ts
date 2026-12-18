import './style.css'
import {
  Palette,UserRound,LockKeyhole,Laptop,KeyRound,Eye,EyeOff,ChevronLeft,ShieldCheck,LogOut,RefreshCw
} from 'lucide'
import {Api,friendly} from './api'
import {apply,appearance} from './preferences'
import type {Workspace} from './workspace'
import {root,tag,box,span,logo,help,btn,command,icon,input,close,report,toast,type Icon} from './ui'

type Client=typeof import('./client')
let api=new Api()
let ui:Workspace|undefined
let pendingTimer=0
function signOut(expired=false){
  clearTimeout(pendingTimer)
  ui?.destroy();ui=undefined
  close()
  void api.logout(!expired).catch(report)
  api=new Api()
  auth()
  if(expired)toast('会话已结束，请重新登录',true)
}
async function enter(current:Api,client:Client){
  if(current!==api || !current.signedIn)return
  clearTimeout(pendingTimer)
  if(current.me.device.status==='pending'){pending(current,client);return}
  if(current.me.device.status!=='active'){signOut(true);return}
  const model=new client.Model(current)
  ui=new client.Workspace(model,()=>signOut())
  try{await model.start()}catch(e){if(current.signedIn){ui.network(false);report(e);ui.retryStartup()}}
}
function pending(current:Api,client:Client){
  const status=span('errorText','')
  const d=current.me.device
  let checking=false
  const check=async()=>{
    if(checking||current!==api||!current.signedIn)return
    checking=true
    clearTimeout(pendingTimer)
    try{
      await current.refresh()
      if(current!==api)return
      if(current.me.device.status!=='pending'){await enter(current,client);return}
      status.textContent=''
    }catch(e){status.textContent=friendly(e)}
    finally{checking=false}
    if(current.signedIn && current.me.device.status==='pending')pendingTimer=window.setTimeout(check,3000)
  }
  root.replaceChildren(box('centerPage',box('pendingPanel',logo(),box('locked',icon(ShieldCheck)),
    box('headline',tag('h1','','等待设备批准'),help('在已登录的可信设备中打开设备列表，核对本机名称和完整指纹后批准。')),
    tag('strong','',d.name),tag('code','fingerprint',client.fingerprint(d.public_key)),status,
    box('actions',command('退出',LogOut,()=>signOut(),'subtle'),command('检查状态',RefreshCw,check,'primary')))))
  pendingTimer=window.setTimeout(check,2000)
}
function auth(register=false){
  const current=api
  current.onExpired=()=>{if(api===current)signOut(true)}
  const hero=box('hero',logo(),tag('h1','heroCaption','设备之间，随手传递。'))
  const user=input('用户名','text','输入用户名')
  user.name='username';user.autocomplete='username';user.maxLength=32;user.autocapitalize='off';user.spellcheck=false
  const password=input('密码','password',register?'至少 12 个字符':'输入密码')
  password.name='password';password.autocomplete=register?'new-password':'current-password'
  const device=input('本机名称','text','设备名称')
  device.autocomplete='off';device.maxLength=48
  device.value=localStorage.getItem('view.name')||(/iPhone/.test(navigator.userAgent)?'我的 iPhone':/iPad/.test(navigator.userAgent)?'我的 iPad':/Android/.test(navigator.userAgent)?'我的手机':'网页端')
  const code=input('邀请码','text','成员注册邀请码')
  code.autocapitalize='off';code.autocomplete='off';code.spellcheck=false
  const toggle=btn('显示密码',Eye,()=>{
    const visible=password.type==='password'
    password.type=visible?'text':'password'
    toggle.replaceChildren(icon(visible?EyeOff:Eye))
    toggle.title=visible?'隐藏密码':'显示密码'
    toggle.setAttribute('aria-label',toggle.title)
  })
  const field=(text:string,art:Icon,el:HTMLInputElement,extra?:HTMLElement)=>{
    el.required=true
    const label=tag('label','formLabel',text)
    el.id=label.htmlFor='auth-'+text
    return box('field',label,box('inputWrap',icon(art),el,extra))
  }
  const submit=tag('button','primary submit',register?'注册并登录':'登录')
  submit.type='submit'
  const error=box('errorText');error.setAttribute('role','alert')
  const form=tag('form','authForm',
    box('headline',tag('h1','',register?'创建私人账号':'登录 PaDesk'),
      help(register?'向 PaCore 管理员索取成员邀请码。账号名限 3 至 32 位英文字母、数字、点、减号和下划线。':'请用 PaCore 账号登录。首次使用需从可信设备批准。此浏览器保留加密设备密钥，清除站点数据会失去本机历史的解密能力。')),
    field('用户名',UserRound,user),field('密码',LockKeyhole,password,toggle),field('本机名称',Laptop,device),
    register&&field('邀请码',KeyRound,code),error,submit,
    command(register?'返回登录':'使用邀请码注册',register?ChevronLeft:undefined,()=>auth(!register),'linkBtn'))
  // Warm up only when a user starts filling in the form. Credentials stay
  // in the form until the complete client (including cryptography) is ready.
  form.addEventListener('focusin',()=>{void import('./client').catch(()=>{})},{once:true})
  form.onsubmit=async event=>{
    event.preventDefault()
    if(submit.disabled)return
    error.textContent=''
    if(!/^[a-z0-9_.-]{3,32}$/i.test(user.value.trim())){error.textContent='用户名需为 3 至 32 位字母、数字、点、减号或下划线';user.focus();return}
    if([...password.value].length<12){error.textContent='密码至少需要 12 个字符';password.focus();return}
    if(!device.value.trim()){error.textContent='请填写设备名称';device.focus();return}
    submit.disabled=true;submit.textContent='正在连接…'
    const switcher=form.querySelector<HTMLButtonElement>('.linkBtn')!
    switcher.disabled=true
    try{
      const client=await import('./client')
      if(current!==api)return
      await current.login(user.value,password.value,device.value,register?code.value.trim():undefined)
      localStorage.setItem('view.name',device.value.trim())
      password.value='';code.value=''
      await enter(current,client)
    }catch(e){error.textContent=friendly(e)}
    finally{submit.disabled=false;switcher.disabled=false;submit.textContent=register?'注册并登录':'登录'}
  }
  root.replaceChildren(box('auth',hero,box('authBody',btn('外观',Palette,appearance,'appearance'),form)))
}
apply()
auth()
window.addEventListener('pagehide',()=>{if(api.signedIn)signOut()})
if('serviceWorker' in navigator && import.meta.env.PROD)void navigator.serviceWorker.register('/sw.js',{updateViaCache:'none'}).catch(()=>{})


