package com.mediasfu.sdk.background

import kotlinx.cinterop.ExperimentalForeignApi
import kotlinx.cinterop.cValue
import platform.Foundation.NSOperatingSystemVersion
import platform.Foundation.NSProcessInfo

/**
 * iOS implementation of VirtualBackgroundProcessorFactory.
 *
 * Uses Vision framework VNGeneratePersonSegmentationRequest (iOS 15+).
 * Returns false on iOS 14.x to degrade gracefully.
 */
actual object VirtualBackgroundProcessorFactory {

    /**
     * Virtual background is supported on iOS 15+ via the Vision framework.
     * VNGeneratePersonSegmentationRequest is unavailable on earlier OS versions. It also needs a Core Image
     * context, which a device with no Metal support may not provide.
     */
    actual fun isSupported(): Boolean =
        isOsSupported() && IOSVirtualBackgroundProcessor.sharedCiContext != null

    @OptIn(ExperimentalForeignApi::class)
    private fun isOsSupported(): Boolean {
        val version = cValue<NSOperatingSystemVersion> {
            majorVersion = 15
            minorVersion = 0
            patchVersion = 0
        }
        return NSProcessInfo.processInfo.isOperatingSystemAtLeastVersion(version)
    }

    /**
     * Create an IOSVirtualBackgroundProcessor on iOS 15+.
     * Returns null when [isSupported] is false.
     */
    actual fun create(context: Any?): VirtualBackgroundProcessor? {
        return if (isSupported()) IOSVirtualBackgroundProcessor() else null
    }
}
