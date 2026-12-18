import {
  ArrowLeft,ArrowLeftRight,Cloud,UserRound,Palette,UserRoundPlus,Search,Ellipsis,ChevronDown,
  PanelRight,Pin,Send,Mic,Folder,Paperclip,Image as ImageIcon,Download,
  Check,CheckCheck,Copy,Reply,Trash2,Forward,Undo2,X,Square,
  ShieldCheck,MonitorPlay,Globe,Eye,RefreshCw,Menu
} from 'lucide'
import {type Device,humanSize} from './types'
import {Model,brief,type Letter} from './model'
import {jobText,pendingText,Panels} from './panels'
import {canSendNow,ended,offerNotice,offerStatus} from './offers'
import type {Job} from './files'
import {appearance} from './preferences'
import {RemoteViewer} from './viewer'
import {Attachments,dropped,selections,type Selection} from './attachments'
import {
  avatar,root,box,tag,span,logo,icon,btn,command,title,confirm,option,linkify,input,sheet,
  identity,status,formatTime,close,toast,report,fileIcon,help
} from './ui'

const matches=(s:string,term:string)=>s.toLocaleLowerCase().includes(term.trim().toLocaleLowerCase())
const narrow=()=>matchMedia('(max-width: 730px)').matches
export class Workspace {
  private peer=''
  private readonly panels:Panels
  private readonly viewer:RemoteViewer
  private readonly app=box('workspace')
  private readonly peers=box('peerList')
  private readonly side=tag('aside','side')
  private readonly room=tag('section','room')
  private readonly server=box('indicator',span('dot online',''),'PaCore')
  private readonly peerSearch=input('查找设备','search','查找设备')
  private readonly history=box('history')
  private readonly filter=input('搜索会话','search','查找消息、链接和文件')
  private readonly header=box('roomHead')
  private readonly text=tag('textarea','composerText')
  private readonly quote=box('quoteArea')
  private readonly composer=box('composer')
  private readonly tools=box('tools')
  private readonly send=btn('发送',Send,()=>this.sendText(),'primary send')
  private readonly drafts=new Attachments(()=>this.autosize(),()=>this.text.focus({preventScroll:true}))
  private readonly lib=tag('aside','lib')
  private readonly quick=box('quick')
  private readonly transfer=btn('传输记录',ArrowLeftRight,()=>this.panels.transfers())
  private readonly sheetSearch=box('searchbar')
  private readonly recorderButton=btn('语音消息',Mic,()=>this.record())
  private readonly pendingButton=command('查看待发文件',undefined,()=>this.showPending(),'pendingCount')
  private readonly toBottom=btn('跳至最新',ChevronDown,()=>this.bottom(),'toBottom')
  private visible=new Map<string,Letter>()
  private observer?:IntersectionObserver
  private reply?:Letter
  private recorder?:MediaRecorder
  private stopped=false
  private rendering=false
  private feedLimit=40
  private limits=new Map<string,number>()
  private albumFilter='全部'
  private filePane=true
  private showSearch=false
  private deviceNodes=new Map<string,{state:string;node:HTMLElement}>()
  private readonly expandedFriends=new Set<string>()
  private pendingScroll=true
  private followBottom=true
  private resizeHistory?:ResizeObserver
  private scrolls=new Map<string,number>()
  private recordingDialog?:HTMLDialogElement
  constructor(private m:Model,logout:()=>void){
    this.panels=new Panels(m,d=>this.select(d),logout)
    this.viewer=new RemoteViewer(m,()=>{this.renderHeader();queueMicrotask(this.onVisible)})
    this.m.onSignal=e=>this.viewer.onSignal(e)
    this.m.onDevices=()=>{this.renderDevices();this.renderHeader();this.viewer.check()}
    this.m.onNetwork=ok=>this.network(ok)
    this.m.onCapacity=()=>{if(!this.stopped)this.panels.refreshCapacity()}
    this.m.onThread=peer=>{if(peer===this.peer)this.renderMessages()}
    this.m.onError=e=>{if(!this.stopped)report(e)}
    this.m.files.onUpdate=j=>this.onJob(j)
    this.m.files.onOffer=o=>{
      if(!this.stopped&&this.history.querySelector('[data-file="'+o.id+'"]'))this.renderMessages()
    }
    this.m.files.visibleOffers=()=>{
      if(this.stopped||!this.peer||!this.history.isConnected||!this.history.clientHeight)return []
      const rect=this.history.getBoundingClientRect()
      return [...this.history.querySelectorAll<HTMLElement>('[data-file]')].filter(node=>{
        const r=node.getBoundingClientRect()
        return r.height&&r.bottom>rect.top&&r.top<rect.bottom
      }).map(node=>node.dataset.file!)
    }
    this.m.files.onQuota=j=>{if(!this.stopped)this.panels.full(j)}
    this.peerSearch.oninput=()=>this.renderDevices()
    this.peerSearch.autocomplete='off'
    this.filter.oninput=()=>{this.feedLimit=this.filter.value?100:this.limits.get(this.peer)??40;this.renderMessages(true)}
    this.history.onscroll=()=>{
      this.followBottom=this.atBottom()
      this.toBottom.hidden=this.followBottom
      if(this.history.scrollTop<130 && !this.filter.value && !this.pendingScroll && this.history.scrollHeight>this.history.clientHeight+140)
        void this.older().catch(report)
    }
    this.history.setAttribute('aria-label','会话记录')
    this.resizeHistory=new ResizeObserver(()=>{
      if(!this.peer||this.stopped||!this.history.clientHeight)return
      if(this.followBottom)this.bottom()
      else this.toBottom.hidden=this.atBottom()
    })
    this.resizeHistory.observe(this.history)
    this.toBottom.hidden=true
    this.pendingButton.hidden=true
    this.server.title='消息服务在线。文件通过独立的加密通道传输。'
    this.sheetSearch.append(icon(Search),this.filter,btn('取消搜索',X,()=>this.toggleSearch(false)))
    this.sheetSearch.hidden=true
    const account=command('我的账号',undefined,()=>this.panels.account(),'avatarBtn',false)
    account.append(span('',this.m.user.username[0].toUpperCase()))
    const top=tag('header','top',btn('全部设备',Menu,()=>this.allDevices(),'menu'),logo(),box('grow'),this.server,btn('云盘',Cloud,()=>this.panels.cloud()),this.transfer,
      btn('外观',Palette,appearance,'wideBtn'),btn('添加设备或好友',UserRoundPlus,()=>this.panels.invite()),account)
    this.side.append(box('sideLabel',title('设备'),box('grow'),btn('刷新设备',RefreshCw,()=>this.m.refresh())),
      box('searchbar peerSearch',icon(Search),this.peerSearch),this.peers)
    this.app.append(top,box('desk',this.side,this.room,this.lib))
    this.emptyRoom()
    this.buildComposer()
    root.replaceChildren(this.app)
    window.addEventListener('resize',this.onSize)
    window.addEventListener('keydown',this.onKey)
    document.addEventListener('visibilitychange',this.onVisible)
    document.addEventListener('close',this.onVisible,true)
    window.addEventListener('dragover',this.guardDrop)
    window.addEventListener('drop',this.guardDrop)
    window.addEventListener('paste',this.paste)
    if(window.visualViewport)window.visualViewport.addEventListener('resize',this.onKeyboard)
    this.onKeyboard()
    this.observe()
  }
  destroy(){
    this.stopped=true
    this.drafts.destroy()
    window.removeEventListener('paste',this.paste)
    this.observer?.disconnect()
    this.viewer.destroy()
    this.resizeHistory?.disconnect()
    this.recordingDialog?.close()
    this.recorder?.stream.getTracks().forEach(t=>t.stop())
    window.removeEventListener('resize',this.onSize)
    window.removeEventListener('keydown',this.onKey)
    document.removeEventListener('visibilitychange',this.onVisible)
    document.removeEventListener('close',this.onVisible,true)
    window.removeEventListener('dragover',this.guardDrop)
    window.removeEventListener('drop',this.guardDrop)
    window.visualViewport?.removeEventListener('resize',this.onKeyboard)
    document.documentElement.style.removeProperty('--visual-height')
  }
  retryStartup(){
    this.peers.replaceChildren(command('重新连接',RefreshCw,async()=>{await this.m.start();this.network(true)},'subtle'))
  }
  network(ok:boolean){
    this.server.replaceChildren(span('dot'+(ok?' online':''),''),ok?'PaCore':'离线')
    this.server.title=ok?'消息服务在线。文件通过独立的加密通道传输。':'消息服务已断开'
    if(!ok)this.viewer.disconnected()
  }
  private guardDrop=(e:DragEvent)=>e.preventDefault()
  private onSize=()=>{this.renderHeader();this.onKeyboard()}
  private onKeyboard=()=>{
    const h=window.visualViewport?.height
    if(h&&window.visualViewport?.scale===1){
      document.documentElement.style.setProperty('--visual-height',Math.round(h)+'px')
      this.app.classList.toggle('keyboard',innerHeight-h>120)
    }
  }
  private onVisible=()=>{
    if(document.hidden){this.recordingDialog?.close();return}
    if(this.stopped||this.viewer.expanded||document.querySelector('dialog[open]'))return
    for(const l of this.visible.values())void this.m.read(l).catch(()=>{})
  }
  private onKey=(e:KeyboardEvent)=>{
    if(e.defaultPrevented||document.querySelector('dialog[open]')||this.viewer.expanded)return
    if((e.metaKey||e.ctrlKey)&&e.key.toLowerCase()==='f'&&this.peer){
      e.preventDefault();this.toggleSearch(true)
    }else if(e.key==='Escape'){
      if(this.showSearch){this.toggleSearch(false);this.text.focus({preventScroll:true})}
      else if(this.reply)this.setReply()
      else if(narrow())this.back()
    }
  }
  private observe(){
    this.observer=new IntersectionObserver(items=>{
      for(const entry of items){
        const id=(entry.target as HTMLElement).dataset.mid
        if(!id)continue
        const l=this.m.threads.get(this.peer)?.find(item=>item.msg.id===id)
        if(!entry.target.isConnected)continue
        if(!entry.isIntersecting||entry.intersectionRect.height<Math.min(12,entry.boundingClientRect.height*.05)||!l){this.visible.delete(id);continue}
        this.visible.set(id,l)
        if(!this.viewer.expanded&&!document.querySelector('dialog[open]'))void this.m.read(l).catch(()=>{})
      }
    },{root:this.history,threshold:0.05})
  }
  private emptyRoom(){
    this.room.replaceChildren(box('welcome',tag('img',''),icon(Globe),title('选择一台设备'),
      command('添加设备或好友',UserRoundPlus,()=>this.panels.invite(),'subtle')))
    this.room.querySelector('img')!.src='/harbor.svg'
    this.room.querySelector('img')!.alt=''
    this.lib.hidden=true
  }
  private isDuplicate(d:Device,withinFriend=false){
    for(const p of this.m.devices.values()){
      if(p.id!==d.id&&p.name===d.name&&(!withinFriend||d.user_id===p.user_id))return true
    }
    return false
  }
  private row(d:Device,kind:'device'|'quick'|'friend'='device'){
    const msg=this.m.previews.get(d.id)
    const conversation=this.m.conversations.find(c=>c.device_id===d.id)
    const selected=d.id===this.peer
    const child=kind==='friend'
    const duplicate=this.isDuplicate(d,child)
    const suffix=duplicate?'#'+d.id.slice(-6).toUpperCase():''
    const name=this.m.display(d)+(suffix?' '+suffix:'')
    const b=command(name,undefined,()=>{
      const actual=this.m.devices.get(d.id)
      if(!actual||actual.public_key!==d.public_key)throw Error('设备列表已改变')
      close()
      if(actual.status==='pending')this.panels.approve(actual)
      else this.select(actual)
    },'peer'+(selected?' selected':'')+(child?' friendDevice':kind==='quick'?' compactPeer':''),false)
    b.classList.remove('iconBtn')
    b.dataset.id=d.id
    b.title=d.name+' · '+identity(d)
    if(selected)b.setAttribute('aria-current','true')
    b.append(avatar(d),box('peerCaption',box('peerName',span('cut',child?d.name:this.m.display(d)),suffix&&span('peerTag',suffix),conversation?.pinned&&icon(Pin)),
      span('preview cut',duplicate?'@'+d.username+' · '+status(d):d.status==='pending'?'待批准':brief(msg).slice(0,90)||status(d))))
    if(d.status==='pending')b.append(span('pendingLabel','待批准'))
    else if(conversation?.unread)b.append(span('unread',conversation.unread>99?'99+':String(conversation.unread)))
    return b
  }
  private revealFriend(friend:string){
    const group=this.peers.querySelector<HTMLElement>('[data-friend="'+friend+'"]')
    if(!group||!this.peers.clientHeight)return
    const target=group.offsetHeight<=this.peers.clientHeight?group:group.querySelector('.selected')??group.querySelector('.friend')
    target?.scrollIntoView({block:'nearest',inline:'nearest'})
  }
  private friendGroup(friend:string,group:Device[],name:string,unread:number){
    const first=group[0]
    const open=this.expandedFriends.has(friend)
    const current=group.some(p=>p.id===this.peer)
    const manage=()=>{
      const actual=this.m.devices.get(first.id)
      if(actual?.user_id===friend)this.panels.friend(actual)
    }
    const b=command(name,undefined,()=>{
      const target=this.m.friendTarget(friend,group)
      if(!target)throw Error('暂无可用的好友设备')
      this.select(target)
    },'peer friend'+(current&&!open?' selected':''),false)
    b.classList.remove('iconBtn')
    b.oncontextmenu=e=>{e.preventDefault();manage()}
    const portrait=box('avatar',icon(UserRound),span(group.some(p=>p.online)?'dot online':'dot',''))
    if(unread>0){
      if(unread>=10)portrait.classList.add('wideBadge')
      const badge=span('unread',unread>99?'99+':String(unread))
      badge.setAttribute('aria-hidden','true')
      b.setAttribute('aria-description',unread+' 条未读消息')
      portrait.append(badge)
    }
    b.title=name+(name!==first.username?' · @'+first.username:'')+(unread?' · '+unread+' 条未读消息':'')
    b.append(portrait,box('peerCaption',span('peerName cut',name),span('preview cut',group.length+' 台设备')))
    const toggle=btn((open?'收起':'展开')+name+'的设备',ChevronDown,()=>{
      if(open)this.expandedFriends.delete(friend)
      else this.expandedFriends.add(friend)
      this.renderDevices()
      this.revealFriend(friend)
    },'friendToggle')
    const children=box('friendDevices')
    children.id='devices-'+friend
    children.hidden=!open
    children.setAttribute('role','group')
    children.setAttribute('aria-label',name+'的设备')
    for(const control of [b,toggle]){
      control.setAttribute('aria-expanded',String(open))
      control.setAttribute('aria-controls',children.id)
    }
    if(open){
      const more=btn('管理好友 '+name,Ellipsis,manage,'friendManage')
      more.append(span('','管理好友'))
      children.append(...group.map(d=>this.row(d,'friend')),more)
    }
    const block=box('friendGroup'+(open?' expanded':''),box('friendHead',b,toggle),children)
    block.dataset.friend=friend
    return block
  }
  // Keep unaffected buttons mounted when a different device changes presence
  // or unread count. This also preserves keyboard focus and pointer targets.
  private syncRows(list:HTMLElement,rows:HTMLElement[]){
    for(const [i,row] of rows.entries()){
      const at=list.children.item(i)
      if(at!==row)list.insertBefore(row,at)
    }
    while(list.childElementCount>rows.length)list.lastElementChild!.remove()
  }
  private renderDevices(){
    if(this.stopped)return
    this.drafts.check(this.m.devices)
    const devices=this.m.ordered()
    if(this.peer&&!this.m.devices.has(this.peer)){this.back();return}
    const list=devices.filter(d=>matches(this.m.display(d)+' '+identity(d),this.peerSearch.value))
    const liveFriends=new Set(devices.filter(d=>d.user_id!==this.m.user.id).map(d=>d.user_id))
    for(const friend of this.expandedFriends)if(!liveFriends.has(friend))this.expandedFriends.delete(friend)
    const conversations=new Map(this.m.conversations.map(c=>[c.device_id,c]))
    const names=new Map<string,number>()
    // Derive the heading and badge from the whole account before filtering.
    // Selecting a device or hiding a child should never rename a friend or lose unread messages.
    const headers=new Map<string,{name:string;unread:number}>()
    for(const d of devices){
      names.set(d.name,(names.get(d.name)??0)+1)
      if(d.user_id===this.m.user.id||d.status!=='active')continue
      const header=headers.get(d.user_id)??{name:d.username,unread:0}
      if(d.alias)header.name=d.alias
      header.unread+=conversations.get(d.id)?.unread??0
      headers.set(d.user_id,header)
    }
    const snapshot=(d:Device)=>{
      const msg=this.m.previews.get(d.id)?.msg,c=conversations.get(d.id)
      return [d.id,d.user_id,d.public_key,d.name,d.alias,d.username,d.platform,d.status,d.online,d.id===this.peer,
        names.get(d.name),msg?.id,msg?.retracted,c?.pinned,c?.unread]
    }
    const next=new Map<string,{state:string;node:HTMLElement}>()
    const render=(key:string,props:unknown,draw:()=>HTMLElement)=>{
      const state=JSON.stringify(props)
      const prev=this.deviceNodes.get(key)
      const row=prev?.state===state?prev:{state,node:draw()}
      next.set(key,row)
      return row.node
    }
    const own=list.filter(d=>d.user_id===this.m.user.id)
    const friends=new Map<string,Device[]>()
    for(const d of list)if(d.user_id!==this.m.user.id){
      if(!friends.has(d.user_id))friends.set(d.user_id,[])
      friends.get(d.user_id)!.push(d)
    }
    const focused=document.activeElement
    const friend=focused?.closest<HTMLElement>('.friendGroup')?.dataset.friend
    const control=focused?.matches('.friendToggle')?'.friendToggle':focused?.matches('.friendManage')?'.friendManage':'.friend'
    const focusedId=focused instanceof HTMLElement&&this.peers.contains(focused)?focused.dataset.id:undefined
    const scroll=this.peers.scrollTop
    const rows:HTMLElement[]=own.map(d=>render(d.id,snapshot(d),()=>this.row(d)))
    if(friends.size)rows.push(render('divider',null,()=>box('friendsDivider','好友')))
    for(const [id,group] of friends){
      const {name,unread}=headers.get(id)??{name:group[0].username,unread:0}
      rows.push(render('friend:'+id,[this.expandedFriends.has(id),name,unread,...group.map(snapshot)],()=>this.friendGroup(id,group,name,unread)))
    }
    if(!list.length)rows.push(render('empty',!!devices.length,()=>box('noPeers',icon(devices.length?Search:ShieldCheck),
      span('',devices.length?'没有匹配设备':'暂无其他设备'),btn('添加设备',UserRoundPlus,()=>this.panels.invite()))))
    this.syncRows(this.peers,rows)
    this.syncRows(this.quick,devices.filter(d=>d.status==='active').map(d=>render('quick:'+d.id,snapshot(d),()=>this.row(d,'quick'))))
    this.deviceNodes=next
    this.peers.scrollTop=scroll
    const restore=focusedId?'[data-id="'+focusedId+'"]':friend?'[data-friend="'+friend+'"] '+control:null
    if(restore&&focused!==document.activeElement)this.peers.querySelector<HTMLElement>(restore)?.focus({preventScroll:true})
  }
  private allDevices(){
    const {content}=sheet('全部设备')
    const search=input('查找设备','search','设备名、账号或编号')
    const list=box('list')
    const update=()=>list.replaceChildren(...this.m.ordered().filter(d=>matches(d.name+' '+identity(d),search.value)).map(d=>this.row(d)))
    content.append(search,list,option('添加设备或好友',UserRoundPlus,()=>this.panels.invite()))
    search.oninput=update;update()
  }
  private back(){
    if(!this.peer)return
    const friend=this.m.devices.get(this.peer)?.user_id
    this.remember()
    this.scrolls.set(this.peer,this.history.scrollTop)
    this.peer=this.m.activePeer='';this.reply=undefined
    this.drafts.select()
    this.app.classList.remove('inRoom')
    this.viewer.collapse()
    this.observer?.disconnect()
    this.visible.clear()
    this.history.replaceChildren()
    this.header.replaceChildren()
    this.emptyRoom();this.renderDevices()
    if(friend&&friend!==this.m.user.id)this.revealFriend(friend)
  }
  private select(d:Device){
    const active=this.m.devices.get(d.id)
    if(this.stopped||active?.status!=='active'||active.user_id!==d.user_id||active.public_key!==d.public_key)return
    d=active
    const friend=d.user_id!==this.m.user.id
    if(friend){
      this.expandedFriends.add(d.user_id)
      this.m.rememberFriend(d)
    }
    if(d.id===this.peer){
      if(friend){this.renderDevices();this.revealFriend(d.user_id)}
      return
    }
    if(this.peer){this.remember();this.scrolls.set(this.peer,this.history.scrollTop);this.viewer.collapse()}
    this.peer=this.m.activePeer=d.id
    this.pendingScroll=true
    this.feedLimit=this.limits.get(this.peer)??40
    this.filter.value=''
    this.showSearch=false;this.sheetSearch.hidden=true
    const draft=this.m.drafts.get(d.id)
    this.text.value=draft?.text??''
    this.reply=undefined
    this.renderReply()
    this.albumFilter='全部'
    this.app.classList.add('inRoom')
    this.room.replaceChildren(this.header,this.sheetSearch,this.history,this.quick,this.composer)
    this.drafts.select(d)
    this.autosize()
    this.renderDevices();this.renderHeader();this.renderMessages(true)
    if(friend)this.revealFriend(d.user_id)
    void this.m.history(d.id).then(()=>{
      if(this.peer===d.id&&draft?.reply&&!this.reply){
        this.reply=this.m.threads.get(d.id)?.find(l=>l.msg.id===draft.reply)
        this.renderReply()
      }
    }).catch(report)
    if(!narrow())this.text.focus()
  }
  private renderHeader(){
    const d=this.m.devices.get(this.peer)
    if(!d)return
    this.text.placeholder='发送消息给'+this.m.display(d)+'…'
    const session=this.app.querySelector(':scope > .minimized')
    if(session)this.tools.append(session)
    const fileBtn=btn('会话文件',PanelRight,()=>this.toggleFiles(),this.filePane&&innerWidth>=1060?'selected':'')
    const profile=command('设备详情',undefined,()=>this.panels.device(d),'peerTitle',false)
    profile.classList.remove('iconBtn')
    const detail=this.isDuplicate(d)?'#'+d.id.slice(-6).toUpperCase()+' · @'+d.username:status(d)
    profile.append(avatar(d),box('grow',tag('strong','cut',this.m.display(d)),span('muted cut',detail)))
    const remote=this.viewer.available(d)&&!this.tools.querySelector('.minimized')?btn('远程桌面',MonitorPlay,()=>this.viewer.show(d)):null
    this.header.replaceChildren(btn('返回设备',ArrowLeft,()=>this.back(),'back'),profile,
      ...remote?[remote]:[],btn('搜索会话',Search,()=>this.toggleSearch(!this.showSearch)),fileBtn,btn('更多操作',Ellipsis,()=>this.panels.device(d)))
    const hidden=this.lib.hidden
    this.lib.hidden=!this.filePane||innerWidth<1060
    if(hidden&&!this.lib.hidden)this.renderFiles()
  }
  private toggleSearch(on:boolean){
    this.showSearch=on;this.sheetSearch.hidden=!on
    if(on)this.filter.focus()
    else{
      this.filter.value='';this.feedLimit=this.limits.get(this.peer)??40;this.renderMessages(true)
      if(!narrow())this.text.focus({preventScroll:true})
    }
  }
  private toggleFiles(){
    if(innerWidth>=1060){this.filePane=!this.filePane;this.renderHeader();this.renderFiles();return}
    const {content}=sheet('会话文件')
    this.renderFiles(content)
  }
  private renderFiles(where=this.lib){
    if(where===this.lib&&this.lib.hidden)return
    const segments=box('segmented')
    const items=box('album')
    where.replaceChildren(...where===this.lib?[title('会话文件')]:[],segments,items)
    for(const filter of ['全部','图片','视频','其他'])
      segments.append(command(filter,undefined,()=>{this.albumFilter=filter;this.renderFiles(where)},this.albumFilter===filter?'selected':''))
    const files=(this.m.threads.get(this.peer)??[]).filter(l=>l.data?.attachment).reverse()
    for(const l of files){
      const d=l.data!,a=d.attachment!
      const kind=d.kind==='image'?'图片':d.kind==='video'?'视频':'其他'
      if(this.albumFilter!=='全部'&&this.albumFilter!==kind)continue
      const b=command(a.name,undefined,()=>this.receive(l),'albumItem',false)
      const o=this.m.files.offers.state(a.id)
      b.classList.remove('iconBtn');b.append(this.fileArt(l,b),box('grow',span('cut',a.name),
        span('muted cut',humanSize(a.size)+(o?' · '+offerStatus(o,l.mine):''))))
      if(o&&o.to===this.m.self.id&&o.stage==='waiting'){
        b.title='接收 '+a.name+' · '+offerNotice;b.setAttribute('aria-description',b.title)
      }
      this.fileMenu(b,l)
      items.append(b)
    }
    if(!items.childElementCount)items.append(box('empty','暂无文件'))
  }
  private atBottom(){return this.history.scrollHeight-this.history.scrollTop-this.history.clientHeight<90}
  private bottom(){this.followBottom=true;this.history.scrollTop=this.history.scrollHeight;this.toBottom.hidden=true}
  private olderBusy=false
  private async older(){
    const peer=this.peer
    if(this.olderBusy||!peer)return
    if(!this.filter.value&&(this.m.threads.get(peer)?.length??0)>this.feedLimit){
      this.feedLimit+=40;this.limits.set(peer,this.feedLimit);this.renderMessages(true,true);return
    }
    if(!this.m.hasMore.get(peer))return
    this.olderBusy=true
    try{
      await this.m.older(peer)
      if(this.peer===peer){
        this.feedLimit+=40
        if(!this.filter.value)this.limits.set(peer,this.feedLimit)
        this.renderMessages(true,true)
      }
    }finally{this.olderBusy=false}
  }
  private renderMessages(force=false,prepend=false){
    if(this.rendering&&!force)return
    this.rendering=true
    queueMicrotask(()=>{
      this.rendering=false
      if(this.stopped||!this.peer)return
      const thread=this.m.threads.get(this.peer)
      const d=this.m.devices.get(this.peer)
      if(!d)return
      const atEnd=this.atBottom()
      const viewTop=this.history.getBoundingClientRect().top
      const anchor=[...this.history.querySelectorAll<HTMLElement>('[data-mid]')].find(row=>row.getBoundingClientRect().bottom>viewTop)
      const offset=anchor?anchor.getBoundingClientRect().top-viewTop:0
      const scroll=this.history.scrollTop
      this.observer?.disconnect();this.visible.clear()
      const list=(thread??[]).filter(l=>!this.filter.value||matches(brief(l),this.filter.value))
      const output=document.createDocumentFragment()
      const more=this.m.hasMore.get(d.id)
      if(more||list.length>this.feedLimit){
        const button=command(this.filter.value?'查找更早记录':'加载更早消息',ChevronDown,async()=>{
          if(list.length>this.feedLimit){this.feedLimit+=40;this.renderMessages(true,true)}
          else await this.older()
        },'moreHistory')
        output.append(button)
      }
      let prevDay=''
      for(const letter of list.slice(-this.feedLimit)){
        const stamp=new Date(letter.msg.created_at*1000)
        const day=stamp.toLocaleDateString('zh-CN',{month:'long',day:'numeric',weekday:'short'})
        if(day!==prevDay){output.append(box('date',day));prevDay=day}
        output.append(this.renderLetter(letter))
      }
      let outgoing=0
      for(const item of this.m.unsent.values()){
        if(item.to!==d.id||thread?.some(l=>l.msg.id===item.id))continue
        const payload=this.m.api.identity.open<{text:string}>(d,item.body)
        const state=this.m.pending.get(item.id)
        const info=state?box('meta',state==='sending'?'发送中…':'移除中…'):box('meta','待发送',
          btn('重试',RefreshCw,()=>this.m.retry(item)),btn('丢弃',X,()=>this.m.discard(item)))
        outgoing++
        output.append(box('letter mine outbox',box('bubble',span('messageText',payload.text)),info))
      }
      const pending=this.pendingUploads(d.id)
      this.updatePendingButton(pending)
      for(const job of pending){
        if(this.filter.value&&!matches(job.name,this.filter.value))continue
        output.append(this.pendingCard(job))
        outgoing++
      }
      if(!list.length&&!outgoing)output.append(box('empty',!thread?'正在读取…':this.filter.value?'没有匹配的消息':'还没有消息'))
      this.history.replaceChildren(output)
      for(const row of this.history.querySelectorAll<HTMLElement>('[data-mid]'))this.observer?.observe(row)
      if(this.pendingScroll&&thread){
        this.pendingScroll=false
        if(this.scrolls.has(this.peer)){
          this.history.scrollTop=this.scrolls.get(this.peer)!
          this.followBottom=this.atBottom()
          this.toBottom.hidden=this.followBottom
        }
        else this.bottom()
      }else if(!prepend&&atEnd)this.bottom()
      else if(anchor?.dataset.mid){
        const restored=this.history.querySelector<HTMLElement>('[data-mid="'+anchor.dataset.mid+'"]')
        if(restored)this.history.scrollTop+=restored.getBoundingClientRect().top-viewTop-offset
        else this.history.scrollTop=scroll
      }
      this.renderFiles()
      this.renderDevices()
      if(this.reply){
        const current=thread?.find(l=>l.msg.id===this.reply!.msg.id)
        if(current&&!current.data){this.reply=current;this.renderReply()}
      }
    })
  }
  private fileArt(l:Letter,button:HTMLButtonElement){
    const body=l.data!,file=body.attachment!
    const art=box('art '+body.kind,icon(fileIcon(body.kind)))
    const thumb=body.kind==='image'&&file.entries.length===1&&!file.entries[0].dir&&this.m.files.thumbnail(file)
    if(thumb){
      const img=tag('img','inlinePhoto')
      img.alt='';img.decoding='async';img.draggable=false
      img.onerror=()=>{img.remove();button.classList.remove('hasPhoto')}
      img.src='data:image/jpeg;base64,'+thumb
      art.append(img);button.classList.add('hasPhoto')
    }
    return art
  }
  private fileMenu(button:HTMLButtonElement,l:Letter){
    let timer=0,held=false,startX=0,startY=0
    const cancel=()=>{clearTimeout(timer);timer=0}
    const show=()=>{
      cancel()
      if(held||!button.isConnected||this.stopped)return
      held=true
      this.actions(l)
    }
    button.setAttribute('aria-keyshortcuts','Shift+F10')
    const note=button.getAttribute('aria-description')||(button.title.startsWith('查看')?button.title:'')
    button.setAttribute('aria-description',(note?note+'。':'')+'长按、右键或 Shift+F10 查看操作')
    button.onpointerdown=e=>{
      cancel();held=false
      if(!e.isPrimary||e.button!==0||e.pointerType==='mouse')return
      startX=e.clientX;startY=e.clientY
      timer=window.setTimeout(show,520)
    }
    button.onpointermove=e=>{if(timer&&Math.hypot(e.clientX-startX,e.clientY-startY)>9)cancel()}
    button.onpointerup=button.onpointercancel=button.onpointerleave=cancel
    button.oncontextmenu=e=>{e.stopPropagation();e.preventDefault();show()}
    button.onkeydown=e=>{
      held=false
      if(e.key==='ContextMenu'||(e.key==='F10'&&e.shiftKey)){e.preventDefault();show()}
    }
    // Mobile engines can synthesize a click at the end of a long press.
    button.addEventListener('click',e=>{
      cancel()
      if(held){e.preventDefault();e.stopImmediatePropagation();held=false}
    },true)
  }
  private renderLetter(l:Letter){
    const {msg:m,data:d,mine}=l
    const row=box('letter'+(mine?' mine':''))
    row.dataset.mid=m.id
    if(!d){
      row.append(box('notice',m.retracted?'消息已撤回':l.unavailable?'本机暂无此条记录':'消息校验失败',btn('消息选项',Ellipsis,()=>this.actions(l))))
      return row
    }
    const bubble=box('bubble')
    if(d.quote){
      const quoted=this.m.threads.get(this.peer)?.find(x=>x.msg.id===d.reply_to)
      bubble.append(box('quote',quoted?.msg.retracted?'已撤回的消息':d.quote))
    }
    if(d.attachment){
      const a=d.attachment, j=this.m.files.jobs.get(a.id)
      const o=this.m.files.offers.state(a.id)
      const local=this.m.files.localCopy(a)
      const get=command(a.name,undefined,()=>this.receive(l),'fileCard',false)
      get.classList.remove('iconBtn');get.dataset.file=a.id
      const status=j?jobText(j):o?offerStatus(o,mine):'已归档'
      const suffix=d.kind!=='folder'&&a.name.match(/\.[a-z0-9]{1,8}$/i)?.[0]
      const name=tag('strong','fileTitle',span('cut',suffix?a.name.slice(0,-suffix.length):a.name),suffix&&tag('bdi','',suffix))
      get.append(this.fileArt(l,get),box('grow',name,
        span(o?'muted offerStatus':'muted cut',humanSize(a.size)+' · '+status)),
        local?icon(Eye):o?'':icon(Download))
      if(local)get.title=(d.kind==='image'?'查看大图 ':'查看与保存 ')+a.name
      if(j?.task?.offer)get.querySelector<HTMLElement>('.muted')!.dataset.phase=j.phase+':'+!!j.running+':'+!!j.accepting
      bubble.classList.add('hasFile')
      bubble.append(get)
      if(o&&!ended(o)&&!j?.output){
        const actions=box('offerActions')
        const me=this.m.self.id
        const waiting=(o.stage==='waiting'||o.stage==='accepted')
        if(o.from===me&&j?.confirmed&&!j.running&&canSendNow(o)&&j.phase!=='done'){
          const send=command('立即发送',Cloud,()=>this.m.files.sendNow(j),'subtle')
          send.title='现在上传云端，对方仍需点击下载'
          actions.append(help('立即发送会将文件上传到云端。接收方仍需点击下载。','立即发送说明'),box('grow'),send)
        }else if(o.to===me&&waiting&&!j?.running&&!j?.accepting){
          get.setAttribute('aria-description','接收 · '+offerNotice)
          get.title='接收 '+a.name+' · '+offerNotice
          const accept=command(j?'重试接收':'接收',Download,()=>this.receive(l),'primary')
          accept.setAttribute('aria-description',offerNotice)
          actions.append(help(offerNotice,'接收说明'),box('grow'),
            command('拒绝',undefined,()=>this.m.files.decline(d),'decline'),accept)
        }else if(o.stage==='cloud'&&!j?.running&&!local){
          actions.append(icon(Cloud),span('grow muted','云端副本'),command('下载',Download,()=>this.receive(l),'subtle'))
        }
        if(actions.childElementCount)bubble.append(actions)
      }
      this.fileMenu(get,l)
    }
    if(d.text)bubble.append(linkify(d.text))
    bubble.oncontextmenu=e=>{
      if((e.target as HTMLElement).closest('a')||getSelection()?.toString())return
      e.preventDefault();this.actions(l)
    }
    const info=box('meta',formatTime(m.created_at))
    const invitation=d.attachment&&this.m.files.offers.state(d.attachment.id)
    if(this.m.archive.supported){
      const sync=m.archived?(invitation?'记录已同步':'云端已同步'):m.available===false?'仅本机':'待同步'
      const state=span('syncState',sync)
      state.title=m.archived?'云端保存了加密聊天记录':m.available===false?'云端已释放此条记录':'等待同步聊天记录'
      info.append(state)
    }
    if(mine)info.append(span('receipt',m.read_at?'已读':invitation?'邀请已发':d.attachment||this.m.archive.supported?'已发送':'已送达'),icon(m.read_at?CheckCheck:Check))
    if(!d.attachment)info.append(btn('消息选项',Ellipsis,()=>this.actions(l)))
    row.append(bubble,info)
    return row
  }
  private actions(l:Letter){
    const {content}=sheet('消息')
    const source=this.m.devices.get(this.peer)
    if(!source)return
    if(l.unavailable)content.append(option('从本人设备补齐',RefreshCw,()=>{
      close()
      this.m.siblings.need(l,true)
      toast('尝试连接已批准且在线的本人设备')
    }))
    if(l.data){
      content.append(box('sample',brief(l).slice(0,150)))
      if(l.data.text)content.append(option('复制',Copy,async()=>{await navigator.clipboard.writeText(l.data!.text);close();toast('已复制')}))
      const o=l.data.attachment&&this.m.files.offers.state(l.data.attachment.id)
      if(l.data.attachment){
        const local=this.m.files.localCopy(l.data.attachment)
        if(local)content.append(option(l.data.kind==='image'?'查看大图':'查看与保存',Eye,()=>{close();this.receive(l)}))
        else if(!o||!ended(o))content.append(option(o?.stage==='cloud'?'下载原件':'接收原件',Download,()=>{close();this.receive(l)}))
      }
      content.append(option('引用',Reply,()=>{close();if(this.showSearch)this.toggleSearch(false);this.setReply(l);this.text.focus()}),
        option('转发',Forward,()=>{
          const {content}=sheet('转发给')
          for(const d of this.m.ordered().filter(x=>x.status==='active')){
            content.append(option(this.m.display(d)+' · '+identity(d),Forward,()=>confirm('确认转发',
              box('',tag('strong','block',this.m.display(d)+' · '+identity(d)),
                l.data?.attachment&&this.m.files.offers.enabled?help(offerNotice,'转发说明'):undefined,
                box('sample',brief(l).slice(0,150))),'转发',async()=>{
                this.ensure(d)
                const current=this.m.threads.get(source.id)?.find(msg=>msg.msg.id===l.msg.id)
                if(!current?.data)throw Error('原消息已撤回')
                if(current.data.attachment){
                  void this.m.files.forward(d,source,current.data)
                  this.panels.transfers()
                }else{await this.m.send(d,current.data.text);close();toast('已转发')}
              })))
          }
        }))
      if(l.msg.from===this.m.self.id)content.append(option('撤回',Undo2,()=>confirm('撤回消息',
        '对方将无法再次下载关联附件。已保存的副本会保留。','撤回',()=>this.m.retract(l),true)))
    }
    content.append(option('从本机移除',Trash2,()=>this.m.hide(l).then(close)))
  }
  private receive(l:Letter){
    if(!l.data?.attachment||!this.peer)return
    const d=this.m.devices.get(this.peer)
    if(!d)return
    const id=l.data.attachment.id
    const prev=this.m.files.jobs.get(id)
    const local=this.m.files.localCopy(l.data.attachment)
    if(local){this.panels.preview(local.job,local.file);return}
    if(prev?.output){toast('本机副本与当前文件不一致');return}
    const o=this.m.files.offers.state(id)
    if(o&&ended(o)){toast(offerStatus(o,l.mine));return}
    if(o&&o.stage!=='cloud'&&o.to!==this.m.self.id){
      if(prev?.mode==='up')this.panels.transfers()
      else toast('请在原设备处理邀请，或等待云端副本')
      return
    }
    if(prev?.running){this.panels.transfers();return}
    void this.m.files.receive(d,l.data)
    this.panels.transfers(0,id)
  }
  // A queued file is local to the sender. It never participates in paging or
  // read receipts. Only the confirmed message belongs to the shared history.
  private pendingUploads(peer:string){
    const jobs=[...this.m.files.jobs.values()].filter(j=>
      j.peer===peer&&j.mode==='up'&&j.phase!=='done'&&!j.confirmed)
    if(!jobs.length)return jobs
    const seen=new Set((this.m.threads.get(peer)??[]).filter(l=>l.mine).map(l=>l.msg.transfer_id))
    return jobs.filter(j=>!seen.has(j.id))
  }
  private updatePendingButton(jobs:Job[]){
    const b=this.pendingButton
    b.hidden=!jobs.length
    if(!jobs.length)return
    const failed=jobs.some(j=>j.phase==='failed')
    const label=jobs.length+(failed?' 个待处理':' 个待发')
    b.textContent=label
    b.title=jobs.length===1?jobs[0].name:label
    b.setAttribute('aria-label','查看待发文件，'+label)
    b.classList.toggle('needsRetry',failed)
  }
  private showPending(){
    if(this.showSearch)this.toggleSearch(false)
    queueMicrotask(()=>{
      const card=this.history.querySelector<HTMLElement>('.pendingFile.needsRetry')??
        this.history.querySelector<HTMLElement>('.pendingFile')
      if(card)card.scrollIntoView({block:'nearest'})
      else this.panels.transfers(1)
    })
  }
  private pendingCard(j:Job){
    const row=box('letter mine pendingFile')
    row.dataset.pendingFile=j.id
    const name=tag('strong','pendingName',j.name)
    name.title=j.name
    const open=btn('查看传输详情',ArrowLeftRight,()=>this.panels.transfers(1))
    const status=span('pendingStatus','')
    const retry=command('重试发送',RefreshCw,()=>{
      if(j.running||this.m.files.jobs.get(j.id)!==j||j.confirmed||this.peer!==j.peer)return
      const device=this.m.devices.get(j.peer)
      if(!device||device.status!=='active')throw Error('设备不可用，请重新确认收件人')
      this.m.api.identity.pin(device)
      return this.m.files.resume(j)
    },'pendingRetry')
    const bar=tag('progress','pendingBar')
    bar.setAttribute('aria-label','文件进度')
    const ext=j.name.match(/\.([a-zA-Z0-9]{1,8})$/)?.[1]
    const size=humanSize(j.size)+(ext&&j.task?.kind!=='folder'?' · '+ext.toUpperCase():'')
    const card=box('bubble hasFile pendingBody',
      box('pendingTop',box('art',icon(fileIcon(j.task?.kind??'file'))),
        box('grow',name,span('muted block',size)),open),
      bar,box('pendingFooter',status,retry))
    row.append(card)
    this.paintPending(row,j)
    return row
  }
  private paintPending(row:HTMLElement,j:Job){
    const text=row.querySelector<HTMLElement>('.pendingStatus')!
    const failed=j.phase==='failed'
    row.dataset.phase=j.phase
    row.classList.toggle('needsRetry',failed)
    text.textContent=pendingText(j)
    text.title=j.reason||text.textContent
    const retry=row.querySelector<HTMLButtonElement>('.pendingRetry')!
    retry.hidden=!(failed||j.phase==='paused')||!!j.running||!(j.task||j.retry)
    const bar=row.querySelector<HTMLProgressElement>('.pendingBar')!
    bar.hidden=!(j.size>0&&(j.phase==='preparing'||j.phase==='busy')&&!j.archived)
    bar.max=Math.max(1,j.size)
    if(j.stage==='connecting')bar.removeAttribute('value')
    else bar.value=Math.min(j.size,j.done+(j.inFlight??0))
  }
  private onJob(j:Job){
    if(this.stopped)return
    this.panels.updateJobs()
    const active=[...this.m.files.jobs.values()].filter(t=>t.phase!=='done')
    this.transfer.classList.toggle('hasJobs',!!active.length)
    if(j.peer===this.peer){
      const card=this.history.querySelector<HTMLElement>('[data-file="'+j.id+'"] .muted')
      if(card){
        card.textContent=humanSize(j.size)+' · '+jobText(j)
        if(j.task?.offer){
          const key=j.phase+':'+!!j.running+':'+!!j.accepting
          if(card.dataset.phase!==key){
            card.dataset.phase=key
            this.renderMessages()
          }
        }
      }
      if(j.mode==='up'){
        const row=this.history.querySelector<HTMLElement>('[data-pending-file="'+j.id+'"]')
        const pending=this.m.files.jobs.get(j.id)===j&&!j.confirmed&&j.phase!=='done'
        if(row&&pending){
          const stick=this.followBottom&&row===this.history.lastElementChild
          const prior=row.dataset.phase
          this.paintPending(row,j)
          if(stick&&prior!==j.phase)this.bottom()
          if(j.phase==='failed'||j.phase==='paused'||j.phase==='waiting')this.updatePendingButton(this.pendingUploads(j.peer))
        }else if(row||pending&&matches(j.name,this.filter.value)||j.phase==='done')this.renderMessages()
      }else if(j.phase==='done')this.renderMessages()
    }
    const inChat=j.mode==='up'&&j.peer===this.peer&&!this.filter.value&&this.history.isConnected
    if(j.phase==='failed'&&!inChat&&!document.querySelector('.jobs')&&!(j.quota&&document.querySelector('dialog[open]')))toast(j.reason,true)
    if(j.phase==='done'&&j.mode==='up'&&j.peer===this.m.self.id&&!document.querySelector('.jobs'))toast('已归档 · '+j.name)
  }
  private setReply(l?:Letter){
    this.reply=l;this.renderReply();this.remember()
  }
  private renderReply(){
    this.quote.hidden=!this.reply
    this.quote.replaceChildren()
    if(this.reply)this.quote.append(icon(Reply),span('grow cut',brief(this.reply)),btn('取消引用',X,()=>this.setReply()))
  }
  private remember(){
    if(!this.peer)return
    void this.m.saveDraft(this.peer,this.text.value,this.reply?.msg.id).catch(report)
  }
  private autosize(){
    this.text.style.height='auto'
    const content=this.text.scrollHeight+this.text.offsetHeight-this.text.clientHeight
    this.text.style.height=(this.text.value?Math.min(135,Math.max(43,content)):43)+'px'
    this.send.disabled=!this.text.value.trim()&&!this.drafts.count
  }
  private ensure(d:Device){
    const latest=this.m.devices.get(d.id)
    if(!latest||latest.status!=='active'||latest.public_key!==d.public_key)throw Error('设备已变更，请重新选择')
  }
  private async sendText(){
    const d=this.m.devices.get(this.peer)
    const text=this.text.value
    if(!d||!text.trim()&&!this.drafts.count)return
    this.ensure(d)
    if(text.trim()&&this.reply&&!this.reply.data)throw Error('原消息已撤回，请取消引用后重试')
    const reply=this.reply
    // Dispatch the immutable selection at this explicit action only. A later
    // room switch or a reply to a text POST must never enqueue another file.
    if(this.drafts.count){
      if(this.showSearch)this.toggleSearch(false)
      this.drafts.send(d,({files,folder})=>{void this.m.files.upload(d,files,folder)})
      this.bottom()
      if(!text.trim()){
        this.text.value='';this.setReply();this.autosize()
        return
      }
    }
    this.send.disabled=true
    try{
      await this.m.send(d,text,reply,()=>{
        if(d.id===this.peer&&this.text.value===text&&this.reply===reply){
          this.text.value='';this.setReply();this.bottom();this.autosize()
        }
      })
    }finally{this.autosize()}
  }
  private buildComposer(){
    if(this.m.files.offers.enabled){
      const hint=help(offerNotice,'文件发送说明')
      this.drafts.view.append(hint)
      this.send.setAttribute('aria-description',offerNotice)
    }
    this.tools.append(btn('添加文件',Paperclip,()=>this.pick()),btn('原图或视频',ImageIcon,()=>this.pick('gallery')),
      btn('文件夹',Folder,()=>this.pick('folder')),this.recorderButton,box('grow'),this.pendingButton,this.toBottom,
      btn('传输记录',ArrowLeftRight,()=>this.panels.transfers(),'back'))
    this.text.autocomplete='off';this.text.maxLength=32000;this.text.rows=1
    this.text.enterKeyHint='send'
    this.text.setAttribute('aria-label','消息')
    this.text.oninput=()=>{this.autosize();this.remember()}
    this.text.onkeydown=e=>{
      if(e.key==='Enter'&&!e.isComposing&&e.keyCode!==229&&!e.shiftKey&&!e.altKey){
        e.preventDefault()
        if(!this.send.disabled)this.send.click()
      }
    }
    this.room.addEventListener('dragover',e=>{
      if(e.dataTransfer?.types.includes('Files')&&this.peer&&!this.viewer.expanded){
        e.preventDefault();this.room.classList.add('dropping')
      }
    })
    this.room.addEventListener('dragleave',e=>{if(!(e.relatedTarget instanceof Node)||!this.room.contains(e.relatedTarget))this.room.classList.remove('dropping')})
    this.room.addEventListener('drop',e=>{
      e.preventDefault();this.room.classList.remove('dropping')
      const d=this.m.devices.get(this.peer)
      if(!d||!e.dataTransfer||this.viewer.expanded||document.querySelector('dialog[open]'))return
      void dropped(e.dataTransfer).then(picks=>this.stage(d,picks)).catch(report)
    })
    this.composer.append(this.quote,this.tools,this.drafts.view,box('writer',this.text,this.send))
  }
  private paste=(e:ClipboardEvent)=>{
    if(e.defaultPrevented||!this.peer||this.viewer.expanded||document.querySelector('dialog[open]'))return
    if(e.target!==this.text&&e.target instanceof Element&&e.target.closest('input,textarea,[contenteditable]'))return
    const data=e.clipboardData
    if(!data||!data.files.length&&!Array.from(data.items??[]).some(item=>item.kind==='file'))return
    const d=this.m.devices.get(this.peer)
    if(!d)return
    e.preventDefault()
    void dropped(data).then(picks=>this.stage(d,picks)).catch(report)
  }
  private stage(d:Device,picks:Selection[]){
    if(this.stopped||!picks.length)return
    this.ensure(d)
    this.drafts.add(d,picks)
  }
  private pick(mode='file'){
    const el=tag('input')
    el.type='file';el.multiple=true
    if(mode==='gallery')el.accept='image/*,video/*'
    if(mode==='folder')el.setAttribute('webkitdirectory','')
    const d=this.m.devices.get(this.peer)
    el.onchange=()=>{
      if(d)try{this.stage(d,selections(Array.from(el.files??[]),mode==='folder'))}catch(e){report(e)}
    }
    el.click()
  }
  private confirmVoice(d:Device,file:File){
    if(this.peer!==d.id){toast('设备已切换，本次录音未发送',true);return}
    confirm('发送语音',box('confirmFiles',tag('strong','block',this.m.display(d)+' · '+identity(d)),
        span('muted',file.name+' · '+humanSize(file.size)),
        this.m.files.offers.enabled&&help(offerNotice,'发送语音说明')),'确认发送',()=>{
      this.ensure(d)
      if(this.peer!==d.id)throw Error('目标设备已改变，本次未发送')
      if(this.showSearch)this.toggleSearch(false)
      void this.m.files.upload(d,[file],false,true)
      queueMicrotask(()=>{if(this.peer===d.id)this.bottom()})
    })
  }
  private async record(){
    const d=this.m.devices.get(this.peer)
    if(!d||this.recorder)return
    if(!window.MediaRecorder||!navigator.mediaDevices?.getUserMedia)throw Error('当前浏览器不支持语音录制')
    const stream=await navigator.mediaDevices.getUserMedia({audio:true,video:false})
    if(this.stopped||document.hidden||d.id!==this.peer){stream.getTracks().forEach(t=>t.stop());return}
    try{
      const type=['audio/mp4','audio/webm;codecs=opus','audio/ogg;codecs=opus'].find(s=>MediaRecorder.isTypeSupported(s))
      const rec=this.recorder=new MediaRecorder(stream,type?{mimeType:type,audioBitsPerSecond:48000}:undefined)
      const {d:dialog,content}=sheet('录制语音')
      this.recordingDialog=dialog
      const pieces:Blob[]=[]
      const timer=box('timer','00:00')
      const start=performance.now()
      let accept=false
      const clock=window.setInterval(()=>{
        const s=Math.floor((performance.now()-start)/1000)
        timer.textContent=String(Math.floor(s/60)).padStart(2,'0')+':'+String(s%60).padStart(2,'0')
        if(s>=300){accept=true;dialog.close()}
      },240)
      dialog.addEventListener('close',()=>{
        clearInterval(clock)
        if(rec.state!=='inactive')rec.stop()
        stream.getTracks().forEach(t=>t.stop())
      },{once:true})
      rec.ondataavailable=e=>{if(e.data.size)pieces.push(e.data)}
      rec.onerror=()=>{accept=false;dialog.close();toast('录音已中止',true)}
      rec.onstop=()=>{
        this.recorder=undefined
        if(!accept||!pieces.length||this.stopped)return
        const ext=rec.mimeType.includes('mp4')?'m4a':rec.mimeType.includes('ogg')?'ogg':'webm'
        const message=new File(pieces,'语音-'+Date.now()+'.'+ext,{type:rec.mimeType})
        this.confirmVoice(d,message)
      }
      content.append(timer,box('actions',command('取消',X,()=>dialog.close(),'subtle'),command('完成录音',Square,()=>{accept=true;dialog.close()},'primary')))
      rec.start(1000)
    }catch(e){stream.getTracks().forEach(t=>t.stop());this.recordingDialog?.close();this.recorder=undefined;throw e}
  }
}






