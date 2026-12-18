import {ArrowDownToLine,ChevronDown,ChevronLeft,Cloud,Download,FileUp,Folder,HardDrive,
  ListFilter,MessageCircle,RefreshCw,Settings2,Trash2,X} from 'lucide'
import {friendly,ServiceError} from './api'
import type {DriveScope} from './drive'
import type {HistoryUsage,HistoryScope,IndexRow} from './history'
import {brief,type Letter,type Model} from './model'
import {bytes,decimal} from './quotas'
import {humanSize} from './types'
import {box,btn,command,confirm,formatTime,help,input,option,report,sheet,span,tag,toast} from './ui'

type Meter=[string,number,string]
type View='local'|'cloud'
type Preview={code:string;count:number;bytes:number;chat_quota_bytes?:number}
type Item={id:string;peer:string;stamp:number;letter?:Letter;bytes?:number}
const exact=(n:number)=>n.toLocaleString('zh-CN')+' 字节'
const amount=(n:number)=>humanSize(n)+'（'+exact(n)+'）'
const status=(s:string)=>span('muted',s)
const label=(caption:string,value:string)=>box('row storageLine',span('grow',caption),tag('strong','',value))
const tabName=(view:View)=>view==='local'?'本机存储':'云端存储'
function meter(groups:Meter[],total:number){
  const chart=box('storageMeter')
  for(const [name,n,color] of groups){
    if(!n||!total)continue
    const segment=span('','')
    segment.style.width=Math.min(100,100*n/total)+'%'
    segment.style.background='var(--'+color+')'
    segment.title=name+' · '+exact(n)
    chart.append(segment)
  }
  chart.setAttribute('role','img')
  chart.setAttribute('aria-label',groups.map(([name,n])=>name+' '+exact(n)).join('，'))
  return chart
}
function legend(groups:Meter[]){
  const result=box('storageLegend')
  for(const [name,n,color] of groups){
    const dot=span('storageDot','');dot.style.background='var(--'+color+')'
    const item=box('row',dot,span('grow',name),tag('strong','',humanSize(n)))
    item.title=name+' · '+exact(n)
    result.append(item)
  }
  return result
}
function back(d:HTMLDialogElement,name:string,action:()=>unknown){
  const header=d.querySelector('.sheetHead')!
  header.prepend(btn(name,ChevronLeft,action,'storageBack'))
  d.classList.add('storageSheet')
}
function select(name:string,options:[string,string][]){
  const el=tag('select','textInput')
  el.setAttribute('aria-label',name)
  for(const [id,text] of options){const choice=tag('option','',text);choice.value=id;el.append(choice)}
  return el
}
function startOfDay(s:string,advance=false){
  if(!s)return
  const date=new Date(s+'T00:00:00')
  if(advance)date.setDate(date.getDate()+1)
  return Math.floor(date.getTime()/1000)
}
const info='本机加密记录长期保留，不设条数或容量上限。清除浏览器站点数据会删除本机密钥和记录。云端只保留配额内的新记录，清理云端不会删除本机记录。'

export class StoragePanel{
  constructor(private m:Model,private files:(s:DriveScope)=>void){}
  show(view:View='cloud'){
    const {d,content}=sheet('存储管理',info)
    back(d,'返回私人云盘',()=>this.files('all'))
    const tabs=box('segmented storageTabs')
    for(const where of ['local','cloud'] as const){
      const t=command(tabName(where),where==='local'?HardDrive:Cloud,()=>this.show(where),where===view?'selected':'')
      t.setAttribute('aria-pressed',String(where===view));tabs.append(t)
    }
    const detail=box('storageDetail',status('正在统计…'))
    content.append(tabs,detail)
    const task=view==='cloud'?this.cloud(detail,d):this.local(detail,d)
    void task.catch(e=>{
      if(d.open)detail.replaceChildren(box('errorText',friendly(e)),command('重试',RefreshCw,()=>this.show(view),'subtle'))
    })
  }
  private async local(detail:HTMLElement,d:HTMLDialogElement){
    const [count,cache,persistent]=await Promise.all([this.m.archive.local.usage(),this.m.cache.storage(),
      navigator.storage?.persisted?.().catch(()=>false)])
    if(!d.open)return
    const previews=[...this.m.files.jobs.values()].filter(j=>j.output&&!j.running)
    let media=0,files=0
    for(const j of previews){
      const b=j.output!
      if(/^(image|video|audio)\//.test(b.type))media+=b.size
      else files+=b.size
    }
    const groups:Meter[]=[['聊天记录',count.bytes,'accent'],['草稿与待发',cache.outbox,'good'],
      ['传输缓存',cache.transfers,'warning']]
    const total=count.bytes+cache.outbox+cache.transfers
    const title=box('row',span('grow','本机已用'),tag('strong','storageTotal',humanSize(total)),
      help('统计本账号在此浏览器保存的加密记录、草稿与待发任务和传输分块，不含数据库索引、应用资源、内存预览和另存的文件。','本机用量说明'))
    const previewsLabel=box('row',tag('strong','grow','临时预览'),span('',humanSize(media+files)),
      help('只清理本次登录保留在内存中的预览。外部文件、草稿、上传和下载任务均不受影响。','临时预览说明'))
    const clear=command('清理预览',Trash2,()=>confirm('清理临时预览',
      previews.length+' 项 · '+amount(media+files)+'。已另存的原件不受影响。','确认清理',()=>{
        for(const j of previews)if(!j.running&&j.output){j.output=undefined;this.m.files.onUpdate(j)}
        this.show('local')
      }),'subtle')
    clear.disabled=!previews.length
    const save=command('导出备份',Download,()=>this.export(),'subtle')
    const load=command('导入备份',FileUp,()=>this.choose(),'subtle')
    save.disabled=!count.count||!this.m.drive.ready
    load.disabled=!this.m.drive.ready
    const backup=this.m.backup.last
    detail.replaceChildren(box('storageBlock',title,meter(groups,total),legend(groups)),
      option('管理本机记录',MessageCircle,()=>this.manage('local')),
      box('storageBlock',previewsLabel,legend([['图片与影音',media,'accent'],['文件',files,'good']]),clear),
      box('row',tag('strong','grow','加密备份'),help('备份仅包含本机已验证的聊天记录和附件清单，不含文件原件、草稿或待发任务。导入需要同一账号和匹配的云盘密钥，浏览器无法统计另存的备份文件。','备份说明')),
      box('storageTools',save,load))
    if(backup)detail.append(label('本次最近导出',backup.count+' 条 · '+humanSize(backup.bytes)))
    if(!this.m.drive.ready)detail.append(box('warning','账号密钥就绪后可导入和导出备份'))
    if(!persistent)detail.append(box('warning','浏览器未保证持久保存，空间不足时可能清除站点数据。请定期导出备份。'))
  }
  private async cloud(detail:HTMLElement,d:HTMLDialogElement){
    const a=this.m.archive
    if(!a.supported){
      detail.replaceChildren(status('当前 PaCore 只支持本机聊天记录'),option('私人云盘',Folder,()=>this.files('all')))
      return
    }
    const u=await a.usage()
    if(!d.open)return
    const groups:Meter[]=[['聊天记录',u.chat_bytes,'accent'],['聊天附件',u.chat_attachment_bytes,'good'],
      ['单独上传',u.standalone_bytes,'storage-file'],['上传预留',u.reserved_bytes,'warning']]
    const summary=box('storageBlock',box('row',span('grow','云端已用'),tag('strong','storageTotal',
      humanSize(u.used_bytes)+' / '+humanSize(u.quota_bytes)),help('已用包括已归档文件和加密聊天记录。上传预留暂占文件空间，未计入已用。','云端用量说明')),
      meter(groups,u.quota_bytes),legend(groups))
    const openFile=option('管理云端文件',Folder,()=>this.files('all'))
    const retry=btn('立即同步',RefreshCw,async()=>{
      await a.retry()
      this.m.siblings.retry()
      if(this.m.activePeer)await this.m.history(this.m.activePeer)
      if(d.open)this.show('cloud')
    })
    const state=status('')
    const update=()=>{
      state.textContent=a.error||a.incomplete||(!a.ready?'等待账号密钥':u.chat_paused||!u.chat_quota_bytes?'云端同步已暂停':a.status||'已开启滚动保存')
      state.classList.toggle('errorText',!!(a.error||a.incomplete))
    }
    update()
    const listener=()=>{if(d.open)update()}
    a.onChange=listener
    d.addEventListener('close',()=>{if(a.onChange===listener)a.onChange=()=>{}},{once:true})
    const manage=command('管理云端记录',MessageCircle,()=>this.manage('cloud'),'subtle')
    manage.disabled=!a.ready||!u.chat_count
    const adjust=command('调整额度',Settings2,()=>this.adjust(u),'subtle')
    const chat=box('storageBlock',box('row',tag('strong','grow','聊天记录'),span('',u.chat_count.toLocaleString('zh-CN')+' 条'),
      help('聊天额度从总量中独立预留。达到上限会释放最早的云端记录，本机副本保留。附件按文件计费一次，不占聊天额度。','聊天额度说明')),
      label('已用 / 额度',humanSize(u.chat_bytes)+' / '+humanSize(u.chat_quota_bytes)),
      meter([groups[0]],u.chat_quota_bytes),box('row syncStatus',state,retry),box('storageTools',manage,adjust))
    if(u.chat_paused||!u.chat_quota_bytes)chat.append(box('warning','聊天仍可收发。请调整额度或释放文件空间后重试同步。'))
    detail.replaceChildren(summary,chat,box('storageBlock',label('文件已用 / 额度',humanSize(u.file_used_bytes)+' / '+humanSize(u.file_quota_bytes)),
      label('文件可用',humanSize(u.available_bytes)),openFile))
  }
  private adjust(u:HistoryUsage){
    const {d,content}=sheet('调整聊天额度','默认预留总量的三分之一，上限 500 MB。输入 0 会关闭云端历史保存，不影响本机记录和发送消息。')
    back(d,'返回云端存储',()=>this.show())
    const max=Math.min(500000000,u.quota_bytes)
    const field=input('聊天额度','text','0 至 '+decimal(max,6))
    field.inputMode='decimal';field.maxLength=18;field.value=decimal(u.chat_quota_bytes,6)
    const line=box('muted')
    const preview=async(reset=false)=>{
      const n=reset?u.chat_default_bytes:bytes(field.value,6)
      if(n<0||n>max)throw Error('请输入 0 至 '+decimal(max,6)+' MB，最多 6 位小数')
      const r=await this.m.archive.previewQuota(n,reset)
      if(!d.open)return
      if(r.chat_quota_bytes!==n)throw Error('额度已变化，请返回重新设置')
      const details=box('storageDetail',label('聊天额度',decimal(n,6)+' MB'),label('文件额度',amount(u.quota_bytes-n)),
        label('将释放最早记录',r.count+' 条 · '+amount(r.bytes)))
      if(r.count||n===0)details.append(box('warning',(!n?'将暂停云端历史保存。':'')+'被释放的云端记录无法恢复。本机记录、附件原件和对方账号不受影响。'))
      if(u.file_used_bytes+u.reserved_bytes>u.quota_bytes-n)details.append(box('warning','文件空间将不足，已有文件会保留。'))
      this.confirm(r,reset?'恢复默认额度':'确认调整额度',details,'quota',()=>this.adjust(u))
    }
    const reset=command('恢复默认',undefined,()=>preview(true),'subtle')
    const apply=command('下一步',undefined,()=>preview(),'primary')
    reset.disabled=!u.chat_custom
    const change=()=>{
      const n=bytes(field.value,6)
      const invalid=n<0||n>max
      apply.disabled=invalid||n===u.chat_quota_bytes
      line.className=invalid?'errorText':'muted'
      line.textContent=invalid?'请输入 0 至 '+decimal(max,6)+' MB，最多 6 位小数':'调整后文件可用 '+humanSize(Math.max(0,u.quota_bytes-n-u.file_used_bytes-u.reserved_bytes))
    }
    field.oninput=change
    field.onkeydown=e=>{if(e.key==='Enter'&&!e.isComposing)apply.click()}
    change()
    content.append(label('当前聊天记录',amount(u.chat_bytes)),label('默认额度',decimal(u.chat_default_bytes,6)+' MB'),
      box('row',field,span('','MB')),line,box('actions',reset,apply))
    field.select()
  }
  private confirm(r:Preview,title:string,detail:HTMLElement,kind:'cleanup'|'quota',cancel:()=>void){
    if(!r.code||!Number.isSafeInteger(r.count)||r.count<0||!Number.isSafeInteger(r.bytes)||r.bytes<0)throw Error('无法核实预览结果')
    const {d,content}=sheet(title)
    d.classList.add('storageSheet')
    const yes=command(kind==='cleanup'?'永久删除':'确认修改',undefined,async()=>{
      yes.disabled=true;no.disabled=true
      try{
        await this.m.archive.confirm(r.code,kind)
        if(d.open){this.show();toast(kind==='cleanup'?'云端记录已清理':'聊天额度已调整')}
      }catch(e){
        if(!d.open)return
        if(e instanceof ServiceError&&e.status===409){this.show();toast('云端数据已变化，请重新预览',true);return}
        no.disabled=false
        toast('操作结果未确认，请重新预览并核对用量',true)
      }
    },r.count||kind==='cleanup'?'danger':'primary')
    const no=command('取消',undefined,cancel,'subtle')
    content.append(detail,box('actions',no,yes));no.focus()
  }
  private async export(){
    const {content,d}=sheet('导出加密备份')
    const progress=status('正在准备…')
    content.append(progress)
    const stop=new AbortController()
    d.addEventListener('close',()=>stop.abort(),{once:true})
    try{
      const result=await this.m.backup.export((n,b)=>{progress.textContent=n+' 条 · '+humanSize(b)},stop.signal)
      if(d.open){this.show('local');toast('已生成 '+result.count+' 条加密记录的备份')}
    }catch(e){
      if(d.open){this.show('local');if(!(e instanceof DOMException&&e.name==='AbortError'))report(e)}
    }
  }
  private choose(){
    const file=tag('input');file.type='file';file.accept='.padesk-backup'
    file.onchange=()=>{
      const selected=file.files?.[0]
      if(selected&&this.m.api.signedIn)void this.import(selected).catch(report)
    }
    file.click()
  }
  private async import(file:File){
    const {content,d}=sheet('导入加密备份')
    back(d,'返回本机存储',()=>this.show('local'))
    const stop=new AbortController()
    const progress=status('正在验证完整性…')
    const update=(n:number,b:number)=>{progress.textContent=n+' 条 · '+humanSize(b)+' / '+humanSize(file.size)}
    d.addEventListener('close',()=>stop.abort(),{once:true})
    content.append(tag('strong','block',file.name),progress)
    const result=await this.m.backup.validate(file,update,stop.signal)
    if(!d.open)return
    const yes=command('确认导入',ArrowDownToLine,async()=>{
      yes.disabled=true
      const done=await this.m.backup.import(file,update,stop.signal)
      await this.m.afterImport()
      if(d.open){this.show('local');toast('已合并 '+done.merged+' 条记录')}
    },'primary')
    progress.textContent='校验通过 · '+result.count+' 条 · '+humanSize(file.size)
    content.append(box('warning','仅合并到本机，重复记录跳过，已撤回状态优先。不发送消息或上传记录。'),yes)
  }
  private manage(where:View){
    const cloud=where==='cloud'
    const {d,content}=sheet(cloud?'云端聊天记录':'本机聊天记录',cloud?
      '仅管理当前账号的云端记录，不会删除本机副本和附件原件。筛选和搜索只显示已加载记录。':'仅管理本机记录。清理后重新打开会话时，可以按需加载仍在云端的记录。')
    back(d,'返回存储管理',()=>this.show(where))
    d.classList.add('recordSheet')
    const search=input('搜索记录','search','搜索已加载的记录')
    const devices=this.m.ordered().filter(d=>d.status==='active')
    const accounts=new Map(devices.map(device=>[device.user_id,device.user_id===this.m.user.id?'本人设备':device.alias||device.username]))
    const owner=select('按账号筛选',[['','所有账号'],...accounts])
    const peer=select('按设备筛选',[['','所有设备'],...devices.map(d=>[d.id,this.m.display(d)+' · #'+d.id.slice(-6)] as [string,string])])
    const type=select('按类型筛选',[['','所有类型'],['text','文字与链接'],['image','图片'],['video','视频'],['voice','语音'],['file','文档及文件'],['folder','文件夹']])
    const size=input('最小附件大小','text','附件至少 MB');size.inputMode='decimal'
    const start=input('开始日期','date'),end=input('结束日期','date')
    const filters=box('recordFilters',owner,peer,type,size,start,end)
    filters.hidden=true
    const extra=btn('筛选条件',ListFilter,()=>{
      filters.hidden=!filters.hidden;extra.setAttribute('aria-expanded',String(!filters.hidden))
      if(!filters.hidden)owner.focus()
    })
    extra.setAttribute('aria-expanded','false')
    const footer=box('row recordTools'),list=box('recordList')
    const records=new Map<string,Item>(),selection=new Set<string>()
    let more=true,before=0,version=0
    const clear=command('清理全部记录',Trash2,()=>preview(),'destructive')
    const reset=btn('取消勾选',X,()=>{selection.clear();render()})
    const marked=span('grow','')
    const load=command('加载更多记录',ChevronDown,async()=>{await next()},'subtle')
    const accept=command('删除所选记录',Trash2,()=>preview(),'danger')
    const revise=()=>{
      version++
      marked.textContent=selection.size?'已选 '+selection.size+' 条':records.size+' 条已加载'
      accept.hidden=reset.hidden=!selection.size
      clear.hidden=!!selection.size||!!(search.value||size.value||type.value)||!!owner.value&&!peer.value||!cloud&&!!(peer.value||start.value||end.value)
      clear.textContent=peer.value||start.value||end.value?'清理指定范围':'清理全部记录'
      clear.setAttribute('aria-label',clear.textContent)
      clear.disabled=!records.size
    }
    const render=()=>{
      const q=search.value.toLocaleLowerCase().trim(),minimum=size.value?bytes(size.value,6):0
      const from=startOfDay(start.value),until=startOfDay(end.value,true)
      const fragment=document.createDocumentFragment()
      let visible=0
      for(const item of records.values()){
        const l=item.letter,kind=l?.data?.kind
        const device=this.m.devices.get(item.peer)
        const name=device?this.m.display(device):'设备 #'+item.peer.slice(-6)
        const labelText=brief(l)||'加密记录 · '+item.id.slice(-6)
        if(owner.value&&owner.value!==device?.user_id||peer.value&&item.peer!==peer.value||type.value&&type.value!==kind||q&&!(name+' '+labelText).toLocaleLowerCase().includes(q)||
           from&&item.stamp<from||until&&item.stamp>=until||minimum<0||minimum>(l?.data?.attachment?.size??0)){
          selection.delete(item.id);continue
        }
        visible++
        const check=tag('input','check');check.type='checkbox';check.checked=selection.has(item.id)
        check.setAttribute('aria-label','选择记录 '+item.id.slice(-6))
        check.onchange=()=>{
          if(check.checked){
            if(selection.size>=500){check.checked=false;toast('一次最多勾选 500 条',true);return}
            selection.add(item.id)
          }else selection.delete(item.id)
          revise()
        }
        const note=span('muted cut',name+' · '+formatTime(item.stamp)+(item.bytes?' · '+humanSize(item.bytes):''))
        note.title=note.textContent??''
        const row=tag('label','recordRow',check,box('grow',tag('strong','cut',labelText.slice(0,130)),note))
        row.dataset.mid=item.id
        fragment.append(row)
      }
      if(!visible)fragment.append(box('empty',minimum<0?'请填写有效的附件大小':more?'当前分页没有匹配的记录':'没有匹配的记录'))
      if(more)fragment.append(load)
      list.replaceChildren(fragment)
      revise()
    }
    const next=async()=>{
      load.disabled=true
      try{
        if(cloud){
          const a=this.m.archive,p=await a.index('','before='+before,true)
          if(!d.open)return
          const local=await a.local.many(p.messages.map(m=>m.id))
          const missing:IndexRow[]=p.messages.filter(m=>!local.has(m.id)&&m.available&&!m.retracted)
          for(const l of await a.fetch(missing))local.set(l.msg.id,l)
          for(const m of p.messages.reverse()){
            const peer=m.from===this.m.self.id?m.to:m.from
            records.set(m.id,{id:m.id,peer,stamp:m.created_at,letter:m.retracted?undefined:local.get(m.id),bytes:m.chat_bytes})
          }
          before=p.messages.at(-1)?.seq||0;more=!!before&&p.has_more
        }else{
          const p=await this.m.archive.local.page('',before)
          for(const l of p.entries.reverse())records.set(l.msg.id,{id:l.msg.id,peer:l.peer,stamp:l.msg.created_at,letter:l,bytes:p.sizes.get(l.msg.id)})
          before=p.before;more=p.more
        }
        if(d.open)render()
      }finally{load.disabled=false}
    }
    const preview=async()=>{
      const v=++version,ids=[...selection]
      if(!cloud){await this.previewLocal(ids,()=>d.open&&version===v);return}
      const scope:HistoryScope=ids.length?{ids}:{peer:peer.value||undefined,since:startOfDay(start.value),until:startOfDay(end.value,true)}
      if(scope.since&&scope.until&&scope.since>=scope.until)throw Error('结束日期不能早于开始日期')
      const result=await this.m.archive.preview(scope)
      if(!d.open||v!==version)return
      if(!result.count){toast('没有可清理的云端记录');return}
      const range=ids.length?'所选记录':(scope.peer?peer.selectedOptions[0].text:'所有设备')+
        (scope.since||scope.until?' · '+(start.value||'最早')+' 至 '+(end.value||'今天'):' · 全部日期')
      const details=box('storageDetail',tag('strong','block',range),label('将删除',result.count+' 条 · '+amount(result.bytes)),
        box('warning','将永久删除本账号的云端记录，无法撤销。本机和其他设备已保存的记录、附件原件、对方的记录均保留。'))
      this.confirm(result,'清理云端记录',details,'cleanup',()=>this.manage(where))
    }
    owner.oninput=()=>{
      for(const o of peer.options){
        o.disabled=o.hidden=!!o.value&&!!owner.value&&this.m.devices.get(o.value)?.user_id!==owner.value
        if(o.hidden&&peer.value===o.value)peer.value=''
      }
      render()
    }
    for(const field of [peer,type,start,end,size,search])field.oninput=render
    footer.append(marked,reset,accept,clear)
    content.append(box('row',search,extra),filters,list,footer)
    list.append(status('正在加载记录…'))
    void next().catch(e=>{if(d.open)list.replaceChildren(box('errorText',friendly(e)),load)})
  }
  private async previewLocal(ids:string[],active:()=>boolean){
    const selected=ids.length?new Set(ids):undefined
    const sizes=new Map<string,number>()
    let before=0,total=0
    while(active()){
      const page=await this.m.archive.local.page('',before,80)
      if(page.damaged)throw Error('部分本机记录无法验证，已停止清理')
      for(const [id,n] of page.sizes)if(!selected||selected.has(id)){sizes.set(id,n);total+=n}
      if(!page.more||sizes.size===selected?.size)break
      before=page.before
    }
    if(!active())return
    if(!sizes.size){toast('没有可清理的本机记录');return}
    const unknown=new Set(sizes.keys())
    let complete=false
    if(this.m.archive.ready)try{
      let before=0,rev:number|undefined
      while(active()){
        const p=await this.m.archive.index('','before='+before,true)
        if(rev!==undefined&&p.history_revision!==rev){throw Error('同步状态已变化')}
        rev=p.history_revision
        for(const m of p.messages)if(m.available)unknown.delete(m.id)
        if(!p.has_more||!unknown.size||!p.messages.length)break
        before=p.messages[0].seq
      }
      complete=true
    }catch{/* Conservatively count every unverified local record at risk. */}
    if(!active())return
    const detail=box('storageDetail',label(selected?'本机所选记录':'本机全部记录',sizes.size+' 条 · '+amount(total)),
      box('warning',(complete?'没有云端副本 ':'未确认有云端副本 ')+unknown.size+' 条，删除后可能无法恢复。只删除本机记录，云端、文件、草稿和待发任务均保留。'))
    confirm('删除本机聊天记录',detail,'确认删除',async()=>{
      const ids=[...sizes.keys()]
      await this.m.removeLocal(ids)
      this.show('local')
      toast('已移除本机记录')
    },true)
  }
}
