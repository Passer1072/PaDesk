# PaDesk remote session v1 and compatible extensions

Only users with two active, approved devices on their own account may start this feature. A contact invitation never grants control. The host must be a visibly signed-in, standard-integrity Windows desktop. The user at the host chooses each time whether to decline, share the primary display only, or also grant mouse and keyboard. No service, auto-start, Windows sign-in, secure desktop, unattended access, OS permission bypass or remote command API.

## Qt interface

The QML object is `desk.remote`. The module emits `changed()` on state or statistics updates and `frameChanged()` for a new image. All properties are read-only.

| Property | Meaning |
| --- | --- |
| `available`, `canHost` | Viewer and host build capabilities. Host requires Windows and the RTC SDK. |
| `state` | `idle`, `requesting`, `incoming`, `connecting`, `active`, `paused`. The idle state can retain `reason`. |
| `role` | `viewer`, `host` or empty when idle. |
| `peerId`, `peerName`, `fingerprint` | Actual approved peer and SHA-256 fingerprint. Display these in the host confirmation prompt. |
| `control` | In the incoming prompt, whether control was requested. Later, whether control was granted. |
| `reason`, `secondsLeft` | Current notice and remaining time to consent or connect. |
| `frameUrl`, `frameWidth`, `frameHeight` | Latest frame via `image://padesk-remote/<sequence>`. Set cache false, PreserveAspectFit, and calculate coordinates inside painted content only. |
| `fps`, `rttMs` | Recent decoded or transmitted frame rate and channel round-trip time. Zero before measurement. |
| `videoActive`, `hardwareVideo` | H.264 currently active. Hardware encoding only reports true at the host after a real hardware-encoded frame. |
| `bitrateKbps`, `droppedFrames` | H.264 payload kbit/s and locally discarded or skipped frames. The bitrate excludes headers and retransmissions. |

- `request(deviceId, wantControl)` starts a fresh request for an approved own device whose capabilities contain `remote-host-v1`. Do not auto-accept or recall permissions.
- `respond(accept, allowControl)` is a host action. Put “拒绝” first and default. Offer “仅查看” and, only if requested, “允许操作”. No action means reject. Explain the screen and input scope explicitly.
- `stop()` is always available on both sides. The Windows host also has an independent always-visible stop bar and local emergency shortcut Ctrl+Alt+Shift+F9. A failed hotkey registration must fail closed.
- `focus(bool)` runs when the viewer's remote canvas gains or loses explicit focus. On window blur, tab/sheet change or minimizing, call `focus(false)`. Focus loss releases remote keys and buttons. No global capture.
- `pointer(action, x, y, button, steps)` uses normalized coordinates [0,1] within the painted screen. Action is move/down/up/wheel. Buttons are Qt left=1, right=2, middle=4. Wheel steps are signed vertical detents.
- `key(qtKey, down, text, autoRepeat)` consumes Qt key events only inside the focused screen. Do not forward desktop shortcuts globally. No automatic clipboard or password transfer.
- `setQuality(maxWidth, fps, quality)` requests a bounded profile. JPEG starts at 1280, 12, 62 and accepts 640..1920, 3..24, 35..85. H.264 starts at 1920, 30, 68 and accepts 640..2560, 5..60, 35..85, subject to the negotiated profile and measured link conditions.
- Call `bindVideoSink(output.videoSink, visible)` only on an active H.264 viewer. Unregister hidden or destroyed outputs. The display uses an NV12 `QVideoFrame` and the actual `VideoOutput.contentRect`. JPEG always uses the image provider.
- Keep chat and file transfer accessible during the session. Never send file contents on the input/control data channels.

## Signaling and ownership

Use PaCore `POST /v1/sessions` and `GET /v1/sessions/{id}` following docs/protocol.md. Each signal uses a new UUID `id` and one logical UUID `sid` for the session. Poll `GET /v1/events` for type `signal`, verify the event peer and fetched envelope sender and recipient. Use the pinned peer public key from `GET /v1/devices` and your own device secret.

Envelope `{id,to,kind:"remote",payload}`. Payload is standard Base64 of `nonce24 || crypto_box_easy(UTF8(JSON),nonce24,peerPublicKey,ownSecretKey)`, fresh random nonce per signal. The plaintext object is `{v:1,id,from,to,kind:"remote",sid,t,at,...}` with Unix seconds `at`. Validate all routing fields and match only the current session and exact peer. Discard duplicates, old or future messages and other users. Server retention is 120 seconds. A request expires after 45 seconds. A closed session cannot be resumed.

1. Viewer sends `{t:"request",control:true,formats:["jpeg-v1"]}`. A viewer supporting H.264 over SRTP should offer `formats:["h264-rtp-v1","jpeg-v1"]` instead. No SDP, ICE or screen access before approval.
2. Host explicitly answers `{t:"accept",control:false,format:"jpeg-v1"}` or `{t:"reject"}`. Never elevate a view-only request. Other attempts receive busy/reject.
3. Viewer creates the three channels below, then creates the offer. Wait for `iceGatheringState === "complete"` and send `{t:"offer",sdp:localDescription.sdp}`. Host applies the offer and sends `{t:"answer",sdp:localDescription.sdp}` after gathering. Use this full-SDP sequence unless both peers explicitly negotiated incremental ICE, as described in [network.md](network.md). Limit each SDP to 64 KiB. Add the recvonly video section only after h264-rtp-v1 was explicitly accepted.
4. Open all three channels before sending any screen frames or input. A signed-in core session remains mandatory. Either side can send `{t:"end"}` over the encrypted signaling channel. Also send `{"t":"end"}` over the ordered control channel when available. On failure, stop locally without waiting for a reply.

Only approved same-account requests use direct ICE. Use STUN `stun:stun.cloudflare.com:3478` where permitted. No credentials travel over WebRTC. Never silently grant control after a network interruption. The optional two-leg route below requires explicit capability negotiation and the same user approval.

## Optional iPhone to Windows interactive route

A viewer may include `home:true` in the encrypted request. Only a host that has enabled the stop controls and obtained consent may indicate `home:true` in its encrypted acceptance. Its signal ID is the single-use grant. If direct ICE never opens, the viewer can switch once during negotiation. It sends a sealed `home` signal under the same session, containing the grant and a fresh random 32-byte key. Never resume a disconnected active session or upgrade view-only permission.

Both peers must reach the PaCore WebRTC bridge over separate reliable ordered `padesk-home-v1` data channels. The HTTPS endpoint advertises `remote_home:1` under `/v1/rtc/health`. HTTPS is used only for session setup, authorization and SDP/ICE exchange. Desktop data, keyboard and pointer events must never use the HTTP file fallback, chat, signaling or the public tunnel.

- Register version 1, role, session ID, other device ID and grant over the data channel. The bridge checks both active identities, the shared account, device roles and a recent Windows-to-iOS signal. It sends `ready` after pairing. A verified encrypted viewer ping is required before sending any picture.
- Use XChaCha20-Poly1305 with a 24-byte random nonce and authenticated context `padesk-home-v1:<sid>:<grant>:<host|viewer>:<sequence>`. Each direction begins at sequence 1. The encrypted payload starts with 1 for JSON, 2 for pointer movement or 3 for an image fragment. Reject invalid packets and replay.
- Fragment headers use big-endian `PDT1`, a 32-bit frame number, six 16-bit values for canvas width/height and region x/y/width/height, then 32-bit JPEG length and offset. Up to 15,000 image bytes follow. Require a complete first image and a new full image after resize. Acknowledge only a complete, validated and displayed update. The host waits for this acknowledgement before updating the next changed region.
- The interactive route targets text and controls. It is limited to a 1280 × 720 canvas, with an initial width of 960 and up to 5 updates per second. If either leg fails or the grant is lost, stop and release all input. The host stop control and emergency shortcut remain active.

## Browser and iOS transport

The viewer creates `RTCPeerConnection` and these in-band negotiated data channels. In browser JavaScript set `binaryType="arraybuffer"` on the screen channel. Await ICE gathering before signaling. Swift uses the same labels and big-endian wire fields.

| Label | Configuration | Direction |
| --- | --- | --- |
| `padesk-control-v1` | ordered reliable | both, UTF-8 JSON up to 4096 bytes |
| `padesk-pointer-v1` | unordered, maxRetransmits=0 | viewer to host, movement only |
| `padesk-screen-v1` | unordered, maxRetransmits=1 | host to viewer, binary JPEG fragments |

- Control heartbeat `{t:"ping",n}` answered by `{t:"pong",n}` every two seconds. Close after ten seconds of silence. Release pressed input on focus loss, pause, transport failure, device revocation, host lock, session switch, consent withdrawal or shutdown. Lock and secure desktop events terminate the session. A new session requires fresh consent.
- Viewer sends `{t:"focus",active:true|false}`. Input is rejected unless the host approved control and the viewer is focused. Move `{t:"move",n,x,y}` on the pointer channel. Ordered channel `{t:"down"|"up"|"wheel",n,x,y,button,steps}`. Use one strictly increasing positive integer n for mouse events. Button events carry their own coordinates. Movement may be coalesced. Clamp all coordinates before OS use.
- Keyboard on the ordered channel `{t:"key",code:"KeyA",down:true}`. Use DOM KeyboardEvent.code values for letters, digits, arrows, navigation, modifiers, function keys and punctuation. No platform scan codes or commands. Printable Unicode is `{t:"text",text:"字"}` for text input without modifiers. Maximum eight UTF-16 code units per event. Send release-all with `{t:"focus",active:false}` on blur or visibility loss.
- Profile change `{t:"quality",width:1280,fps:12,quality:62}`. Sender may reduce frame rate and quality under congestion. A viewer receiving a complete validated frame can send `{t:"frame",n:frameNumber}`. Only measured values should be displayed.
- Touch peers can map one-finger movement to pointer, tap to left click, long press to right click and two-finger scrolling to wheel. Never infer clicks from view-only gestures.

## JPEG fragments

Each binary WebRTC message is at most 16,384 bytes including a fixed 24-byte network-order header. Fragment payload is 16,360 bytes except the final remainder. Frames are independently decodable, at most 1,048,576 bytes, 1920 by 1080 pixels. Keep at most two incomplete frames, drop stale fragments and frames older than 800 ms. Verify JPEG dimensions before allocating decoded output. Do not render a partial image.

| Offset | Bytes | Contents |
| --- | --- | --- |
| 0 | 4 | ASCII PDJ1 |
| 4 | 4 | uint32 increasing frame number from 1 |
| 8 | 4 | uint32 sender monotonic milliseconds modulo 2^32 |
| 12 | 2 | uint16 frame width |
| 14 | 2 | uint16 frame height |
| 16 | 2 | uint16 zero-based fragment index |
| 18 | 2 | uint16 count = ceil(total / 16360) |
| 20 | 4 | uint32 full JPEG byte length |

For a complete browser frame, use `createImageBitmap(new Blob([bytes], {type:"image/jpeg"}))` and draw to a canvas, releasing the previous bitmap. On iOS also support an image element decoded from a temporary blob URL. Reject other MIME types and malformed headers.

## Negotiated H.264 video

The host chooses `{t:"accept",control:false,format:"h264-rtp-v1"}` only if the viewer advertised it and Media Foundation is available. Existing devices can always negotiate JPEG. Keep the three original channels with exactly their original reliability settings in both modes. They provide control, pointer motion and a JPEG fallback. They never transport H.264 data.

- The viewer adds one receive-only video transceiver before creating its offer. No audio, outgoing camera, microphone, system input capture or browser permission is required. Use WebRTC H264/90000 with dynamic payload type 96..127, packetization-mode=1, a baseline profile (e.g. 42e033 for level 5.1), and level-asymmetry-allowed=1. The application m-line carries the three original data channels. The answer uses a send-only H.264 video section with the matching mid and payload. A browser should bind the incoming track to an inline, muted video element and clear it on teardown.
- The sender converts the primary BGRA surface to NV12, emits low-delay H.264 without B pictures, and packetizes Annex B access units over SRTP with 90 kHz timestamps. RTCP sender reports, NACK and PLI are supported. A requested IDR should contain SPS and PPS. Native clients accept bounded progressive 8-bit 4:2:0 frames, up to 2560 × 1440 and 2 MiB per compressed access unit. They validate the SPS before submitting media to the decoder. The decoder queue holds at most three frames. A receiver dropping a reference frame requests an IDR.
- The desktop receiver holds one timestamp for ordered reassembly and permits one generic NACK for a small, bounded gap when negotiated. Late fragments from older timestamps are ignored. A missing marker or incomplete access unit triggers refresh at the next frame boundary. The recovery budget allows three initial requests at least 120 ms apart, increasing the separation up to 400 ms for slower links. One credit returns every 400 ms. The host shares a budget between RTCP PLI and control-channel requests, has one additional credit for jitter and a 90 ms minimum gap. Already pending keyframes are coalesced. These limits only govern requested refreshes. Encoder keyframes and profile changes are independent.
- Initial H.264 request is 1920 × 1080 at 60 fps, quality 68. Request 2560 × 1440 at 60 fps with `{t:"quality",width:2560,fps:60,quality:70}`. Lower H.264 levels constrain size and rate. Slow links or decoders may lower the selected values. Source resolution is never increased. Static screens may send only occasional refreshes.
- Optional viewer report `{t:"video-receiver",frames:57,dropped:3}` once per second counts newly delivered frames and local drops in the preceding interval. A viewer may ask for a keyframe with `{t:"idr"}` if its WebRTC implementation cannot send an RTCP PLI.
- Either endpoint may send `{t:"fallback",format:"jpeg-v1"}` on the reliable control channel. The downgrade is permanent for this session. Stop displaying any video track, retain the verified connection, clear held input and switch to PDJ1 fragments. Never change the control grant or attempt silent reconnection. A new session requires a new confirmation.

## Test boundary

Automated tests use synthetic image data and an in-memory input sink. They must not acquire real desktop contents, open actual remote sessions, or generate physical keyboard/mouse events. Integration with Windows capture and input requires a separate supervised opt-in verification on two trusted devices.

