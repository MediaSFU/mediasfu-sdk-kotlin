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

## 🚨 **BREAKING: AI Phone Agents at $0.10 per 1,000 minutes**

📞 **Call our live AI demos right now:**
- 🇺🇸 **+1 (785) 369-1724** - Mixed Support Demo  
- 🇬🇧 **+44 7445 146575** - AI Conversation Demo  
- 🇨🇦 **+1 (587) 407-1990** - Technical Support Demo  
- 🇨🇦 **+1 (647) 558-6650** - Friendly AI Chat Demo  

**Traditional providers charge $0.05 per minute. We charge $0.10 per 1,000 minutes. That's 500x cheaper.**

✅ **Deploy AI phone agents in 30 minutes**  
✅ **Works with ANY SIP provider** (Twilio, Telnyx, Zadarma, etc.)  
✅ **Seamless AI-to-human handoffs**  
✅ **Real-time call analytics & transcription**  

📖 **[Complete SIP/PSTN Documentation →](https://mediasfu.com/telephony)**

---

MediaSFU offers a cutting-edge streaming experience that empowers users to customize their recordings and engage their audience with high-quality streams. Whether you're a content creator, educator, or business professional, MediaSFU provides the tools you need to elevate your streaming game.

<div style="text-align: center;">

<img src="https://mediasfu.com/images/header_1.jpg" alt="Preview Page" title="Preview Page" style="max-height: 600px;">

</div>

---

# MediaSFU Kotlin SDK Documentation

## Unlock the Power of MediaSFU Community Edition  

**MediaSFU Community Edition is free and open-source**—perfect for developers who want to run their own media server without upfront costs. With robust features and simple setup, you can launch your media solution in minutes. **Ready to scale?** Upgrade seamlessly to **MediaSFU Cloud** for enterprise-grade performance and global scalability.  

**[Get started now on GitHub!](https://github.com/MediaSFU/MediaSFUOpen)** 

---

## Table of Contents

- [Features](#features)
- [Getting Started](#getting-started)
- [📱 Kotlin SDK Guide](#kotlin-sdk-guide)
- [Troubleshooting](#troubleshooting)
- [Contributing](#contributing)

---

# Features <a name="features"></a>

MediaSFU's Kotlin SDK comes with a host of powerful features out of the box:

1. **Screen Sharing with Annotation Support**: Share your screen with participants and annotate in real-time for enhanced presentations and collaborations.
2. **Collaborative Whiteboards**: Create and share whiteboards for real-time collaborative drawing and brainstorming sessions.
3. **Breakout Rooms**: Create multiple sub-meetings within a single session to enhance collaboration and focus.
4. **Pagination**: Efficiently handle large participant lists with seamless pagination.
5. **Polls**: Conduct real-time polls to gather instant feedback from participants.
6. **Media Access Requests Management**: Manage media access requests with ease to ensure smooth operations.
7. **Video Effects**: Apply various video effects, including virtual backgrounds, to enhance the visual experience.
8. **Chat (Direct & Group)**: Facilitate communication with direct and group chat options.
9. **Cloud Recording (track-based)**: Customize recordings with track-based options, including watermarks, name tags, background colors, and more.
10. **Managed Events**: Manage events with features to handle abandoned and inactive participants, as well as enforce time and capacity limits.

## 🆕 **New Advanced Media Access**

**Interested in getting just the media stream of a specific participant?** Use `MediaSfuHeadlessController.participantMedia()`, shown in the [README](README.md#headless-controller-and-live-media).

**Need to access available cameras and microphones?** Use `parameters.getMediaDevicesList()` to enumerate all available media devices on the user's system programmatically.

---

# Getting Started <a name="getting-started"></a>

This section will guide users through the initial setup and installation of the Kotlin SDK.

### Documentation Reference

For comprehensive documentation on the available methods, components, and functions, please visit [mediasfu.com](https://www.mediasfu.com/kotlin/). This resource provides detailed information for this guide and additional documentation.

## Installation

### 1. Add the Package to Your Project

**Gradle (Kotlin DSL)**

```kotlin
// settings.gradle.kts
dependencyResolutionManagement {
    repositories {
        mavenCentral()
        google()
        maven("https://jitpack.io")
    }
}

// build.gradle.kts (app level)
dependencies {
    // For Android-only projects (recommended):
    implementation("com.mediasfu:mediasfu-sdk-android:1.0.11")
    
    // For Kotlin Multiplatform projects, add this dependency to androidMain.
}
```

The Android SDK supplies `com.mediasfu:mediasoup-client:1.0.9` transitively. Do not add or pin an older client version.

> **Protect API credentials:** Android apps cannot keep embedded API keys secret. For production, create/join rooms through your backend and return only the room response the app needs. Use direct credentials only for local evaluation. See the [MediaSFU Sandbox](https://www.mediasfu.com/sandbox) for API request/response shapes.

**Gradle (Groovy)**

```groovy
// build.gradle (app level)
dependencies {
    implementation 'com.mediasfu:mediasfu-sdk-android:1.0.11'
}
```

### 2. Obtain an API Key (If Required)

You can get your API key by signing up or logging into your account at [mediasfu.com](https://www.mediasfu.com/).

> **Important:** You must obtain an API key from [mediasfu.com](https://www.mediasfu.com/) to use this package with MediaSFU Cloud. You do not need the API Key if self-hosting.

## **Self-Hosting MediaSFU**

If you plan to self-host MediaSFU or use it without MediaSFU Cloud services, you don't need an API key. You can access the open-source version of MediaSFU from the [MediaSFU Open Repository](https://github.com/MediaSFU/MediaSFUOpen).

This setup allows full flexibility and customization while bypassing the need for cloud-dependent credentials.

---

### 3. Configure Your Project

#### Android Setup

1. **Update Gradle Configuration**

   Open the `build.gradle.kts` file located at `<project root>/app/build.gradle.kts`:

   ```kotlin
   android {
       compileSdk = 34
       defaultConfig {
           minSdk = 24
           targetSdk = 34
       }
       compileOptions {
           sourceCompatibility = JavaVersion.VERSION_17
           targetCompatibility = JavaVersion.VERSION_17
       }
       kotlinOptions {
           jvmTarget = "17"
       }
       buildFeatures {
           compose = true
       }
   }
   ```

2. **AndroidManifest Permissions**

   Open the `AndroidManifest.xml` file located at `<project root>/app/src/main/AndroidManifest.xml`:

   ```xml
   <uses-permission android:name="android.permission.INTERNET" />
   <uses-permission android:name="android.permission.CAMERA" />
   <uses-permission android:name="android.permission.RECORD_AUDIO" />
   <uses-permission android:name="android.permission.ACCESS_NETWORK_STATE" />
   <uses-permission android:name="android.permission.CHANGE_NETWORK_STATE" />
   <uses-permission android:name="android.permission.MODIFY_AUDIO_SETTINGS" />
   <uses-permission android:name="android.permission.FOREGROUND_SERVICE"/>
   <uses-permission android:name="android.permission.WAKE_LOCK" />

   <!-- Optional: Bluetooth support -->
   <uses-permission android:name="android.permission.BLUETOOTH" android:maxSdkVersion="30" />
   <uses-permission android:name="android.permission.BLUETOOTH_ADMIN" android:maxSdkVersion="30" />
   <uses-permission android:name="android.permission.BLUETOOTH_CONNECT" />
   ```

---

# 📱 Kotlin SDK Guide <a name="kotlin-sdk-guide"></a>

- **First room, own screens and headless use:** the [README](README.md).
- **A complete app** with camera, microphone and screen-share permissions: [`demo-app`](demo-app/src/main/java/com/mediasfu/demo/MainActivity.kt).
- **Every option of the room:** `MediasfuGenericOptions` in [`MediasfuGeneric.kt`](shared/src/commonMain/kotlin/com/mediasfu/sdk/ui/mediasfu/MediasfuGeneric.kt).
- **Guides by task:** [Android](https://mediasfu.com/docs/sdks/android/) and [Kotlin](https://mediasfu.com/docs/sdks/kotlin/).

## Host leave behavior

`ConfirmExitOptions.endRoomOnHostExit` defaults to `true`, preserving the established host-exit behavior. Set it to `false` for a host-only **Leave room** action that disconnects the host while the room and other participants remain active. The standard host dialog provides both **Leave room** and **End for everyone**.

---

# Troubleshooting <a name="troubleshooting"></a>

## Common Issues

### Camera/Microphone Not Working

1. Check permissions in AndroidManifest.xml
2. Request runtime permissions:

```kotlin
val permissions = arrayOf(
    Manifest.permission.CAMERA,
    Manifest.permission.RECORD_AUDIO
)
requestPermissions(permissions, PERMISSION_REQUEST_CODE)
```

### Connection Issues

1. Verify internet connection
2. Check firewall settings (ports 443, 3000)
3. Verify credentials are correct

### Build Errors

1. Ensure minSdk >= 24
2. Use a Kotlin compiler of version 2.2 or newer: the SDK is built with it
3. Enable Compose in build.gradle

---

# Contributing <a name="contributing"></a>

We welcome contributions! Please see our [Contributing Guidelines](CONTRIBUTING.md) for details.

1. Fork the repository
2. Create a feature branch
3. Make your changes
4. Submit a pull request

---

## License

MIT © [MediaSFU](https://mediasfu.com)

---

<p align="center">
  <strong>Built with ❤️ by the MediaSFU Team</strong>
</p>
