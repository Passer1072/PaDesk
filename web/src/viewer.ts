import {MessageCircle,Settings2,MonitorPlay,Monitor,MousePointer2,Keyboard,PhoneOff} from 'lucide'
import type {Model} from './model'
import {type Device,type Notification,type Signal,validId,uuid} from './types'
import {gather,opened,localArchive} from './rtc'
import {Frames} from './frames'
import {PeerIce,filteredSdp,type IceBatch} from './ice'
import {VideoTrack,h264Codecs} from './video'
import {box,btn,command,tag,span,sheet,close,toast,help,report,identity} from './ui'
import {fingerprint} from './keys'

interface Payload extends Partial<IceBatch> {
  trickle?:boolean
  v:number;kind:string;id:string;from:string;to:string;t:string;sid:string;at:number
  sdp?:string;format?:string;control?:boolean
}
type Point={x:number;y:number}
const presets=[{name:'办公',width:1920,fps:8,quality:80},{name:'均衡',width:1280,fps:12,quality:62},{name:'流畅',width:1024,fps:24,quality:49}]
const h264Presets=[{name:'办公',width:2560,fps:30,quality:84},{name:'均衡',width:1920,fps:30,quality:68},{name:'流畅',width:1280,fps:60,quality:57},{name:'高清',width:2560,fps:60,quality:70}]
export class RemoteViewer {
  private video?:VideoTrack
  private videoRequested=false
  private awaitingVideo=0
  private keyframeAt=0
  private get profiles(){return this.video?h264Presets:presets}
  private host?:Device
  private sid=''
  private control=false
  private focused=false
  private state:'idle'|'waiting'|'connecting'|'active'='idle'
  private pc?:RTCPeerConnection
  private ice?:PeerIce
  private channel?:RTCDataChannel
  private pointer?:RTCDataChannel
  private image?:RTCDataChannel
  private frames=new Frames()
  private timer=0
  private expiry=0
  private seen=new Set<string>()
  private sent=0
  private pending=0
  private heartbeat=0
  private rtt=0
  private last=0
  private counter=0
  private rate=0
  private sequence=0
  private decoding=false
  private rendered=false
  private preset=1
  private selectedAuto=true
  private previousHash?:Uint8ClampedArray
  private activity=0
  private probe=tag('canvas')
  private screen=tag('canvas','screen')
  private hint=span('videoState','')
  private info=span('streamMeta','')
  private name=tag('strong','cut')
  private container=box('viewer')
  private stage=box('stage',this.screen,this.hint)
  private bar=box('minimized')
  private activate=btn('接管输入',MousePointer2,()=>this.take())
  private keyBtn=btn('输入文字',Keyboard,()=>this.openKeyboard())
  private message=tag('input','textInput')
  private queued=Promise.resolve()
  private touches=new Map<number,Point>()
  private press?:{id:number;start:number;pos:Point;multi:boolean;move:boolean}
  private consumed=new Set<number>()
  private pendingMove?:Point
  private raf=0
  private keys=new Set<string>()
  get expanded(){return this.container.isConnected}
  constructor(private m:Model,private update:()=>void){
    this.probe.width=28;this.probe.height=16
    this.screen.tabIndex=0
    this.screen.setAttribute('aria-label','共享的 Windows 桌面')
    this.container.append(box('videoTop',this.name,this.info,box('grow'),this.activate,this.keyBtn,
      btn('画质',Settings2,()=>this.settings()),
      btn('返回聊天',MessageCircle,()=>this.collapse()),
      btn('停止远程会话',PhoneOff,()=>this.end(),'danger')),this.stage)
    this.bar.append(command('返回桌面',MonitorPlay,()=>this.expand(),'primary'),btn('停止会话',PhoneOff,()=>this.end(),'danger'))
    this.bindInputs()
    window.addEventListener('blur',this.blur)
    document.addEventListener('visibilitychange',this.visibility)
  }
  private visibility=()=>{if(document.hidden)this.blur();else if(this.video&&this.expanded){this.awaitingVideo=performance.now();this.video.play()}}
  private blur=()=>{
    const release=this.focused
    this.focused=false
    if(release)this.send({t:'focus',active:false})
    this.keys.clear();this.touches.clear();this.consumed.clear()
    this.press=undefined;this.pendingMove=undefined
    cancelAnimationFrame(this.raf);this.raf=0
    this.activate.classList.remove('selected')
    this.keyBtn.disabled=true
    this.message.remove()
    this.status()
  }
  destroy(){
    this.end('',true)
    window.removeEventListener('blur',this.blur)
    document.removeEventListener('visibilitychange',this.visibility)
  }
  available(d:Device){
    return this.active(d)||d.status==='active'&&d.online&&d.user_id===this.m.user.id&&
      d.capabilities?.includes('remote-host-v1')&&!!window.RTCPeerConnection
  }
  active(d:Device){return this.host?.id===d.id}
  check(){
    if(this.host){
      const d=this.m.devices.get(this.host.id)
      if(!d||d.status!=='active'||d.public_key!==this.host.public_key||d.user_id!==this.m.user.id)this.end('设备授权已变化',false)
    }
  }
  disconnected(){if(this.host)this.end('连接已中断',false)}
  show(d:Device){
    if(this.active(d)){this.expand();return}
    if(this.host){toast('请先结束当前远程会话');return}
    if(!this.available(d))throw Error('设备暂不支持远控')
    const {content}=sheet('远程桌面','仅在本次连接内生效。切回聊天或离开页面时会释放远端按键和指针。')
    content.append(tag('strong','block',d.name),span('muted',identity(d)),tag('code','fingerprint',fingerprint(d.public_key)),
      box('warning','本次请求需在对端确认。批准后，两台设备会交换直连地址。'),
      command('仅查看',Monitor,()=>this.request(d,false),'subtle'),command('请求操作',MousePointer2,()=>this.request(d,true),'primary'))
  }
  private async request(d:Device,control:boolean){
    if(this.host||!this.available(d))throw Error('无法发起请求')
    this.m.api.identity.pin(d)
    document.querySelectorAll('.toast[data-scope="remote"]').forEach(t=>t.remove())
    this.host=d;this.sid=uuid();this.control=control;this.state='waiting'
    this.expiry=performance.now()+45000
    close();this.expand();this.update()
    this.timer=window.setInterval(()=>this.tick(),350)
    this.videoRequested=!!h264Codecs().length
    const formats=this.videoRequested?['h264-rtp-v1','jpeg-v1']:['jpeg-v1']
    try{await this.signal('request',{control,formats,trickle:true})}catch(e){this.end('',false);throw e}
  }
  private async signal(t:string,extra:Record<string,unknown>={}){
    if(!this.host||!this.sid||!this.m.api.signedIn)return
    const id=uuid(),to=this.host.id,kind='remote'
    const payload=this.m.api.identity.seal(this.host,{v:1,kind,id,from:this.m.self.id,to,sid:this.sid,t,at:Math.floor(Date.now()/1000),...extra})
    await this.m.api.post('/sessions',{id,to,kind,payload})
  }
  onSignal(e:Notification){
    if(!this.host||e.peer!==this.host.id||!validId(e.id)||this.seen.has(e.id)||this.seen.size>256)return
    this.seen.add(e.id)
    const session=this.sid
    this.queued=this.queued.then(async()=>{
      if(session!==this.sid||!this.host)return
      const s=e.signal??await this.m.api.get<Signal>('/sessions/'+e.id)
      if(s.kind!=='remote'||s.id!==e.id||s.to!==this.m.self.id||s.from!==e.peer||!this.host||this.sid!==session)return
      const p=this.m.api.identity.open<Payload>(this.host,s.payload)
      const age=Date.now()/1000-p.at
      if(p.kind!==s.kind||p.id!==s.id||p.from!==s.from||p.to!==s.to||p.sid!==this.sid||p.v!==1||
        !Number.isInteger(p.at)||age>45||age< -15)return
      if(p.t==='end'||p.t==='reject'){this.end(p.t==='end'?'对方已结束会话':'对方拒绝了请求',false);return}
      if(p.t==='accept'&&this.state==='waiting'){
        const video=p.format==='h264-rtp-v1'&&this.videoRequested
        if((!video&&p.format!=='jpeg-v1')||typeof p.control!=='boolean'||p.control&&!this.control)throw Error('远控授权不一致')
        this.control=p.control
        await this.offer(video,p.trickle===true)
      }else if(p.t==='ice'&&this.state==='connecting'&&this.ice){
        await this.ice.receive(p)
      }else if(p.t==='answer'&&this.state==='connecting'&&this.pc&&!this.pc.remoteDescription){
        if(typeof p.sdp!=='string'||p.sdp.length>65536)throw Error('连接应答无效')
        const pc=this.pc
        await pc.setRemoteDescription({type:'answer',sdp:filteredSdp(p.sdp)})
        if(this.sid!==session||this.pc!==pc)return
        await this.ice?.apply()
        if(this.sid!==session||this.pc!==pc)return
        // Waiting here would block the same queue that delivers later ICE.
        void Promise.all([opened(this.channel!),opened(this.pointer!),opened(this.image!)]).then(()=>{
          if(this.sid!==session||this.pc!==pc||this.state!=='connecting')return
          this.ice?.close();this.ice=undefined
          this.state='active';this.expiry=0
          this.awaitingVideo=this.heartbeat=this.last=performance.now();this.sent=0
          this.status();this.setProfile(1)
        }).catch(e=>{if(this.sid===session&&this.pc===pc){this.end();report(e)}})
      }
    }).catch(e=>{if(this.sid===session){this.end();report(e)}})
  }
  private async offer(useVideo:boolean,trickle:boolean){
    this.state='connecting';this.expiry=performance.now()+35000;this.status()
    const id=this.sid
    const pc=this.pc=new RTCPeerConnection({iceServers:localArchive?[]:[{urls:'stun:stun.cloudflare.com:3478'}]})
    if(trickle)this.ice=new PeerIce(pc,
      batch=>id===this.sid&&pc===this.pc?this.signal('ice',{...batch}):Promise.resolve(),
      e=>{if(this.sid===id&&pc===this.pc&&this.state==='connecting'){this.end();report(e)}})
    pc.onconnectionstatechange=()=>{
      if(pc===this.pc&&['failed','closed','disconnected'].includes(pc.connectionState))this.disconnected()
    }
    this.channel=pc.createDataChannel('padesk-control-v1',{ordered:true})
    this.pointer=pc.createDataChannel('padesk-pointer-v1',{ordered:false,maxRetransmits:0})
    this.image=pc.createDataChannel('padesk-screen-v1',{ordered:false,maxRetransmits:1})
    this.image.binaryType='arraybuffer'
    if(useVideo){
      const video=this.video=new VideoTrack((v,delta)=>{
        if(this.sid!==id||!this.video)return
        this.counter+=delta
        if(!this.rendered||this.screen.width!==v.videoWidth||this.screen.height!==v.videoHeight){
          this.screen.width=v.videoWidth;this.screen.height=v.videoHeight
          this.rendered=true;this.status()
        }
        if(this.selectedAuto&&this.counter%12===0)this.motion(v)
      },()=>{if(this.sid===id)this.fallback(true)})
      this.stage.prepend(video.element)
      this.screen.classList.add('inputLayer')
      video.offer(pc)
    }
    for(const c of [this.channel,this.pointer,this.image])c.onclose=c.onerror=()=>{if(this.sid===id)this.disconnected()}
    this.channel.onmessage=({data})=>{
      if(this.sid!==id||typeof data!=='string'||data.length>4096)return
      try{
        const m=JSON.parse(data)
        if(m.t==='end'){this.end('对方已停止共享',false);return}
        if(m.t==='fallback'&&m.format==='jpeg-v1'){this.fallback(false);return}
        if(m.t==='ping'&&Number.isSafeInteger(m.n)){
          this.heartbeat=performance.now()
          this.send({t:'pong',n:m.n})
        }
        if(m.t==='pong'&&m.n===this.pending){this.heartbeat=performance.now();this.rtt=Math.max(1,Math.round(this.heartbeat-this.sent))}
      }catch{this.disconnected()}
    }
    this.image.onmessage=({data})=>{
      if(!(data instanceof ArrayBuffer)||this.sid!==id||this.video)return
      const frame=this.frames.add(data)
      if(frame&&!this.decoding)void this.draw(frame,id)
    }
    await pc.setLocalDescription(await pc.createOffer())
    if(!trickle)await gather(pc)
    if(id!==this.sid||this.pc!==pc||!pc.localDescription)return
    await this.signal('offer',{sdp:filteredSdp(pc.localDescription.sdp,!trickle)})
    if(id===this.sid&&pc===this.pc)this.ice?.startSending()
  }
  private stopTrack(){
    if(this.pc)this.pc.ontrack=null
    const v=this.video;this.video=undefined;v?.destroy()
    this.screen.classList.remove('inputLayer')
    this.awaitingVideo=this.keyframeAt=0
  }
  private fallback(tell:boolean){
    if(!this.video||!this.host)return
    this.blur()
    this.stopTrack()
    this.rendered=false;this.rate=this.counter=0;this.activity=0;this.previousHash=undefined
    this.frames.clear();this.screen.width=this.screen.height=1
    if(tell)this.send({t:'fallback',format:'jpeg-v1'})
    this.setProfile(1);this.status()
    toast('已切换至兼容画面',false,'remote')
  }
  private async draw(f:NonNullable<ReturnType<Frames['add']>>,session:string){
    this.decoding=true
    try{
      const bitmap=await createImageBitmap(new Blob([f.data],{type:'image/jpeg'}))
      try{
        if(this.sid!==session||bitmap.width!==f.w||bitmap.height!==f.h)return
        if(this.screen.width!==f.w||this.screen.height!==f.h){this.screen.width=f.w;this.screen.height=f.h}
        const ctx=this.screen.getContext('2d',{alpha:false})
        if(!ctx)throw Error('浏览器画面初始化失败')
        ctx.drawImage(bitmap,0,0)
        if(this.selectedAuto&&this.counter%5===0)this.motion(bitmap)
        this.counter++;this.rendered=true
        this.send({t:'frame',n:f.n})
        this.status()
      }finally{bitmap.close()}
    }catch{if(this.sid===session)this.end('桌面图像解码失败')}
    finally{this.decoding=false}
  }
  private motion(bitmap:ImageBitmap|HTMLVideoElement){
    const ctx=this.probe.getContext('2d',{willReadFrequently:true})
    if(!ctx)return
    ctx.drawImage(bitmap,0,0,28,16)
    const sample=ctx.getImageData(0,0,28,16).data
    if(this.previousHash){
      let changed=0
      for(let i=0;i<sample.length;i+=4)if(Math.abs(sample[i+1]-this.previousHash[i+1])>16)changed++
      this.activity=this.activity*.7+.3*changed/448
    }
    this.previousHash=sample
  }
  private lastAdjustment=0
  private tick(){
    const now=performance.now()
    if(this.expiry&&now>=this.expiry){this.end('远控请求已超时');return}
    if(this.state!=='active'){this.status();return}
    if(now-this.heartbeat>10000){this.disconnected();return}
    if(!this.sent||now-this.sent>=2000){
      this.sent=now;this.pending=Math.round(now)
      this.send({t:'ping',n:this.pending})
    }
    if(now-this.last>=1000){
      if(this.video&&this.expanded&&!document.hidden){
        const stalled=now-Math.max(this.video.lastFrame,this.awaitingVideo)
        if(stalled>5500)this.fallback(true)
        else{
          if(stalled>1800&&now-this.keyframeAt>1600){this.send({t:'idr'});this.keyframeAt=now}
          this.send({t:'video-receiver',frames:Math.min(180,this.counter),dropped:Math.min(180,this.video.losses())})
        }
      }
      this.rate=Math.round(this.counter*1000/(now-this.last));this.counter=0;this.last=now
      if(this.selectedAuto&&now-this.lastAdjustment>5000&&this.rendered&&this.rtt){
        let desired=this.preset
        if(this.rtt>180)desired=2
        else if(this.activity>.13)desired=this.video&&this.rtt<45?3:2
        else if(this.activity<.025&&this.rtt<85)desired=0
        else if(this.activity<.09&&this.activity>.04)desired=1
        if(this.preset!==desired)this.setProfile(desired)
        this.lastAdjustment=now
      }
      this.status()
    }
  }
  private setProfile(index:number){
    this.preset=index
    const {width,fps,quality}=this.profiles[index]
    this.send({t:'quality',width,fps,quality})
  }
  private settings(){
    this.blur()
    const {content}=sheet('画质','自动模式根据画面变化和往返时间调整。手动选择为上限，实际效果取决于网络、设备和屏幕。')
    const selection=this.video
    content.append(span('muted',[(selection?'H.264':'JPEG'),this.rendered?this.screen.width+' × '+this.screen.height:'',this.rate?this.rate+' 帧／秒':'',this.rtt?this.rtt+' ms':''].filter(Boolean).join(' · ')))
    content.append(command('自动',undefined,()=>{this.selectedAuto=true;this.setProfile(1);close()},this.selectedAuto?'selected':'subtle'))
    this.profiles.forEach((p,i)=>content.append(command(p.name+' · '+p.width+' px · '+p.fps+' 帧',undefined,()=>{
      if(selection!==this.video){this.settings();return}
      this.selectedAuto=false;this.setProfile(i);close()
    },!this.selectedAuto&&this.preset===i?'selected':'subtle')))
    content.append(box('row','触控手势',help('先点接管输入。轻点左键，长按右键，滑动移动指针，双指滚动。打开聊天、失焦和断线会释放按键。')))
  }
  private status(){
    this.activate.hidden=this.keyBtn.hidden=!this.control
    this.activate.disabled=!this.rendered||this.state!=='active'
    this.keyBtn.disabled=!this.focused
    this.name.textContent=this.name.title=this.host?.name||''
    const left=Math.max(0,Math.ceil((this.expiry-performance.now())/1000))
    this.hint.textContent=this.state==='waiting'?'等待对端确认 · '+left+' 秒':this.state==='connecting'?'正在建立直连':!this.rendered?'等待画面':this.control&&!this.focused?'点按画面以接管输入':''
    this.hint.hidden=!this.hint.textContent
    this.info.textContent=this.state==='active'?((this.control?(this.focused?'正在控制':'已释放'):'仅查看')+
      (this.rate?' · '+this.rate+' fps':'')+(this.rtt?' · '+this.rtt+' ms':'')):''
  }
  private send(value:Record<string,unknown>,move=false){
    const channel=move?this.pointer:this.channel
    if(channel?.readyState!=='open')return
    if(channel.bufferedAmount>65536){if(!move)this.end('控制通道已拥塞',false);return}
    try{channel.send(JSON.stringify(value))}catch{if(!move)this.end('控制通道已关闭',false)}
  }
  private take(){
    if(this.focused){this.blur();return}
    if(!this.rendered||!this.control||this.state!=='active'||document.hidden||!this.expanded)return
    this.screen.focus({preventScroll:true})
    this.focused=true
    this.send({t:'focus',active:true})
    this.activate.classList.add('selected')
    this.status()
  }
  private openKeyboard(){
    if(!this.focused)return
    if(this.message.isConnected){this.message.remove();this.screen.focus();return}
    this.message.type='text';this.message.autocomplete='off';this.message.spellcheck=false
    this.message.placeholder='输入到远程设备'
    this.message.setAttribute('aria-label','远程键盘')
    this.message.value=''
    this.message.oninput=e=>{
      if(!this.focused||(e as InputEvent).isComposing)return
      for(const char of Array.from(this.message.value).slice(0,128))this.send({t:'text',text:char})
      this.message.value=''
    }
    this.message.onbeforeinput=e=>{
      if(!this.focused)return
      if(e.inputType==='deleteContentBackward'){
        e.preventDefault();this.send({t:'key',code:'Backspace',down:true});this.send({t:'key',code:'Backspace',down:false})
      }
    }
    this.message.onkeydown=e=>{
      if(e.key==='Enter'&&!e.isComposing&&this.focused){
        e.preventDefault()
        this.send({t:'key',code:'Enter',down:true})
        this.send({t:'key',code:'Enter',down:false})
      }
    }
    this.container.append(this.message)
    this.message.focus()
  }
  private convert(event:MouseEvent):Point|undefined{
    const r=this.screen.getBoundingClientRect()
    const scale=Math.min(r.width/this.screen.width,r.height/this.screen.height)
    const width=scale*this.screen.width,height=scale*this.screen.height
    if(!width||!height)return
    const x=(event.clientX-r.left-(r.width-width)/2)/width
    const y=(event.clientY-r.top-(r.height-height)/2)/height
    return x>=0&&x<=1&&y>=0&&y<=1?{x,y}:undefined
  }
  private emit(t:string,where:Point,button=1,steps=0){
    if(!this.focused||this.state!=='active'||!this.control||!this.expanded)return
    if(t==='move'){
      this.pendingMove=where
      if(!this.raf)this.raf=requestAnimationFrame(()=>{
        this.raf=0
        if(this.pendingMove&&this.focused)this.send({t:'move',...this.pendingMove,n:++this.sequence},true)
        this.pendingMove=undefined
      })
    }else{
      this.pendingMove=undefined
      this.send({t,...where,button,steps,n:++this.sequence})
    }
  }
  private bindInputs(){
    const canvas=this.screen
    const mouseButton=(b:number)=>b===0?1:b===2?2:b===1?4:0
    canvas.oncontextmenu=e=>e.preventDefault()
    canvas.onpointerdown=e=>{
      if(!this.control||!this.rendered)return
      const p=this.convert(e)
      if(!p)return
      e.preventDefault()
      canvas.setPointerCapture(e.pointerId)
      if(!this.focused){this.consumed.add(e.pointerId);this.take();return}
      if(e.pointerType==='touch'){
        this.touches.set(e.pointerId,p)
        if(!this.press)this.press={pos:p,start:performance.now(),multi:false,id:e.pointerId,move:false}
        if(this.touches.size>1)this.press.multi=true
      }else if(mouseButton(e.button))this.emit('down',p,mouseButton(e.button))
    }
    canvas.onpointermove=e=>{
      if(!this.focused||this.consumed.has(e.pointerId))return
      const p=this.convert(e)
      if(!p)return
      if(e.pointerType!=='touch'){this.emit('move',p);return}
      const last=this.touches.get(e.pointerId)
      if(!last||!this.press)return
      if(this.press.multi){
        if(Math.abs(p.y-last.y)>.035){
          this.emit('wheel',p,0,Math.sign(p.y-last.y))
          this.touches.set(e.pointerId,p)
        }
      }else if(this.press.id===e.pointerId){
        if(Math.hypot(this.press.pos.x-p.x,this.press.pos.y-p.y)>.02)this.press.move=true
        if(this.press.move)this.emit('move',p)
      }
    }
    canvas.onpointerup=e=>{
      if(this.consumed.delete(e.pointerId)||!this.focused)return
      const p=this.convert(e)
      if(!p){this.blur();return}
      if(e.pointerType==='touch'){
        const tap=this.press
        if(tap&&!tap.multi&&!tap.move&&tap.id===e.pointerId){
          const b=performance.now()-tap.start>550?2:1
          this.emit('down',p,b);this.emit('up',p,b)
        }
        this.touches.delete(e.pointerId)
        if(!this.touches.size)this.press=undefined
      }else if(mouseButton(e.button))this.emit('up',p,mouseButton(e.button))
    }
    canvas.onpointercancel=this.blur
    canvas.onwheel=e=>{
      const p=this.convert(e)
      if(!p||!this.focused||!e.deltaY)return
      e.preventDefault();this.emit('wheel',p,0,-Math.sign(e.deltaY))
    }
    const key=(event:KeyboardEvent)=>{
      if(!this.focused||event.isComposing||!event.code)return
      if(event.code==='Escape'){event.preventDefault();this.blur();return}
      if(event.metaKey||event.code.startsWith('Meta')){this.blur();return}
      if(!/^(Key[A-Z]|Digit[0-9]|F(?:[1-9]|1[0-2])|Arrow(?:Right|Left|Up|Down)|Shift(?:Left|Right)|Alt(?:Left|Right)|Control(?:Left|Right)|Backspace|Space|Enter|Tab|Delete|Home|End|PageDown|PageUp|Insert|Minus|Equal|BracketLeft|BracketRight|Backslash|Semicolon|Quote|Comma|Period|Slash|Backquote)$/.test(event.code))return
      event.preventDefault();event.stopPropagation()
      const down=event.type==='keydown'
      if(!down&&!this.keys.has(event.code))return
      if(down)this.keys.add(event.code);else this.keys.delete(event.code)
      this.send({t:'key',code:event.code,down})
    }
    canvas.onkeydown=canvas.onkeyup=key
    this.container.addEventListener('focusout',e=>{
      if(this.focused&&e.relatedTarget!==this.message&&e.relatedTarget!==this.screen&&
        e.relatedTarget!==this.activate&&e.relatedTarget!==this.keyBtn)this.blur()
    })
  }
  private expand(){
    if(!this.host)return
    this.bar.remove()
    document.body.append(this.container)
    this.awaitingVideo=performance.now();this.video?.play()
    this.status()
  }
  collapse(){
    if(!this.host)return
    this.blur();this.container.remove()
    document.querySelector('.workspace > .desk')?.before(this.bar)
    this.update()
  }
  private end(reason='',notify=true){
    if(!this.host)return
    this.focused=false
    if(notify){
      if(this.channel?.readyState==='open'){
        try{this.channel.send(JSON.stringify({t:'end'}))}catch{/* Already closed. */}
      }
      void this.signal('end').catch(()=>{})
    }
    this.sid='';this.host=undefined;this.state='idle';this.control=false
    this.blur()
    this.container.remove();this.bar.remove()
    this.stopTrack();this.videoRequested=false
    this.ice?.close();this.ice=undefined
    this.pc?.close();this.pc=undefined
    this.channel=this.pointer=this.image=undefined
    this.screen.width=this.screen.height=1
    this.seen.clear();this.frames.clear()
    this.rendered=false;this.previousHash=undefined;this.activity=0
    this.rate=this.rtt=this.counter=this.sequence=0
    clearInterval(this.timer)
    this.update()
    if(reason)toast(reason,false,'remote')
  }
}





