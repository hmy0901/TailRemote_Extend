package com.hmy0901.tailremote.extend

import java.nio.ByteBuffer
import java.nio.ByteOrder
import kotlin.math.abs
import kotlin.math.hypot
import kotlin.math.roundToInt

/**
 * Pure Kotlin touch, gesture, S Pen, mouse, and keyboard input engine.
 * Mirrors shared/InputModes.h and emits exact TailRemote binary DataChannel opcodes (0x01–0x09, 0x18).
 */
class NativeInputController {

    enum class OpMode { DESKTOP_NATIVE, RDP_TOUCH, TEAMVIEWER_TOUCH }

    data class TouchPoint(val id: Int, val x: Float, val y: Float)

    data class Settings(
        var mode: OpMode = OpMode.RDP_TOUCH,
        var teamViewerSensitivity: Float = 1.15f,
        var teamViewerAccel: Boolean = true,
        var followCursor: Boolean = true,
        var panLock: Boolean = false,
        var longPressMs: Long = 350L,
        var doubleTapMs: Long = 280L,
        var tapSlopPx: Float = 12f,
        var scrollSpeed: Float = 1.5f
    )

    sealed class Action {
        data class Move(val displayId: String, val u: Double, val v: Double) : Action()
        data class ButtonDown(val displayId: String, val button: Int, val u: Double, val v: Double) : Action()
        data class ButtonUp(val displayId: String, val button: Int, val u: Double, val v: Double) : Action()
        data class ButtonUpNoWarp(val displayId: String, val button: Int) : Action()
        data class Wheel(val displayId: String, val u: Double, val v: Double, val dx: Float, val dy: Float) : Action()
        data class ZoomAt(val factor: Float, val anchorX: Float, val anchorY: Float) : Action()
        data class PanBy(val dx: Float, val dy: Float) : Action()
        data class FollowCursor(val cursorVx: Float, val cursorVy: Float) : Action()
    }

    object Wire {
        private fun normU16(norm: Double): Short {
            val clamped = if (norm.isFinite()) norm.coerceIn(0.0, 1.0) else 0.0
            return (clamped * 65535.0).roundToInt().coerceIn(0, 65535).toShort()
        }

        fun mouseMove(mods: Int, u: Double, v: Double, seq: Int): ByteArray =
            ByteBuffer.allocate(10).order(ByteOrder.LITTLE_ENDIAN)
                .put(0x01.toByte()).put(mods.toByte())
                .putShort(normU16(u)).putShort(normU16(v))
                .putInt(seq).array()

        fun mouseButton(down: Boolean, mods: Int, button: Int, u: Double, v: Double, seq: Int): ByteArray =
            ByteBuffer.allocate(11).order(ByteOrder.LITTLE_ENDIAN)
                .put((if (down) 0x02 else 0x03).toByte())
                .put(mods.toByte()).put(button.toByte())
                .putShort(normU16(u)).putShort(normU16(v))
                .putInt(seq).array()

        fun wheel(mods: Int, hasPos: Boolean, u: Double, v: Double, dx: Float, dy: Float): ByteArray =
            ByteBuffer.allocate(15).order(ByteOrder.LITTLE_ENDIAN)
                .put(0x04.toByte()).put(mods.toByte())
                .put((if (hasPos) 0x02 else 0x00).toByte())
                .putShort(normU16(u)).putShort(normU16(v))
                .putFloat(dx).putFloat(dy).array()

        fun key(down: Boolean, mods: Int, repeat: Boolean, domCode: String): ByteArray {
            val codeBytes = domCode.toByteArray(Charsets.UTF_8)
            val len = codeBytes.size.coerceAtMost(255)
            return ByteBuffer.allocate(4 + len).order(ByteOrder.LITTLE_ENDIAN)
                .put((if (down) 0x05 else 0x06).toByte())
                .put(mods.toByte()).put((if (repeat) 1 else 0).toByte())
                .put(len.toByte()).put(codeBytes, 0, len).array()
        }

        fun text(utf8: String): ByteArray {
            val bytes = utf8.toByteArray(Charsets.UTF_8)
            val len = bytes.size.coerceAtMost(65535)
            return ByteBuffer.allocate(3 + len).order(ByteOrder.LITTLE_ENDIAN)
                .put(0x07.toByte()).putShort(len.toShort()).put(bytes, 0, len).array()
        }

        fun buttonUpNoWarp(mods: Int, button: Int): ByteArray =
            byteArrayOf(0x09.toByte(), mods.toByte(), button.toByte())

        fun latencyPing(clientTsUs: Long): ByteArray =
            ByteBuffer.allocate(9).order(ByteOrder.LITTLE_ENDIAN)
                .put(0x18.toByte()).putLong(clientTsUs).array()
    }

    val settings = Settings()
    var cursorVx: Float = 0f
    var cursorVy: Float = 0f
    var cursorInitialized: Boolean = false

    private enum class GestureKind { NONE, SINGLE, TWO_FINGER, PAN }
    private enum class TwoFingerMode { UNDECIDED, PINCH, SCROLL }

    private val activePoints = mutableListOf<TouchPoint>()
    private var gestureKind = GestureKind.NONE
    private var twoMode = TwoFingerMode.UNDECIDED
    private var primaryDown = false
    private var movedPastSlop = false
    private var longPressFired = false
    var isDragging = false
        private set
    private var dragButton = 0
    var dragOriginDisplayId: String = ""
        private set

    private var downTimeMs = 0L
    private var downX = 0f
    private var downY = 0f
    private var lastX = 0f
    private var lastY = 0f
    private var lastTapMs = 0L
    private var lastTapX = 0f
    private var lastTapY = 0f

    private var twoPrevDist = 0f
    private var twoPrevMidX = 0f
    private var twoPrevMidY = 0f
    private var panPrevMidX = 0f
    private var panPrevMidY = 0f

    fun reset() {
        activePoints.clear()
        gestureKind = GestureKind.NONE
        twoMode = TwoFingerMode.UNDECIDED
        primaryDown = false
        movedPastSlop = false
        longPressFired = false
        isDragging = false
        dragButton = 0
        dragOriginDisplayId = ""
        lastTapMs = 0L
    }

    private fun ensureCursorInside(ws: WorkspaceLayoutEngine.WorkspaceLayout, vw: Float, vh: Float) {
        if (!cursorInitialized) {
            cursorVx = vw * 0.5f
            cursorVy = vh * 0.5f
            cursorInitialized = true
        }
        if (ws.tiles.isNotEmpty() && ws.workspaceWidth > 0f && ws.workspaceHeight > 0f) {
            val minX = ws.originX
            val minY = ws.originY
            val maxX = ws.originX + ws.workspaceWidth * ws.effectiveScale - 1f
            val maxY = ws.originY + ws.workspaceHeight * ws.effectiveScale - 1f
            if (maxX >= minX) cursorVx = cursorVx.coerceIn(minX, maxX)
            if (maxY >= minY) cursorVy = cursorVy.coerceIn(minY, maxY)
        }
    }

    fun onDown(
        ws: WorkspaceLayoutEngine.WorkspaceLayout,
        vw: Float,
        vh: Float,
        pt: TouchPoint,
        nowMs: Long
    ): List<Action> {
        val out = mutableListOf<Action>()
        ensureCursorInside(ws, vw, vh)
        upsertPoint(pt)

        when {
            activePoints.size == 1 -> {
                primaryDown = true
                downTimeMs = nowMs
                downX = pt.x; lastX = pt.x
                downY = pt.y; lastY = pt.y
                longPressFired = false
                movedPastSlop = false
                if (settings.panLock) {
                    gestureKind = GestureKind.PAN
                } else {
                    gestureKind = GestureKind.SINGLE
                    val withinDouble = lastTapMs > 0 && (nowMs - lastTapMs) <= settings.doubleTapMs
                    val nearLast = hypot(pt.x - lastTapX, pt.y - lastTapY) <= settings.tapSlopPx * 3f
                    if (settings.mode == OpMode.TEAMVIEWER_TOUCH && withinDouble && nearLast) {
                        val hit = WorkspaceLayoutEngine.viewportToDisplay(ws, cursorVx, cursorVy)
                        if (hit.found) {
                            isDragging = true
                            dragButton = 0
                            dragOriginDisplayId = hit.displayId
                            out.add(Action.ButtonDown(hit.displayId, 0, hit.u, hit.v))
                        }
                        lastTapMs = 0L
                    }
                }
            }
            activePoints.size == 2 -> {
                releaseDrag(out)
                gestureKind = GestureKind.TWO_FINGER
                twoPrevDist = hypot(activePoints[1].x - activePoints[0].x, activePoints[1].y - activePoints[0].y)
                twoPrevMidX = (activePoints[0].x + activePoints[1].x) * 0.5f
                twoPrevMidY = (activePoints[0].y + activePoints[1].y) * 0.5f
                twoMode = TwoFingerMode.UNDECIDED
            }
            else -> {
                releaseDrag(out)
                gestureKind = GestureKind.PAN
                panPrevMidX = activePoints.map { it.x }.average().toFloat()
                panPrevMidY = activePoints.map { it.y }.average().toFloat()
            }
        }
        return out
    }

    fun onMove(
        ws: WorkspaceLayoutEngine.WorkspaceLayout,
        vw: Float,
        vh: Float,
        points: List<TouchPoint>
    ): List<Action> {
        val out = mutableListOf<Action>()
        ensureCursorInside(ws, vw, vh)
        val prevX = lastX
        val prevY = lastY
        points.forEach { upsertPoint(it) }
        val primary = activePoints.firstOrNull() ?: return out

        when (gestureKind) {
            GestureKind.PAN -> {
                if (activePoints.size == 1 && settings.panLock) {
                    out.add(Action.PanBy(primary.x - prevX, primary.y - prevY))
                    lastX = primary.x; lastY = primary.y
                } else if (activePoints.size >= 3) {
                    val mx = activePoints.map { it.x }.average().toFloat()
                    val my = activePoints.map { it.y }.average().toFloat()
                    out.add(Action.PanBy(mx - panPrevMidX, my - panPrevMidY))
                    panPrevMidX = mx; panPrevMidY = my
                }
            }
            GestureKind.TWO_FINGER -> {
                if (activePoints.size < 2) return out
                val p0 = activePoints[0]
                val p1 = activePoints[1]
                val dist = hypot(p1.x - p0.x, p1.y - p0.y)
                val midX = (p0.x + p1.x) * 0.5f
                val midY = (p0.y + p1.y) * 0.5f
                val dDist = dist - twoPrevDist
                val dMidX = midX - twoPrevMidX
                val dMidY = midY - twoPrevMidY

                if (twoMode == TwoFingerMode.UNDECIDED) {
                    if (abs(dDist) > 10f && twoPrevDist > 1f) {
                        twoMode = TwoFingerMode.PINCH
                    } else if (hypot(dMidX, dMidY) > 8f) {
                        twoMode = TwoFingerMode.SCROLL
                    }
                }
                if (twoMode == TwoFingerMode.PINCH && twoPrevDist > 1f && dist > 1f) {
                    val factor = (dist / twoPrevDist).coerceIn(0.5f, 2.0f)
                    out.add(Action.ZoomAt(factor, midX, midY))
                } else if (twoMode == TwoFingerMode.SCROLL) {
                    val hit = if (settings.mode == OpMode.TEAMVIEWER_TOUCH) {
                        WorkspaceLayoutEngine.viewportToDisplay(ws, cursorVx, cursorVy)
                    } else {
                        WorkspaceLayoutEngine.viewportToDisplay(ws, midX, midY)
                    }
                    out.add(Action.Wheel(hit.displayId, hit.u, hit.v, -dMidX * settings.scrollSpeed, -dMidY * settings.scrollSpeed))
                }
                twoPrevDist = dist
                twoPrevMidX = midX
                twoPrevMidY = midY
            }
            GestureKind.SINGLE -> {
                if (!primaryDown) return out
                val dx = primary.x - lastX
                val dy = primary.y - lastY
                lastX = primary.x; lastY = primary.y
                val totalDist = hypot(primary.x - downX, primary.y - downY)
                if (!movedPastSlop && totalDist > settings.tapSlopPx) {
                    movedPastSlop = true
                    if (settings.mode == OpMode.RDP_TOUCH && !longPressFired && !isDragging) {
                        val startHit = WorkspaceLayoutEngine.viewportToDisplay(ws, downX, downY)
                        if (startHit.found) {
                            isDragging = true
                            dragButton = 0
                            dragOriginDisplayId = startHit.displayId
                            out.add(Action.ButtonDown(startHit.displayId, 0, startHit.u, startHit.v))
                        }
                    }
                }
                if (settings.mode == OpMode.RDP_TOUCH) {
                    val hit = WorkspaceLayoutEngine.viewportToDisplay(ws, primary.x, primary.y)
                    if (hit.found) {
                        cursorVx = primary.x
                        cursorVy = primary.y
                        out.add(Action.Move(hit.displayId, hit.u, hit.v))
                    }
                } else if (settings.mode == OpMode.TEAMVIEWER_TOUCH) {
                    val rawDist = hypot(dx, dy)
                    var gain = settings.teamViewerSensitivity.coerceIn(0.3f, 3.0f)
                    if (settings.teamViewerAccel) {
                        gain *= (1.0f + rawDist * 0.03f).coerceIn(1.0f, 2.2f)
                    }
                    cursorVx += dx * gain
                    cursorVy += dy * gain
                    ensureCursorInside(ws, vw, vh)
                    val hit = WorkspaceLayoutEngine.viewportToDisplay(ws, cursorVx, cursorVy)
                    if (hit.found) {
                        out.add(Action.Move(hit.displayId, hit.u, hit.v))
                        if (settings.followCursor) {
                            out.add(Action.FollowCursor(cursorVx, cursorVy))
                        }
                    }
                }
            }
            GestureKind.NONE -> Unit
        }
        return out
    }

    fun tickTimers(ws: WorkspaceLayoutEngine.WorkspaceLayout, nowMs: Long): List<Action> {
        val out = mutableListOf<Action>()
        if (gestureKind == GestureKind.SINGLE && primaryDown && !movedPastSlop && !longPressFired && !isDragging) {
            if (nowMs >= downTimeMs && (nowMs - downTimeMs) >= settings.longPressMs) {
                longPressFired = true
                val tx = if (settings.mode == OpMode.TEAMVIEWER_TOUCH) cursorVx else downX
                val ty = if (settings.mode == OpMode.TEAMVIEWER_TOUCH) cursorVy else downY
                val hit = WorkspaceLayoutEngine.viewportToDisplay(ws, tx, ty)
                if (hit.found) {
                    out.add(Action.ButtonDown(hit.displayId, 2, hit.u, hit.v))
                    out.add(Action.ButtonUp(hit.displayId, 2, hit.u, hit.v))
                }
            }
        }
        return out
    }

    fun onUp(ws: WorkspaceLayoutEngine.WorkspaceLayout, pt: TouchPoint, nowMs: Long): List<Action> {
        val out = mutableListOf<Action>()
        activePoints.removeAll { it.id == pt.id }
        if (gestureKind == GestureKind.SINGLE) {
            val tx = if (settings.mode == OpMode.TEAMVIEWER_TOUCH) cursorVx else pt.x
            val ty = if (settings.mode == OpMode.TEAMVIEWER_TOUCH) cursorVy else pt.y
            val hit = WorkspaceLayoutEngine.viewportToDisplay(ws, tx, ty)
            if (isDragging) {
                if (hit.found && dragOriginDisplayId.isNotEmpty() && hit.displayId != dragOriginDisplayId) {
                    out.add(Action.ButtonUpNoWarp(dragOriginDisplayId, dragButton))
                } else {
                    val target = if (hit.found) hit.displayId else dragOriginDisplayId
                    out.add(Action.ButtonUp(target, dragButton, hit.u, hit.v))
                }
                isDragging = false
                dragOriginDisplayId = ""
            } else if (!movedPastSlop && !longPressFired && hit.found) {
                if (settings.mode == OpMode.RDP_TOUCH) {
                    cursorVx = tx; cursorVy = ty
                }
                out.add(Action.Move(hit.displayId, hit.u, hit.v))
                out.add(Action.ButtonDown(hit.displayId, 0, hit.u, hit.v))
                out.add(Action.ButtonUp(hit.displayId, 0, hit.u, hit.v))
                lastTapMs = nowMs
                lastTapX = pt.x
                lastTapY = pt.y
            }
            primaryDown = false
            gestureKind = GestureKind.NONE
        } else if (activePoints.isEmpty()) {
            gestureKind = GestureKind.NONE
            primaryDown = false
            twoMode = TwoFingerMode.UNDECIDED
        }
        return out
    }

    fun releaseAll(): List<Action> {
        val out = mutableListOf<Action>()
        releaseDrag(out)
        reset()
        return out
    }

    private fun releaseDrag(out: MutableList<Action>) {
        if (isDragging) {
            out.add(Action.ButtonUpNoWarp(dragOriginDisplayId, dragButton))
            isDragging = false
            dragOriginDisplayId = ""
        }
    }

    private fun upsertPoint(pt: TouchPoint) {
        val idx = activePoints.indexOfFirst { it.id == pt.id }
        if (idx >= 0) activePoints[idx] = pt else activePoints.add(pt)
    }
}
