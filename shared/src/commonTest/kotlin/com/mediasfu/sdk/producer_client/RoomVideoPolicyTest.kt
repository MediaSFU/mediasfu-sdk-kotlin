package com.mediasfu.sdk.producer_client

import com.mediasfu.sdk.methods.utils.producer.ProducerOptionsType
import com.mediasfu.sdk.methods.utils.producer.ProducerCodecOptions
import com.mediasfu.sdk.methods.utils.producer.HParams
import com.mediasfu.sdk.methods.utils.producer.VParams
import com.mediasfu.sdk.webrtc.RtpEncodingParameters
import kotlin.test.Test
import kotlin.test.assertEquals
import kotlin.test.assertFalse
import kotlin.test.assertNull
import kotlin.test.assertSame
import kotlin.test.assertTrue

class RoomVideoPolicyTest {
    private fun preset() = ProducerOptionsType(
        encodings = listOf(
            RtpEncodingParameters(rid = "low", maxBitrate = 200_000, scaleResolutionDownBy = 4.0),
            RtpEncodingParameters(rid = "mid", maxBitrate = 400_000, scaleResolutionDownBy = 2.0),
            RtpEncodingParameters(rid = "high", maxBitrate = 800_000, minBitrate = 160_000,
                maxFramerate = 24.0, active = false, scalabilityMode = "L3T3"),
        ),
        codecOptions = ProducerCodecOptions(videoGoogleStartBitrate = 320),
    )

    @Test fun roomSizeAndExplicitPolicy() {
        assertTrue(cameraSimulcastOff("chat", null, false))
        assertTrue(cameraSimulcastOff("conference", 2, false))
        assertTrue(cameraSimulcastOff("conference", 6, true))
        assertFalse(cameraSimulcastOff("conference", 6, false))
        assertFalse(cameraSimulcastOff("conference", null, false))
    }

    @Test fun fullResolutionEncodingRetainsLimitsAndPreset() {
        val original = preset()
        val scaled = updateEncodingBitrates(original, "hd")
        val single = applyCameraEncodingPolicy(scaled, true)
        val full = single.encodings.single()
        assertEquals(1_800_000, full.maxBitrate)
        assertEquals(360_000, full.minBitrate)
        assertEquals(24.0, full.maxFramerate)
        assertFalse(full.active)
        assertNull(full.rid)
        assertEquals(1.0, full.scaleResolutionDownBy)
        assertEquals("L1T3", full.scalabilityMode)
        assertSame(scaled.codecOptions, single.codecOptions)
        assertEquals(3, original.encodings.size)
        assertEquals(800_000, original.encodings.last().maxBitrate)
        assertEquals(3, applyCameraEncodingPolicy(scaled, false).encodings.size)
    }

    @Test fun customPresetDoesNotNeedFullResolutionLayerLast() {
        val original = preset()
        val custom = original.copy(encodings = original.encodings.reversed())
        val single = applyCameraEncodingPolicy(custom, true)
        assertEquals(800_000, single.encodings.single().maxBitrate)
        assertEquals(3, custom.encodings.size)
    }

    @Test fun resolutionScalingPreservesOtherProducerOptions() {
        val original = preset()
        original["customSetting"] = "preserved"
        for ((resolution, factor) in listOf("sd" to 0.5625, "hd" to 2.25, "fhd" to 4.5, "qhd" to 10.0, "QnHD" to 0.125)) {
            val scaled = updateEncodingBitrates(original, resolution)
            assertEquals((800_000 * factor).toInt(), scaled.encodings.last().maxBitrate)
            assertFalse(scaled.encodings.last().active)
            assertEquals("preserved", scaled["customSetting"])
        }
    }

    // The camera ladder is MediaSFU's (one lean table, no app option). Top layers match the media server tables
    // (DSFU2/mediasoup/incomingBitrateCap.cjs): participant 800k / host 960k base.
    @Test fun topLayersPerTier() {
        val tops = mapOf("QnHD" to (100_000 to 120_000), "sd" to (450_000 to 540_000), "hd" to (1_800_000 to 2_160_000),
            "fhd" to (3_600_000 to 4_320_000), "qhd" to (8_000_000 to 9_600_000))
        for ((resolution, top) in tops) {
            val guest = updateEncodingBitrates(VParams.getVideoParams(), resolution)
            val host = updateEncodingBitrates(HParams.getH264Params(), resolution)
            assertEquals(top.first, guest.encodings.last().maxBitrate, "$resolution guest")
            assertEquals(top.second, host.encodings.last().maxBitrate, "$resolution host")
            val factor = cameraBitrateFactor(resolution)
            assertEquals((200_000 * factor).toInt(), guest.encodings.first().maxBitrate)
            assertEquals(top.first, applyCameraEncodingPolicy(guest, true).encodings.single().maxBitrate)
        }
    }

    @Test fun tiersMatchInAnyCaseAndUnknownTiersScaleLikeSd() {
        assertEquals(cameraBitrateFactor("QnHD"), cameraBitrateFactor("qnhd"))
        assertEquals(cameraBitrateFactor("hd"), cameraBitrateFactor("HD"))
        assertEquals(cameraBitrateFactor("sd"), cameraBitrateFactor("unknown"))
        assertEquals(cameraBitrateFactor("sd"), cameraBitrateFactor(null))
        assertEquals(100_000, updateEncodingBitrates(VParams.getVideoParams(), "qnhd").encodings.last().maxBitrate)
    }

    @Test fun normalizeVideoQualityGivesTheServerSpelling() {
        assertEquals("QnHD", normalizeVideoQuality("qnhd"))
        assertEquals("QnHD", normalizeVideoQuality(" QNHD "))
        assertEquals("hd", normalizeVideoQuality("HD"))
        assertEquals("fhd", normalizeVideoQuality("fhd"))
        assertNull(normalizeVideoQuality("4k"))
        assertNull(normalizeVideoQuality(null))
        assertEquals(0, videoQualityRank("qnhd"))
        assertEquals(4, videoQualityRank("QHD"))
        assertEquals(-1, videoQualityRank("8k"))
    }

    @Test fun startBitrateShrinksWithTheLadderAndNeverGrows() {
        fun start(resolution: String) = updateEncodingBitrates(preset(), resolution).codecOptions!!.videoGoogleStartBitrate
        assertEquals(180, start("sd"))
        assertEquals(40, start("QnHD"))
        assertEquals(320, start("hd"))
        assertEquals(320, start("qhd"))
        assertEquals(320, preset().codecOptions!!.videoGoogleStartBitrate)
    }
}
