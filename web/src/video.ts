import {tag} from './ui'

// Receive only. Negotiation uses the browser's advertised codec profiles and
// levels; never change its SDP to promise a decoder capability we cannot verify.
export function h264Codecs(){
  try{
    return (window.RTCRtpReceiver?.getCapabilities?.('video')?.codecs??[]).filter(codec=>{
      const fmt=codec.sdpFmtpLine?.toLowerCase().replace(/\s+/g,'')??''
      const match=fmt.match(/(?:^|;)profile-level-id=42[\da-f]{2}([\da-f]{2})(?:;|$)/)
      return codec.mimeType.toLowerCase()==='video/h264'&&codec.clockRate===90000&&
        !!match&&parseInt(match[1],16)>=31&&parseInt(match[1],16)<=52&&/(?:^|;)packetization-mode=1(?:;|$)/.test(fmt)
    })
  }catch{return []}
}

export class VideoTrack {
  element=tag('video','screen remoteVideo')
  private track?:MediaStreamTrack
  private callback=0
  private timer=0
  private lastDropped=0
  private presented=0
  private lost=0
  lastFrame=0
  constructor(private ready:(v:HTMLVideoElement,frames:number)=>void,private failed:()=>void){
    const v=this.element
    v.muted=true;v.autoplay=true;v.playsInline=true;v.controls=false;v.disablePictureInPicture=true
    v.setAttribute('aria-hidden','true')
    v.oncontextmenu=e=>e.preventDefault()
  }
  offer(pc:RTCPeerConnection){
    const codecs=h264Codecs()
    if(!codecs.length)throw Error('浏览器不支持接收此视频格式')
    const receiver=pc.addTransceiver('video',{direction:'recvonly'})
    if(receiver.setCodecPreferences)receiver.setCodecPreferences(codecs)
    pc.ontrack=e=>{
      if(e.track.kind!=='video'||this.track||e.transceiver!==receiver){e.track.stop();return}
      this.track=e.track
      const r=receiver.receiver
      try{if('jitterBufferTarget' in r)r.jitterBufferTarget=20}catch{/* Older devices choose their own buffer. */}
      const v=this.element
      v.srcObject=new MediaStream([e.track])
      e.track.onended=()=>this.failed()
      v.onerror=()=>this.failed()
      this.play()
      if(typeof v.requestVideoFrameCallback==='function'){
        const tick:VideoFrameRequestCallback=(_,data)=>{
          if(this.track!==e.track)return
          this.frame(data.presentedFrames)
          if(this.track===e.track)this.callback=v.requestVideoFrameCallback(tick)
        }
        this.callback=v.requestVideoFrameCallback(tick)
      }else{
        this.timer=window.setInterval(()=>{
          if(this.track!==e.track||v.readyState<2||v.paused)return
          this.frame(v.getVideoPlaybackQuality?.().totalVideoFrames??this.presented+1)
        },40)
      }
    }
  }
  play(){
    if(!this.track)return
    void this.element.play().catch(e=>{
      if(e.name!=='AbortError'&&this.track&&this.element.isConnected)this.failed()
    })
  }
  private frame(total:number){
    const v=this.element
    if(!v.videoWidth||!v.videoHeight||total<=this.presented)return
    if(v.videoWidth>2560||v.videoHeight>1440){this.failed();return}
    const delta=Math.min(120,total-this.presented)
    this.presented=total
    this.lastFrame=performance.now()
    const dropped=v.getVideoPlaybackQuality?.().droppedVideoFrames||0
    this.lost+=Math.max(0,dropped-this.lastDropped)
    this.lastDropped=dropped
    this.ready(v,delta)
  }
  losses(){
    const n=this.lost;this.lost=0
    return n
  }
  destroy(){
    const v=this.element
    if(this.callback)v.cancelVideoFrameCallback?.(this.callback)
    clearInterval(this.timer)
    if(this.track){this.track.onended=null;this.track.stop();this.track=undefined}
    v.onerror=null;v.pause();v.srcObject=null;v.remove()
  }
}
