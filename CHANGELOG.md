# Changelog

## 1.0.13

Rooms
- Sign-language assistant on new rooms. `CreateMediaSFURoomOptions(signAssist = SignAssistOptions(...))` asks for MediaSFU's sign-language assistant (`signers`, `avatar`, `voice`, `required`; `SignAssistOptions()` alone reads the host's signing). The create answer's `CreateJoinRoomResponse.signAssist` says whether it is joining, with its per-minute rate, or why it could not come. It runs on MediaSFU Cloud rooms created with the account's API key and is paid from the account's sign credit.
- `getSignAssistOnMediaSfu` reads the assistant's state, minutes and charge so far, and a caption stream for your own player; `stopSignAssistOnMediaSfu` stops it early, and billing stops with it.
- A refused create keeps the server's reason: `CreateJoinRoomError` now has `code` (for example `SIGN_CREDITS_REQUIRED` or `region-unavailable`) and `status`. An empty refusal body says `HTTP error! Status: <code>` instead of `Unknown error`.
- Send new server fields and read the whole reply. `CreateMediaSFURoomOptions` and `JoinMediaSFURoomOptions` take `extra` (a `JsonObject`; build one with `mediaSfuJsonObjectOf(mapOf(...))`): fields sent as they are beside the typed ones, so a field MediaSFU adds later works without an SDK update. A typed field that is sent wins, and `extra` can never set `action`, `userName`, `meetingID` or the credentials. The map-based `createJoinRoom` now sends the fields it does not read (for example `region` or `waitRoom`) instead of dropping them. `CreateJoinRoomResult` and `SignAssistOnMediaSfuResult` now have `raw`, the server's whole JSON reply, on success and on refusal (`mediaSfuPlainMapOf` turns it into plain maps for Swift). A refused join now also has the HTTP `status`.
- A warning before an empty call ends. When people are in a room but nobody has shared audio or video for 15 minutes, everyone now sees "This room ends in 5:00 unless someone shares audio or video." before the server ends it. Turning on a microphone, camera or screen share keeps the room open.

## 1.0.12

Breakout rooms
- Breakout timers. Before starting, the host picks a length: no timer, or 5 to 60 minutes. While rooms run, the host sees the time left and can add five minutes.
- Everyone sees a countdown next to their own room and a warning one minute before the end. When the server ends the rooms, they see `Breakout rooms have ended: time is up`. The countdown corrects for the device clock.
- Participants open their own room's page when rooms start or when they are moved, and return to the main room when rooms end. The host's own room is followed too.
- The meeting display type the host had before starting is kept and restored at the end.
- Room plans are checked with the server's rules and sentences before they are sent.

Joining and media
- A media server that refuses a connection now says why (`connection-rejected`). Join errors are plain sentences: wrong credentials, no meeting minutes left, offline, unreachable or timed out.
- Refusals that cannot succeed are not retried, and consume nodes that refuse the room are skipped for a minute.
- Network failures before a connection opens no longer count toward the limit of five requests a minute.
- On Android, socket listeners are registered before the connection opens, so a fast admission answer is never missed.
- When a busy consume node has a backup, new streams are taken from the backup.
- Screen-share audio from a browser plays with its own card (`<name> · Screen audio`), apart from the sharer's voice. Tap the card to mute it for yourself.
- When you join the same room from another tab or device, this one says `You joined from another tab or device.` and offers **Use this one**. It never rejoins by itself.
- Joins send the room credential you last received, so a restart rejoins under the same name. The credential is kept for 24 hours; on Android it also survives app restarts.
- Camera layers follow the lean bitrate table for every video quality, in any letter case.
- `CreateMediaSFURoomOptions` accepts `region`, `regionStrict` and `waitRoom`.

Participants
- Labels show each participant's display name where one is set.
- In audio-only rooms, a muted participant can unmute.

Repository
- The Unity desktop bridge (`unity-native-bridge`) now encodes and decodes H.264 with Windows Media Foundation.
- iOS: virtual backgrounds are offered only where Core Image can render. A device with no Metal used to crash when the processor was created.
- The iOS simulator test suite runs to the end and passes (368 tests); four stale iOS tests and one timing-dependent test were corrected.

## 1.0.11

- Add a TURN relay fallback for networks that block direct media ports. When the media server offers a relay, a transport that stays unconnected for the server-chosen wait restarts ICE once with relay servers, and reports the outcome to the server.
- In the server's `always` relay mode, create send and receive transports with the offered relay servers.
- If no path connects, tell the user once per media connection: "Your network is blocking the call connection. Try another network (a phone hotspot works) or turn off your VPN, then rejoin."
- Servers that do not offer a relay behave as before, apart from that message.
- Require `com.mediasfu:mediasoup-client` 1.0.9, which accepts TURN credentials when ICE servers are updated on a live transport.

## 1.0.10

- Allow an explicit microphone retry to recreate a missing producer or terminal send transport instead of resuming stale paused state. Preserve normal mute/resume behavior, transient disconnections and host restrictions.
- Discover stock translation voices from the joined room's configured provider and output language, with bounded requests and safe empty/error handling.
- Select returned voices in the Advanced picker, including neutral voices. Room, language, connection and configuration changes clear stale selections; saving submits the selected voice ID and provider.
- Add the optional voice-aware callback to classic event settings while retaining the existing translation callback.
- Fix the room-join coroutine's access to the owning state options when applying simulcast and capacity settings.
- Add catalogue, socket, cancellation and Compose context-change regression coverage, plus Kotlin usage and Apple validation guides.

## 1.0.7

- Prevent concurrent `connectIps` calls from creating duplicate consume sockets by serializing the endpoint check, connection, room join, and state update sequence.
- Updated the Android, Kotlin Multiplatform, and usage examples to reference `1.0.7`.

## 1.0.6

- Previous release.
