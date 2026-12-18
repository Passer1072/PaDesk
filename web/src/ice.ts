// WebRTC candidate exchange shared by authenticated device sessions. Only browser-to-browser
// sessions can exchange browser-generated, opaque mDNS names.
export interface IceBatch {candidates:RTCIceCandidateInit[];complete:boolean}
export function numericIce(line:string,loopback=location.hostname==='127.0.0.1'||location.hostname==='localhost'){
  if(typeof line!=='string'||line.length>1024||/[\r\n\0%]/.test(line))return false
  const match=/^candidate:[^\s]+ 1 udp \d{1,10} ([0-9a-f:.]+) (\d{1,5}) typ (host|srflx|prflx)(?: |$)/i.exec(line)
  if(!match||Number(match[2])<1024||Number(match[2])>65535)return false
  const ip=match[1].toLowerCase()
  if(ip.includes(':')){
    if(ip.includes('.')||ip.startsWith('::')||/^(?:fe[89ab]|ff)/.test(ip))return false
    try{
      const normalized=new URL('http://['+ip+']/').hostname.slice(1,-1)
      return !normalized.startsWith('::')&&!/^(?:fe[89ab]|ff)/.test(normalized)
    }catch{return false}
  }
  const v=ip.split('.').map(Number)
  if(v.length!==4||v.join('.')!==ip||v.some(n=>n>255)||v[0]<1||v[0]>=224||v[0]===169&&v[1]===254)return false
  return v[0]!==127||loopback&&ip==='127.0.0.1'
}
export function filteredSdp(sdp:string,allowInline=true){
  if(typeof sdp!=='string'||sdp.length>65536||!sdp.startsWith('v=0')||sdp.includes('\0'))throw Error('会话描述无效')
  const lines=sdp.split(/\r?\n/)
  if(lines.length>512||lines.some(l=>l.length>2048||l.includes('\r')))throw Error('会话描述过长')
  let count=0
  return lines.filter(l=>{
    if(/^a=candidate:/i.test(l))return allowInline&&++count<=64&&numericIce(l.slice(2))
    return allowInline||l!=='a=end-of-candidates'
  }).join('\r\n')
}

function maskedBrowserHost(line:string){
  // No user-selected DNS names. Two browsers can have *only* ephemeral
  // RFC 6762 .local candidates on a LAN with STUN unreachable.
  if(typeof line!=='string'||line.length>1024||/[\r\n\0%]/.test(line))return false
  const m=/^candidate:[^\s]+ 1 udp \d{1,10} [a-f\d]{8}-(?:[a-f\d]{4}-){3}[a-f\d]{12}\.local (\d{1,5}) typ host(?: |$)/i.exec(line)
  return !!m&&Number(m[1])>=1024&&Number(m[1])<=65535
}

export class PeerIce {
  private local:RTCIceCandidateInit[]=[]
  private pending:RTCIceCandidateInit[]=[]
  private localSeen=new Set<string>()
  private seen=new Set<string>()
  private finished=false
  private described=false
  private stopped=false
  private scheduled=0
  private sending=false
  private sentEnd=false
  private batches=0
  constructor(private pc:RTCPeerConnection,private send:(b:IceBatch)=>Promise<void>,private failed:(e:unknown)=>void,private browser=false){
    pc.onicecandidate=({candidate})=>{
      if(this.stopped||this.sentEnd)return
      if(candidate===null)this.finished=true
      else if(candidate.candidate&&this.valid(candidate.candidate)){
        const {sdpMid,sdpMLineIndex}=candidate
        const key=sdpMid+'\n'+candidate.candidate
        if(!sdpMid||sdpMid.length>64||this.localSeen.has(key)||this.localSeen.size>=64)return
        this.localSeen.add(key)
        this.local.push({candidate:candidate.candidate,sdpMid,sdpMLineIndex})
      }
      this.queue()
    }
  }
  private valid(value:string){return numericIce(value)||this.browser&&maskedBrowserHost(value)}
  startSending(){this.described=true;this.queue()}
  private queue(){
    if(this.stopped||!this.described||this.sentEnd||this.sending||this.scheduled||!this.local.length&&!this.finished)return
    this.scheduled=window.setTimeout(()=>{
      this.scheduled=0
      void this.flush().catch(e=>{if(!this.stopped)this.failed(e)})
    },this.finished?0:12)
  }
  private async flush(){
    if(this.stopped||this.sending||this.sentEnd)return
    this.sending=true
    while(!this.stopped&&!this.sentEnd&&(this.local.length||this.finished)){
      const candidates=this.local.splice(0,16)
      this.sentEnd=this.finished&&this.local.length===0
      await this.send({candidates,complete:this.sentEnd})
    }
    this.sending=false
  }
  async receive(batch:Partial<IceBatch>){
    if(this.stopped)return
    if(!Array.isArray(batch.candidates)||typeof batch.complete!=='boolean'||batch.candidates.length>16||++this.batches>64)
      throw Error('连接候选过多或格式错误')
    for(const c of batch.candidates){
      if(!c||!c.candidate||!this.valid(c.candidate)||typeof c.sdpMid!=='string'||!/^[\w.+-]{1,64}$/.test(c.sdpMid)||
         (c.sdpMLineIndex!=null&&(!Number.isInteger(c.sdpMLineIndex)||c.sdpMLineIndex<0||c.sdpMLineIndex>1)))continue
      const key=c.sdpMid+'\n'+c.candidate
      if(this.seen.has(key))continue
      if(this.seen.size>=64)throw Error('连接候选过多')
      this.seen.add(key)
      this.pending.push({candidate:c.candidate,sdpMid:c.sdpMid,sdpMLineIndex:c.sdpMLineIndex})
    }
    // Native queued POSTs may arrive out of order. An early "complete"
    // must not invalidate a late candidate that was already in flight.
    await this.apply()
  }
  async apply(){
    const sdp=this.pc.remoteDescription?.sdp
    if(!sdp||this.stopped)return
    const mids=Array.from(sdp.matchAll(/^a=mid:([^\r\n]+)/gm),m=>m[1])
    while(!this.stopped&&this.pending.length){
      const c=this.pending.shift()!,mid=mids.indexOf(c.sdpMid!)
      if(mid<0||c.sdpMLineIndex!=null&&mid!==c.sdpMLineIndex)continue
      await this.pc.addIceCandidate(c).catch(()=>{/* Other allowed candidates may work. */})
    }
  }
  close(){
    this.stopped=true;clearTimeout(this.scheduled)
    this.pc.onicecandidate=null
    this.pending.length=0;this.local.length=0
  }
}

