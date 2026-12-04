package com.mediasfu.sdk.producer_client

import com.mediasfu.sdk.methods.utils.producer.ProducerOptionsType

/** Camera policy only; screen sharing and audio retain their own encoding presets. */
internal fun cameraSimulcastOff(eventType: String?, capacity: Int?, simulcastOff: Boolean): Boolean =
    simulcastOff || eventType?.lowercase() == "chat" || capacity == 2

internal fun applyCameraEncodingPolicy(
    producerOptions: ProducerOptionsType,
    singleEncoding: Boolean,
): ProducerOptionsType {
    if (!singleEncoding || producerOptions.encodings.isEmpty()) return producerOptions
    val full = producerOptions.encodings.withIndex().minWithOrNull(
        compareBy<IndexedValue<com.mediasfu.sdk.webrtc.RtpEncodingParameters>> {
            it.value.scaleResolutionDownBy ?: 1.0
        }.thenByDescending { it.index }
    )!!.value
    return producerOptions.copy(encodings = listOf(full.copy(
        rid = null,
        scaleResolutionDownBy = 1.0,
        scalabilityMode = full.scalabilityMode?.let { "L1T3" },
    )))
}

/** Video quality tiers in the server's spelling, lowest to highest. The server accepts exactly these strings. */
val VIDEO_QUALITY_ORDER: List<String> = listOf("QnHD", "sd", "hd", "fhd", "qhd")

/**
 * The server spelling of a quality tier given in any case ("qnhd" -> "QnHD", "HD" -> "hd"), or null for an unknown
 * value. Match tiers in any case, but always send these exact strings: the server refuses "qnhd".
 */
fun normalizeVideoQuality(value: String?): String? {
    val lower = value?.trim()?.lowercase() ?: return null
    return VIDEO_QUALITY_ORDER.firstOrNull { it.lowercase() == lower }
}

/** Position of a tier in [VIDEO_QUALITY_ORDER] (any case), or -1 when unknown. */
fun videoQualityRank(value: String?): Int = normalizeVideoQuality(value)?.let { VIDEO_QUALITY_ORDER.indexOf(it) } ?: -1

/**
 * Camera bitrate per room tier. Factors scale the base vParams/hParams ladder (SD = 1) and match the media server's
 * tables (DSFU2/mediasoup/incomingBitrateCap.cjs), which cap what a sender may use. The ladder is MediaSFU's to set,
 * so apps cannot change it.
 */
private val CAMERA_BITRATE_FACTORS = mapOf(
    "QnHD" to 0.125, "sd" to 0.5625, "hd" to 2.25, "fhd" to 4.5, "qhd" to 10.0,
)

/** Factor applied to the base camera ladder; tiers match in any case and unknown tiers scale like SD. */
internal fun cameraBitrateFactor(targetResolution: String?): Double =
    CAMERA_BITRATE_FACTORS[normalizeVideoQuality(targetResolution)] ?: CAMERA_BITRATE_FACTORS.getValue("sd")

/** Scales the camera ladder for the room tier. The start bitrate shrinks with the ladder and never grows. */
internal fun updateEncodingBitrates(producerOptions: ProducerOptionsType, targetResolution: String): ProducerOptionsType {
    val factor = cameraBitrateFactor(targetResolution)
    val scaled = producerOptions.copy(encodings = producerOptions.encodings.map { encoding ->
        encoding.copy(
            maxBitrate = encoding.maxBitrate?.let { (it * factor).toInt() },
            minBitrate = encoding.minBitrate?.let { (it * factor).toInt() },
        )
    })
    val codecOptions = producerOptions.codecOptions
    if (factor >= 1.0 || codecOptions == null) return scaled
    return scaled.copy(codecOptions = codecOptions.copy(
        videoGoogleStartBitrate = (codecOptions.videoGoogleStartBitrate * factor).toInt(),
    ))
}
