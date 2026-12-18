import {
  Plus,UserRoundPlus,Check,Copy,Trash2,Pause,Play,X,Download,FolderOpen,LogOut,
  Palette,Server,HardDrive,Pencil,Pin,PinOff,ShieldCheck,Unlink,ArrowDown,ArrowUp,Link2,Cloud,Upload,UserRound,Folder,ChevronDown,
  RefreshCw,Search,Wifi,WifiOff,MessageCircle
} from 'lucide'
import {box,tag,avatar,identity,span,input,formatTime,option,icon,confirm,help,btn,command,close,sheet,toast,report} from './ui'
import {fingerprint} from './keys'
import {appearance} from './preferences'
import {Model} from './model'
import {memberCapacity} from './quotas'
import {humanSize,validId,type Device} from './types'
import {validate,type Job} from './files'
import type {DriveScope,DriveDetail,DriveItem,DrivePage} from './drive'

export const jobText=(j:Job)=>{
  if(j.phase==='waiting')return '已排队'
  if(j.phase==='failed')return j.reason||'未完成'
  if(j.phase==='paused')return '已暂停'
  if(j.phase==='done')return j.mode==='up'?'已归档':j.directBytes?'已校验 · 设备直传 '+humanSize(j.directBytes):'已校验'
  const percent=j.size?Math.floor(100*j.done/j.size):0
  return (j.stop?'正在暂停':j.phase==='preparing'?'正在加密':j.mode==='up'?'正在归档':j.directBytes?'设备直传':'正在接收')+' · '+percent+'%'
}
function quota(used:number,limit:number){
  const meter=tag('progress','')
  meter.max=Math.max(1,limit);meter.value=used
  meter.setAttribute('aria-label','已用容量')
  return box('quota',box('row',span('grow','我的文件'),span('',humanSize(used)+' / '+humanSize(limit))),meter)
}
function details(d:Device){
  return box('identity',box('row',avatar(d),box('grow',tag('strong','block',d.name),span('muted',identity(d)))),
    tag('code','fingerprint',fingerprint(d.public_key)))
}
const fileName=(j:Job)=>j.name+(j.task?.kind==='folder'?'.zip':'')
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
  private previewId?:string
  refreshCapacity=()=>{}
  private current=0
  constructor(private m:Model,private open:(d:Device)=>void,private logout:()=>void){}
  invite(){
    const {content}=sheet('添加设备或好友','在你的其他设备上登录同一账号即可申请加入。成员邀请码用于新账号注册，好友码只绑定两台设备，均限使用一次。')
    const issue=async(member:boolean)=>{
      const result=await this.m.api.post<{code:string;expires_at:number}>(member?'/auth/invites':'/contacts/invites')
      const {content}=sheet(member?'成员邀请码':'本机好友码')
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
      await this.m.refresh();close();toast('已添加好友设备')
    },'primary')))
    const pending=this.m.ordered().filter(d=>d.status==='pending')
    if(pending.length)content.append(tag('h3','subheading','待批准'))
    for(const device of pending)content.append(option(device.name,ShieldCheck,()=>this.approve(device)))
  }
  approve(d:Device){
    const {content}=sheet('批准新设备')
    content.append(details(d),
      box('warning','仅在两端指纹完全一致时批准。新设备可使用你的账号和获授权的服务。'),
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
    confirm(own?'撤销设备授权':'移除好友设备',box('',details(d),box('warning',own?'这台设备将立即退出，原密钥不能再登录。':'双方将无法继续互发消息或下载会话中的附件。')),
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
      const direct=(allow:boolean)=>confirm(allow?'允许直连':'关闭直连',
        allow?'双方同意后，两台设备建立直连时可能互相看到公网和局域网地址。':'停止向这台设备授权直连，PaCore 归档不受影响。',allow?'允许':'关闭',
        async()=>{
          const r=await this.m.api.post<{allowed:boolean}>('/contacts/'+d.id+'/direct',{allow})
          await this.m.refresh()
          close();toast(!allow?'已关闭直连':r.allowed?'双方已同意':'等待对方同意')
        })
      const requested=d.direct_requested??d.direct_allowed
      if(!requested)content.append(option('允许共享直连地址',Wifi,()=>direct(true)))
      if(requested||d.direct_requested===undefined)content.append(option(requested&&!d.direct_allowed?'等待对方同意 · 撤销申请':'撤销直连许可',WifiOff,()=>direct(false)))
    }
    content.append(option(d.user_id===this.m.user.id?'撤销设备授权':'移除好友设备',Unlink,()=>this.revoke(d)))
  }
  account(){
    const {content}=sheet('我的账号','设备密钥用登录密码加密后存放在此浏览器。清除网站数据会删除本机密钥。')
    content.append(details(this.m.self),option('本机名称',Pencil,()=>this.rename(this.m.self)),
      option('云盘',HardDrive,()=>this.transfers(2)),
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
    const {content}=sheet('传输记录','归档后可以关闭发送设备。接收端校验并保存后，原件仍会占用发送方配额，直到手动清理。')
    const bar=box('segmented')
    this.current=tab;this.previewId=previewId
    const view=this.jobsView=box('list jobs')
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
    const fragment=document.createDocumentFragment()
    for(const j of list){
      const buttons=box('jobActions')
      if(j.running&&j.task)buttons.append(btn('暂停',Pause,()=>this.m.files.pause(j)))
      else if(j.phase!=='done'&&(j.task||j.retry))buttons.append(btn('继续传输',Play,()=>this.m.files.resume(j)))
      if(j.quota)buttons.append(btn('管理云盘',Cloud,()=>this.cloud()))
      if(j.output)buttons.append(btn('查看与保存',Download,()=>this.preview(j)))
      if(!j.running)buttons.append(btn(j.phase==='done'?'移除记录':'取消传输',X,()=>{
        if(j.phase==='done')return this.m.files.forget(j)
        confirm('取消传输','将删除本机缓存并释放未完成的归档。','取消传输',()=>this.m.files.forget(j,true),true)
      }))
      const bar=tag('progress','');bar.value=j.done;bar.max=Math.max(1,j.size);bar.setAttribute('aria-label','传输进度')
      const peer=this.m.devices.get(j.peer)
      fragment.append(box('job',box('row',icon(j.mode==='up'?ArrowUp:ArrowDown),
        box('grow',tag('strong','cut',j.name),span('muted cut',(peer?.name??'设备')+' · '+humanSize(j.size))),buttons),
        j.running&&bar,span(j.phase==='failed'?'errorText':'jobText',jobText(j))))
    }
    if(!list.length)fragment.append(box('empty','暂无记录'))
    view.replaceChildren(fragment)
  }
  preview(j:Job){
    if(!j.output)throw Error('请重新下载')
    const {d,content}=sheet('已校验原件')
    const blob=j.output,url=URL.createObjectURL(blob)
    d.addEventListener('close',()=>setTimeout(()=>URL.revokeObjectURL(url),10000),{once:true})
    if(blob.type.startsWith('image/')){
      const image=tag('img','media');image.src=url;image.alt=j.name
      content.append(image)
    }else if(blob.type.startsWith('video/')||blob.type.startsWith('audio/')){
      const media=tag(blob.type.startsWith('video/')?'video':'audio','media')
      media.controls=true;media.src=url
      if(media instanceof HTMLVideoElement)media.playsInline=true
      content.append(media)
    }
    const save=tag('a','primary button',icon(Download),'保存文件')
    save.href=url;save.download=fileName(j)
    content.append(tag('strong','block',fileName(j)),box('row',span('muted',humanSize(blob.size)),help('已在本机核验 SHA-256。使用保存文件或系统分享，选择保存位置。')),save)
    const file=new File([blob],fileName(j),{type:blob.type})
    if(navigator.canShare?.({files:[file]}))content.append(command('系统分享',ArrowUp,()=>navigator.share({files:[file]}),'subtle'))
  }

  friend(d:Device){
    if(d.user_id===this.m.user.id||!validId(d.user_id))return
    const group=this.m.ordered().filter(p=>p.user_id===d.user_id)
    const {content}=sheet(d.alias||d.username,'备注仅自己可见。每台好友设备需单独配对，好友关系不授予桌面控制权限。')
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
      '将删除与 @'+d.username+' 之间的所有设备配对，双方无法继续互发消息。','删除好友',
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
    const {content,d}=sheet('私人云盘','一键清理默认只选聊天附件。聊天附件和单独上传的原件共用账号配额。只有持有云盘密钥的已批准设备可解密，退出登录不会删除云端文件。')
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
        command('清空整个云盘',Trash2,()=>cleanup('all',menu),'destructive'))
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
        const meter=quota(page.used_bytes+page.reserved_bytes,page.quota_bytes)
        const full=page.available_bytes===0
        upload.disabled=folder.disabled=full||!this.m.drive.ready
        meter.querySelector('.grow')!.textContent=page.quota_bytes===0?'未分配容量':full?'已满，请清理':page.available_bytes<page.quota_bytes*.1?'剩余不足 10%':'云端用量'
        meter.classList.toggle('full',full)
        if(page.reserved_bytes)meter.append(span('muted cut','上传中预留 '+humanSize(page.reserved_bytes)+' · 可用 '+humanSize(page.available_bytes)))
        info.prepend(meter)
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
        const name=tag('strong','cut',item.state==='uploading'?'未完成的上传':'加密附件 · '+item.id.slice(-6))
        const meta=span('muted cut',humanSize(item.size)+' · '+formatTime(item.created_at))
        const detail=tag('label','grow',name,meta)
        check.id='drive-'+item.id
        detail.htmlFor=check.id
        const row=box('driveRow',check,detail)
        const download=btn('下载',Download,()=>{})
        download.disabled=true
        row.append(download,btn('删除此文件',Trash2,()=>cleanup([item.id])))
        list.append(row)
        const job=this.m.files.jobs.get(item.id)
        if(job)name.textContent=job.name
        name.title=name.textContent||''
        if(item.has_entry&&this.m.drive.ready)tasks.push(async()=>{
          if(!d.open)return
          try{
            const data=await this.m.drive.get(item.id)
            validate(data.attachment,data.kind)
            if(!d.open)return
            name.textContent=name.title=data.attachment.name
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
    const labels:Record<DriveScope,string>={all:'整个云盘',uploads:'未完成上传',drive:'单独上传的原件',chat:'聊天附件'}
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












