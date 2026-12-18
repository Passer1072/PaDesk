import {Check,ChevronLeft,ChevronRight,RefreshCw,RotateCcw} from 'lucide'
import {ServiceError,friendly,type Api} from './api'
import {humanSize,validId,type User} from './types'
import {box,btn,command,icon,input,sheet,span,tag} from './ui'

interface Member extends User {
  reserved_bytes:number; default_bytes:number; custom_quota:boolean
}
interface Pool {
  capacity_bytes:number; unassigned_bytes:number; users:Member[]
}

// Conversion is intentionally decimal and string-based. The final byte must
// survive switching between units or reviewing a fractional default quota.
export function decimal(bytes:number,precision:number){
  const s=String(bytes).padStart(precision+1,'0')
  const part=s.slice(-precision).replace(/0+$/,'')
  return s.slice(0,-precision)+(part?'.'+part:'')
}
export function bytes(text:string,precision:number){
  const value=text.trim()
  if(value.length>28||!/^\d+(?:\.\d+)?$/.test(value))return -1
  const [integer,part='']=value.split('.')
  if(part.length>precision)return -1
  const result=Number(integer+part.padEnd(precision,'0'))
  return Number.isSafeInteger(result)?result:-1
}
const exact=(n:number)=>n>=1e9?decimal(n,9)+' GB':n>=1e6?decimal(n,6)+' MB':n>=1e3?decimal(n,3)+' KB':n+' B'
function validate(pool:Pool,self:string){
  const ids=new Set<string>(),cap=pool.capacity_bytes
  let sum=pool.unassigned_bytes
  const invalid=()=>{throw Error('未能核对成员容量，请刷新或检查 PaCore 版本')}
  if(!Array.isArray(pool.users)||!Number.isSafeInteger(cap)||cap<1||cap>2**50||
     !Number.isSafeInteger(sum)||sum<0||sum>cap)invalid()
  for(const r of pool.users){
    if(!validId(r.id)||ids.has(r.id)||r.role!==(r.id===self?'owner':'member')||
       !/^[a-z0-9._-]{3,32}$/i.test(r.username)||typeof r.custom_quota!=='boolean'||
       ![r.used_bytes,r.reserved_bytes,r.default_bytes,r.quota_bytes].every(n=>Number.isSafeInteger(n)&&n>=0&&n<=cap)||
       r.used_bytes+r.reserved_bytes>r.quota_bytes||r.quota_bytes>cap-sum)invalid()
    sum+=r.quota_bytes;ids.add(r.id)
  }
  if(!ids.has(self)||sum!==cap)invalid()
}
const summary=(key:string,value:string)=>box('row quotaLine',span('muted',key),tag('strong','',value))

export async function memberCapacity(api:Api,notice=''){
  if(!api.signedIn||api.me.user.role!=='owner')return
  const {d,content}=sheet('成员容量','已分配的额度包括已用空间和上传预留。修改配额不会清理文件。恢复默认后，该账号跟随 PaCore 设置。')
  d.classList.add('membersSheet')
  const again=()=>memberCapacity(api)
  const refresh=btn('刷新成员容量',RefreshCw,again)
  d.querySelector('.sheetHead')!.lastElementChild!.before(refresh)
  const rows=box('memberRows')
  const status=span('muted','正在读取…')
  content.append(status)
  refresh.disabled=true
  try{
    const pool=await api.get<Pool>('/admin/users')
    if(!d.open)return
    validate(pool,api.me.user.id)
    const meter=tag('progress','')
    meter.setAttribute('aria-label','已分配')
    meter.max=pool.capacity_bytes;meter.value=pool.capacity_bytes-pool.unassigned_bytes
    const totals=box('poolStats',summary('可分配',exact(pool.unassigned_bytes)),summary('总容量',exact(pool.capacity_bytes)))
    content.replaceChildren(totals,meter)
    if(notice)content.append(span('errorText',notice))
    for(const user of pool.users){
      const row=command('调整 @'+user.username,undefined,()=>edit(api,pool,user),'memberRow',true)
      row.replaceChildren(box('memberInfo',box('row',tag('strong','cut','@'+user.username),
        user.id===api.me.user.id?span('muted','本人'):user.custom_quota&&span('muted','自定义')),
        span('muted memberMeta','已用 '+humanSize(user.used_bytes)+' · 预留 '+humanSize(user.reserved_bytes))),
        span('memberAmount',exact(user.quota_bytes)),icon(ChevronRight))
      rows.append(row)
    }
    content.append(rows)
  }catch(e){
    if(d.open)content.replaceChildren(span('errorText',friendly(e)),command('重试',RefreshCw,again,'subtle'))
  }finally{refresh.disabled=false}
}

function edit(api:Api,pool:Pool,person:Member,prior?:{value:string;digits:number}){
  const {d,content}=sheet('调整容量','使用十进制单位。1 GB 等于 1,000 MB。零额度保留账号，不能上传非空文件。')
  d.classList.add('quotaEditor')
  const min=person.used_bytes+person.reserved_bytes,max=person.quota_bytes+pool.unassigned_bytes
  let precision=prior?.digits??9
  const amount=input('新容量','text')
  amount.inputMode='decimal';amount.maxLength=28;amount.autocomplete='off'
  amount.value=prior?.value??decimal(person.quota_bytes,precision)
  const range=span('quotaRange muted','')
  range.setAttribute('aria-live','polite')
  const issue=(n:number)=>{
    if(n<0)return '请填写精确到字节的非负数字'
    if(n<min)return '已用和预留共 '+exact(min)+'，不能再减'
    if(n>max)return '剩余可分配容量不足，最多可设 '+exact(max)
    return ''
  }
  const preview=(reset:boolean)=>{
    const n=reset?person.default_bytes:bytes(amount.value,precision)
    const error=issue(n)
    if(error){range.classList.add('errorText');range.textContent=error;return}
    if(!reset&&person.quota_bytes===n)return
    const back=()=>edit(api,pool,person,{value:amount.value,digits:precision})
    const {d:dialog,content:confirm}=sheet(reset?'恢复默认容量':'确认调整容量')
    dialog.classList.add('quotaEditor')
    const no=command('取消',undefined,back,'subtle')
    const yes=command('确认保存',Check,async()=>{
      yes.disabled=no.disabled=true
      try{
        const result=await api.post<{ok:boolean}>('/admin/users/'+person.id+'/quota',{
          quota_bytes:n,expected_quota_bytes:person.quota_bytes,reset
        })
        if(!result.ok)throw Error()
        if(api.me.user.id===person.id)await api.refresh()
        if(dialog.open)await memberCapacity(api)
      }catch(e){
        if(!dialog.open||api.signal.aborted)return
        await memberCapacity(api,e instanceof ServiceError&&e.status===409?'额度或占用已变化，请重新确认':'未确认保存结果，请核对最新容量')
      }
    },'primary')
    confirm.append(tag('strong','quotaTarget','@'+person.username),
      summary('当前',exact(person.quota_bytes)),summary('调整后',exact(n)),
      summary('剩余可分',exact(max-n)),box('actions',no,yes))
    no.focus()
  }
  const gb=command('GB',undefined,()=>switchUnit(9))
  const mb=command('MB',undefined,()=>switchUnit(6))
  const next=command('下一步',ChevronRight,()=>preview(false),'primary')
  const cancel=command('返回',ChevronLeft,()=>memberCapacity(api),'subtle')
  const reset=command('恢复默认',RotateCcw,()=>preview(true),'subtle')
  reset.disabled=!person.custom_quota
  const update=()=>{
    const n=bytes(amount.value,precision)
    const warning=issue(n)
    gb.classList.toggle('selected',precision===9);mb.classList.toggle('selected',precision===6)
    gb.setAttribute('aria-pressed',String(precision===9));mb.setAttribute('aria-pressed',String(precision===6))
    range.classList.toggle('errorText',!!warning)
    range.textContent=warning||'可设 '+exact(min)+' – '+exact(max)
    next.disabled=!!warning||n===person.quota_bytes
  }
  const switchUnit=(digits:number)=>{
    const n=bytes(amount.value,precision)
    if(n>=0)amount.value=decimal(n,digits)
    precision=digits;update()
  }
  amount.oninput=update
  amount.onkeydown=e=>{if(e.key==='Enter'&&!e.isComposing&&!next.disabled)next.click()}
  content.append(tag('strong','quotaTarget','@'+person.username),
    box('poolStats',summary('当前',exact(person.quota_bytes)),summary('默认',exact(person.default_bytes))),
    box('row amountField',amount,box('segmented',gb,mb)),range,box('actions quotaActions',reset,cancel,next))
  update()
}

