export type Id = string
export interface ChatCapacity {
  history_sync?:number; chat_bytes?:number; chat_count?:number; chat_paused?:boolean; history_revision?:number
  chat_quota_bytes?:number; chat_default_bytes?:number; chat_custom?:boolean; file_quota_bytes?:number
  file_used_bytes?:number; chat_attachment_bytes?:number; standalone_bytes?:number; reserved_bytes?:number; available_bytes?:number
}
export interface User extends ChatCapacity {
  small_file_bytes?:number; transfer_offers?:number
  id:Id; username:string; role:'owner'|'member'; quota_bytes:number; used_bytes:number
}
export interface Device {
  id:Id; user_id:Id; username:string; name:string; platform:string; public_key:string; alias:string
  status:'active'|'pending'|'revoked'; online:boolean; last_seen:number
  capabilities:string[]; direct_allowed:boolean; direct_requested?:boolean
  account_friend?:boolean; friend_last?:boolean
  history_key_id?:Id|null; history_public_key?:string|null
}
export interface Me {device:Device; user:User; expires_at:number}
export interface Auth extends Me {token:string}
export interface Message {
  id:Id; seq:number; from:Id; to:Id; body:string; transfer_id:Id|null
  created_at:number; read_at:number|null; retracted:boolean
  archived?:boolean; available?:boolean; offer?:Offer|null
  original_from?:Id;original_to?:Id;chat_bytes?:number
  archive_state?:'archived'|'pending'|'withdrawn'|'cleared'|'rolled'
  history?:{key_id:Id;author:Id;from:Id;to:Id;public_key:string}|null
}
export interface Conversation {device_id:Id; latest_id:string|null; latest_seq:number; latest_at:number; unread:number; pinned:boolean}
export interface Entry {path:string; size:number; sha256:string; dir:boolean}
export interface Manifest {id:Id; key:string; name:string; size:number; entries:Entry[]; thumb?:string}
export type Kind='text'|'file'|'folder'|'image'|'video'|'voice'
export interface Body {
  v:1; id:Id; from:Id; to:Id; kind:Kind; text:string
  reply_to?:Id; quote?:string; attachment?:Manifest
}
export interface Transfer {
  id:Id; from:Id; to:Id; size:number; chunk_size:number; chunks:number
  received:number[]; state:'offered'|'uploading'|'committed'|'deleted'; created_at:number; message_id?:Id
}
export interface Offer {
  id:Id; message_id:Id; from:Id; to:Id; size:number
  stage:'waiting'|'accepted'|'cloud_requested'|'uploading'|'cloud'|'received'|'declined'|'cancelled'|'deleted'
  accepted:boolean; delivered:boolean; direct:boolean; can_cloud:boolean; peer_online:boolean; updated_at:number
}
export interface Library {items:Transfer[]; user:User; capacity_bytes:number; used_bytes:number; reserved_bytes:number}
export interface Notification {signal?:Signal; seq:number; type:'message'|'read'|'retract'|'signal'|'device'|'quota'|'history'|'history_clear'|'offer'; id:Id; peer:Id}
export interface Signal {id:Id; from:Id; to:Id; kind:'remote'|'files'|'share'|'history'; payload:string; created_at:number; transfer_id?:Id|null}
export const validId=(id:unknown): id is Id=>typeof id==='string' && /^[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}$/.test(id)
export const uuid=()=>crypto.randomUUID()
export const utf8=(s:string)=>new TextEncoder().encode(s)
export const humanSize=(bytes:number)=>{
  const i=Math.min(4,Math.max(0,Math.floor(Math.log(Math.max(1,bytes))/Math.log(1000))))
  const n=bytes/1000**i
  return n.toFixed(i && n<100?1:0)+' '+['B','KB','MB','GB','TB'][i]
}
export const chunkSize=4194304




