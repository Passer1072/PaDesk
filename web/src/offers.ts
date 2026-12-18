import {Api,ServiceError} from './api'
import {validId,type Body,type Offer} from './types'

export type OfferAction='accept'|'decline'|'cancel'|'cloud'|'received'
export type OfferBinding=Pick<Offer,'id'|'message_id'|'from'|'to'|'size'>
const stages=['waiting','accepted','cloud_requested','uploading','cloud','received','declined','cancelled','deleted']
export const ended=(o:Offer)=>o.stage==='declined'||o.stage==='cancelled'||o.stage==='deleted'
export const readyForDirect=(o:Offer)=>o.accepted&&o.direct&&!o.delivered&&o.stage==='accepted'
export const canSendNow=(o:Offer)=>o.can_cloud&&!o.delivered&&(o.stage==='waiting'||o.stage==='accepted')
export const offerNotice='仅限这份附件。双方在线时，接收后优先直连，彼此可见网络地址。空间足够会留存云端副本，空间不足时仅直连。'
export const bodyBinding=(b:Body):OfferBinding=>({
  id:b.attachment!.id,size:b.attachment!.size,message_id:b.id,from:b.from,to:b.to
})
function matches(o:Offer,r:OfferBinding){
  return o.id===r.id&&o.message_id===r.message_id&&o.from===r.from&&o.to===r.to&&o.size===r.size
}
function verify(o:Offer,r:OfferBinding){
  if(!o||!matches(o,r)||![o.id,o.message_id,o.from,o.to].every(validId)||o.from===o.to||
    !Number.isSafeInteger(o.size)||o.size<0||o.size>50000000000||
    !Number.isSafeInteger(o.updated_at)||o.updated_at<0||!stages.includes(o.stage)||
    [o.accepted,o.delivered,o.direct,o.can_cloud,o.peer_online].some(b=>typeof b!=='boolean')||
    o.direct&&!readyForDirect(o))throw Error('邀请与附件清单不匹配')
}

// Treat status as metadata only. A page of history, including a locally
// restored one, can never grant a read or trigger a recipient download.
export class Offers {
  private states=new Map<string,Offer>()
  private requests=new Map<string,Promise<Offer|undefined>>()
  onChange=(_o:Offer)=>{}
  constructor(private api:Api){}
  get enabled(){return this.api.me.user.transfer_offers===1}
  state(id:string){return this.states.get(id)}
  observe(o:Offer|null|undefined,b:Body){
    if(!o||!b.attachment||!this.enabled)return
    try{this.store(o,bodyBinding(b),false)}catch{/* No access is granted by untrusted history metadata. */}
  }
  private store(o:Offer,r:OfferBinding,live:boolean){
    verify(o,r)
    const old=this.states.get(o.id)
    if(old){
      verify(old,r)
      if(ended(old)||old.updated_at>o.updated_at||(!live&&old.updated_at===o.updated_at)||
        old.delivered&&!o.delivered&&!ended(o)||old.stage==='cloud'&&o.stage!=='cloud'&&!ended(o))return old
    }
    this.states.set(o.id,o)
    if(live&&(!old||old.stage!==o.stage||old.peer_online!==o.peer_online||old.can_cloud!==o.can_cloud||
      old.delivered!==o.delivered||old.accepted!==o.accepted||old.direct!==o.direct))this.onChange(o)
    return o
  }
  // Serialize GETs and actions on one invitation. Unix timestamps alone do
  // not order two changes made within the same second.
  async query(r:OfferBinding,action?:OfferAction,legacy=false){
    if(!validId(r.id))throw Error('无效的附件编号')
    const path='/transfers/'+r.id+'/offer'
    const next=(this.requests.get(r.id)??Promise.resolve()).catch(()=>{}).then(async()=>{
      try{
        const o=action?await this.api.post<Offer>(path+'/'+action,{}):await this.api.get<Offer>(path)
        return this.store(o,r,true)
      }catch(e){
        if(legacy&&!action&&!this.states.has(r.id)&&e instanceof ServiceError&&e.status===404)return undefined
        throw e
      }
    })
    this.requests.set(r.id,next)
    try{return await next}finally{if(this.requests.get(r.id)===next)this.requests.delete(r.id)}
  }
  async require(r:OfferBinding,action?:OfferAction){
    const o=await this.query(r,action)
    if(!o)throw Error('文件邀请已失效')
    return o
  }
}

export function offerStatus(o:Offer,mine:boolean){
  if(o.stage==='declined')return mine?'对方已拒绝':'已拒绝'
  if(o.stage==='cancelled')return '发送已取消'
  if(o.stage==='deleted')return '云端副本已删除'
  if(o.stage==='cloud')return o.delivered?(mine?'对方已接收 · 已归档':'已接收 · 已归档'):'已归档'
  if(o.stage==='uploading'||o.stage==='cloud_requested'){
    if(o.delivered)return mine?'对方已接收 · 正在归档':'已接收 · 正在归档'
    return o.stage==='uploading'?'正在归档':'等待上传云端'
  }
  if(o.delivered)return (mine?'对方已接收':'已接收')+(o.can_cloud?' · 待归档':' · 仅直连')
  if(!o.peer_online)return (mine?'等待对方上线':'发送设备离线')+(o.can_cloud?'':' · 仅直连')
  if(o.stage==='accepted')return o.can_cloud?'等待直连':'等待直连 · 仅直连'
  return (mine?'等待接收方同意':'待接收')+(o.can_cloud?'':' · 仅直连')
}
