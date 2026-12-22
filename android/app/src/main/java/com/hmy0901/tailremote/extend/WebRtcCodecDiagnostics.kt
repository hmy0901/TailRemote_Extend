package com.hmy0901.tailremote.extend

import android.media.MediaCodecList
import android.os.Build

/**
 * Inspects device hardware video decoder capabilities (H.264 & HEVC/H.265)
 * for multi-stream WebRTC diagnostics (e.g., Galaxy Tab S9 / S25 Ultra).
 */
object WebRtcCodecDiagnostics {

    data class CodecSupportSummary(
        val h264HardwareDecoders: Int,
        val hevcHardwareDecoders: Int,
        val maxConcurrentH264: Int,
        val maxConcurrentHevc: Int,
        val dual1080p60LikelyHardware: Boolean
    )

    fun inspect(): CodecSupportSummary {
        val list = MediaCodecList(MediaCodecList.REGULAR_CODECS)
        var h264Hw = 0
        var hevcHw = 0
        var maxH264 = 0
        var maxHevc = 0

        for (info in list.codecInfos) {
            if (info.isEncoder) continue
            val isHw = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                info.isHardwareAccelerated
            } else {
                !info.name.startsWith("OMX.google.", ignoreCase = true) &&
                    !info.name.startsWith("c2.android.", ignoreCase = true)
            }
            if (!isHw) continue

            for (type in info.supportedTypes) {
                val caps = try {
                    info.getCapabilitiesForType(type)
                } catch (_: Exception) {
                    null
                }
                val instances = caps?.maxSupportedInstances ?: 1
                if (type.equals("video/avc", ignoreCase = true)) {
                    h264Hw++
                    maxH264 = maxOf(maxH264, instances)
                } else if (type.equals("video/hevc", ignoreCase = true)) {
                    hevcHw++
                    maxHevc = maxOf(maxHevc, instances)
                }
            }
        }
        return CodecSupportSummary(
            h264HardwareDecoders = h264Hw,
            hevcHardwareDecoders = hevcHw,
            maxConcurrentH264 = maxH264,
            maxConcurrentHevc = maxHevc,
            dual1080p60LikelyHardware = maxH264 >= 2 || maxHevc >= 2
        )
    }

    fun formatReport(): String {
        val s = inspect()
        return buildString {
            appendLine("H.264 HW Decoders: ${s.h264HardwareDecoders} (max instances: ${s.maxConcurrentH264})")
            appendLine("HEVC HW Decoders: ${s.hevcHardwareDecoders} (max instances: ${s.maxConcurrentHevc})")
            appendLine("Dual 1080p60 HW decode ready: ${if (s.dual1080p60LikelyHardware) "Yes" else "Fallback to H.264/SW may occur"}")
            append("Note: If multi-stream 4K60 exceeds WebView MediaCodec limits, native SurfaceView MediaCodec decoding is planned for a future release.")
        }
    }
}
