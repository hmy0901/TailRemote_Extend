package com.hmy0901.tailremote.extend

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import java.nio.ByteBuffer
import java.nio.ByteOrder

class CursorSyncControllerTest {

    @Test
    fun decodesCursorStateShapeEmbeddedAndLatencyPong() {
        val ctrl = CursorSyncController()
        val pkt = ByteBuffer.allocate(12).order(ByteOrder.LITTLE_ENDIAN)
            .put(0x17.toByte())
            .put((0x01 or 0x02 or 0x08).toByte())
            .putShort(32768.toShort())
            .putShort(16384.toShort())
            .putShort(4.toShort())
            .putShort(8.toShort())
            .putShort(9.toShort())
            .array()
        ctrl.onBinaryMessage("d1", pkt)
        assertTrue(ctrl.snapshot.valid && ctrl.snapshot.visible && ctrl.snapshot.insideDisplay)
        assertEquals("d1", ctrl.snapshot.displayId)
        assertEquals(4, ctrl.snapshot.hotX)
        assertEquals(8, ctrl.snapshot.hotY)

        val shapeName = "text".toByteArray()
        ctrl.onBinaryMessage("d1", byteArrayOf(0x11.toByte(), shapeName.size.toByte()) + shapeName)
        assertEquals("text", ctrl.snapshot.shape)

        ctrl.onBinaryMessage("d1", byteArrayOf(0x10.toByte(), 1.toByte()))
        assertTrue(ctrl.snapshot.embeddedInVideo)

        var gotClient = 0L
        var gotHost = 0L
        ctrl.onLatencyPong = { _, ct, ht -> gotClient = ct; gotHost = ht }
        val pong = ByteBuffer.allocate(17).order(ByteOrder.LITTLE_ENDIAN)
            .put(0x18.toByte()).putLong(111222L).putLong(333444L).array()
        ctrl.onBinaryMessage("d1", pong)
        assertEquals(111222L, gotClient)
        assertEquals(333444L, gotHost)
    }
}
