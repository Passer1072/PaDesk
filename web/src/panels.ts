import {
  Plus,UserRoundPlus,Check,Copy,Trash2,Pause,Play,X,Download,FolderOpen,LogOut,
  Palette,Server,HardDrive,Pencil,Pin,PinOff,ShieldCheck,Unlink,ArrowDown,ArrowUp,Link2,Cloud,Upload,UserRound,Folder,ChevronDown,
  RefreshCw,Search,Wifi,WifiOff,MessageCircle,ZoomIn,ZoomOut
} from 'lucide'
import {box,tag,avatar,identity,span,input,formatTime,option,icon,confirm,help,btn,command,close,sheet,toast,report} from './ui'
import {fingerprint} from './keys'
import {appearance} from './preferences'
import {Model} from './model'
import {memberCapacity} from './quotas'
import {security} from './account-ui'
import {StoragePanel} from './storage'
import {photoCanvas} from './photos'
import {humanSize,validId,type Device} from './types'
import {validate,type Job} from './files'
import {canSendNow,ended,offerStatus} from './offers'
import type {DriveScope,DriveDetail,DriveItem,DrivePage} from './drive'

const progressBytes=(j:Job)=>Math.min(j.size,j.done+(j.inFlight??0))
const progressText=(j:Job)=>{
  if(j.stop)return '正在暂停'
  if(j.phase==='waiting')return '已排队'
  if(j.route==='small'&&j.stage==='connecting')return '直连未通，正在用加密备用通道'
  if(j.route==='device'&&j.stage==='connecting')return '正在连接发送设备'
  if(j.stage==='connecting')return '正在连接文件通道'
  if(j.stage==='committing')return '正在确认归档'
  if(j.stage==='verifying')return '正在校验'
  const preparing=j.phase==='preparing'||j.stage==='preparing'
  const action=preparing?'正在加密':j.route==='small'?'加密备用通道':j.route==='device'?'设备直传':j.mode==='up'?'正在归档':'正在接收'
  const percent=j.size?Math.min(99,Math.floor(100*progressBytes(j)/j.size)):0
  return j.size?action+' · '+percent+'%':action
}
const failedText=(j:Job)=>{
  if(j.quota)return '云盘空间不足'
  if(j.route==='small')return '加密备用通道未完成'
  if(j.stage==='connecting'){
    if(/本机分块|缓存|清单|不可用|无权|不匹配|已被删除/.test(j.reason))return j.mode==='up'?'归档未完成':'接收未完成'
    return '文件通道连接失败'
  }
  if(j.stage==='committing')return '归档结果待确认'
  if(j.stage==='verifying')return '校验未完成'
  if(j.stage==='preparing'||!j.task)return '准备文件失败'
  return j.mode==='up'?'归档中断':'接收中断'
}
const sentText='已归档 · 消息已发送'
const invitationText=(j:Job)=>{
  const o=j.offer
  if(o&&ended(o))return offerStatus(o,j.mode==='up')
  if(j.phase==='paused')return j.confirmed?'邀请已发 · 已暂停':'已暂停'
  if(j.phase==='queued')return j.mode==='down'?'下载排队中':(o?.delivered?'对方已接收 · ':'')+'归档排队中'
  if(j.phase==='failed')return j.stage==='offering'?'邀请结果待确认':j.mode==='down'?'接收未完成':
    (o?.delivered?'对方已接收 · ':'')+'归档未完成'
  if(j.stage==='offering')return '正在发送邀请'
  if(j.phase==='done'&&j.output)return '已校验'+(j.directBytes?' · 设备直传 '+humanSize(j.directBytes):'')
  if(o&&(j.phase==='done'||j.phase==='offered'))return offerStatus(o,j.mode==='up')
  if(j.phase==='waiting'||j.stage==='offered')return o?offerStatus(o,j.mode==='up'):'等待确认'
  return (j.mode==='up'&&o?.delivered?'对方已接收 · ':'')+progressText(j)
}
// A confirmed message is not evidence of receipt or a saved copy.
export function pendingText(j:Job){
  if(j.task?.offer)return invitationText(j)
  if(j.confirmed)return sentText
  const stopped=j.phase==='failed'||j.phase==='paused'||j.phase==='done'
  if(j.stage==='sending')return stopped?'已归档 · 发送结果待确认':'已归档 · 正在发送'
  if(j.archived)return '已归档 · 待发送'
  if(j.phase==='done')return '发送结果待确认'
  if(j.phase==='failed')return '未发送 · '+failedText(j)
  if(j.phase==='paused')return j.stage==='committing'?'未发送 · 归档结果待确认':'未发送 · 已暂停'
  if(j.phase==='waiting')return '待发送 · 已排队'
  return progressText(j)
}
export function jobText(j:Job){
  if(j.task?.offer)return invitationText(j)
  if(j.mode==='up'&&j.confirmed)return '已归档'
  if(j.phase==='done')return j.mode==='up'?'已归档':j.directBytes?'已校验 · 设备直传 '+humanSize(j.directBytes):'已校验'
  if(j.mode==='up'&&j.archived)return '已归档 · 清单待同步'
  if(j.phase==='failed')return failedText(j)
  if(j.phase==='paused')return j.stage==='committing'?'归档结果待确认':'已暂停'
  return progressText(j)
}
function jobStatus(j:Job,toDevice:boolean){
  const status=toDevice?pendingText(j):jobText(j)
  const line=span(j.phase==='failed'?'errorText':'jobText','')
  if(status===sentText)line.append(span('','已归档'),' · 消息已发送')
  else line.textContent=status
  if(j.phase==='failed'&&j.reason){
    const reason=j.reason.replace('未连接到 PaCore，请检查网络并重试','请求未完成，请检查网络后重试')
      .replace('当前网络无法直连 PaCore，进度已保留。可切换网络后重试。','进度已保留，可切换网络后继续')
      .replace('PaCore 直连已中断，请续传','请检查网络后继续传输')
    if(!status.includes(reason))line.append(' · '+reason)
  }
  return line
}
function quota(page:DrivePage,openHistory:()=>void){
  const {used_bytes:used,quota_bytes:limit,reserved_bytes:reserved,available_bytes:available}=page
  const full=available===0&&limit>0
  const fileLimit=page.file_quota_bytes??limit
  const label=!limit?'未分配容量':!fileLimit?'未分配文件额度':full?(reserved?'暂无可用容量':'已满，请清理'):available<fileLimit*.1?'剩余不足 10%':'云端用量'
  const meter=tag('progress','')
  meter.max=Math.max(1,limit);meter.value=used
  meter.setAttribute('aria-label','已用容量')
  const amount='已用 '+humanSize(used)+' / '+humanSize(limit)
  meter.setAttribute('aria-valuetext',amount)
  const summary=box('quota',box('row',span('grow',label),span('',amount)),meter)
  summary.classList.toggle('full',full)
  const history=page.chat_bytes
  if(history!==undefined&&Number.isSafeInteger(history)&&history>=0&&history<=used){
    const files=used-history
    const detail=command('聊天记录',MessageCircle,openHistory,'historyUsage')
    detail.append(tag('strong','',humanSize(history)))
    detail.setAttribute('aria-description',history.toLocaleString('zh-CN')+' 字节')
    const fileLabel=span('fileUsage','文件 '+humanSize(files)+(page.file_quota_bytes!=null?' / '+humanSize(page.file_quota_bytes):''))
    fileLabel.title=files.toLocaleString('zh-CN')+' 字节'
    summary.append(box('driveBreakdown',fileLabel,detail))
  }
  if(reserved)summary.append(span('muted','上传预留 '+humanSize(reserved)+' · 可用 '+humanSize(available)))
  return summary
}
function details(d:Device){
  return box('identity',box('row',avatar(d),box('grow',tag('strong','block',d.name),span('muted',identity(d)))),
    tag('code','fingerprint',fingerprint(d.public_key)))
}
const fileName=(j:Job)=>j.name+(j.task?.kind==='folder'?'.zip':'')
// Ellipsize only the stem. The final extension must remain visible before
// saving, including on narrow screens where the action buttons take priority.
function showName(label:HTMLElement,name:string){
  label.title=name
  const ext=/\.[a-z0-9]{1,10}$/i.exec(name)?.[0]
  if(!ext||ext===name){
    label.style.removeProperty('display')
    label.textContent=name
    return
  }
  label.style.display='flex'
  const suffix=tag('bdi','',ext)
  suffix.style.flex='none'
  label.replaceChildren(span('cut',name.slice(0,-ext.length)),suffix)
}
// Keep both ends of the file list on a row boundary at rest. Measure the
// actual controls (safe areas, translations, user fonts and warnings included).
function fitDrive(d:HTMLDialogElement,body:HTMLElement,list:HTMLElement){
  const px=(v:string)=>parseFloat(v)||0
  let frame=0
  let anchor:HTMLElement|null=null
  const release=()=>{anchor=null}
  // Keep the last explicit selection visible through a toolbar change or
  // rotation. A deliberate scroll or focus change takes priority.
  list.addEventListener('wheel',release,{passive:true})
  list.addEventListener('pointerdown',release,{passive:true})
  list.addEventListener('touchstart',release,{passive:true})
  list.addEventListener('keydown',event=>{
    if(['ArrowUp','ArrowDown','PageUp','PageDown','Home','End','Tab'].includes(event.key))release()
  })
  list.addEventListener('focusin',event=>{
    if(event.target instanceof Element&&!anchor?.contains(event.target))release()
  })
  list.addEventListener('change',event=>{
    const field=event.target
    if(!(field instanceof HTMLInputElement)||!field.matches('.check'))return
    anchor=field.checked?field.closest<HTMLElement>('.driveRow'):null
    schedule()
  })
  const resize=()=>{
    frame=0
    if(!d.open)return
    const row=Array.from(list.querySelectorAll<HTMLElement>('.driveRow')).find(el=>el.offsetHeight)
    if(!row){list.style.removeProperty('height');return}
    const modal=getComputedStyle(d),layout=getComputedStyle(body)
    const sheetHead=d.querySelector('.sheetHead')!.getBoundingClientRect().height
    const around=Array.from(body.children).filter(c=>c!==list&&c.getBoundingClientRect().height)
      .reduce((n,c)=>n+c.getBoundingClientRect().height+px(layout.rowGap),0)
    const free=px(modal.maxHeight)-px(modal.borderTopWidth)-px(modal.borderBottomWidth)
      -sheetHead-around-px(layout.paddingTop)-px(layout.paddingBottom)
    const step=px(getComputedStyle(list).rowGap),line=row.getBoundingClientRect().height
    const total=list.querySelectorAll('.driveRow:not([hidden]),.subtle').length
    const rows=Math.max(1,Math.min(total,8,Math.floor((free+step+.1)/(line+step))))
    const h=rows*(line+step)-step
    list.style.height=h+'px'
    list.style.setProperty('--row',line+'px')
    if(anchor){
      if(!list.contains(anchor)||anchor.hidden||!anchor.querySelector('input.check:checked'))return release()
      const target=anchor.getBoundingClientRect(),view=list.getBoundingClientRect()
      if(target.bottom>view.bottom+.5)list.scrollTop+=target.bottom-view.bottom
      else if(target.top<view.top-.5)list.scrollTop+=target.top-view.top
    }
  }
  const schedule=()=>{if(!frame)frame=requestAnimationFrame(resize)}
  const observer=new ResizeObserver(schedule)
  for(const el of [...body.children,d.querySelector('.sheetHead')!])observer.observe(el)
  const changes=new MutationObserver(schedule)
  changes.observe(list,{childList:true,subtree:true,attributes:true,attributeFilter:['hidden']})
  window.addEventListener('resize',schedule)
  window.visualViewport?.addEventListener('resize',schedule)
  d.addEventListener('close',()=>{
    window.removeEventListener('resize',schedule)
    window.visualViewport?.removeEventListener('resize',schedule)
    observer.disconnect();changes.disconnect();cancelAnimationFrame(frame)
  },{once:true})
  schedule()
}
export class Panels {
  private jobsView?:HTMLElement
  private jobRows=new Map<Job,{row:HTMLElement;buttons:string}>()
  private previewId?:string
  refreshCapacity=()=>{}
  private current=0
  constructor(private m:Model,private open:(d:Device)=>void,private logout:()=>void){}
  invite(){
    const synced=this.m.self.account_friend!==undefined
    const {content}=sheet('添加设备或好友',synced?
      '用成员邀请码注册新账号。好友码限用一次，建立好友后双方已批准的设备都可聊天和收发文件。直连仍需逐台同意。':
      '在你的其他设备上登录同一账号即可申请加入。成员邀请码用于新账号注册，好友码只绑定两台设备，均限使用一次。')
    const issue=async(member:boolean)=>{
      const result=await this.m.api.post<{code:string;expires_at:number}>(member?'/auth/invites':'/contacts/invites')
      const {content}=sheet(member?'成员邀请码':synced?'账号好友码':'本机好友码')
      content.append(tag('code','fingerprint',result.code),span('muted',formatTime(result.expires_at)+' 失效'),
        command('复制',Copy,async()=>{await navigator.clipboard.writeText(result.code);toast('已复制')},'primary'))
    }
    if(this.m.user.role==='owner')content.append(option('邀请新成员',UserRoundPlus,()=>issue(true)))
    content.append(option('生成好友码',Link2,()=>issue(false)))
    const code=input('好友码','text','输入对方的好友码')
    code.spellcheck=false;code.autocapitalize='off'
    content.append(box('inlineInput',code,btn('添加好友',Plus,async()=>{
      if(!code.value.trim())throw Error('请输入好友码')
      await this.m.api.post('/contacts/accept',{code:code.value.trim()})
      await this.m.refresh();close();toast(synced?'已添加好友':'已添加好友设备')
    },'primary')))
    const pending=this.m.ordered().filter(d=>d.status==='pending')
    if(pending.length)content.append(tag('h3','subheading','待批准'))
    for(const device of pending)content.append(option(device.name,ShieldCheck,()=>this.approve(device)))
  }
  approve(d:Device){
    const {content}=sheet('批准新设备')
    content.append(details(d),
      box('warning','仅在两端指纹完全一致时批准。新设备可读取你的云端文件'+(this.m.archive.supported?'和聊天记录':'')+'，并使用获授权的服务。'),
      box('actions',command('拒绝',X,()=>this.revoke(d),'subtle'),
        command('批准设备',Check,async()=>{
          const current=this.m.devices.get(d.id)
          if(current?.public_key!==d.public_key || current.status!=='pending')throw Error('申请状态已变更，请重新核对')
          await this.m.api.post('/devices/'+d.id+'/approve')
          await this.m.refresh();close();toast('已批准设备')
        },'primary')))
  }
  revoke(d:Device){
    const own=d.user_id===this.m.user.id
    const impact=this.m.archive.supported?'设备将立即下线，重新登录须再次批准。其他已批准设备可继续访问云端数据。已保存的本机记录和文件不会被远程删除。':'这台设备将立即退出，原密钥不能再登录。'
    confirm(own?'撤销设备授权':'移除好友设备',box('',details(d),box('warning',own?impact:d.account_friend?
      '你的所有设备将与这台好友设备断开，无法继续互发消息或下载会话附件。重新添加需要新的好友码。':'双方将无法继续互发消息或下载会话中的附件。')),
      own?'撤销授权':'移除',async()=>{
        if(own)await this.m.api.post('/devices/'+d.id+'/revoke')
        else await this.m.api.remove('/contacts/'+d.id)
        await this.m.refresh()
      },true)
  }
  rename(d:Device){
    const {content}=sheet('重命名设备')
    const name=input('设备名称')
    name.value=d.name;name.maxLength=48
    content.append(name,command('保存',Check,async()=>{
      if(!name.value.trim())throw Error('请填写设备名称')
      await this.m.api.post('/devices/'+d.id+'/rename',{name:name.value.trim()})
      if(d.id===this.m.self.id){
        localStorage.setItem('view.name',name.value.trim())
        await this.m.api.refresh()
      }
      await this.m.refresh();close()
    },'primary'))
    name.select()
  }
  device(d:Device){
    if(d.status==='pending'){this.approve(d);return}
    const {content}=sheet('设备详情','设备指纹用于核对加密身份。你可以通过另一条可信渠道比较这组字符。')
    const pinned=!!this.m.conversations.find(c=>c.device_id===d.id)?.pinned
    content.append(details(d),option('进入会话',MessageCircle,()=>{close();this.open(d)}),
      option(pinned?'取消置顶':'置顶会话',pinned?PinOff:Pin,async()=>{
        await this.m.api.post('/conversations/'+d.id+'/pin',{pinned:!pinned})
        await this.m.refresh();close();toast(pinned?'已取消置顶':'已置顶')
      }))
    if(d.user_id===this.m.user.id)content.append(option('重命名',Pencil,()=>this.rename(d)))
    else{
      content.append(option('管理好友',UserRound,()=>this.friend(d)))
      const direct=(allow:boolean)=>confirm(allow?'允许直连':'关闭直连',
        allow?'双方同意后，旧版附件可通过这两台设备直连，彼此可见公网和局域网地址。新文件邀请仍需逐件接收。':
          '将撤销设备间的长期授权并停止正在进行的直连。以后仍可点击接收单个文件，PaCore 归档不受影响。',allow?'允许':'关闭',
        async()=>{
          const r=await this.m.api.post<{allowed:boolean}>('/contacts/'+d.id+'/direct',{allow})
          await this.m.refresh()
          close();toast(!allow?'已关闭直连':r.allowed?'双方已同意':'等待对方同意')
        })
      const requested=d.direct_requested??d.direct_allowed
      if(!requested)content.append(option('允许共享直连地址',Wifi,()=>direct(true)))
      if(requested||d.direct_requested===undefined)content.append(option(requested&&!d.direct_allowed?'等待对方同意 · 撤销申请':'撤销直连许可',WifiOff,()=>direct(false)))
    }
    if(d.user_id===this.m.user.id&&this.m.archive.supported)content.append(option('远程下线',LogOut,()=>
      confirm('远程下线',box('',details(d),box('warning','立即结束该设备上的会话。保留设备授权，之后可以重新登录。')),'确认下线',async()=>{
        await this.m.api.post('/devices/'+d.id+'/logout')
        await this.m.refresh()
      },true)))
    content.append(option(d.user_id===this.m.user.id?'撤销设备授权':'移除好友设备',Unlink,()=>this.revoke(d)))
  }
  account(){
    const {content}=sheet('我的账号','设备密钥用登录密码加密后存放在此浏览器。清除网站数据会删除本机密钥。')
    content.append(details(this.m.self),option('本机名称',Pencil,()=>this.rename(this.m.self)),
      ...(this.m.api.accountSupported?[option('账号安全',ShieldCheck,()=>security(this.m))]:[]),
      option('云盘',HardDrive,()=>this.transfers(2)),
      option('存储管理',HardDrive,()=>new StoragePanel(this.m,s=>this.cloud(s)).show('local')),
      ...(this.m.user.role==='owner'?[option('成员容量',Cloud,()=>memberCapacity(this.m.api))]:[]),
      option('外观',Palette,appearance),
      option('PaCore 服务',Server,()=>this.services()),
      command('退出登录',LogOut,()=>confirm('退出登录','本机密钥会保留。未完成的传输可以在下次登录后继续。','退出登录',this.logout),'subtle'))
  }
  async services(){
    const {content}=sheet('PaCore 服务','仅能调用 PaCore 管理员预先登记的服务和操作。')
    const payload=await this.m.api.get<{services:{id:string;name:string;actions:string[]}[]}>('/services')
    if(!payload.services.length)content.append(box('empty','还没有接入服务'))
    for(const s of payload.services){
      content.append(tag('h3','subheading',icon(Server),s.name))
      for(const action of s.actions)content.append(option(action,Play,()=>confirm('执行服务操作',s.name+' · '+action,'执行',async()=>{
        const r=await this.m.api.post<{ok:boolean;status:number}>('/actions',{service:s.id,action})
        if(!r.ok)throw Error('服务返回 '+r.status)
        close();toast('执行成功')
      })))
    }
  }
  transfers(tab=0,previewId?:string){
    if(tab===2){this.cloud();return}
    const {d,content}=sheet('传输记录','“已归档”表示云盘收齐了文件。“消息已发送”表示服务器接受了消息，无法据此判断对方是否已保存。发送结果待确认时，点继续传输核对原任务。接收文件校验后，还需选择保存位置。')
    const bar=box('segmented')
    this.current=tab;this.previewId=previewId
    const view=this.jobsView=box('list jobs')
    this.jobRows.clear()
    d.addEventListener('close',()=>{
      if(this.jobsView===view){this.jobsView=undefined;this.jobRows.clear();this.previewId=undefined}
    },{once:true})
    for(const [i,text] of ['全部传输','未完成','云盘'].entries())
      bar.append(command(text,undefined,()=>this.transfers(i),i===tab?'selected':''))
    content.append(bar,view)
    this.updateJobs()
  }
  updateJobs(){
    const view=this.jobsView
    if(!view?.isConnected||!view.closest('dialog[open]')||this.current===2)return
    // Only the item that opened this sheet may open a preview on completion.
    // Changing tabs or dismissing the sheet cancels the preview intent.
    const requested=this.previewId&&this.m.files.jobs.get(this.previewId)
    if(requested&&requested.output&&requested.phase==='done'){
      this.previewId=undefined
      this.preview(requested)
      return
    }
    const list=[...this.m.files.jobs.values()].reverse().filter(j=>!this.current||j.phase!=='done')
    // A progress tick must not detach the button under the pointer or keyboard focus.
    const next=new Map<Job,{row:HTMLElement;buttons:string}>()
    let restore:HTMLElement|null=null
    for(const j of list){
      const old=this.jobRows.get(j)
      const shape=[!!j.running,!!j.task,!!j.retry,!!j.quota,!!j.output,j.phase==='done',j.phase==='offered',
        j.phase==='queued',j.offer?.stage,j.offer?.can_cloud,j.offer?.delivered,j.offer?.peer_online].join()
      const row=old?.buttons===shape?old.row:this.jobRow(j)
      if(old&&old.row!==row&&old.row.contains(document.activeElement)){
        const label=document.activeElement?.getAttribute('aria-label')
        if(label==='暂停'||label==='继续传输')restore=row.querySelector('[aria-label="暂停"],[aria-label="继续传输"]')
      }
      next.set(j,{row,buttons:shape})
      if(old?.row===row&&!j.running&&row.dataset.phase===j.phase&&row.dataset.stage===(j.stage??'')&&row.dataset.archived===String(!!j.archived))continue
      const bar=row.querySelector('progress')!
      bar.hidden=!j.running
      if(j.stage==='connecting'||j.stage==='offering'||j.stage==='offered'||j.phase==='waiting')bar.removeAttribute('value')
      else bar.value=progressBytes(j)
      bar.setAttribute('aria-label',j.phase==='preparing'?'加密进度':'传输进度')
      row.lastElementChild!.replaceWith(jobStatus(j,j.peer!==this.m.self.id&&j.mode==='up'))
      row.dataset.phase=j.phase
      row.dataset.stage=j.stage??''
      row.dataset.archived=String(!!j.archived)
    }
    for(const [job,{row}] of this.jobRows)if(next.get(job)?.row!==row)row.remove()
    this.jobRows=next
    if(!list.length){view.replaceChildren(box('empty','暂无记录'));return}
    view.querySelector('.empty')?.remove()
    let pos=0
    for(const {row} of next.values()){
      if(view.children[pos]!==row)view.insertBefore(row,view.children.item(pos))
      pos++
    }
    restore?.focus({preventScroll:true})
  }
  private jobRow(j:Job){
      const buttons=box('jobActions')
      if(!j.running&&j.mode==='up'&&j.offer&&canSendNow(j.offer)&&j.confirmed&&j.phase!=='done'){
        const now=btn('立即发送',Upload,()=>this.m.files.sendNow(j))
        now.title='立即上传云端，对方仍需点击下载'
        buttons.append(now)
      }
      if((j.running||j.phase==='offered'||j.phase==='queued')&&j.task)buttons.append(btn('暂停',Pause,()=>this.m.files.pause(j)))
      else if(j.phase!=='done'&&(j.task||j.retry))buttons.append(btn('继续传输',Play,()=>this.m.files.resume(j)))
      if(j.quota)buttons.append(btn('管理云盘',Cloud,()=>this.cloud()))
      if(j.output)buttons.append(btn('查看与保存',Download,()=>this.preview(j)))
      if(!j.running)buttons.append(btn(j.phase==='done'?'移除记录':'取消传输',X,()=>{
        if(j.phase==='done')return this.m.files.forget(j)
        const impact=j.mode==='down'?'将删除本机接收缓存，云端原件会保留。'
          :j.task?.offer?'将停止传输并删除本机缓存。未接收的邀请会取消，已保存的副本不受影响。'
          :j.stage==='sending'?'发送结果待确认。移除本机任务不会撤回已发消息，云端原件会保留。'
          :j.archived?'将删除本机任务和缓存，云端原件会保留。'
          :'将删除本机缓存并释放未完成上传的预留容量，已归档的原件会保留。'
        confirm('取消传输',impact,'取消传输',()=>this.m.files.forget(j,true),true)
      }))
      const bar=tag('progress','')
      bar.max=Math.max(1,j.size)
      const peer=this.m.devices.get(j.peer)
      const cloud=j.peer===this.m.self.id
      const target=cloud?'我的云盘':peer?this.m.display(peer):'设备 #'+j.peer.slice(-6)
      const label=tag('strong','cut')
      showName(label,j.name)
      const detail=span('muted cut',humanSize(j.size)+' · '+target)
      detail.title=peer&&!cloud?target+' · '+identity(peer):target
      return box('job',box('row',icon(j.mode==='up'?ArrowUp:ArrowDown),
        box('grow',label,detail),buttons),bar,span('jobText',''))
  }
  preview(j:Job,blob=j.output){
    if(!blob)throw Error('请重新下载')
    const {d,content}=sheet(j.output?'已校验原件':'本机原图')
    const url=URL.createObjectURL(blob)
    d.addEventListener('close',()=>setTimeout(()=>URL.revokeObjectURL(url),10000),{once:true})
    const save=tag('a','primary button',icon(Download),'保存文件')
    save.href=url;save.download=fileName(j)
    const file=new File([blob],fileName(j),{type:blob.type})
    const share=navigator.canShare?.({files:[file]})?command('系统分享',ArrowUp,()=>navigator.share({files:[file]}),'subtle'):undefined
    if(blob.type.startsWith('image/')&&j.task?.kind==='image'){
      d.classList.add('photoSheet')
      const view=box('photoViewport',span('','正在读取图片…'))
      view.tabIndex=0
      view.setAttribute('aria-label','图片预览')
      const zoom=btn('放大图片',ZoomIn,()=>{
        const large=view.classList.toggle('zoomed')
        const text=large?'适应窗口':'放大图片'
        zoom.replaceChildren(icon(large?ZoomOut:ZoomIn))
        zoom.title=text;zoom.setAttribute('aria-label',text)
        view.scrollLeft=(view.scrollWidth-view.clientWidth)/2
        view.scrollTop=(view.scrollHeight-view.clientHeight)/2
        view.focus({preventScroll:true})
      })
      zoom.disabled=true
      const name=span('grow cut',fileName(j))
      name.title=fileName(j)
      content.append(view,box('photoTools',name,zoom,save,share))
      void photoCanvas(blob).catch(()=>undefined).then(canvas=>{
        if(!d.open){if(canvas)canvas.width=canvas.height=0;return}
        if(!canvas){view.replaceChildren(span('','图片格式不支持或尺寸过大，可保存后查看'));return}
        canvas.setAttribute('role','img');canvas.setAttribute('aria-label',fileName(j))
        canvas.ondblclick=()=>zoom.click()
        zoom.disabled=false
        view.replaceChildren(canvas)
        d.addEventListener('close',()=>{canvas.width=canvas.height=0},{once:true})
      })
      return
    }
    if(blob.type.startsWith('video/')||blob.type.startsWith('audio/')){
      const media=tag(blob.type.startsWith('video/')?'video':'audio','media')
      media.controls=true;media.src=url
      if(media instanceof HTMLVideoElement)media.playsInline=true
      content.append(media)
    }
    content.append(tag('strong','block',fileName(j)),box('row',span('muted',humanSize(blob.size)),help('已在本机核验 SHA-256。使用保存文件或系统分享，选择保存位置。')),save)
    if(share)content.append(share)
  }

  friend(d:Device){
    if(d.user_id===this.m.user.id||!validId(d.user_id))return
    const group=this.m.ordered().filter(p=>p.user_id===d.user_id)
    const {content}=sheet(d.alias||d.username,d.account_friend?
      '好友、私人备注、置顶和上次打开的设备随账号同步。直连需双方逐台同意，好友无远控权限。':
      '备注仅自己可见。每台好友设备需单独配对，好友关系不授予桌面控制权限。')
    content.append(span('muted','@'+d.username+' · '+group.length+' 台设备'))
    for(const peer of group){
      const b=option(peer.name,UserRound,()=>{close();this.open(peer)})
      b.append(span('muted','#'+peer.id.slice(-6)))
      content.append(b)
    }
    content.append(option('设置备注',Pencil,()=>{
      const {content}=sheet('设置备注','留空恢复对方的账号名。')
      const alias=input('备注名','text',d.username)
      alias.value=d.alias||'';alias.maxLength=40
      content.append(alias,command('保存',Check,async()=>{
        await this.m.api.post('/friends/'+d.user_id+'/alias',{alias:alias.value.trim()})
        await this.m.refresh();close()
      },'primary'))
      alias.focus()
    }),command('删除好友',Trash2,()=>confirm('删除好友',
      '将从双方所有设备删除与 @'+d.username+' 的好友关系，双方无法继续互发消息。','删除好友',
      async()=>{await this.m.api.remove('/friends/'+d.user_id);await this.m.refresh()},true),'destructive'))
  }
  full(j:Job){
    // A queued upload must never close an active recording, cleanup or call.
    const dialog=document.querySelector('dialog[open]')
    if(dialog&&!dialog.querySelector('.jobs'))return
    const {content}=sheet('云盘空间不足')
    content.append(box('warning',j.reason+'。清理后可在传输记录中继续。'),
      command('管理云盘',Cloud,()=>this.cloud(),'primary'))
  }
  cloud(scope:DriveScope='all'){
    const {content,d}=sheet('私人云盘',(this.m.archive.supported?'已用包括文件和加密聊天记录。点击聊天记录可单独管理本机与云端。':'已用只计算已归档的文件。')+'上传预留减少文件可用空间，未完成的上传不能下载。一键清理只清理聊天附件，保留单独上传的文件和聊天记录。')
    d.classList.add('cloudSheet')
    const info=box('driveSummary'),list=box('list driveList'),bar=box('segmented driveTabs')
    const search=input('查找文件','search','查找已加载的文件')
    search.hidden=true
    const none=box('empty','没有匹配的文件')
    none.hidden=true
    const filter=()=>{
      const term=search.value.toLowerCase().trim()
      const rows=Array.from(list.querySelectorAll<HTMLElement>('.driveRow'))
      let changed=false
      for(const row of rows){
        row.hidden=!!term&&!row.querySelector('strong')?.textContent?.toLowerCase().includes(term)
        const check=row.querySelector<HTMLInputElement>('input.check')
        if(row.hidden&&check?.checked){
          check.checked=false
          chosen.delete(check.id.slice('drive-'.length))
          changed=true
        }
      }
      // This also runs when a decrypted title replaces its temporary name.
      if(changed)updateSelection()
      none.hidden=!term||rows.some(row=>!row.hidden)
      if(!none.hidden)list.style.removeProperty('height')
    }
    search.oninput=filter
    const find=btn('查找文件',Search,()=>{
      search.hidden=!search.hidden
      find.classList.toggle('selected',!search.hidden)
      find.setAttribute('aria-expanded',String(!search.hidden))
      if(search.hidden){search.value='';filter()}
      else search.focus()
    })
    find.setAttribute('aria-expanded','false')
    const title=d.querySelector('.sheetHead')!
    title.insertBefore(find,title.lastElementChild)
    title.insertBefore(btn('刷新',RefreshCw,()=>this.cloud(scope)),title.lastElementChild)
    list.append(none)
    const chosen=new Set<string>()
    const labels:Record<DriveScope,string>={all:'全部',drive:'单独上传',chat:'聊天附件',uploads:'未完成'}
    let revision=0
    const cleanup=(which:DriveScope|string[],source=d)=>{
      const version=++revision
      return this.cleanup(which,scope,()=>source.open&&revision===version)
    }
    const selected=command('删除所选',Trash2,()=>cleanup([...chosen]),'destructive')
    selected.disabled=true
    const count=span('grow','')
    const clear=btn('取消勾选',X,()=>{
      for(const c of list.querySelectorAll<HTMLInputElement>('input.check'))c.checked=false
      chosen.clear()
      updateSelection()
    })
    const marked=box('row driveMarked',count,clear,selected)
    const updateSelection=()=>{
      revision++
      clean.disabled=moreClean.disabled=!!chosen.size
      count.textContent='已选 '+chosen.size+' 项'
      selected.disabled=marked.hidden=!chosen.size
      d.classList.toggle('marking',!!chosen.size)
    }
    const pick=(directory:boolean)=>{
      const f=tag('input')
      f.type='file';f.multiple=true
      if(directory)f.setAttribute('webkitdirectory','')
      f.onchange=()=>{
        const files=Array.from(f.files??[])
        if(!files.length||!d.open)return
        confirm('上传到云盘',files.length+' 个文件 · '+humanSize(files.reduce((n,file)=>n+file.size,0)),'上传',()=>{
          if(directory)void this.m.files.upload(this.m.self,files,true)
          else for(const item of files)void this.m.files.upload(this.m.self,[item])
          this.transfers()
        })
      }
      f.click()
    }
    for(const key of Object.keys(labels) as DriveScope[])bar.append(command(labels[key],undefined,()=>this.cloud(key),scope===key?'selected':''))
    const clean=command('一键清理',Trash2,()=>cleanup('chat'),'destructive')
    const moreClean=btn('其他清理范围',ChevronDown,()=>{
      const {content,d:menu}=sheet('清理云盘')
      content.append(option('清理未完成上传',HardDrive,()=>cleanup('uploads',menu)),
        option('清理聊天附件',MessageCircle,()=>cleanup('chat',menu)),
        option('清理单独上传',FolderOpen,()=>cleanup('drive',menu)),
        command(this.m.archive.supported?'清空所有云端文件':'清空整个云盘',Trash2,()=>cleanup('all',menu),'destructive'))
    },'destructive')
    updateSelection()
    const upload=command('上传文件',Upload,()=>pick(false),'primary')
    const folder=btn('上传文件夹',Folder,()=>pick(true),'subtle')
    upload.disabled=folder.disabled=true
    content.append(info,box('driveActions',upload,folder,box('grow'),clean,moreClean),bar,search,list,marked)
    fitDrive(d,content,list)
    if(!this.m.drive.ready)info.append(box('warning','等待已批准的设备同步云盘密钥'))
    let cursor=0
    const more=command('加载更多',ChevronDown,async()=>{await load()},'subtle')
    const updateMeter=(page:DrivePage)=>{
        info.querySelector('.quota')?.remove()
        upload.disabled=folder.disabled=page.available_bytes===0||!this.m.drive.ready
        info.prepend(quota(page,()=>new StoragePanel(this.m,s=>this.cloud(s==='all'?scope:s)).show()))
    }
    const refresh=()=>{
      if(!d.open)return
      void this.m.drive.page('all',0,1).then(page=>{if(d.open)updateMeter(page)})
        .catch(e=>{if(d.open)report(e)})
    }
    this.refreshCapacity=refresh
    d.addEventListener('close',()=>{if(this.refreshCapacity===refresh)this.refreshCapacity=()=>{}},{once:true})
    const load=async()=>{
      const page=await this.m.drive.page(scope,cursor)
      if(!d.open)return
      if(!cursor){
        updateMeter(page)
        if(!page.items.length)list.append(box('empty','暂无文件'))
      }
      const tasks:(()=>Promise<void>)[]=[]
      for(const item of page.items){
        if(!validId(item.id))continue
        cursor=item.cursor
        const check=tag('input','check')
        check.type='checkbox';check.setAttribute('aria-label','选择文件 '+item.id.slice(-6))
        check.onchange=()=>{
          if(check.checked){
            if(chosen.size>=500){check.checked=false;toast('一次最多勾选 500 项',true);return}
            chosen.add(item.id)
          }else chosen.delete(item.id)
          updateSelection()
        }
        const incomplete=item.state==='uploading'
        const name=tag('strong','cut')
        const job=this.m.files.jobs.get(item.id)
        showName(name,job?.name??(incomplete?'未完成的上传 · ':'加密附件 · ')+item.id.slice(-6))
        const state=incomplete?'未完成 · 不可下载':item.standalone?'单独上传':item.message_id?'聊天附件':'已归档 · 发送未确认'
        const meta=span('muted cut',state)
        // Omit whole trailing fields when there is not enough room.
        meta.style.cssText='display:flex;flex-wrap:wrap;column-gap:4px;line-height:1.4;max-height:1.4em'
        meta.append(span('','· '+humanSize(item.size)),span('','· '+formatTime(item.created_at)))
        meta.title=meta.textContent||''
        const detail=tag('label','grow',name,meta)
        check.id='drive-'+item.id
        detail.htmlFor=check.id
        const row=box('driveRow',check,detail)
        row.dataset.state=item.state
        const download=btn(incomplete?'未完成，暂不可下载':'下载',Download,()=>{})
        download.disabled=true
        row.append(download,btn('删除此文件',Trash2,()=>cleanup([item.id])))
        list.append(row)
        if(item.state!=='committed')continue
        if(item.has_entry&&this.m.drive.ready)tasks.push(async()=>{
          if(!d.open)return
          try{
            const data=await this.m.drive.get(item.id)
            validate(data.attachment,data.kind)
            if(!d.open)return
            showName(name,data.attachment.name)
            if(search.value)filter()
            check.setAttribute('aria-label','选择 '+name.textContent)
            download.replaceWith(btn('下载 '+name.textContent,Download,()=>this.driveReceive(item,data)))
          }catch{meta.textContent='清单不可用 · '+humanSize(item.size)}
        })
        else if(item.message_id){
          const peer=this.m.devices.get(item.to)
          if(peer)download.replaceWith(btn('打开原会话',MessageCircle,()=>{close();this.open(peer)}))
        }
      }
      filter()
      if(page.has_more)list.append(more)
      else more.remove()
      await Promise.all(Array.from({length:3},async()=>{while(d.open&&tasks.length)await tasks.shift()!()}))
    }
    void load().catch(report)
  }
  private driveReceive(item:DriveItem,data:DriveDetail){
    const current=this.m.files.jobs.get(item.id)
    if(current?.output){this.preview(current);return}
    void this.m.files.driveDownload(item,data)
    this.transfers(0,item.id)
  }
  private async cleanup(which:DriveScope|string[],back:DriveScope,active:()=>boolean){
    const labels:Record<DriveScope,string>={all:this.m.archive.supported?'所有云端文件':'整个云盘',uploads:'未完成上传',drive:'单独上传的原件',chat:'聊天附件'}
    const preview=await this.m.drive.preview(which)
    if(!active())return
    if(!preview.count){toast('没有可清理的文件');return}
    const impact=typeof which==='string'?labels[which]:'已选文件'
    const {content,d}=sheet('永久删除'+impact)
    content.append(tag('strong','block',preview.count+' 个文件 · '+humanSize(preview.bytes)+'（'+preview.bytes.toLocaleString('zh-CN')+' 字节）'),
      box('warning',(which==='chat'?'仅清理聊天附件，保留单独上传的文件。':'')+'这些原件将永久删除，无法再次下载。已经另存的本地文件会保留。'))
    const yes=command('确认永久删除',Trash2,async()=>{
      yes.disabled=true
      try{
        const outcome=await this.m.drive.confirm(preview.code)
        if(!d.open)return
        const cleared=typeof which==='string'?undefined:new Set(which)
        for(const j of this.m.files.jobs.values()){
          if(cleared?.has(j.id)||which==='all'&&j.mode==='up'){
            if(j.running)this.m.files.pause(j)
            if(!j.running&&j.phase==='done'&&!j.output)await this.m.files.forget(j)
          }
        }
        this.cloud(back);toast('已释放 '+humanSize(outcome.bytes))
      }catch{
        if(d.open){this.cloud(back);toast('未确认清理结果，请核对最新容量后重试',true)}
      }
    },'danger')
    const cancel=command('取消',undefined,()=>this.cloud(back),'subtle')
    content.append(box('actions',cancel,yes));cancel.focus()
  }
}












