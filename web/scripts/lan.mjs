import {isIPv4} from 'node:net'

// Build-only setting. No automatic subnet discovery, host aliases, wildcards,
// credentials, DNS names or plain HTTP. Never echo an invalid input into logs.
export function lanOrigin(raw){
  const match=typeof raw==='string'&&/^https:\/\/([\d.]+):([1-9]\d{0,4})$/.exec(raw)
  if(match&&isIPv4(match[1])&&Number(match[2])<=65535){
    const [a,b]=match[1].split('.').map(Number)
    if(a===10 || a===172&&b>=16&&b<=31 || a===192&&b===168)return new URL(raw).origin
  }
  throw Error('Expected an exact https://<RFC1918 IPv4>:<port> LAN origin')
}
export function configuredLAN(value){
  if(!value?.trim())throw Error('A private build requires PADESK_LAN_ORIGINS in web/.env or the environment')
  return [...new Set(value.split(',').map(item=>lanOrigin(item.trim())))]
}
