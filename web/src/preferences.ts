import {Palette,LayoutDashboard,Check} from 'lucide'
import {sheet,box,command,span,icon,tag} from './ui'

const names=['夜航','书房','画册','随行']
const layouts=['紧凑设备栏','设备列表','文件网格','底部快切']
const colors=['#101723','#fbfcfa','#fcf8f2','#ffffff']
const slot=(key:string)=>{
  const v=Number(localStorage.getItem('view.'+key)??0)
  return Number.isInteger(v)&&v>=0&&v<=3?v:0
}
export function apply(){
  const root=document.documentElement
  root.dataset.theme=String(slot('palette'))
  root.dataset.layout=String(slot('layout'))
  document.querySelector('meta[name="theme-color"]')!.setAttribute('content',colors[slot('palette')])
}
export function appearance(){
  const {content}=sheet('外观')
  for(const [group,art,options,key] of [
    ['配色',Palette,names,'palette'],['布局',LayoutDashboard,layouts,'layout']
  ] as const){
    const grid=box('choiceGrid')
    function draw(){
      grid.replaceChildren()
      options.forEach((name,i)=>{
        const chosen=i===slot(key)
        const b=command(name,undefined,()=>{localStorage.setItem('view.'+key,String(i));apply();draw()},'choice'+(chosen?' selected':''))
        b.setAttribute('aria-pressed',String(chosen))
        b.prepend(key==='palette'?span('swatch tone'+i,''):span('styleIcon style'+i,''))
        if(chosen)b.append(icon(Check))
        grid.append(b)
      })
    }
    draw()
    content.append(tag('h3','subheading',icon(art),group),grid)
  }
}
