// The LAN list is validated at build time. Exact origin matching also binds
// the port. Never trust URL parameters, local storage or a server response.
declare const __PADESK_LAN_ORIGINS__:readonly string[]
const loopback=(location.protocol==='http:'||location.protocol==='https:') &&
  (location.hostname==='127.0.0.1'||location.hostname==='localhost')
export const localArchive=loopback || (
  location.protocol==='https:' && __PADESK_LAN_ORIGINS__.includes(location.origin)
)
export const allowHttpChunks=localArchive && import.meta.env.MODE!=='rtc-lab'
