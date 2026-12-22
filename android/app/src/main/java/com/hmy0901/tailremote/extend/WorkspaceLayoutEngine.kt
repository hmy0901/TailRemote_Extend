package com.hmy0901.tailremote.extend

import kotlin.math.max
import kotlin.math.min

/**
 * Pure Kotlin multi-display workspace layout & viewport transform engine.
 * Mirrors shared/WorkspaceLayout.h for consistent behavior across Windows & Android native clients.
 */
object WorkspaceLayoutEngine {

    const val MIN_ZOOM = 0.25f
    const val MAX_ZOOM = 4.0f

    enum class ViewMode { PRIMARY, EXTENDED, SINGLE, ALL }
    enum class Arrangement { HORIZONTAL, VERTICAL, ACTUAL, CUSTOM }
    enum class ZoomMode { FIT, ACTUAL_1TO1, FREE }

    data class DisplayInfo(
        val id: String,
        val name: String,
        val x: Int = 0,
        val y: Int = 0,
        val pixelWidth: Int = 1920,
        val pixelHeight: Int = 1080,
        val logicalWidth: Int = 1920,
        val logicalHeight: Int = 1080,
        val dpi: Int = 96,
        val rotation: Int = 0,
        val refreshRate: Int = 60,
        val primary: Boolean = false,
        val isVirtual: Boolean = false,
        val ownedByExtend: Boolean = false
    )

    data class RectF(val x: Float, val y: Float, val w: Float, val h: Float) {
        val right: Float get() = x + w
        val bottom: Float get() = y + h
        fun contains(px: Float, py: Float): Boolean =
            px >= x && px < (x + w) && py >= y && py < (y + h)
    }

    data class TileLayout(
        val displayIndex: Int,
        val displayId: String,
        val name: String,
        val rotation: Int,
        val primary: Boolean,
        val isVirtual: Boolean,
        val sourceWidth: Int,
        val sourceHeight: Int,
        val workspaceRect: RectF,
        val viewportRect: RectF
    )

    data class WorkspaceLayout(
        val workspaceWidth: Float = 0f,
        val workspaceHeight: Float = 0f,
        val baseScale: Float = 1f,
        val effectiveScale: Float = 1f,
        val originX: Float = 0f,
        val originY: Float = 0f,
        val panX: Float = 0f,
        val panY: Float = 0f,
        val tiles: List<TileLayout> = emptyList()
    )

    data class DisplayHit(
        val found: Boolean,
        val displayIndex: Int = -1,
        val displayId: String = "",
        val u: Double = 0.0,
        val v: Double = 0.0
    )

    data class PointF(val valid: Boolean, val x: Float = 0f, val y: Float = 0f)

    data class ZoomResult(val zoom: Float, val panX: Float, val panY: Float)

    fun normalizeRotation(deg: Int): Int {
        var r = deg % 360
        if (r < 0) r += 360
        return when {
            r in 45..134 -> 90
            r in 135..224 -> 180
            r in 225..314 -> 270
            else -> 0
        }
    }

    fun effectiveDimensions(d: DisplayInfo): Pair<Int, Int> {
        val pw = max(1, d.pixelWidth)
        val ph = max(1, d.pixelHeight)
        return when (normalizeRotation(d.rotation)) {
            90, 270 -> ph to pw
            else -> pw to ph
        }
    }

    fun clampZoom(z: Float): Float = if (z.isFinite()) z.coerceIn(MIN_ZOOM, MAX_ZOOM) else 1.0f

    fun tileToSourceUv(rotation: Int, tuIn: Double, tvIn: Double): Pair<Double, Double> {
        val tu = tuIn.coerceIn(0.0, 1.0)
        val tv = tvIn.coerceIn(0.0, 1.0)
        return when (normalizeRotation(rotation)) {
            90 -> tv to (1.0 - tu)
            180 -> (1.0 - tu) to (1.0 - tv)
            270 -> (1.0 - tv) to tu
            else -> tu to tv
        }
    }

    fun sourceToTileUv(rotation: Int, uIn: Double, vIn: Double): Pair<Double, Double> {
        val u = uIn.coerceIn(0.0, 1.0)
        val v = vIn.coerceIn(0.0, 1.0)
        return when (normalizeRotation(rotation)) {
            90 -> (1.0 - v) to u
            180 -> (1.0 - u) to (1.0 - v)
            270 -> v to (1.0 - u)
            else -> u to v
        }
    }

    fun selectVisibleIndices(
        displays: List<DisplayInfo>,
        mode: ViewMode,
        singleDisplayId: String = ""
    ): List<Int> {
        if (displays.isEmpty()) return emptyList()
        when (mode) {
            ViewMode.ALL -> return displays.indices.toList()
            ViewMode.SINGLE -> {
                if (singleDisplayId.isNotEmpty()) {
                    val idx = displays.indexOfFirst { it.id == singleDisplayId }
                    if (idx >= 0) return listOf(idx)
                }
            }
            ViewMode.EXTENDED -> {
                val owned = displays.indexOfFirst { it.isVirtual && it.ownedByExtend }
                if (owned >= 0) return listOf(owned)
                val virt = displays.indexOfFirst { it.isVirtual }
                if (virt >= 0) return listOf(virt)
                val nonPri = displays.indexOfFirst { !it.primary }
                if (nonPri >= 0) return listOf(nonPri)
            }
            ViewMode.PRIMARY -> Unit
        }
        val pri = displays.indexOfFirst { it.primary }
        return listOf(if (pri >= 0) pri else 0)
    }

    fun computeLayout(
        displays: List<DisplayInfo>,
        mode: ViewMode,
        arrangement: Arrangement,
        viewportW: Float,
        viewportH: Float,
        zoomMode: ZoomMode,
        zoom: Float,
        panX: Float,
        panY: Float,
        customOffsets: Map<String, Pair<Int, Int>> = emptyMap(),
        singleDisplayId: String = ""
    ): WorkspaceLayout {
        val indices = selectVisibleIndices(displays, mode, singleDisplayId)
        if (indices.isEmpty()) return WorkspaceLayout()

        val wsTiles = mutableListOf<TileLayout>()
        var wsW = 0f
        var wsH = 0f

        if (indices.size == 1 || arrangement == Arrangement.HORIZONTAL) {
            var cx = 0f
            var maxH = 0f
            for (idx in indices) {
                val d = displays[idx]
                val (ew, eh) = effectiveDimensions(d)
                wsTiles.add(
                    TileLayout(
                        displayIndex = idx,
                        displayId = d.id,
                        name = d.name,
                        rotation = normalizeRotation(d.rotation),
                        primary = d.primary,
                        isVirtual = d.isVirtual,
                        sourceWidth = max(1, d.pixelWidth),
                        sourceHeight = max(1, d.pixelHeight),
                        workspaceRect = RectF(cx, 0f, ew.toFloat(), eh.toFloat()),
                        viewportRect = RectF(0f, 0f, 0f, 0f)
                    )
                )
                cx += ew.toFloat()
                maxH = max(maxH, eh.toFloat())
            }
            wsW = cx
            wsH = maxH
        } else if (arrangement == Arrangement.VERTICAL) {
            var cy = 0f
            var maxW = 0f
            for (idx in indices) {
                val d = displays[idx]
                val (ew, eh) = effectiveDimensions(d)
                wsTiles.add(
                    TileLayout(
                        displayIndex = idx,
                        displayId = d.id,
                        name = d.name,
                        rotation = normalizeRotation(d.rotation),
                        primary = d.primary,
                        isVirtual = d.isVirtual,
                        sourceWidth = max(1, d.pixelWidth),
                        sourceHeight = max(1, d.pixelHeight),
                        workspaceRect = RectF(0f, cy, ew.toFloat(), eh.toFloat()),
                        viewportRect = RectF(0f, 0f, 0f, 0f)
                    )
                )
                cy += eh.toFloat()
                maxW = max(maxW, ew.toFloat())
            }
            wsW = maxW
            wsH = cy
        } else {
            data class RawTile(val idx: Int, val x: Int, val y: Int, val w: Int, val h: Int)
            val raw = mutableListOf<RawTile>()
            var autoX = 0
            for (idx in indices) {
                val d = displays[idx]
                val (ew, eh) = effectiveDimensions(d)
                val (px, py) = if (arrangement == Arrangement.CUSTOM) {
                    customOffsets[d.id] ?: (autoX to 0)
                } else {
                    d.x to d.y
                }
                autoX += ew
                raw.add(RawTile(idx, px, py, ew, eh))
            }
            val minX = raw.minOf { it.x }
            val minY = raw.minOf { it.y }
            val maxX = raw.maxOf { it.x + it.w }
            val maxY = raw.maxOf { it.y + it.h }
            for (rt in raw) {
                val d = displays[rt.idx]
                wsTiles.add(
                    TileLayout(
                        displayIndex = rt.idx,
                        displayId = d.id,
                        name = d.name,
                        rotation = normalizeRotation(d.rotation),
                        primary = d.primary,
                        isVirtual = d.isVirtual,
                        sourceWidth = max(1, d.pixelWidth),
                        sourceHeight = max(1, d.pixelHeight),
                        workspaceRect = RectF(
                            (rt.x - minX).toFloat(),
                            (rt.y - minY).toFloat(),
                            rt.w.toFloat(),
                            rt.h.toFloat()
                        ),
                        viewportRect = RectF(0f, 0f, 0f, 0f)
                    )
                )
            }
            wsW = max(1, maxX - minX).toFloat()
            wsH = max(1, maxY - minY).toFloat()
        }

        if (viewportW <= 0f || viewportH <= 0f || wsW <= 0f || wsH <= 0f) {
            return WorkspaceLayout(wsW, wsH, 1f, 1f, 0f, 0f, 0f, 0f, wsTiles)
        }

        val fitScale = min(viewportW / wsW, viewportH / wsH)
        val effScale = when (zoomMode) {
            ZoomMode.FIT -> fitScale
            ZoomMode.ACTUAL_1TO1 -> 1.0f
            ZoomMode.FREE -> clampZoom(zoom)
        }
        val contentW = wsW * effScale
        val contentH = wsH * effScale
        val clampedPanX = if (zoomMode == ZoomMode.FIT || contentW <= viewportW) 0f else {
            val mp = (contentW - viewportW) * 0.5f
            panX.coerceIn(-mp, mp)
        }
        val clampedPanY = if (zoomMode == ZoomMode.FIT || contentH <= viewportH) 0f else {
            val mp = (contentH - viewportH) * 0.5f
            panY.coerceIn(-mp, mp)
        }
        val ox = (viewportW - contentW) * 0.5f + clampedPanX
        val oy = (viewportH - contentH) * 0.5f + clampedPanY
        val mappedTiles = wsTiles.map { t ->
            t.copy(
                viewportRect = RectF(
                    ox + t.workspaceRect.x * effScale,
                    oy + t.workspaceRect.y * effScale,
                    t.workspaceRect.w * effScale,
                    t.workspaceRect.h * effScale
                )
            )
        }
        return WorkspaceLayout(wsW, wsH, fitScale, effScale, ox, oy, clampedPanX, clampedPanY, mappedTiles)
    }

    fun zoomAtPoint(
        ws: WorkspaceLayout,
        viewportW: Float,
        viewportH: Float,
        oldZoom: Float,
        newZoom: Float,
        anchorX: Float,
        anchorY: Float,
        panX: Float,
        panY: Float
    ): ZoomResult {
        val oz = max(0.001f, oldZoom)
        val nz = clampZoom(newZoom)
        val cw0 = ws.workspaceWidth * oz
        val ch0 = ws.workspaceHeight * oz
        val ox0 = (viewportW - cw0) * 0.5f + panX
        val oy0 = (viewportH - ch0) * 0.5f + panY
        val wx = (anchorX - ox0) / oz
        val wy = (anchorY - oy0) / oz
        val cw1 = ws.workspaceWidth * nz
        val ch1 = ws.workspaceHeight * nz
        var npx = anchorX - wx * nz - (viewportW - cw1) * 0.5f
        var npy = anchorY - wy * nz - (viewportH - ch1) * 0.5f
        npx = if (cw1 <= viewportW) 0f else npx.coerceIn(-(cw1 - viewportW) * 0.5f, (cw1 - viewportW) * 0.5f)
        npy = if (ch1 <= viewportH) 0f else npy.coerceIn(-(ch1 - viewportH) * 0.5f, (ch1 - viewportH) * 0.5f)
        return ZoomResult(nz, npx, npy)
    }

    fun viewportToDisplay(ws: WorkspaceLayout, vx: Float, vy: Float): DisplayHit {
        if (ws.tiles.isEmpty() || ws.effectiveScale <= 0f) return DisplayHit(false)
        val wx = (vx - ws.originX) / ws.effectiveScale
        val wy = (vy - ws.originY) / ws.effectiveScale
        for (t in ws.tiles) {
            if (t.workspaceRect.contains(wx, wy)) {
                val tu = if (t.workspaceRect.w > 0f) (wx - t.workspaceRect.x) / t.workspaceRect.w else 0f
                val tv = if (t.workspaceRect.h > 0f) (wy - t.workspaceRect.y) / t.workspaceRect.h else 0f
                val (u, v) = tileToSourceUv(t.rotation, tu.toDouble(), tv.toDouble())
                return DisplayHit(true, t.displayIndex, t.displayId, u, v)
            }
        }
        return DisplayHit(false)
    }

    fun displayToViewport(ws: WorkspaceLayout, displayId: String, u: Double, v: Double): PointF {
        val t = ws.tiles.firstOrNull { it.displayId == displayId } ?: return PointF(false)
        val (tu, tv) = sourceToTileUv(t.rotation, u, v)
        return PointF(
            valid = true,
            x = t.viewportRect.x + tu.toFloat() * t.viewportRect.w,
            y = t.viewportRect.y + tv.toFloat() * t.viewportRect.h
        )
    }

    fun followCursorPan(
        ws: WorkspaceLayout,
        viewportW: Float,
        viewportH: Float,
        cursorVx: Float,
        cursorVy: Float,
        marginPx: Float,
        panX: Float,
        panY: Float
    ): Pair<Float, Float> {
        if (viewportW <= 0f || viewportH <= 0f) return panX to panY
        var px = panX
        var py = panY
        val m = min(marginPx, min(viewportW, viewportH) * 0.25f)
        if (cursorVx < m) px += (m - cursorVx)
        else if (cursorVx > viewportW - m) px -= (cursorVx - (viewportW - m))
        if (cursorVy < m) py += (m - cursorVy)
        else if (cursorVy > viewportH - m) py -= (cursorVy - (viewportH - m))
        val cw = ws.workspaceWidth * ws.effectiveScale
        val ch = ws.workspaceHeight * ws.effectiveScale
        px = if (cw <= viewportW) 0f else px.coerceIn(-(cw - viewportW) * 0.5f, (cw - viewportW) * 0.5f)
        py = if (ch <= viewportH) 0f else py.coerceIn(-(ch - viewportH) * 0.5f, (ch - viewportH) * 0.5f)
        return px to py
    }
}
