import {ChevronLeft,ChevronRight,Trash2,X} from 'lucide'
import {fileKind,safeName} from './files'
import {inspectPhoto,makeThumb,photoLimit} from './photos'
import {humanSize,type Device} from './types'
import {box,btn,fileIcon,icon,identity,span,tag} from './ui'

export interface Selection {files:File[];folder:boolean}
interface Item extends Selection {name:string;size:number;url?:string}
interface Draft {key:string;owner:string;items:Item[];scroll:number}

function inspect({files,folder}:Selection):Item{
  if(!files.length||files.length>10000)throw Error('文件夹为空或条目超过 10000 个')
  const name=folder?files[0].webkitRelativePath.split('/')[0]:files[0].name
  if(!safeName(name))throw Error('文件名不兼容，请更名后重试')
  let size=0
  for(const f of files){
    if(folder){
      const path=f.webkitRelativePath.split('/')
      if(path[0]!==name||path.length<2||path.length>97||!path.every(safeName))throw Error('文件夹路径不受支持')
    }
    size+=f.size
  }
  if(!Number.isSafeInteger(size)||size>50000000000)throw Error('文件过大，请拆分后再试')
  return {name,size,files,folder}
}
export function selections(files:File[],folder=false){
  if(!files.length)return []
  return folder?[{files,folder}]:files.map(f=>({files:[f],folder:false}))
}

// DataTransfer is only readable during the event. Capture the entries before
// awaiting the first directory read. Browsers return directory children in batches.
export async function dropped(data:DataTransfer){
  const items=Array.from(data.items??[]).filter(i=>i.kind==='file')
  const entries=items.map(i=>i.webkitGetAsEntry?.())
  const flat=Array.from(data.files??[])
  if(!entries.some(e=>e?.isDirectory))return selections(flat.length?flat:items.map(i=>i.getAsFile()).filter((f):f is File=>!!f))
  let count=0
  const walk=async(e:FileSystemEntry,path:string[],files:File[])=>{
    if(++count>10000||path.length>=97||!safeName(e.name))throw Error('文件夹过大或路径不受支持')
    if(e.isFile){
      const source=await new Promise<File>((resolve,reject)=>(e as FileSystemFileEntry).file(resolve,reject))
      if(!path.length)files.push(source)
      else{
        const f=new File([source],source.name,{type:source.type,lastModified:source.lastModified})
        Object.defineProperty(f,'webkitRelativePath',{value:[...path,e.name].join('/')})
        files.push(f)
      }
    }else{
      const reader=(e as FileSystemDirectoryEntry).createReader()
      for(;;){
        const list=await new Promise<FileSystemEntry[]>((resolve,reject)=>reader.readEntries(resolve,reject))
        if(!list.length)break
        for(const item of list)await walk(item,[...path,e.name],files)
      }
    }
  }
  const result:Selection[]=[]
  for(const e of entries){
    if(!e)throw Error('无法读取拖入的目录，请使用文件夹按钮')
    const files:File[]=[]
    await walk(e,[],files)
    result.push({files,folder:e.isDirectory})
  }
  return result
}

// Before Send, only this window holds File handles. No task, reservation,
// message, local plaintext database row, or cross-session replay is created.
export class Attachments {
  private all=new Map<string,Draft>()
  private target?:Device
  private list=box('draftList')
  private pendingPhotos=new WeakMap<Element,()=>Promise<void>>()
  private previewQueue=Promise.resolve()
  private previews=new IntersectionObserver(rows=>{
    for(const row of rows){
      if(!row.isIntersecting)continue
      this.previews.unobserve(row.target)
      const draw=this.pendingPhotos.get(row.target)
      if(draw)this.previewQueue=this.previewQueue.then(draw).catch(()=>{})
    }
  },{root:this.list,rootMargin:'0px 120px'})
  private previous=btn('上一页附件',ChevronLeft,()=>this.page(-1),'draftStep')
  private next=btn('下一页附件',ChevronRight,()=>this.page(1),'draftStep')
  private resize=new ResizeObserver(()=>this.measure())
  private clearButton=btn('清空待发送附件',Trash2,()=>{
    if(this.target)this.clear(this.target.id)
    this.focus()
  },'clearDrafts')
  readonly view=box('draftShelf',this.previous,this.list,this.next,this.clearButton)
  constructor(private change:()=>void,private focus:()=>void){
    this.view.hidden=true
    this.resize.observe(this.view)
    this.view.setAttribute('role','group')
    this.list.setAttribute('role','list')
    this.list.setAttribute('aria-label','待发送附件')
    this.list.onscroll=()=>{
      const d=this.active
      if(d)d.scroll=this.list.scrollLeft
      this.edges()
    }
    this.list.onwheel=e=>{
      if(!e.deltaY||e.deltaX||e.ctrlKey||this.list.scrollWidth<=this.list.clientWidth)return
      e.preventDefault()
      const delta=e.deltaY*(e.deltaMode===1?16:1)
      if(Math.abs(delta)>=40)this.page(Math.sign(delta))
      else this.list.scrollLeft+=delta
    }
    this.list.onkeydown=e=>{
      if(e.altKey||e.ctrlKey||e.metaKey)return
      const item=e.target instanceof Element?e.target.closest('.draftItem'):null
      if(item&&e.key==='Delete'){
        e.preventDefault()
        item.querySelector('button')?.click()
        return
      }
      if(!['ArrowLeft','ArrowRight','Home','End','PageUp','PageDown'].includes(e.key))return
      e.preventDefault()
      const direction=['ArrowLeft','PageUp'].includes(e.key)?-1:1
      const absolute=e.key==='Home'?0:e.key==='End'?this.count-1:undefined
      if(item){
        const index=Array.prototype.indexOf.call(this.list.children,item)
        const next=absolute??Math.max(0,Math.min(this.count-1,index+direction))
        const target=this.list.children[next]
        target?.querySelector('button')?.focus({preventScroll:true})
        target?.scrollIntoView({block:'nearest',inline:'nearest'})
      }else if(absolute!==undefined)this.list.scrollLeft=absolute?this.list.scrollWidth:0
      else this.page(direction)
    }
  }
  private page(direction:number){
    const first=this.list.children[0] as HTMLElement|undefined
    if(!first)return
    const unit=first.offsetWidth+10
    const amount=Math.max(1,Math.floor((this.list.clientWidth+6)/unit))*unit
    this.list.scrollLeft+=direction*amount
    this.edges()
  }
  private measure(){
    if(this.view.hidden||!this.list.clientWidth)return
    const left=this.list.scrollLeft
    this.previous.hidden=this.next.hidden=true
    const overflow=this.list.scrollWidth>this.list.clientWidth+1
    this.previous.hidden=this.next.hidden=!overflow
    this.list.tabIndex=overflow?0:-1
    this.list.scrollLeft=left
    this.edges()
  }
  private edges(){
    this.previous.disabled=this.list.scrollLeft<=1
    this.next.disabled=this.list.scrollLeft+this.list.clientWidth>=this.list.scrollWidth-1
    this.list.classList.toggle('before',!this.previous.disabled)
    this.list.classList.toggle('after',!this.next.disabled)
  }
  private get active(){return this.target&&this.all.get(this.target.id)}
  get count(){return this.active?.items.length??0}
  private matches(d:Device,draft:Draft){return d.status==='active'&&d.public_key===draft.key&&d.user_id===draft.owner}
  check(devices:Map<string,Device>){
    for(const [id,draft] of this.all){
      const d=devices.get(id)
      if(!d||!this.matches(d,draft))this.clear(id)
    }
  }
  select(d?:Device){
    this.target=d
    this.render()
  }
  destroy(){
    this.previews.disconnect()
    this.resize.disconnect()
    this.select()
    for(const id of this.all.keys())this.clear(id)
  }
  private clear(id:string){
    for(const item of this.all.get(id)?.items??[])if(item.url)URL.revokeObjectURL(item.url)
    this.all.delete(id)
    if(this.target?.id===id)this.render()
  }
  add(d:Device,picks:Selection[]){
    if(d.id!==this.target?.id)throw Error('设备已切换，请重新选择附件')
    const draft=this.active??{key:d.public_key,owner:d.user_id,items:[],scroll:0}
    if(!this.matches(d,draft))throw Error('设备已变更，请重新选择')
    if(!picks.length)return
    if(picks.length+draft.items.length>10000)throw Error('一次最多选择 10000 个附件')
    const items=picks.map(inspect)
    const first=draft.items.length
    draft.items.push(...items)
    this.all.set(d.id,draft)
    this.render()
    const node=this.list.children.item(first) as HTMLElement|null
    if(node)this.list.scrollLeft=node.offsetLeft
    this.focus()
  }
  send(d:Device,start:(selection:Selection)=>void){
    const draft=this.active
    if(!draft)return
    if(this.target?.id!==d.id||!this.matches(d,draft))throw Error('设备已变更，本次未发送')
    let sent=0
    try{
      for(const item of draft.items){start(item);sent++}
    }finally{
      for(const item of draft.items.splice(0,sent))if(item.url)URL.revokeObjectURL(item.url)
      if(!draft.items.length)this.clear(d.id)
      else this.render()
    }
  }
  private render(){
    const draft=this.active,d=this.target
    this.previews.disconnect()
    this.list.replaceChildren()
    this.view.hidden=!draft?.items.length
    this.clearButton.hidden=this.count<2
    if(d&&draft){
      this.view.setAttribute('aria-label','待发送至 '+d.name+' · '+identity(d))
      for(const item of draft.items)this.list.append(this.card(draft,item))
      this.measure()
      this.list.scrollLeft=draft.scroll
      this.edges()
    }
    this.change()
  }
  private card(draft:Draft,item:Item){
    const {name,size,files,folder}=item
    const kind=folder?'folder':fileKind(name)
    const thumb=box('draftThumb '+kind,icon(fileIcon(kind)))
    const f=files[0]
    if(kind==='image'&&size<=photoLimit){
      this.pendingPhotos.set(thumb,async()=>{
        if(!thumb.isConnected)return
        const header=await inspectPhoto(f)
        if(!header||!thumb.isConnected)return
        const img=tag('img')
        img.alt='';img.decoding='async';img.draggable=false
        img.onerror=()=>img.remove()
        if(header.width*header.height>4_000_000||header.type==='image/gif'){
          const encoded=await makeThumb(f)
          if(!encoded||!thumb.isConnected)return
          img.src='data:image/jpeg;base64,'+encoded
        }else img.src=item.url??=URL.createObjectURL(f.slice(0,size,header.type))
        thumb.append(img)
      })
      this.previews.observe(thumb)
    }
    const suffix=!folder&&name.match(/\.[A-Za-z0-9]{1,8}$/)?.[0]
    const title=tag('strong','',span('cut',suffix?name.slice(0,-suffix.length):name),suffix&&tag('bdi','',suffix))
    const sizeText=(folder?files.length+' 项 · ':'')+humanSize(size)
    const remove=btn('移除 '+name,X,()=>{
      if(this.active!==draft||!this.target)return
      const index=draft.items.indexOf(item)
      if(index<0)return
      draft.items.splice(index,1)
      if(item.url)URL.revokeObjectURL(item.url)
      if(!draft.items.length){this.clear(this.target.id);this.focus();return}
      const focus=remove.matches(':focus-visible')
      this.render()
      if(focus)this.list.children[Math.min(index,draft.items.length-1)].querySelector('button')?.focus()
    },'removeDraft')
    const card=box('draftItem',thumb,box('draftInfo',title,span('cut',sizeText)),remove)
    card.title=name+' · '+sizeText
    card.setAttribute('role','listitem')
    return card
  }
}
