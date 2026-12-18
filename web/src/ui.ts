import {
  createElement,CircleQuestionMark,X,Check,Monitor,Globe,Server,Smartphone,
  Image as ImageIcon,Film,AudioLines,Folder,FileText,ChevronRight
} from 'lucide'
import {friendly} from './api'
import type {Device,Kind} from './types'
export type Icon=typeof X
type Child=Node|string|null|undefined|false
export const root=document.querySelector<HTMLElement>('#app')!
export const icon=(node:Icon)=>createElement(node,{'aria-hidden':'true','stroke-width':1.75,width:20,height:20})
export function tag<K extends keyof HTMLElementTagNameMap>(name:K,cls='',...children:Child[]){
  const node=document.createElement(name)
  if(cls)node.className=cls
  for(const c of children)if(c!==null && c!==undefined&&c!==false)node.append(c)
  return node
}
export const box=(cls:string,...children:Child[])=>tag('div',cls,...children)
export const span=(cls:string,text:string)=>tag('span',cls,text)
export const title=(text:string)=>tag('h2','',text)
export const logo=()=>{
  const img=tag('img','logo');img.src='/padesk.svg';img.alt=''
  return box('brand',img,'PaDesk')
}
export const deviceIcon=(d:Device)=>d.platform==='windows'?Monitor:d.platform==='web'?Globe:d.platform==='ios'?Smartphone:Server
export const fileIcon=(kind:Kind)=>kind==='folder'?Folder:kind==='image'?ImageIcon:kind==='video'?Film:kind==='voice'?AudioLines:FileText
export function avatar(d:Device){
  const a=box('avatar',icon(deviceIcon(d)),span(d.online?'dot online':'dot',''))
  a.setAttribute('aria-label',d.online?'在线':'离线')
  return a
}
export const identity=(d:Device)=>'@'+d.username+' · #'+d.id.slice(-6).toUpperCase()
export const status=(d:Device)=>(d.status==='pending'?'待批准':d.online?'在线':'离线')+' · '+(d.platform==='ios'?'iOS':d.platform.charAt(0).toUpperCase()+d.platform.slice(1))

export function toast(message:string,error=false,scope?:string){
  document.querySelectorAll('.toast').forEach(t=>t.remove())
  const note=box('toast'+(error?' error':''),message)
  note.setAttribute('role',error?'alert':'status')
  if(scope)note.dataset.scope=scope
  ;(document.querySelector('dialog[open]')||document.body).append(note)
  setTimeout(()=>note.remove(),error?6500:3300)
}
export const report=(e:unknown)=>toast(friendly(e),true)
export function command(label:string,art:Icon|undefined,action:()=>unknown,cls='',show=true){
  const b=tag('button',cls+(show?'':' iconBtn'),art&&icon(art),show?label:'')
  b.type='button';b.setAttribute('aria-label',label)
  if(!show)b.title=label
  b.addEventListener('click',async()=>{
    if(b.dataset.busy)return
    b.dataset.busy='1'
    try{await action()}catch(e){report(e)}
    finally{delete b.dataset.busy}
  })
  return b
}
export const btn=(label:string,art:Icon,action:()=>unknown,cls='')=>command(label,art,action,cls,false)

let hideHint:(()=>void)|undefined
export function help(text:string,label='使用说明'){
  const b=btn(label,CircleQuestionMark,()=>{if(b.getAttribute('aria-expanded')==='true')hide();else reveal()},'help')
  b.removeAttribute('title')
  b.setAttribute('aria-expanded','false')
  b.setAttribute('aria-description',text)
  let timer=0,bubble:HTMLElement|undefined
  function hide(){
    clearTimeout(timer)
    bubble?.remove();bubble=undefined
    b.setAttribute('aria-expanded','false')
    document.removeEventListener('pointerdown',outside,true)
    document.removeEventListener('keydown',escape,true)
    window.removeEventListener('resize',hide)
    if(hideHint===hide)hideHint=undefined
  }
  function outside(e:Event){if(!b.contains(e.target as Node)&&!bubble?.contains(e.target as Node))hide()}
  function escape(e:KeyboardEvent){if(e.key==='Escape'){e.preventDefault();e.stopPropagation();hide();b.focus()}}
  function reveal(){
    if(!b.isConnected||bubble)return
    hideHint?.()
    clearTimeout(timer)
    hideHint=hide
    bubble=box('tooltip',text)
    bubble.setAttribute('role','tooltip')
    ;(b.closest('dialog')||document.body).append(bubble)
    b.setAttribute('aria-expanded','true')
    const r=b.getBoundingClientRect(),w=bubble.offsetWidth,h=bubble.offsetHeight
    const top=r.bottom+h+14<=innerHeight?r.bottom+5:Math.max(8,r.top-h-5)
    const left=Math.min(innerWidth-w-10,Math.max(10,r.left+r.width/2-w/2))
    bubble.style.top=top+'px';bubble.style.left=left+'px'
    document.addEventListener('pointerdown',outside,true)
    document.addEventListener('keydown',escape,true)
    window.addEventListener('resize',hide)
    bubble.addEventListener('pointerenter',()=>clearTimeout(timer))
    bubble.addEventListener('pointerleave',hide)
  }
  b.onpointerenter=e=>{if(e.pointerType==='mouse'){clearTimeout(timer);timer=window.setTimeout(reveal,420)}}
  b.onpointerleave=e=>{if(e.pointerType==='mouse'){clearTimeout(timer);timer=window.setTimeout(hide,140)}}
  b.onfocus=()=>{if(b.matches(':focus-visible'))timer=window.setTimeout(reveal,300)}
  b.onblur=hide
  return b
}
export function close(){
  hideHint?.()
  document.querySelectorAll('dialog[open]').forEach(d=>(d as HTMLDialogElement).close())
}
export function sheet(name:string,info?:string){
  close()
  const d=tag('dialog','sheet')
  const content=box('sheetContent')
  const heading=tag('h2','',name);heading.id='sheet-title'
  // Native showModal otherwise focuses the first question mark on WebKit,
  // which would open an unsolicited tooltip over the action bar.
  heading.tabIndex=-1;heading.autofocus=true
  d.setAttribute('aria-labelledby',heading.id)
  d.append(box('sheetHead',heading,info&&help(info),box('grow'),btn('关闭',X,close)),content)
  document.body.append(d)
  d.onclose=()=>d.remove()
  d.onclick=e=>{if(e.target===d){
    const r=d.getBoundingClientRect()
    if(e.clientX<r.left||e.clientX>r.right||e.clientY<r.top||e.clientY>r.bottom)d.close()
  }}
  d.showModal()
  return {d,content}
}
export function confirm(name:string,detail:Child,accept:string,action:()=>unknown,danger=false){
  const {d,content}=sheet(name)
  const yes=command(accept,undefined,async()=>{
    yes.disabled=true
    try{await action();d.close()}finally{yes.disabled=false}
  },danger?'danger':'primary')
  const no=command('取消',undefined,close,'subtle')
  content.append(box('confirm',detail),box('actions',no,yes))
  no.focus()
}
export function input(label:string,type='text',placeholder=label){
  const node=tag('input','textInput')
  node.type=type;node.placeholder=placeholder;node.setAttribute('aria-label',label)
  return node
}
export const option=(label:string,art:Icon,action:()=>unknown,selected?:boolean)=>{
  const el=command(label,art,action,'option'+(selected?' selected':''))
  el.append(box('grow'),icon(selected?Check:ChevronRight))
  return el
}
export function linkify(s:string){
  const wrap=span('messageText','')
  for(const part of s.split(/(https?:\/\/[^\s<>"'，。！？、）】]+)/gi)){
    if(/^https?:\/\//i.test(part)){
      try{
        const u=new URL(part)
        if(!u.username&&!u.password&&['https:','http:'].includes(u.protocol)){
          const a=tag('a','',part)
          a.href=u.href;a.target='_blank';a.rel='noopener noreferrer nofollow';a.referrerPolicy='no-referrer'
          wrap.append(a);continue
        }
      }catch{/* Show malformed URLs as plain text. */}
    }
    wrap.append(part)
  }
  return wrap
}
export function formatTime(seconds:number){
  const d=new Date(seconds*1000)
  const date=d.toDateString()===new Date().toDateString()?'':(d.getMonth()+1)+'月'+d.getDate()+'日 '
  return date+d.toLocaleTimeString('zh-CN',{hour12:false,hour:'2-digit',minute:'2-digit'})
}


