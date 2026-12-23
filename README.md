<p align="center">
  <img src="https://www.mediasfu.com/logo192.png" width="100" alt="MediaSFU Logo">
</p>

<p align="center">
  <a href="https://twitter.com/media_sfu">
    <img src="https://img.shields.io/badge/Twitter-1DA1F2?style=for-the-badge&logo=twitter&logoColor=white" alt="Twitter" />
  </a>
  <a href="https://www.mediasfu.com/forums">
    <img src="https://img.shields.io/badge/Community-Forum-blue?style=for-the-badge&logo=discourse&logoColor=white" alt="Community Forum" />
  </a>
  <a href="https://github.com/MediaSFU">
    <img src="https://img.shields.io/badge/GitHub-181717?style=for-the-badge&logo=github&logoColor=white" alt="Github" />
  </a>
  <a href="https://www.mediasfu.com/">
    <img src="https://img.shields.io/badge/Website-4285F4?style=for-the-badge&logo=google-chrome&logoColor=white" alt="Website" />
  </a>
  <a href="https://www.youtube.com/channel/UCELghZRPKMgjih5qrmXLtqw">
    <img src="https://img.shields.io/badge/YouTube-FF0000?style=for-the-badge&logo=youtube&logoColor=white" alt="Youtube" />
  </a>
</p>

<p align="center">
  <a href="https://opensource.org/licenses/MIT">
    <img src="https://img.shields.io/badge/License-MIT-yellow.svg?style=flat-square" alt="License: MIT" />
  </a>
  <a href="https://mediasfu.com">
    <img src="https://img.shields.io/badge/Built%20with-MediaSFU-blue?style=flat-square" alt="Built with MediaSFU" />
  </a>
  <a href="https://kotlinlang.org">
    <img src="https://img.shields.io/badge/Kotlin-7F52FF?style=flat-square&logo=kotlin&logoColor=white" alt="Kotlin" />
  </a>
  <a href="https://developer.android.com/jetpack/compose">
    <img src="https://img.shields.io/badge/Jetpack_Compose-4285F4?style=flat-square&logo=jetpack-compose&logoColor=white" alt="Jetpack Compose" />
  </a>
</p>

---

# MediaSFU Kotlin SDK

**Real-time video conferencing for Android** — drop-in solution with pre-built UI or full customization.

📖 **[Full Documentation →](README_FULL.md)** | [Translation voice selection](docs/translation-voices.md) | [Apple translation validation](docs/apple-translation-validation.md) | 🌐 **[mediasfu.com](https://www.mediasfu.com/)**

---

## Sign language in every conversation

<a href="https://mediasfu.com/sign-language"><img align="right" width="220" src="https://mediasfu.com/images/usecases/sign-assist-signer-560.webp" alt="A woman signs hello to her camera"></a>

Deaf and hearing people meet in the same room, each in their own language.

- **Speech becomes signing.** A 3D avatar signs what people say, in American (ASL) or British Sign Language (BSL).
- **Signing becomes captions and a voice (beta).** Someone signs ASL to an ordinary camera, one sign at a time for now. Everyone reads it, and can hear it, in English or over 90 other languages.
- **One field on your server.** Your app doesn't change: the room it already shows has the avatar and the captions.

```js
// On your server, with your account's API key
import { randomUUID } from 'node:crypto';

const response = await fetch('https://mediasfu.com/v1/rooms/', {
  method: 'POST',
  headers: {
    'Content-Type': 'application/json',
    Authorization: `Bearer ${process.env.MEDIASFU_API_USERNAME}:${process.env.MEDIASFU_API_KEY}`,
    'Idempotency-Key': randomUUID(),
  },
  body: JSON.stringify({
    action: 'create', userName: 'dana', duration: 60, capacity: 10, eventType: 'conference',
    signAssist: {
      signers: ['dana'],
      avatar: true,
      voice: true, // also speak what is signed
      outputLanguage: 'es', // captions and voice from signing; English when left out
    },
  }),
});
const room = await response.json(); // room.signAssist.state is "joining" or "joined"
```

`signers` are the user names whose signing is read. For BSL, use `signLanguage: 'bfi'` with `signers: []`: the avatar signs
what is said.

In meetings from $0.06 a minute for the avatar alone. This example, with one person signing, the avatar and the voice, is
$0.25 a minute. On any paid plan, and we turn it on for your account when you ask. [All prices](https://mediasfu.com/docs/usage/sign-assist-pricing/)

**[See it](https://mediasfu.com/sign-language)** · **[API](https://mediasfu.com/sign-language-api)** · **[Guide](https://mediasfu.com/docs/usage/sign-assist/)** · **[Request access](https://mediasfu.com/support)**

## ⚡ Quick Start (2 Minutes)

### 1. Add Dependency

```kotlin
// build.gradle.kts (app level)
dependencies {
    // For Android-only projects (recommended):
    implementation("com.mediasfu:mediasfu-sdk-android:1.0.11")
    
    // For Kotlin Multiplatform projects, add this dependency to androidMain.
}
```

Version 1.0.11 is the newest one on Maven Central. Apple framework distribution remains separate; this Maven release does not include Apple binaries.

The Android SDK supplies `com.mediasfu:mediasoup-client:1.0.9` transitively. Do not add or pin an older client version.

> **Protect API credentials:** Android apps cannot keep embedded API keys secret. For production, create/join rooms through your backend and return only the room response the app needs. Use direct credentials only for local evaluation. See the [MediaSFU Sandbox](https://www.mediasfu.com/sandbox) for API request/response shapes and [MediaSFU](https://www.mediasfu.com/) for API access.
>
> **MediaSFU Open** is your own locally/self-hosted MediaSFU media server. It is separate from MediaSFU Cloud; configure the SDK to use the URL of the server you operate.

### 2. Use It

```kotlin
import android.Manifest
import androidx.activity.compose.rememberLauncherForActivityResult
import androidx.activity.result.contract.ActivityResultContracts
import androidx.compose.runtime.Composable
import androidx.compose.runtime.LaunchedEffect
import androidx.compose.runtime.getValue
import androidx.compose.runtime.mutableStateOf
import androidx.compose.runtime.remember
import androidx.compose.runtime.setValue
import androidx.compose.ui.platform.LocalContext
import com.mediasfu.sdk.methods.MediasfuParameters
import com.mediasfu.sdk.model.Credentials
import com.mediasfu.sdk.ui.mediasfu.MediasfuGeneric
import com.mediasfu.sdk.ui.mediasfu.MediasfuGenericOptions
import com.mediasfu.sdk.webrtc.WebRtcFactory

@Composable
fun RoomScreen() {
    val context = LocalContext.current

    // Android asks the person, and only your app can show that question.
    var asked by remember { mutableStateOf(false) }
    val ask = rememberLauncherForActivityResult(
        ActivityResultContracts.RequestMultiplePermissions()
    ) { asked = true }
    LaunchedEffect(Unit) {
        ask.launch(arrayOf(Manifest.permission.CAMERA, Manifest.permission.RECORD_AUDIO))
    }

    // Without this device the room connects, but the camera and the microphone never start.
    val parameters = remember(context) {
        MediasfuParameters().apply { device = WebRtcFactory.createDevice(context) }
    }

    if (asked) {
        MediasfuGeneric(
            options = MediasfuGenericOptions(
                // For your own device only: they can be read out of an app.
                credentials = Credentials(
                    apiUserName = "your-api-username",
                    apiKey = "your-64-character-api-key",
                ),
                sourceParameters = parameters,
            )
        )
    }
}
```

With credentials the room opens a Create / Join form. To keep the key on your server, leave `credentials` out, pass
`createMediaSFURoom` and `joinMediaSFURoom` that ask your server, and add `preJoinPageWidget = { PreJoinPage(it) }`
(`com.mediasfu.sdk.ui.mediasfu.PreJoinPage`), or the room opens a page that asks for an existing room's token.

### 3. Run

```bash
./gradlew :app:installDebug
```

`app` is the usual module name. Add the permissions [below](#android-permissions) first.

**Done!** You have a full-featured video conferencing app with:
- ✅ Video & audio streaming
- ✅ Screen sharing
- ✅ Chat messaging
- ✅ Participant management
- ✅ Recording capabilities
- ✅ Breakout rooms & polls

---

## 📦 Installation

### Gradle (Kotlin DSL)

```kotlin
dependencies {
    // For Android-only projects (recommended):
    implementation("com.mediasfu:mediasfu-sdk-android:1.0.11")
    
    // For Kotlin Multiplatform projects, add this dependency to androidMain.
}
```

### Android Permissions

Add to `AndroidManifest.xml`:

```xml
<uses-permission android:name="android.permission.INTERNET" />
<uses-permission android:name="android.permission.CAMERA" />
<uses-permission android:name="android.permission.RECORD_AUDIO" />
<uses-permission android:name="android.permission.MODIFY_AUDIO_SETTINGS" />
```

---

## 🎯 Room Types

All room types are convenience wrappers around `MediasfuGeneric` with pre-configured event types:

| Type | Default Event Type | Use Case |
|------|-------------------|----------|
| `MediasfuGeneric` | `CONFERENCE` | General meetings |
| `MediasfuBroadcast` | `BROADCAST` | Live streaming |
| `MediasfuWebinar` | `WEBINAR` | Educational sessions |
| `MediasfuConference` | `CONFERENCE` | Business meetings |
| `MediasfuChat` | `CHAT` | Chat-focused |

```kotlin
import com.mediasfu.sdk.ui.mediasfu.*
import com.mediasfu.sdk.model.Credentials

val options = MediasfuGenericOptions(
    // Development only. In production, create/join rooms through your backend.
    credentials = Credentials(apiUserName = "user", apiKey = "key")
)

// Pick the right one for your use case - all use the same options!
MediasfuWebinar(options = options)
MediasfuBroadcast(options = options)
MediasfuConference(options = options)
```

---

## 🧩 Components (Flutter/React-like API)

Import and use components directly — no boilerplate:

```kotlin
import com.mediasfu.sdk.ui.AudioGrid
import com.mediasfu.sdk.ui.components.display.AudioGridOptions

@Composable
fun CustomLayout(parameters: MediasfuParameters) {
    AudioGrid(AudioGridOptions(
        participants = parameters.participants,
        columnsPerRow = 3
    ))
    
}
```

### Available Components

| Component | Description |
|-----------|-------------|
| `AudioGrid` | Audio participant grid |
| `AudioCard` | Single audio participant |
| `FlexibleGrid` | Flexible video grid |
| `FlexibleVideo` | Main video display |
| `MiniCard` | Compact participant card |
| `Pagination` | Page controls |
| `AlertComponent` | Alert messages |
| `MainAspectComponent` | Layout container |

---

## 🎨 Customization Modes

### Mode 1: Default UI (Easiest)

```kotlin
@Composable
fun App() {
    MediasfuGeneric(options = options)
}
```

### Mode 2: Your own room screen

The form stays ours, the room screen is yours. `state` holds the room and its actions:

```kotlin
@Composable
fun App(parameters: MediasfuParameters) {
    MediasfuGeneric(
        options = MediasfuGenericOptions(
            credentials = credentials,
            sourceParameters = parameters,
            defaultEventType = EventType.CHAT,
            customComponent = { state ->
                Column {
                    Text("People: ${state.room.participants.size}")
                    Button(onClick = state::toggleAudio) { Text("Microphone") }
                    Button(onClick = state::toggleVideo) { Text("Camera") }
                    Button(onClick = { state.exitSession() }) { Text("Leave") }
                }
            },
        )
    )
}
```

In conference and webinar rooms our control bar stays under your screen.

### Mode 3: Render the standard UI from an engine-owned state

`ModernMediasfuGenericHead` renders the exact same maintained room tree as
`MediasfuGeneric`; it does not create another socket, media controller, or copy of
room state. This is useful when your Compose application owns the state and decides
where the standard MediaSFU interface belongs.

```kotlin
@Composable
fun RoomScreen(options: MediasfuGenericOptions) {
    val roomState = rememberMediasfuGenericState(options)

    ModernMediasfuGenericHead(
        state = roomState,
        modifier = Modifier.fillMaxSize(),
    )
}
```

Create the state once and render either `MediasfuGeneric` or
`ModernMediasfuGenericHead`, not both. Modals, sidebar navigation, media controls,
reconnection, and teardown remain owned by that single state. For a fully custom
interface, continue to use headless parameters and component overrides.

### Headless controller and live media

Use the UI-independent controller when your app owns every Compose surface:

```kotlin
import com.mediasfu.sdk.headless.MediaSfuHeadlessController

val headless = MediaSfuHeadlessController(engine)
val snapshot = headless.snapshot() // immutable copy; call again for current state

if (snapshot.readiness.mediaControlsReady) {
    val video = headless.participantMedia(
        participantName = "Ada",
        kind = "video"
    )
    // Render `video` with your platform video renderer when non-null.
}

// Do not filter audio by the visible video page: every remote audio stream is here.
val allAudio = snapshot.media.audioStreams
```

Polling and Compose rendering must call `engine.getCurrentParams()` for a pure read. `getUpdatedAllParams()` is retained for update/publication workflows and should not be used as a getter. `updateSourceParameters` is dispatched from Compose effects, after composition.

To skip the form, name the room yourself. `returnUI = false` hides only the form: the room screen still shows. Failures
arrive in `onPreJoinError`:

```kotlin
val options = MediasfuGenericOptions(
    returnUI = false,
    noUIPreJoinOptionsJoin = mapOf(
        "action" to "join", "meetingID" to roomName, "userName" to "guest",
    ),
    onPreJoinError = { message ->
        uiState.update { it.copy(errorMessage = message) }
    }
)
```

Create and join rooms through your backend proxy in production so API credentials never ship in the app. `onPreJoinError` reports validation, connection, and timeout failures without requiring the built-in pre-join screen.

For an embedded room, set first-class fractions on `MediasfuGenericOptions`; values are clamped to the parent bounds and default to filling the parent:

```kotlin
val embedded = MediasfuGenericOptions(
    containerWidthFraction = 0.75f,
    containerHeightFraction = 0.65f
)
```

### Let a host leave without ending the room

Host exits preserve existing behavior by default and end the room. Set `endRoomOnHostExit` to `false` when your product offers a separate **Leave room** action:

```kotlin
import com.mediasfu.sdk.methods.exit_methods.ConfirmExitOptions
import com.mediasfu.sdk.methods.exit_methods.confirmExit

confirmExit(
    ConfirmExitOptions(
        socket = socket,
        member = member,
        roomName = roomName,
        endRoomOnHostExit = false
    )
)
```

The built-in host exit dialog exposes both **Leave room** and **End for everyone**. Participants still receive the normal leave action.

### Virtual backgrounds and breakout rooms in custom Compose UI

Keep the SDK background component tied to the room engine's current state and
render the processed local track when one is active; do not maintain a separate
preview-only camera pipeline. Android virtual backgrounds use the SDK's native
processor. Check platform support before offering the control on another
target.

Use the SDK breakout planner or its typed room operations for assignment,
**Save**, and **Start**. Moving a participant requires a room-membership
transition; filtering Compose tiles is presentation only and cannot update
media consumers. Render validation failures in your own surface when running
headless.

### Breakout timers

Before starting rooms, the host can choose a timer: no timer, or 5 to 60 minutes. While rooms run, the host sees the
time left and can add five minutes. Each participant sees a countdown next to their own room, which turns red in the
last minute. When the time is up, the server ends the rooms. In a custom UI, use `BreakoutTimer.state`,
`extendBreakoutTimer` and `validateBreakoutRoomPlan`.

### Connection errors

A media server answers each connection with `connection-success`, or `connection-rejected` with a reason. Joining then
fails with a `MediaSocketConnectException`:
- `userMessage` is a sentence for the person joining;
- `phase` says where the attempt stopped (`BEFORE_OPEN`, `AFTER_OPEN`, `REJECTED` or `TIMEOUT`);
- `retryable` is false when the same credentials cannot succeed.

The built-in pre-join page shows `userMessage`. A custom UI can use `describeMediaSocketError(error)`.

### Screen-share audio and joining twice

When a browser shares a tab or screen with its sound, listeners hear it with its own card (`<name> · Screen audio`).
Tapping the card mutes it on that device only.

If you join the same room under the same name from another tab or device, the older one shows
`You joined from another tab or device.` and offers **Use this one**. It never rejoins by itself.

REST joins send the room credential you last received, so a restarted app rejoins under the same name. The credential
is kept for 24 hours; on Android it is stored in the app's private preferences. To use your own store, set
`MediasfuRejoinCredentials.storage`.

---

### Sign-language assistant (MediaSFU Cloud)

Ask for MediaSFU's sign-language assistant when you create a room. It turns the listed signers' signing into captions
(and into speech with `voice = true`), and its avatar can sign what is spoken. It is paid per started minute from the
account's sign credit, so create these rooms from a trusted backend with the account API key.

```kotlin
val created = createRoomOnMediaSfu(
    CreateMediaSFUOptions(
        payload = CreateMediaSFURoomOptions(
            action = "create", duration = 60, capacity = 10, userName = "host01",
            signAssist = SignAssistOptions(signers = listOf("host01"), avatar = true, required = false)
        ),
        apiUserName = apiUserName,
        apiKey = apiKey
    )
)
when (val data = created.data) {
    is CreateJoinRoomError -> println("${data.code}: ${data.error}") // e.g. SIGN_CREDITS_REQUIRED (HTTP 402)
    is CreateJoinRoomResponse -> println(data.signAssist?.state)     // joining, joined; refused when required = false
}

val options = SignAssistOnMediaSfuOptions(roomName = "your-room-name", apiUserName = apiUserName, apiKey = apiKey)
val status = getSignAssistOnMediaSfu(options) // state, minutes, charge so far, caption stream
stopSignAssistOnMediaSfu(options)             // billing stops with it
```

`required` (default true) refuses the whole create when the assistant cannot come (`SIGN_CREDITS_REQUIRED`,
`SIGN_ASSIST_NOT_ENABLED`, `SIGN_ASSIST_UNAVAILABLE`, ...); with `false` the room opens without it.

#### Send fields this SDK does not type yet, and read the whole reply

When MediaSFU adds a room field, you can use it the day it ships, with no SDK update: put it in `extra`, and read new
reply fields from `raw`. The server still checks every field, so `extra` is no way around a rule.

```kotlin
val created = createRoomOnMediaSfu(
    CreateMediaSFUOptions(
        payload = CreateMediaSFURoomOptions(
            action = "create",
            duration = 60,
            capacity = 10,
            userName = "host01",
            signAssist = SignAssistOptions(signers = listOf("host01"), avatar = true),
            extra = mediaSfuJsonObjectOf(mapOf("someNewField" to true)), // sent as is beside the typed fields
        ),
        apiUserName = apiUserName,
        apiKey = apiKey,
    )
)

if (!created.success) {
    val error = created.data as CreateJoinRoomError
    println("${error.code} ${error.status} ${created.raw}") // code, HTTP status, the whole reply
} else {
    println(created.raw?.get("someNewReplyField"))             // any reply field, typed or not
}

val reply: Map<String, Any?>? = created.raw?.let { mediaSfuPlainMapOf(it) } // plain maps and lists, easy from Swift
```

From Swift (Apple), the map-based helper is the shortest path: fields it does not read go out as `extra`.

```swift
let result = try await CreateJoinRoomKt.createJoinRoom(
    payload: [
        "action": "create", "userName": "host01", "duration": 60, "capacity": 10,
        "signAssist": ["signers": ["host01"], "avatar": true],
        "someNewField": true,
    ],
    apiUserName: apiUserName,
    apiKey: apiKey
)
if let raw = result.raw {
    print(MediaSfuRequestKt.mediaSfuPlainMapOf(json: raw)) // the server's whole reply
}
```

- `extra` on `CreateMediaSFURoomOptions`, `JoinMediaSFURoomOptions` and `SignAssistOnMediaSfuOptions` (sent as the
  body of a stop): each field is sent unless a typed field already sends it. `action`, `userName`, `meetingID` and the
  credentials can never be set from `extra`.
- `raw` on `CreateJoinRoomResult` and `SignAssistOnMediaSfuResult`: the server's JSON reply as received, on success and
  on refusal. Null when the request never reached MediaSFU or the reply was not JSON.
- Keep the account API key on your server: in a shipped app, let your backend create the room and hand the app the room.
- Prices and quality are not SDK options, in `extra` or anywhere else: MediaSFU sets them on the server.

## 🔧 Key Methods

```kotlin
// Media controls
parameters.clickVideo(parameters)       // Toggle video
parameters.clickAudio(parameters)       // Toggle audio
parameters.clickScreenShare(parameters) // Toggle screen share

// State
parameters.videoAlreadyOn              // Boolean
parameters.audioAlreadyOn              // Boolean
parameters.participants                // List<Participant>

// Modals
parameters.updateIsParticipantsModalVisible(true)
parameters.updateIsMessagesModalVisible(true)
```

---

## 🏠 Self-Hosting

No API key needed for self-hosting. Use [MediaSFU Open](https://github.com/MediaSFU/MediaSFUOpen):

```kotlin
import com.mediasfu.sdk.ui.mediasfu.MediasfuGeneric
import com.mediasfu.sdk.ui.mediasfu.MediasfuGenericOptions

MediasfuGeneric(
    options = MediasfuGenericOptions(
        connectMediaSFU = false,
        localLink = "http://your-server:3000"
    )
)
```

---

## 📚 More Resources

- **[Full Documentation](README_FULL.md)** — Complete API reference, all components, methods
- **[mediasfu.com](https://www.mediasfu.com/)** — Official docs
- **[Community Forum](https://www.mediasfu.com/forums)** — Get help
- **[GitHub](https://github.com/MediaSFU)** — Source code

---

## 📄 License

MIT © [MediaSFU](https://mediasfu.com)

## Camera simulcast and recording bitrate

Camera simulcast is disabled automatically for `chat` rooms and rooms with a configured capacity of exactly two. This uses the room's configured capacity, not the number of participants currently connected. Larger rooms retain simulcast unless `simulcastOff = true` is supplied.

Single-encoding mode uses the full-resolution camera layer and preserves its bitrate and frame-rate limits. Screen-sharing and audio encodings are unchanged. Enabling recording no longer adds a 20% camera bitrate or initial-bitrate uplift.

The server's join-response `capacity` takes precedence. For servers that omit it, supply `roomCapacity = 2` as a client-side hint. Programmatic room creation also uses `noUIPreJoinOptionsCreate["capacity"]` as the hint. This option does not change server-side capacity or authorization.

```kotlin
MediasfuGenericOptions(simulcastOff = true, roomCapacity = 2)
```
