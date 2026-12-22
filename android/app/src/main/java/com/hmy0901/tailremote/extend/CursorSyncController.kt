package com.hmy0901.tailremote.extend

import java.nio.ByteBuffer
import java.nio.ByteOrder

/**
 * Decodes video-FPS-independent cursor sync packets (0x10, 0x11, 0x17) and latency pong (0x18)
 * from Windows Host DataChannels.
 */
class CursorSyncController {

    companion object {
        const val OP_CURSOR_EMBEDDED = 0x10
        const val OP_CURSOR_SHAPE = 0x11
        const val OP_CURSOR_STATE = 0x17
        const val OP_LATENCY_PING = 0x18

        const val FLAG_VISIBLE = 0x01
        const val FLAG_INSIDE_DISPLAY = 0x02
        const val FLAG_EMBEDDED = 0x04
        const val FLAG_HAS_HOTSPOT = 0x08
    }

    data class Snapshot(
        val valid: Boolean = false,
        val displayId: String = "",
        val visible: Boolean = false,
        val insideDisplay: Boolean = false,
        val embeddedInVideo: Boolean = false,
        val u: Double = 0.0,
        val v: Double = 0.0,
        val hotX: Int = 0,
        val hotY: Int = 0,
        val shape: String = "default",
        val seq: Int = 0
    )

    @Volatile
    var snapshot: Snapshot = Snapshot()
        private set

    var onLatencyPong: ((displayId: String, clientTsUs: Long, hostTsUs: Long) -> Unit)? = null

    fun onBinaryMessage(displayId: String, data: ByteArray) {
        if (data.isEmpty()) return
        val op = data[0].toInt() and 0xFF
        when (op) {
            OP_CURSOR_STATE -> {
                if (data.size < 12) return
                val flags = data[1].toInt() and 0xFF
                val bb = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
                val xU16 = bb.getShort(2).toInt() and 0xFFFF
                val yU16 = bb.getShort(4).toInt() and 0xFFFF
                val hotX = bb.getShort(6).toInt() and 0xFFFF
                val hotY = bb.getShort(8).toInt() and 0xFFFF
                val seq = bb.getShort(10).toInt() and 0xFFFF
                val inside = (flags and FLAG_INSIDE_DISPLAY) != 0
                val cur = snapshot
                if (inside || cur.displayId == displayId || !cur.valid) {
                    snapshot = cur.copy(
                        valid = true,
                        displayId = displayId,
                        visible = (flags and FLAG_VISIBLE) != 0,
                        insideDisplay = inside,
                        embeddedInVideo = (flags and FLAG_EMBEDDED) != 0,
                        u = xU16 / 65535.0,
                        v = yU16 / 65535.0,
                        hotX = if ((flags and FLAG_HAS_HOTSPOT) != 0) hotX else 0,
                        hotY = if ((flags and FLAG_HAS_HOTSPOT) != 0) hotY else 0,
                        seq = seq
                    )
                }
            }
            OP_CURSOR_EMBEDDED -> {
                if (data.size < 2) return
                val cur = snapshot
                if (cur.displayId == displayId) {
                    snapshot = cur.copy(embeddedInVideo = data[1].toInt() != 0)
                }
            }
            OP_CURSOR_SHAPE -> {
                if (data.size < 2) return
                val sLen = (data[1].toInt() and 0xFF).coerceAtMost(data.size - 2)
                val shape = String(data, 2, sLen, Charsets.UTF_8)
                val cur = snapshot
                if (cur.displayId == displayId || !cur.valid) {
                    snapshot = cur.copy(shape = shape)
                }
            }
            OP_LATENCY_PING -> {
                if (data.size < 17) return
                val bb = ByteBuffer.wrap(data).order(ByteOrder.LITTLE_ENDIAN)
                val clientTsUs = bb.getLong(1)
                val hostTsUs = bb.getLong(9)
                onLatencyPong?.invoke(displayId, clientTsUs, hostTsUs)
            }
        }
    }

    fun reset() {
        snapshot = Snapshot()
    }
}
