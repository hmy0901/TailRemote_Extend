package com.hmy0901.tailremote.extend

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertTrue
import org.junit.Test
import kotlin.math.abs

class WorkspaceLayoutEngineTest {

    private val dual = listOf(
        WorkspaceLayoutEngine.DisplayInfo("d1", "Primary", 0, 0, 1920, 1080, 1920, 1080, 96, 0, 60, primary = true),
        WorkspaceLayoutEngine.DisplayInfo("d2", "Extended", 1920, 0, 1920, 1080, 1920, 1080, 96, 0, 60, isVirtual = true, ownedByExtend = true)
    )

    @Test
    fun horizontal32by9StitchingAndHitTest() {
        val ws = WorkspaceLayoutEngine.computeLayout(
            dual, WorkspaceLayoutEngine.ViewMode.ALL, WorkspaceLayoutEngine.Arrangement.HORIZONTAL,
            1920f, 1080f, WorkspaceLayoutEngine.ZoomMode.FIT, 1f, 0f, 0f
        )
        assertEquals(3840f, ws.workspaceWidth, 0.01f)
        assertEquals(1080f, ws.workspaceHeight, 0.01f)
        assertEquals(0.5f, ws.effectiveScale, 0.001f)

        val h1 = WorkspaceLayoutEngine.viewportToDisplay(ws, 480f, 540f)
        assertTrue(h1.found && h1.displayId == "d1" && abs(h1.u - 0.5) < 0.001)
        val h2 = WorkspaceLayoutEngine.viewportToDisplay(ws, 1440f, 540f)
        assertTrue(h2.found && h2.displayId == "d2" && abs(h2.u - 0.5) < 0.001)
        assertFalse(WorkspaceLayoutEngine.viewportToDisplay(ws, 500f, 100f).found)
    }

    @Test
    fun verticalAndNegativeActualTopology() {
        val wsV = WorkspaceLayoutEngine.computeLayout(
            dual, WorkspaceLayoutEngine.ViewMode.ALL, WorkspaceLayoutEngine.Arrangement.VERTICAL,
            1920f, 1080f, WorkspaceLayoutEngine.ZoomMode.FIT, 1f, 0f, 0f
        )
        assertEquals(1920f, wsV.workspaceWidth, 0.01f)
        assertEquals(2160f, wsV.workspaceHeight, 0.01f)

        val neg = listOf(
            WorkspaceLayoutEngine.DisplayInfo("l", "Left", -1920, -200, 1920, 1080, 1280, 720, 144),
            WorkspaceLayoutEngine.DisplayInfo("m", "Main", 0, 0, 2560, 1440, 2560, 1440, 96, primary = true)
        )
        val wsA = WorkspaceLayoutEngine.computeLayout(
            neg, WorkspaceLayoutEngine.ViewMode.ALL, WorkspaceLayoutEngine.Arrangement.ACTUAL,
            1920f, 1080f, WorkspaceLayoutEngine.ZoomMode.FIT, 1f, 0f, 0f
        )
        assertEquals(4480f, wsA.workspaceWidth, 0.01f)
        assertEquals(1640f, wsA.workspaceHeight, 0.01f)
        assertEquals(0f, wsA.tiles[0].workspaceRect.x, 0.01f)
        assertEquals(1920f, wsA.tiles[1].workspaceRect.x, 0.01f)
    }

    @Test
    fun rotationAndZoomAtPointRoundTrip() {
        for (rot in listOf(0, 90, 180, 270)) {
            val (su, sv) = WorkspaceLayoutEngine.tileToSourceUv(rot, 0.25, 0.75)
            val (tu, tv) = WorkspaceLayoutEngine.sourceToTileUv(rot, su, sv)
            assertTrue(abs(tu - 0.25) < 0.001 && abs(tv - 0.75) < 0.001)
        }
        assertEquals(0.25f, WorkspaceLayoutEngine.clampZoom(0.05f), 0.001f)
        assertEquals(4.0f, WorkspaceLayoutEngine.clampZoom(8.0f), 0.001f)

        val ws = WorkspaceLayoutEngine.computeLayout(
            dual, WorkspaceLayoutEngine.ViewMode.ALL, WorkspaceLayoutEngine.Arrangement.HORIZONTAL,
            1920f, 1080f, WorkspaceLayoutEngine.ZoomMode.FREE, 1.0f, 0f, 0f
        )
        val before = WorkspaceLayoutEngine.viewportToDisplay(ws, 1200f, 540f)
        val zr = WorkspaceLayoutEngine.zoomAtPoint(ws, 1920f, 1080f, 1.0f, 2.0f, 1200f, 540f, 0f, 0f)
        val ws2 = WorkspaceLayoutEngine.computeLayout(
            dual, WorkspaceLayoutEngine.ViewMode.ALL, WorkspaceLayoutEngine.Arrangement.HORIZONTAL,
            1920f, 1080f, WorkspaceLayoutEngine.ZoomMode.FREE, zr.zoom, zr.panX, zr.panY
        )
        val after = WorkspaceLayoutEngine.viewportToDisplay(ws2, 1200f, 540f)
        assertEquals(before.displayId, after.displayId)
        assertTrue(abs(before.u - after.u) < 0.01)
    }
}
