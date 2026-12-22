package com.hmy0901.tailremote.extend

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.abs

class NativeInputControllerTest {

    private val dual = listOf(
        WorkspaceLayoutEngine.DisplayInfo("d1", "Primary", 0, 0, 1920, 1080, primary = true),
        WorkspaceLayoutEngine.DisplayInfo("d2", "Extended", 1920, 0, 1920, 1080, isVirtual = true, ownedByExtend = true)
    )
    private val ws = WorkspaceLayoutEngine.computeLayout(
        dual, WorkspaceLayoutEngine.ViewMode.ALL, WorkspaceLayoutEngine.Arrangement.HORIZONTAL,
        1920f, 1080f, WorkspaceLayoutEngine.ZoomMode.FIT, 1f, 0f, 0f
    )

    @Test
    fun rdpTapLongPressAndCrossDisplayDrag() {
        val ctrl = NativeInputController()
        ctrl.settings.mode = NativeInputController.OpMode.RDP_TOUCH
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(1, 480f, 540f), 100L)
        val tap = ctrl.onUp(ws, NativeInputController.TouchPoint(1, 480f, 540f), 150L)
        assertEquals(3, tap.size)
        assertTrue(tap[0] is NativeInputController.Action.Move)
        assertTrue(tap[1] is NativeInputController.Action.ButtonDown && (tap[1] as NativeInputController.Action.ButtonDown).button == 0)

        // Long press RMB
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(1, 1440f, 540f), 200L)
        val rmb = ctrl.tickTimers(ws, 600L)
        assertEquals(2, rmb.size)
        assertEquals("d2", (rmb[0] as NativeInputController.Action.ButtonDown).displayId)
        assertEquals(2, (rmb[0] as NativeInputController.Action.ButtonDown).button)
        assertTrue(ctrl.onUp(ws, NativeInputController.TouchPoint(1, 1440f, 540f), 650L).isEmpty())

        // Cross-display drag emits ButtonUpNoWarp on d1
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(1, 500f, 540f), 1000L)
        ctrl.onMove(ws, 1920f, 1080f, listOf(NativeInputController.TouchPoint(1, 1400f, 540f)))
        val up = ctrl.onUp(ws, NativeInputController.TouchPoint(1, 1400f, 540f), 1100L)
        assertEquals(1, up.size)
        assertTrue(up[0] is NativeInputController.Action.ButtonUpNoWarp)
        assertEquals("d1", (up[0] as NativeInputController.Action.ButtonUpNoWarp).displayId)
    }

    @Test
    fun teamViewerRelativeNeverJumpsOnRetouch() {
        val ctrl = NativeInputController()
        ctrl.settings.mode = NativeInputController.OpMode.TEAMVIEWER_TOUCH
        ctrl.settings.teamViewerSensitivity = 1.0f
        ctrl.settings.teamViewerAccel = false
        ctrl.cursorVx = 480f
        ctrl.cursorVy = 540f
        ctrl.cursorInitialized = true

        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(1, 100f, 200f), 100L)
        ctrl.onMove(ws, 1920f, 1080f, listOf(NativeInputController.TouchPoint(1, 150f, 200f)))
        assertTrue(abs(ctrl.cursorVx - 530f) < 0.5f)
        ctrl.onUp(ws, NativeInputController.TouchPoint(1, 150f, 200f), 150L)

        // Re-touch on opposite side of screen -> cursor must NOT jump
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(1, 1600f, 400f), 400L)
        assertTrue(abs(ctrl.cursorVx - 530f) < 0.5f)
        val click = ctrl.onUp(ws, NativeInputController.TouchPoint(1, 1600f, 400f), 440L)
        assertEquals("d1", (click[0] as NativeInputController.Action.Move).displayId)
    }

    @Test
    fun multiTouchPinchAndPan() {
        val ctrl = NativeInputController()
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(1, 500f, 500f), 100L)
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(2, 600f, 500f), 110L)
        val pinch = ctrl.onMove(ws, 1920f, 1080f, listOf(NativeInputController.TouchPoint(2, 700f, 500f)))
        assertTrue(pinch.any { it is NativeInputController.Action.ZoomAt && it.factor > 1.5f })

        ctrl.reset()
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(1, 400f, 500f), 200L)
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(2, 500f, 500f), 205L)
        ctrl.onDown(ws, 1920f, 1080f, NativeInputController.TouchPoint(3, 600f, 500f), 210L)
        val pan = ctrl.onMove(ws, 1920f, 1080f, listOf(NativeInputController.TouchPoint(1, 430f, 500f)))
        assertTrue(pan.any { it is NativeInputController.Action.PanBy && it.dx > 0f })
    }

    @Test
    fun wireEncodersMatchProtocol() {
        assertEquals(10, NativeInputController.Wire.mouseMove(0, 0.5, 0.5, 1).size)
        assertEquals(0x01, NativeInputController.Wire.mouseMove(0, 0.5, 0.5, 1)[0].toInt() and 0xFF)
        assertEquals(0x09, NativeInputController.Wire.buttonUpNoWarp(0, 0)[0].toInt() and 0xFF)
        assertEquals(9, NativeInputController.Wire.latencyPing(1234L).size)
    }
}
