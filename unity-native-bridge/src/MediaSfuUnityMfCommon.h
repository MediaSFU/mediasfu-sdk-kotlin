// Shared Windows Media Foundation plumbing for the Unity desktop bridge's
// H264 decoder and encoder. Internal to the bridge.
//
// Media Foundation is loaded at run time, so the bridge still loads on Windows
// editions that do not have it (N editions without the Media Feature Pack).

#pragma once

#include <windows.h>
// Defines the Media Foundation GUIDs in each file that uses them (selectany),
// so the bridge needs no mfuuid.lib. Must come before the Media Foundation headers.
#include <initguid.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>

#include <string>

namespace mediasfu_unity {

struct MediaFoundationApi {
    using MFStartupFn = HRESULT(WINAPI*)(ULONG, DWORD);
    using MFTEnumExFn = HRESULT(WINAPI*)(
        GUID, UINT32, const MFT_REGISTER_TYPE_INFO*, const MFT_REGISTER_TYPE_INFO*, IMFActivate***, UINT32*);
    using MFCreateMediaTypeFn = HRESULT(WINAPI*)(IMFMediaType**);
    using MFCreateSampleFn = HRESULT(WINAPI*)(IMFSample**);
    using MFCreateMemoryBufferFn = HRESULT(WINAPI*)(DWORD, IMFMediaBuffer**);

    MFStartupFn startup = nullptr;
    MFTEnumExFn enumEx = nullptr;
    MFCreateMediaTypeFn createMediaType = nullptr;
    MFCreateSampleFn createSample = nullptr;
    MFCreateMemoryBufferFn createMemoryBuffer = nullptr;
    bool started = false;
};

// Loads and starts Media Foundation once for the life of the process.
// Returns null when it is not installed or did not start.
MediaFoundationApi* LoadMediaFoundation();

// Media Foundation objects need COM on the calling thread. WebRTC's codec
// threads have none, so each thread that touches a transform joins the
// multithreaded apartment once, and leaves it when the thread ends.
void EnsureComOnThisThread();

std::string HrText(HRESULT hr);

// Appends a line to the file named by MEDIASFU_UNITY_NATIVE_LOG, when that
// environment variable is set. For field diagnostics: the Unity player log
// does not capture the bridge's own output.
void NativeDiagnosticLog(const std::string& line);

} // namespace mediasfu_unity
