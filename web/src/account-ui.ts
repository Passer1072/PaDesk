import {Check,Copy,KeyRound,ShieldCheck,X} from 'lucide'
import type {Api} from './api'
import {fingerprint} from './keys'
import type {Model} from './model'
import {validId} from './types'
import {box,command,confirm,input,option,sheet,span,tag,toast} from './ui'

type RecoveryRequest={id:string;username:string;user_id:string;device_id:string;name:string;platform:string;
  public_key:string;created_at:number;expires_at:number;status:string}
const danger='恢复会撤销本账号其他所有设备的授权并结束会话。已经保存在其他设备的本机记录和文件不会被远程删除。'
const expiry=(time:number)=>new Date(time*1000).toLocaleString('zh-CN',{hour12:false})

export function lost(api:Api,leave:()=>void){
  const {content,d}=sheet('找回账号','仅在已无法使用任何可信设备时申请。仍能使用旧设备时，请在旧设备上核对本机指纹并批准。')
  const status=span('muted','正在核对恢复条件…')
  const instruction=box('warning',danger+' 获批后请在 10 分钟内用本机和原密码重新登录。')
  const apply=command('申请管理员批准',ShieldCheck,async()=>{
    const result=await api.post<{status:string;expires_at:number}>('/auth/recovery')
    if(!d.open)return
    if(result.status!=='pending')throw Error('申请状态已变更，请重新核实')
    apply.disabled=true
    status.textContent='等待管理员批准 · '+expiry(result.expires_at)+' 前有效'
  },'danger')
  apply.disabled=true
  content.append(tag('strong','',api.me.device.name),tag('code','fingerprint',fingerprint(api.me.device.public_key)),
    instruction,status,apply)
  void api.get<{request:RecoveryRequest|null}>('/auth/recovery').then(({request})=>{
    if(!d.open)return
    if(request?.status==='pending'&&request.expires_at>Date.now()/1000)
      status.textContent='等待管理员批准 · '+expiry(request.expires_at)+' 前有效'
    else{status.textContent='';apply.disabled=false}
  }).catch(()=>{if(d.open)status.textContent='恢复申请暂不可用，请先在已授权的设备上设置恢复密钥。'})
  if(api.me.user.role==='owner'){
    const code=input('管理员应急码','password','输入离线保存的应急码')
    code.autocomplete='off';code.spellcheck=false
    const use=command('用应急码恢复',KeyRound,async()=>{
      if(!code.value.trim())throw Error('请填写应急码')
      const body={code:code.value.trim()};code.value=''
      const result=await api.post<{status:string}>('/auth/recovery',body)
      if(result.status!=='approved')throw Error('应急码未获确认')
      if(api.signedIn){leave();toast('已批准，请在 10 分钟内用原密码登录')}
    },'danger')
    content.append(code,use)
  }
}

function passwordChange(m:Model){
  if(!m.drive.ready)throw Error('请在账号密钥就绪后修改密码')
  const {content,d}=sheet('修改密码','本机保留加密聊天记录。在其他浏览器下次登录时，可能还需要本机原密码来解锁旧记录。')
  const prior=input('原密码','password'),next=input('新密码','password','新密码，至少 12 个字符'),repeat=input('再次输入新密码','password')
  prior.autocomplete='current-password';next.autocomplete=repeat.autocomplete='new-password'
  const submit=command('确认修改',Check,async()=>{
    if(!prior.value)throw Error('请填写原密码')
    if(next.value!==repeat.value)throw Error('两次输入的新密码不一致')
    if([...next.value].length<12||new TextEncoder().encode(next.value).length>1024)throw Error('新密码至少 12 个字符，最多 1024 字节')
    const action=m.api.changePassword(prior.value,next.value,key=>m.drive.recovery(key))
    prior.value=next.value=repeat.value=''
    await action
    if(d.open)d.close()
    if(m.api.signedIn)toast('密码已修改，其他会话已退出')
  },'primary')
  content.append(prior,next,repeat,box('warning','修改后，其他设备和其他浏览器标签页需重新登录。请保管好原密码。'),submit)
  d.addEventListener('close',()=>{prior.value=next.value=repeat.value=''},{once:true})
  repeat.onkeydown=e=>{if(e.key==='Enter'&&!e.isComposing)submit.click()}
  prior.focus()
}
function ownerCode(api:Api){
  confirm('生成管理员应急码','生成后旧应急码立即失效。应急码仅显示一次，请离线保存。','生成应急码',async()=>{
    const {code}=await api.post<{code:string}>('/admin/recovery/code')
    if(!code||!api.signedIn)throw Error('未能生成应急码')
    const {content}=sheet('管理员应急码')
    content.append(box('warning','仅显示一次。请离线保存，勿转发或截屏分享。'),tag('code','fingerprint',code),
      command('复制应急码',Copy,async()=>{await navigator.clipboard.writeText(code);toast('已复制，请离线保存')},'primary'))
  })
}
async function approvals(api:Api){
  const {d,content}=sheet('账号恢复审批','请通过独立可信渠道核对申请人和设备的完整指纹。管理员不会获取成员的解密密钥。')
  const {requests}=await api.get<{requests:RecoveryRequest[]}>('/admin/recovery')
  if(!d.open)return
  const pending=requests.filter(r=>validId(r.id)&&r.status==='pending'&&r.expires_at>Date.now()/1000)
  if(!pending.length)content.append(box('empty','暂无恢复申请'))
  for(const r of pending){
    const details=()=>box('identity',tag('strong','block','@'+r.username+' · '+r.name),span('muted',r.platform+' · '+expiry(r.expires_at)+' 前有效'),
      tag('code','fingerprint',fingerprint(r.public_key)))
    const act=(approve:boolean)=>{
      const {content,d}=sheet(approve?'批准账号恢复':'拒绝账号恢复')
      const checked=tag('input','check');checked.type='checkbox'
      const submit=command(approve?'撤销旧授权并批准':'确认拒绝',undefined,async()=>{
        if(approve&&!checked.checked)throw Error('请先核对申请人和完整设备指纹')
        await api.post('/admin/recovery/'+r.id,{approve})
        if(d.open)d.close()
        toast(approve?'已批准，请提醒申请人在 10 分钟内重新登录':'已拒绝申请')
      },'danger')
      if(approve){
        submit.disabled=true
        checked.onchange=()=>{submit.disabled=!checked.checked}
      }
      content.append(details(),box('warning',approve?danger+' 仅本次申请的设备可用原密码重新登录。':'申请人的现有设备授权和登录状态不会改变。'))
      if(approve)content.append(tag('label','row',checked,'已核对申请人和完整设备指纹'))
      content.append(box('actions',command('取消',undefined,()=>d.close(),'subtle'),submit))
    }
    content.append(details(),box('actions',command('拒绝',X,()=>act(false),'subtle'),command('核对并批准',ShieldCheck,()=>act(true),'primary')))
  }
}
export function security(m:Model){
  const {content}=sheet('账号安全','修改密码会重新保护账号恢复密钥。设备下线和撤销授权请在对应设备的详情页操作。')
  content.append(option('修改密码',KeyRound,()=>passwordChange(m)))
  if(m.user.role==='owner')content.append(option('账号恢复审批',ShieldCheck,()=>approvals(m.api)),
    option('生成管理员应急码',KeyRound,()=>ownerCode(m.api)))
}
