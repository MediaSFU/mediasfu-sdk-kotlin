// Shared Windows Media Foundation plumbing. See the header.

#include "MediaSfuUnityMfCommon.h"

#include <objbase.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <mutex>

#include "rtc_base/logging.h"

namespace mediasfu_unity {

MediaFoundationApi* LoadMediaFoundation()
{
    static MediaFoundationApi api;
    static std::once_flag once;
    std::call_once(once, [] {
        HMODULE module = ::LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module)
        {
            RTC_LOG(LS_WARNING) << "Media Foundation is not installed; H264 is off.";
            NativeDiagnosticLog("Media Foundation is not installed; H264 is off.");
            return;
        }
        api.startup = reinterpret_cast<MediaFoundationApi::MFStartupFn>(::GetProcAddress(module, "MFStartup"));
        api.enumEx = reinterpret_cast<MediaFoundationApi::MFTEnumExFn>(::GetProcAddress(module, "MFTEnumEx"));
        api.createMediaType =
            reinterpret_cast<MediaFoundationApi::MFCreateMediaTypeFn>(::GetProcAddress(module, "MFCreateMediaType"));
        api.createSample =
            reinterpret_cast<MediaFoundationApi::MFCreateSampleFn>(::GetProcAddress(module, "MFCreateSample"));
        api.createMemoryBuffer = reinterpret_cast<MediaFoundationApi::MFCreateMemoryBufferFn>(
            ::GetProcAddress(module, "MFCreateMemoryBuffer"));
        if (!api.startup || !api.enumEx || !api.createMediaType || !api.createSample || !api.createMemoryBuffer)
        {
            RTC_LOG(LS_WARNING) << "Media Foundation is missing functions; H264 is off.";
            NativeDiagnosticLog("Media Foundation is missing functions; H264 is off.");
            return;
        }
        // Started once for the life of the process; never shut down, because
        // codecs on other threads may still use it while the player exits.
        api.started = SUCCEEDED(api.startup(MF_VERSION, MFSTARTUP_LITE));
        if (!api.started)
        {
            RTC_LOG(LS_WARNING) << "Media Foundation did not start; H264 is off.";
            NativeDiagnosticLog("Media Foundation did not start; H264 is off.");
        }
    });
    return api.started ? &api : nullptr;
}

void EnsureComOnThisThread()
{
    struct ComScope {
        bool initialized = false;
        ComScope()
        {
            const HRESULT hr = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            // RPC_E_CHANGED_MODE: the thread is already in a single-threaded
            // apartment, which also works for these in-process objects.
            initialized = SUCCEEDED(hr);
        }
        ~ComScope()
        {
            if (initialized)
            {
                ::CoUninitialize();
            }
        }
    };
    thread_local ComScope scope;
}

std::string HrText(HRESULT hr)
{
    char text[16];
    std::snprintf(text, sizeof(text), "0x%08lX", static_cast<unsigned long>(hr));
    return text;
}

void NativeDiagnosticLog(const std::string& line)
{
    static const std::string path = [] {
        char* value = nullptr;
        size_t length = 0;
        std::string result;
        if (_dupenv_s(&value, &length, "MEDIASFU_UNITY_NATIVE_LOG") == 0 && value)
        {
            result = value;
            std::free(value);
        }
        return result;
    }();
    if (path.empty())
    {
        return;
    }
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    FILE* file = nullptr;
    if (fopen_s(&file, path.c_str(), "a") != 0 || !file)
    {
        return;
    }
    const auto now = std::chrono::system_clock::now();
    const std::time_t seconds = std::chrono::system_clock::to_time_t(now);
    const int millis = static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    std::tm utc = {};
    gmtime_s(&utc, &seconds);
    char stamp[32];
    std::strftime(stamp, sizeof(stamp), "%H:%M:%S", &utc);
    std::fprintf(file, "%s.%03dZ [pid %lu] %s\n", stamp, millis, ::GetCurrentProcessId(), line.c_str());
    std::fclose(file);
}

} // namespace mediasfu_unity
